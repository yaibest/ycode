/* A bot's memory in the window (docs/design/bot/memory.md M3): RK_BOT_MEMORY decoded again only when its version
 * changes; a dialog with the lines waiting for the owner (take or drop), the facts of MEMORY.md (the owner's first;
 * edited or forgotten; a list built only where it is seen) and the newest changes (who, what; undone). Changes go as
 * CMD_BOT_MEMORY; the core owns the file, its record and the rows. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define FACTS_SHOWN 2000   /* YC_MEM_FACTS_MAX */
#define PENDING_SHOWN 50   /* the core keeps 50 */
#define HISTORY_SHOWN 50   /* the core sends the newest 50 */
#define FACT_ROW 40.0f
#define FACTS_HIGH 320.0f  /* the facts' list at most this high (its own scroll) */

typedef struct { char *line, *text, *from; int kind; bool owner, marked; } fact_row;
typedef struct { int64_t id, at; int kind; char *label, *line, *text; } pend_row;
typedef struct { int64_t id, at, thread; int by; bool undone; char *label, *added, *removed; int nadded, nremoved; } hist_row;

static struct {
    bool open;
    int64_t bot;
    uint64_t ver;
    fact_row f[FACTS_SHOWN];
    int nf, order[FACTS_SHOWN];   /* order: the owner's first, then the rest, each as in the file */
    bool more, tidy, tidying;
    pend_row p[PENDING_SHOWN];
    int np;
    hist_row h[HISTORY_SHOWN];
    int nh;
    int editing;                  /* a fact's index being edited, -1 none */
    char edit[1024];
    bool focus;
} BM;

static void clear(void) {
    for (int i = 0; i < BM.nf; i++) { free(BM.f[i].line); free(BM.f[i].text); free(BM.f[i].from); }
    for (int i = 0; i < BM.np; i++) { free(BM.p[i].label); free(BM.p[i].line); free(BM.p[i].text); }
    for (int i = 0; i < BM.nh; i++) { free(BM.h[i].label); free(BM.h[i].added); free(BM.h[i].removed); }
    BM.nf = BM.np = BM.nh = 0;
}

static char *dup_of(yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return yb_strdup(s ? s : ""); }

static int count_lines(const char *s) { int n = 0; for (; s && *s; s++) if (*s == '\n') n++; return n; }

static void decode(const ui_res *r) {
    if (!r->blob || r->ver == BM.ver) return;
    BM.ver = r->ver;
    clear();
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *root = yyjson_doc_get_root(d), *o;
    size_t i, n;
    yyjson_arr_foreach(yyjson_obj_get(root, "facts"), i, n, o) {
        if (BM.nf == FACTS_SHOWN) break;
        fact_row *f = &BM.f[BM.nf++];
        f->line = dup_of(o, "line");
        f->text = dup_of(o, "text");
        f->from = dup_of(o, "from");
        f->kind = (int)yyjson_get_int(yyjson_obj_get(o, "kind"));
        f->owner = yyjson_is_true(yyjson_obj_get(o, "owner"));
        f->marked = yyjson_is_true(yyjson_obj_get(o, "marked"));
    }
    BM.more = yyjson_is_true(yyjson_obj_get(root, "more"));
    BM.tidy = yyjson_is_true(yyjson_obj_get(root, "tidy"));
    BM.tidying = yyjson_is_true(yyjson_obj_get(root, "tidying"));
    int k = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int j = 0; j < BM.nf; j++) if (BM.f[j].owner == (pass == 0)) BM.order[k++] = j;
    yyjson_arr_foreach(yyjson_obj_get(root, "pending"), i, n, o) {
        if (BM.np == PENDING_SHOWN) break;
        pend_row *p = &BM.p[BM.np++];
        p->id = yyjson_get_sint(yyjson_obj_get(o, "id"));
        p->at = yyjson_get_sint(yyjson_obj_get(o, "at"));
        p->label = dup_of(o, "label");
        p->line = dup_of(o, "line");
        p->text = dup_of(o, "text");
        p->kind = (int)yyjson_get_int(yyjson_obj_get(o, "kind"));
    }
    yyjson_arr_foreach(yyjson_obj_get(root, "history"), i, n, o) {
        if (BM.nh == HISTORY_SHOWN) break;
        hist_row *h = &BM.h[BM.nh++];
        h->id = yyjson_get_sint(yyjson_obj_get(o, "id"));
        h->at = yyjson_get_sint(yyjson_obj_get(o, "at"));
        h->thread = yyjson_get_sint(yyjson_obj_get(o, "thread"));
        h->by = (int)yyjson_get_int(yyjson_obj_get(o, "by"));
        h->undone = yyjson_is_true(yyjson_obj_get(o, "undone"));
        h->label = dup_of(o, "label");
        h->added = dup_of(o, "added");
        h->removed = dup_of(o, "removed");
        h->nadded = count_lines(h->added);
        h->nremoved = count_lines(h->removed);
    }
    yyjson_doc_free(d);
    if (BM.editing >= BM.nf) BM.editing = -1;
}

void ui_bot_memory(int64_t bot) {
    clear();
    memset(&BM, 0, sizeof BM);
    BM.open = true;
    BM.bot = bot;
    BM.editing = -1;
}

static void send(int op, int64_t row, const char *s1, const char *s2) {
    yc_msg *m = yc_msg_new(CMD_BOT_MEMORY);
    m->ver = (uint64_t)BM.bot;
    m->i1 = op;
    m->i2 = (int)row;
    m->s1 = s1 ? yb_strdup(s1) : NULL;
    m->s2 = s2 ? yb_strdup(s2) : NULL;
    yc_core_send(m);
}

static void when(int64_t t, char *out, size_t cap) {
    if (t <= 0) { yb_snprintf(out, cap, "\xe2\x80\x94"); return; }
    struct tm tm;
    yb_localtime(t, &tm);
    strftime(out, cap, "%m-%d %H:%M", &tm);
}

static const char *by_text(const hist_row *h) {
    switch (h->by) {
    case YC_MEMBY_OWNER: return TR(botmem_by_owner);
    case YC_MEMBY_BOT: return TR(botmem_by_bot);
    case YC_MEMBY_AUTO: return TR(botmem_by_auto);
    case YC_MEMBY_AGENT: return TR(botmem_by_agent);
    case YC_MEMBY_UNDO: return TR(botmem_by_undo);
    case YC_MEMBY_TIDY: return TR(botmem_by_tidy);
    case YC_MEMBY_CHANNEL: return TR(botmem_by_channel);
    default: return TR(botmem_by_cut);
    }
}

static const char *kind_text(int kind) {
    switch (kind) {
    case 1: return TR(botmem_kind_rule);
    case 2: return TR(botmem_kind_prefers);
    case 3: return TR(botmem_kind_decided);
    case 4: return TR(botmem_kind_lesson);
    case 5: return TR(botmem_kind_fact);
    default: return TR(botmem_kind_none);
    }
}

static void fact_line(cui_ctx *ui, int idx) {
    fact_row *f = &BM.f[idx];
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(FACT_ROW), .gap = 10, .align = CUI_ALIGN_CENTER) {
        cui_box(ui, .width = CUI_PX(56)) { kit_text(ui, kind_text(f->kind), .small = true, .tone = f->owner ? KIT_TONE_ACCENT : KIT_TONE_DIM, .nowrap = true); }
        if (BM.editing == idx) {
            cui_box(ui, .width = CUI_FILL) {
                int ev = kit_input(ui, "edit", BM.edit, sizeof BM.edit, .framed = true, .autofocus = BM.focus);
                BM.focus = false;
                if (ev & CUI_SUBMITTED) { send(YC_MEMCMD_EDIT, 0, f->line, BM.edit); BM.editing = -1; }
            }
            if (kit_link(ui, "save", TR(botmem_save))) { send(YC_MEMCMD_EDIT, 0, f->line, BM.edit); BM.editing = -1; }
            if (kit_link(ui, "cancel", TR(common_cancel))) BM.editing = -1;
        } else {
            kit_text(ui, f->text, .nowrap = true, .fill = true);
            if (f->from[0]) { char from[160]; TRF(from, sizeof from, botmem_from, TS("from", f->from)); kit_text(ui, from, .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
            if (kit_link(ui, "edit", TR(botmem_edit))) { BM.editing = idx; BM.focus = true; yb_snprintf(BM.edit, sizeof BM.edit, "%s", f->line); }
            if (kit_link(ui, "forget", TR(botmem_forget))) send(YC_MEMCMD_FORGET, 0, f->line, NULL);
        }
    }
}

static void lines_shown(cui_ctx *ui, const char *lines, const char *sign, int tone, int most) {
    int k = 0;
    for (const char *p = lines; p && *p && k < most; k++) {
        const char *nl = strchr(p, '\n');
        char one[300];
        yb_snprintf(one, sizeof one, "%s %.*s", sign, (int)(nl ? nl - p : (long)strlen(p)), p);
        kit_text(ui, one, .small = true, .mono = true, .tone = tone, .nowrap = true, .fill = true);
        p = nl ? nl + 1 : p + strlen(p);
    }
}

/* its body: in its dialog or in the bot page's panel (docs/design/bot/page.md P3) */
static void memory_body(cui_ctx *ui, const ui_res *r) {
    if (!r->blob) { kit_skeleton(ui, "botmem-wait", 5, FACT_ROW, 0, KIT_AT_ONCE(cui_time(ui))); }
    else {
        if (BM.np) {
            char head[80];
            TRF(head, sizeof head, botmem_pending_n, TN("n", BM.np));
            kit_text(ui, head, .small = true, .tone = KIT_TONE_WARNING);
            for (int i = 0; i < BM.np; i++) {
                pend_row *p = &BM.p[i];
                cui_push_id_int(ui, (int)p->id);
                cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
                    cui_box(ui, .width = CUI_PX(56)) { kit_text(ui, kind_text(p->kind), .small = true, .tone = KIT_TONE_ACCENT, .nowrap = true); }
                    cui_column(ui, .width = CUI_FILL, .gap = 2) {
                        kit_text(ui, p->text[0] ? p->text : p->line, .fill = true);
                        if (p->label[0]) { char from[160]; TRF(from, sizeof from, botmem_from, TS("from", p->label)); kit_text(ui, from, .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
                    }
                    if (kit_link(ui, "take", TR(botmem_take))) send(YC_MEMCMD_ACCEPT, p->id, NULL, NULL);
                    if (kit_link(ui, "drop", TR(botmem_drop))) send(YC_MEMCMD_DROP, p->id, NULL, NULL);
                }
                cui_pop_id(ui);
            }
            kit_separator(ui);
        }
        char head[80];
        TRF(head, sizeof head, botmem_facts_n, TN("n", BM.nf));
        kit_text(ui, head, .small = true, .tone = KIT_TONE_MUTED);
        if (!BM.nf) kit_text(ui, TR(botmem_none), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        else {
            float h = (float)BM.nf * FACT_ROW;
            if (h > FACTS_HIGH) h = FACTS_HIGH;
            int first = 0, last = 0;
            cui_virtual_list(ui, "botmem-facts", BM.nf, FACT_ROW, CUI_PX(h), &first, &last) {
                for (int k = first; k < last; k++) { cui_push_id_int(ui, BM.order[k]); fact_line(ui, BM.order[k]); cui_pop_id(ui); }
            }
        }
        if (BM.more) kit_text(ui, TR(botmem_more), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {   /* M4: tidied up each night, or now */
            if (kit_switch(ui, "botmem-tidy", BM.tidy)) { BM.tidy = !BM.tidy; send(YC_MEMCMD_TIDY_AUTO, BM.tidy, NULL, NULL); }
            kit_text(ui, TR(botmem_tidy_nightly), .fill = true);
            if (BM.tidying) kit_text(ui, TR(botmem_tidying), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
            else if (BM.nf && kit_link(ui, "tidy-now", TR(botmem_tidy_now))) { BM.tidying = true; send(YC_MEMCMD_TIDY, 0, NULL, NULL); }
        }
        if (BM.nh) {
            kit_separator(ui);
            kit_text(ui, TR(botmem_history), .small = true, .tone = KIT_TONE_MUTED);
            for (int i = 0; i < BM.nh; i++) {
                hist_row *hr = &BM.h[i];
                cui_push_id_int(ui, (int)hr->id);
                cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
                    char at[32], what[200];
                    when(hr->at, at, sizeof at);
                    kit_text(ui, at, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                    yb_snprintf(what, sizeof what, "%s%s%s", by_text(hr), hr->label[0] ? " \xc2\xb7 " : "", hr->label);
                    kit_text(ui, what, .small = true, .nowrap = true, .fill = true);
                    if (hr->undone) kit_text(ui, TR(botmem_undone), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                    else if (kit_link(ui, "undo", TR(botmem_undo))) send(YC_MEMCMD_UNDO, hr->id, NULL, NULL);
                }
                lines_shown(ui, hr->added, "+", KIT_TONE_ADDED, 3);
                lines_shown(ui, hr->removed, "\xe2\x88\x92", KIT_TONE_DELETED, 3);
                cui_pop_id(ui);
            }
        }
    }
}

void ui_bot_memory_dialog(cui_ctx *ui) {
    if (!BM.open) return;
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_MEMORY, BM.bot, 0, NULL }, YC_PRIO_VISIBLE);
    decode(r);
    const ui_bot *b = model_bot(BM.bot);
    if (!b) { BM.open = false; return; }
    char title[160];
    TRF(title, sizeof title, botmem_title, TS("name", b->name ? b->name : ""));
    kit_dialog(ui, title, &BM.open, .width = 640, .description = TR(botmem_desc)) {
        memory_body(ui, r);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Close", TR(botmem_close), KIT_BUTTON_PRIMARY, true)) BM.open = false;
        }
    }
}

void ui_bot_memory_panel(cui_ctx *ui, int64_t bot) {   /* the bot page's "Memory" */
    if (BM.open && BM.bot != bot) { kit_text(ui, TR(bot_autos_elsewhere), .small = true, .tone = KIT_TONE_DIM, .fill = true); return; }
    if (BM.bot != bot) { clear(); memset(&BM, 0, sizeof BM); BM.bot = bot; BM.editing = -1; }
    const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_MEMORY, bot, 0, NULL }, YC_PRIO_VISIBLE);
    decode(r);
    kit_text(ui, TR(botmem_desc), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    memory_body(ui, r);
}

/* self test: what the dialog has of that bot's memory (opened when it is not); false until it came */
bool ui_bot_memory_test(int64_t bot, int *facts, int *pending, int *history) {
    if (!BM.open || BM.bot != bot) ui_bot_memory(bot);
    *facts = BM.nf; *pending = BM.np; *history = BM.nh;
    return BM.ver != 0;
}
int64_t ui_bot_memory_test_row(int which, int i) { return which == 0 ? (i < BM.np ? BM.p[i].id : 0) : (i < BM.nh ? BM.h[i].id : 0); }
void ui_bot_memory_test_send(int op, int64_t row, const char *s1, const char *s2) { send(op, row, s1, s2); }
void ui_bot_memory_test_close(void) { BM.open = false; }
