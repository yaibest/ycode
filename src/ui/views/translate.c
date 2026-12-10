/* A reply's actions and its translation (docs/design/agent/translation.md TR1, TR6): under each finished reply, copy, the
 * votes and translate; the translation, when open, under them in a fold, streamed as it comes.
 *
 * The translation is the core's (RK_TRANSLATION, kept in its table, never part of the conversation); which replies have one
 * comes once per thread and language (RK_TRANSLATIONS). What is open, and what was asked this run, is the window's: a small
 * table by (thread, seq), the oldest going past UI_TR_KEYS. UI thread. */
#include "base/util.h"
#include "ui/ui_internal.h"
#include "ui/kit/kit.h"
#include "ui/settings.h"
#include "ui/lang/tr.h"
#include "ui/res.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define UI_TR_KEYS 256           /* replies with a translation open or asked for, remembered; past it the oldest goes (closed) */
#define TR_FOLD_GUESS 60.0f      /* the fold's height before the translation has been measured */

typedef struct { int64_t thread; int seq; bool open, asked; unsigned long used; } tr_key;
static tr_key K[UI_TR_KEYS];
static int nk;
static unsigned long tick;
static bool kinds_set;

/* RK_TRANSLATION decoded */
enum { ST_NONE, ST_WAITING, ST_RUNNING, ST_DONE, ST_ERROR };
typedef struct { int state; char *text, *error, *model; bool cut; } tr_data;
/* RK_TRANSLATIONS decoded: the seqs, ascending */
typedef struct { int *seq; int n; } tr_list;

static void *one_decode(const ui_res *r) {
    tr_data *d = calloc(1, sizeof *d);
    if (!d) abort();
    yyjson_doc *doc = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(doc);
    const char *st = yyjson_get_str(yyjson_obj_get(o, "state"));
    static const char *const NAMES[] = { "none", "waiting", "running", "done", "error" };
    for (int k = 0; st && k < 5; k++) if (!strcmp(st, NAMES[k])) d->state = k;
    yyjson_val *t = yyjson_obj_get(o, "text");
    if (yyjson_is_str(t)) d->text = yc_strndup(yyjson_get_str(t), yyjson_get_len(t));
    d->error = yc_strdup(yyjson_get_str(yyjson_obj_get(o, "error")));
    d->model = yc_strdup(yyjson_get_str(yyjson_obj_get(o, "model")));
    d->cut = yyjson_get_bool(yyjson_obj_get(o, "cut"));
    yyjson_doc_free(doc);
    return d;
}

static void one_free(void *p) {
    tr_data *d = p;
    if (!d) return;
    free(d->text); free(d->error); free(d->model);
    free(d);
}

static int cmp_int(const void *a, const void *b) { int x = *(const int *)a, y = *(const int *)b; return (x > y) - (x < y); }

static void *list_decode(const ui_res *r) {
    tr_list *l = calloc(1, sizeof *l);
    if (!l) abort();
    int cap = 0;
    for (const char *p = r->blob; p && *p && l->n < YC_TRANSLATED_SEQS;) {
        int v = atoi(p);
        if (v > 0) {
            if (l->n == cap) { cap = cap ? cap * 2 : 32; l->seq = realloc(l->seq, sizeof(int) * (size_t)cap); if (!l->seq) abort(); }
            l->seq[l->n++] = v;
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    if (l->n) yc_qsort(l->seq, (size_t)l->n, sizeof(int), cmp_int);
    return l;
}

static void list_free(void *p) {
    tr_list *l = p;
    if (!l) return;
    free(l->seq);
    free(l);
}

static void set_kinds(void) {
    if (kinds_set) return;
    kinds_set = true;
    ui_res_kind_set(RK_TRANSLATION, &(ui_res_kind){ .decode = one_decode, .free_data = one_free });
    ui_res_kind_set(RK_TRANSLATIONS, &(ui_res_kind){ .decode = list_decode, .free_data = list_free });
}

const char *ui_translate_lang(void) {
    const char *set = ui_pref_text(PREF_TEXT_TR_LANG);
    return set && *set ? set : yc_tr_tag(yc_tr_locale());
}

/* the language as people read it: the interface's own name for a language it has, else the tag */
static const char *lang_label(const char *tag) {
    int loc = yc_tr_match(tag);
    return loc >= 0 ? yc_tr_native_name(loc) : tag;
}

static tr_key *key_of(int64_t thread, int seq, bool add) {
    for (int i = 0; i < nk; i++) if (K[i].thread == thread && K[i].seq == seq) { K[i].used = ++tick; return &K[i]; }
    if (!add) return NULL;
    int at = nk;
    if (nk == UI_TR_KEYS) {   /* the one least recently used goes (closed) */
        at = 0;
        for (int i = 1; i < nk; i++) if (K[i].used < K[at].used) at = i;
    } else nk++;
    K[at] = (tr_key){ thread, seq, false, false, ++tick };
    return &K[at];
}

static bool kept(const tr_list *l, int seq) {
    if (!l) return false;
    int lo = 0, hi = l->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (l->seq[mid] == seq) return true;
        if (l->seq[mid] < seq) lo = mid + 1; else hi = mid - 1;
    }
    return false;
}

/* the translation under the actions: its head (language, model, copy), the text streamed, a failure with "try again" */
static void panel(cui_ctx *ui, ui_thread *t, ui_item *it, const ui_res *r, const tr_data *d, const char *lang) {
    const yc_palette *p = ui_pal();
    bool running = d && (d->state == ST_WAITING || d->state == ST_RUNNING);
    cui_row(ui, .id = "tr-body", .width = CUI_FILL, .gap = 10, .pad_top = 2, .pad_bottom = 6) {
        cui_box(ui, .width = CUI_PX(3), .height = CUI_FILL, .radius = 2, .bg = ui_c(yc_alpha(p->accent, 0.55f))) {}
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            char head[192];
            TRF(head, sizeof head, chat_translation_head, TS("lang", lang_label(lang)));
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
                if (d && d->model && *d->model) {
                    char both[320];
                    yc_snprintf(both, sizeof both, "%s · %s", head, d->model);
                    kit_text(ui, both, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
                } else kit_text(ui, head, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
                if (d && d->state == ST_DONE && d->text && kit_copy_button(ui, "tr-copy", d->text)) kit_toast(ui, TR(common_copied), 1);
            }
            if (d && d->state == ST_ERROR) {
                kit_alert(ui, TR(chat_translate_failed), d->error ? yc_tr_core_rot(d->error) : NULL, KIT_TONE_ERROR);
                if (kit_button(ui, "tr-retry", TR(chat_translate_retry), KIT_BUTTON_NEUTRAL, true))
                    ui_cmd(CMD_TRANSLATE, 0, t->id, lang, NULL, YC_TRANSLATE_START, it->seq);
            } else if (d && d->text && *d->text) {
                cui_markdown(ui, "tr-md", d->text, .size = UI_FONT, .color = ui_c(p->text), .streaming = running,
                             .code_block = running ? NULL : ui_markdown_code);
                if (d->cut && !running) kit_text(ui, TR(chat_translate_cut), .small = true, .tone = KIT_TONE_DIM, .fill = true);
            } else {   /* nothing yet: its lines' place held (the first look: at once) */
                double since = r && r->loading_since > 0 ? r->loading_since : cui_time(ui);
                kit_skeleton(ui, "tr-skel", 3, 20.0f, 0, running ? KIT_AT_ONCE(since) : since);
            }
        }
    }
}

void ui_reply_actions(cui_ctx *ui, ui_thread *t, ui_item *it, const char *text) {
    set_kinds();
    const char *lang = ui_translate_lang();
    bool draft = t->is_draft || !t->id;
    const ui_res *lr = draft ? NULL : ui_res_use((yc_rkey){ RK_TRANSLATIONS, t->id, 0, (char *)lang }, YC_PRIO_VISIBLE);
    const tr_list *list = lr && lr->state == RS_READY ? lr->data : NULL;
    tr_key *k = draft ? NULL : key_of(t->id, it->seq, false);
    bool has = kept(list, it->seq);
    const ui_res *r = NULL;
    const tr_data *d = NULL;
    if (k && (k->open || k->asked)) {   /* open, or asked this run (its state shows on the button): its translation */
        r = ui_res_use((yc_rkey){ RK_TRANSLATION, t->id, it->seq, (char *)lang }, YC_PRIO_VISIBLE);
        d = r->state == RS_READY ? r->data : NULL;
    }
    int st = d ? d->state : has ? ST_DONE : ST_NONE;
    bool open = k && k->open;
    int tr = draft ? KIT_TR_OFF
           : st == ST_WAITING || st == ST_RUNNING ? KIT_TR_RUNNING
           : st == ST_ERROR ? KIT_TR_ERROR
           : st == ST_DONE ? (open ? KIT_TR_OPEN : KIT_TR_CLOSED)
           : KIT_TR_NONE;
    const char *tip = tr == KIT_TR_RUNNING ? TR(chat_translate_stop) : tr == KIT_TR_OPEN ? TR(chat_translate_hide)
                    : tr == KIT_TR_CLOSED ? TR(chat_translate_show) : tr == KIT_TR_ERROR ? TR(chat_translate_retry_tip) : TR(chat_translate);
    int hit = kit_reply_actions(ui, "reply", text, tr, tip);
    if (hit & CUI_RESPONSE_COPY) kit_toast(ui, TR(common_copied), 1);
    if (hit & KIT_REPLY_TRANSLATE) {
        k = key_of(t->id, it->seq, true);
        if (tr == KIT_TR_RUNNING) {   /* stopped: what came is dropped, back to none */
            ui_cmd(CMD_TRANSLATE, 0, t->id, lang, NULL, YC_TRANSLATE_STOP, it->seq);
            k->open = false;
        } else if (tr == KIT_TR_OPEN) k->open = false;
        else if (tr == KIT_TR_CLOSED) { k->open = true; k->asked = true; }
        else {   /* none, or failed: (again) */
            ui_cmd(CMD_TRANSLATE, 0, t->id, lang, NULL, YC_TRANSLATE_START, it->seq);
            k->open = true;
            k->asked = true;
        }
        open = k->open;
    }
    /* the translation, opened and closed in 160 ms */
    cui_push_id_int(ui, it->seq);
    float fold = kit_fold_progress(ui, "tr-fold", open);
    if (fold > 0.002f || open) {
        cui_rect was = cui_get_rect(ui, cui_make_id(ui, "tr-body"));
        if (kit_fold_begin(ui, fold, open, was.h > 0 ? was.h : TR_FOLD_GUESS)) {
            if (!r) {   /* (closing, not asked this run: still drawn as it was) */
                r = ui_res_use((yc_rkey){ RK_TRANSLATION, t->id, it->seq, (char *)lang }, YC_PRIO_VISIBLE);
                d = r->state == RS_READY ? r->data : NULL;
            }
            panel(ui, t, it, r, d, lang);
            kit_fold_end(ui);
        }
    }
    cui_pop_id(ui);
}

/* self test: the reply's translation opened as a click would (start, or open a kept one) */
void ui_translate_test_open(int64_t thread, int seq, bool open) {
    tr_key *k = key_of(thread, seq, true);
    if (open && !k->open) ui_cmd(CMD_TRANSLATE, 0, thread, ui_translate_lang(), NULL, YC_TRANSLATE_START, seq);
    k->open = open;
    k->asked = k->asked || open;
}

/* self test: the state of a reply's translation as its button shows it (KIT_TR_*), and its text (NULL none) */
int ui_translate_test_state(int64_t thread, int seq, const char **text) {
    const char *lang = ui_translate_lang();
    const ui_res *r = ui_res_peek((yc_rkey){ RK_TRANSLATION, thread, seq, (char *)lang });
    const tr_data *d = r && r->state == RS_READY ? r->data : NULL;
    const ui_res *lr = ui_res_peek((yc_rkey){ RK_TRANSLATIONS, thread, 0, (char *)lang });
    const tr_list *l = lr && lr->state == RS_READY ? lr->data : NULL;
    tr_key *k = key_of(thread, seq, false);
    if (text) *text = d ? d->text : NULL;
    int st = d ? d->state : kept(l, seq) ? ST_DONE : ST_NONE;
    return st == ST_WAITING || st == ST_RUNNING ? KIT_TR_RUNNING : st == ST_ERROR ? KIT_TR_ERROR
         : st == ST_DONE ? (k && k->open ? KIT_TR_OPEN : KIT_TR_CLOSED) : KIT_TR_NONE;
}

/* self test: a running translation stopped as its button would */
void ui_translate_test_stop(int64_t thread, int seq) {
    tr_key *k = key_of(thread, seq, true);
    ui_cmd(CMD_TRANSLATE, 0, thread, ui_translate_lang(), NULL, YC_TRANSLATE_STOP, seq);
    k->open = false;
}
