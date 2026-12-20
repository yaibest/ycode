/* A reply's actions and its translation (docs/design/agent/translation.md TR1, TR6): under each finished reply, copy, the
 * votes and translate; the translation, when open, under them in a fold, streamed as it comes.
 *
 * The translation is the core's (RK_TRANSLATION, kept in its table, never part of the conversation); which replies have one
 * comes once per thread and language (RK_TRANSLATIONS). What is open, and what was asked this run, is the window's: a small
 * table by (thread, seq), the oldest going past UI_TR_KEYS. UI thread. */
#include "base/util.h"
#include "ui/ui_internal.h"
#include <ykit/kit.h>
#include "ui/settings.h"
#include "ui/lang/tr.h"
#include "client/res.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define UI_TR_KEYS 256           /* replies with a translation open or asked for, remembered; past it the oldest goes (closed) */
#define TR_FOLD_GUESS 60.0f      /* the fold's height before the translation has been measured */

typedef struct { int64_t thread; int seq; bool open, asked; unsigned long used; double since; } tr_key;   /* since: a sent one's skeleton's start */
static tr_key K[UI_TR_KEYS];
static int nk;
static unsigned long tick;
static bool kinds_set;

/* RK_TRANSLATION decoded */
enum { ST_NONE, ST_WAITING, ST_RUNNING, ST_DONE, ST_ERROR };
typedef struct { int state; char *text, *error, *model, *agent; bool cut; } tr_data;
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
    if (yyjson_is_str(t)) d->text = yb_strndup(yyjson_get_str(t), yyjson_get_len(t));
    d->error = yb_strdup(yyjson_get_str(yyjson_obj_get(o, "error")));
    d->model = yb_strdup(yyjson_get_str(yyjson_obj_get(o, "model")));
    d->agent = yb_strdup(yyjson_get_str(yyjson_obj_get(o, "agent")));
    d->cut = yyjson_get_bool(yyjson_obj_get(o, "cut"));
    yyjson_doc_free(doc);
    return d;
}

static void one_free(void *p) {
    tr_data *d = p;
    if (!d) return;
    free(d->text); free(d->error); free(d->model); free(d->agent);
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
    if (l->n) yb_qsort(l->seq, (size_t)l->n, sizeof(int), cmp_int);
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
    ui_res_kind_set(RK_TEXT_TRANSLATION, &(ui_res_kind){ .decode = one_decode, .free_data = one_free });   /* (seltr.c's: the same shape) */
}

/* a translation's fields (RK_TRANSLATION's or RK_TEXT_TRANSLATION's data), the pointers borrowed from r's data: used at once */
bool ui_translation_fields(const ui_res *r, ui_translation *out) {
    set_kinds();
    memset(out, 0, sizeof *out);
    const tr_data *d = r && r->state == RS_READY ? r->data : NULL;
    if (!d) return false;
    static const int STATES[] = { UI_TRS_NONE, UI_TRS_WAITING, UI_TRS_RUNNING, UI_TRS_DONE, UI_TRS_ERROR };
    out->state = STATES[d->state];
    out->text = d->text; out->error = d->error; out->model = d->model; out->agent = d->agent;
    out->cut = d->cut;
    return true;
}

void ui_translate_kinds(void) { set_kinds(); }

const char *ui_translate_lang_label(const char *tag) {
    int loc = yc_tr_match(tag);
    return loc >= 0 ? yc_tr_native_name(loc) : tag;
}

const char *ui_translate_lang(void) {
    const char *set = ui_pref_text(PREF_TEXT_TR_LANG);
    return set && *set ? set : yc_tr_tag(yc_tr_locale());
}

/* the language as people read it: the interface's own name for a language it has, else the tag */
static const char *lang_label(const char *tag) { return ui_translate_lang_label(tag); }

static tr_key *key_of(int64_t thread, int seq, bool add) {
    for (int i = 0; i < nk; i++) if (K[i].thread == thread && K[i].seq == seq) { K[i].used = ++tick; return &K[i]; }
    if (!add) return NULL;
    int at = nk;
    if (nk == UI_TR_KEYS) {   /* the one least recently used goes (closed) */
        at = 0;
        for (int i = 1; i < nk; i++) if (K[i].used < K[at].used) at = i;
    } else nk++;
    K[at] = (tr_key){ thread, seq, false, false, ++tick, 0 };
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
    const kit_palette *p = kit_pal();
    bool running = d && (d->state == ST_WAITING || d->state == ST_RUNNING);
    cui_row(ui, .id = "tr-body", .width = CUI_FILL, .gap = 10, .pad_top = 2, .pad_bottom = 6) {
        cui_box(ui, .width = CUI_PX(3), .height = CUI_FILL, .radius = 2, .bg = kit_c(kit_alpha(p->accent, 0.55f))) {}
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            char head[192];
            TRF(head, sizeof head, chat_translation_head, TS("lang", lang_label(lang)));
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
                if (d && d->model && *d->model) {
                    char both[320];
                    yb_snprintf(both, sizeof both, "%s · %s", head, d->model);
                    kit_text(ui, both, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
                } else kit_text(ui, head, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
                if (d && d->state == ST_DONE && d->text && kit_copy_button(ui, "tr-copy", d->text)) kit_toast(ui, TR(common_copied), 1);
            }
            if (d && d->state == ST_ERROR) {
                kit_alert(ui, TR(chat_translate_failed), d->error ? yc_tr_core_rot(d->error) : NULL, KIT_TONE_ERROR);
                if (kit_button(ui, "tr-retry", TR(chat_translate_retry), KIT_BUTTON_NEUTRAL, true))
                    ui_cmd(CMD_TRANSLATE, 0, t->id, lang, NULL, YC_TRANSLATE_START, it->seq);
            } else if (d && d->text && *d->text) {
                cui_markdown(ui, "tr-md", d->text, .size = KIT_FONT, .color = kit_c(p->text), .streaming = running,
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

/* ---- a message of the person's translated before it was sent (docs/design/agent/translation-send.md TS8) ----
 * Its item's detail says how it went ({"send": {...}}, proto/msg.h YC_SEND_*), parsed once a version (a few slots, the
 * least recently used going). Under the message: a line saying so, and the text the agent got in a fold (open while it
 * is translated, and after that until closed; else closed); a failure with "try again" and "send as written". */
#define SENT_SLOTS 8
typedef struct { int64_t thread; int seq; uint64_t ver; unsigned long used; yyjson_doc *doc; } sent_slot;
static sent_slot SS[SENT_SLOTS];

static yyjson_val *sent_of(const ui_thread *t, const ui_item *it) {
    if (!it->detail || strncmp(it->detail, "{\"send\"", 7)) return NULL;
    int at = 0;
    for (int i = 0; i < SENT_SLOTS; i++) {
        if (SS[i].doc && SS[i].thread == t->id && SS[i].seq == it->seq) {
            if (SS[i].ver == it->ver) { SS[i].used = ++tick; return yyjson_obj_get(yyjson_doc_get_root(SS[i].doc), "send"); }
            at = i;
            break;
        }
        if (SS[i].used < SS[at].used) at = i;
    }
    yyjson_doc_free(SS[at].doc);
    SS[at] = (sent_slot){ t->id, it->seq, it->ver, ++tick, yyjson_read(it->detail, strlen(it->detail), YYJSON_READ_ALLOW_INVALID_UNICODE) };
    return yyjson_obj_get(yyjson_doc_get_root(SS[at].doc), "send");
}

static int sent_state(yyjson_val *s) {
    static const char *const NAMES[] = { "waiting", "running", "done", "failed", "original" };
    const char *st = yyjson_get_str(yyjson_obj_get(s, "state"));
    for (int k = 0; st && k <= YC_SEND_ORIGINAL; k++) if (!strcmp(st, NAMES[k])) return k;
    return -1;
}

static void sent_failed(cui_ctx *ui, const ui_thread *t, const ui_item *it, const char *error) {
    kit_alert(ui, TR(chat_sent_failed), error ? yc_tr_core_rot(error) : NULL, KIT_TONE_ERROR);
    cui_row(ui, .gap = 8) {
        if (kit_button(ui, "sent-retry", TR(chat_sent_retry), KIT_BUTTON_NEUTRAL, true))
            ui_cmd(CMD_TRANSLATE, 0, t->id, NULL, NULL, YC_TRANSLATE_SEND_RETRY, it->seq);
        if (kit_button(ui, "sent-original", TR(chat_sent_original), KIT_BUTTON_NEUTRAL, true))
            ui_cmd(CMD_TRANSLATE, 0, t->id, NULL, NULL, YC_TRANSLATE_SEND_ORIGINAL, it->seq);
    }
}

static void sent_text(cui_ctx *ui, int st, const char *lang, const char *text, const char *model, double since) {
    const kit_palette *p = kit_pal();
    bool running = st == YC_SEND_WAITING || st == YC_SEND_RUNNING;
    char head[192];
    TRF(head, sizeof head, chat_sent_head, TS("lang", lang_label(lang)));
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
        if (model && *model) {
            char both[320];
            yb_snprintf(both, sizeof both, "%s · %s", head, model);
            kit_text(ui, both, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
        } else kit_text(ui, head, .small = true, .tone = KIT_TONE_DIM, .fill = true, .nowrap = true);
        if (st == YC_SEND_DONE && text && kit_copy_button(ui, "sent-copy", text)) kit_toast(ui, TR(common_copied), 1);
    }
    if (text && *text) cui_markdown(ui, "sent-md", text, .size = KIT_FONT, .color = kit_c(p->text), .streaming = running,
                                    .code_block = running ? NULL : ui_markdown_code);
    else kit_skeleton(ui, "sent-skel", 2, 20.0f, 0, KIT_AT_ONCE(since));   /* nothing yet: its lines' place held from the first frame */
}

/* the text the agent got (or gets) beside a line; or the failure with what can be done */
static void sent_panel(cui_ctx *ui, const ui_thread *t, const ui_item *it, int st, const char *lang, const char *text,
                       const char *model, const char *error, double since) {
    const kit_palette *p = kit_pal();
    cui_row(ui, .id = "sent-body", .width = CUI_FILL, .gap = 10, .pad_top = 2, .pad_bottom = 4) {
        cui_box(ui, .width = CUI_PX(3), .height = CUI_FILL, .radius = 2,
                .bg = kit_c(kit_alpha(st == YC_SEND_FAILED ? p->error : p->accent, 0.55f))) {}
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            if (st == YC_SEND_FAILED) sent_failed(ui, t, it, error);
            else sent_text(ui, st, lang, text, model, since);
        }
    }
}

void ui_sent_translation(cui_ctx *ui, ui_thread *t, const ui_item *it) {
    if (t->is_draft || !t->id) return;
    yyjson_val *s = sent_of(t, it);
    int st = s ? sent_state(s) : -1;
    if (st < 0) return;
    const char *lang = yyjson_get_str(yyjson_obj_get(s, "lang"));
    yyjson_val *tv = yyjson_obj_get(s, "text");
    const char *text = yyjson_get_str(tv), *model = yyjson_get_str(yyjson_obj_get(s, "model"));
    const char *error = yyjson_get_str(yyjson_obj_get(s, "error"));
    if (!lang) lang = "en";
    tr_key *k = key_of(t->id, it->seq, st != YC_SEND_DONE && st != YC_SEND_ORIGINAL);
    if (k && (st == YC_SEND_WAITING || st == YC_SEND_RUNNING || st == YC_SEND_FAILED)) {
        if (!k->open || k->since <= 0) k->since = cui_time(ui);
        k->open = true;   /* (and after it is done, until closed) */
    }
    bool open = k && k->open && st != YC_SEND_ORIGINAL;
    double since = k && k->since > 0 ? k->since : cui_time(ui);
    cui_push_id(ui, "sent");
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END) {
        cui_column(ui, .max_width = UI_CONTENT_WIDTH * 0.8f, .align = CUI_ALIGN_END, .gap = 2) {
            char line[192];
            if (st == YC_SEND_WAITING || st == YC_SEND_RUNNING) {
                TRF(line, sizeof line, chat_sent_translating, TS("lang", lang_label(lang)));
                kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            } else if (st == YC_SEND_DONE) {
                TRF(line, sizeof line, chat_sent_translated, TS("lang", lang_label(lang)));
                if (kit_link(ui, "sent-toggle", line)) { k = key_of(t->id, it->seq, true); k->open = !k->open; open = k->open; }
            } else if (st == YC_SEND_ORIGINAL) kit_text(ui, TR(chat_sent_as_written), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            float fold = kit_fold_progress(ui, "sent-fold", open);
            if (fold > 0.002f || open) {
                cui_rect was = cui_get_rect(ui, cui_make_id(ui, "sent-body"));
                if (kit_fold_begin(ui, fold, open, was.h > 0 ? was.h : TR_FOLD_GUESS)) {
                    sent_panel(ui, t, it, st, lang, text, model, error, since);
                    kit_fold_end(ui);
                }
            }
        }
    }
    cui_pop_id(ui);
}

/* the person's last message in t is being translated before it goes (its turn starting meanwhile says so) */
bool ui_sent_translating(const ui_thread *t) {
    for (int i = t->nitems - 1; i >= 0; i--) {
        const ui_item *it = &t->items[i];
        if (it->kind != IT_USER && it->kind != IT_STEER) continue;
        if (!it->loaded || !it->detail) return false;
        int st = sent_state(sent_of(t, it));
        return st == YC_SEND_WAITING || st == YC_SEND_RUNNING;
    }
    return false;
}

/* self test: a message's translation before it was sent, as its detail says (YC_SEND_*, -1 none) and the text sent */
int ui_sent_test_state(const ui_thread *t, const ui_item *it, const char **text) {
    yyjson_val *s = sent_of(t, it);
    if (text) *text = s ? yyjson_get_str(yyjson_obj_get(s, "text")) : NULL;
    return s ? sent_state(s) : -1;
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
