/* In the Markdown preview being edited (docs/design/editor/markdown-insert.md MI1, MI2): "/" typed at a line's start or after
 * a blank lists what can be put in; words selected with the pointer get a small bar of marks over them. Both only run the
 * commands of mdwrite.c.
 *
 * The list's commands, their other words (English, pinyin, its initials) and how they match: translated from Winc
 * (https://github.com/DEEIX-AI/Winc), crates/winc-app/src/app/preview/markdown/slash.rs, Apache-2.0. Modified: C, no math and
 * no contents (the preview draws neither). */
#include "ui/ui_internal.h"
#include "ui/editor/mdview.h"
#include "ui/lang/tr.h"
#include <cui/cui_icons.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- the "/" list ---- */

static const struct { int cmd, name, group, key; const char *mark, *words; } ALL[] = {   /* mark: an icon, or a word drawn as one */
    { UI_MD_H1, TR_md_h1, 0, 0, "H1", "h1 heading title biaoti bt" }, { UI_MD_H2, TR_md_h2, 0, 0, "H2", "h2 heading title biaoti bt" },
    { UI_MD_H3, TR_md_h3, 0, 0, "H3", "h3 heading title biaoti bt" },
    { UI_MD_BULLET, TR_md_bullet, 0, 0, CUI_ICON_LIST, "ul bullet list liebiao wuxu lb" }, { UI_MD_ORDERED, TR_md_ordered, 0, 0, "1.", "ol ordered numbered list liebiao youxu lb" },
    { UI_MD_TASK, TR_md_task, 0, 0, CUI_ICON_LIST_CHECKS, "todo task checkbox renwu rw" }, { UI_MD_QUOTE, TR_md_quote, 0, 0, ">", "quote blockquote yinyong yy" },
    { UI_MD_CODE_BLOCK, TR_md_code_block, 1, 0, CUI_ICON_CODE, "code block daima dm" }, { UI_MD_TABLE, TR_md_table, 1, 0, CUI_ICON_GRID_3X3, "table biaoge bg" },
    { UI_MD_IMAGE, TR_md_image, 1, 0, CUI_ICON_IMAGE, "image picture img tupian tp" }, { UI_MD_LINK, TR_md_link, 1, UI_K_MD_LINK, CUI_ICON_LINK, "link url lianjie lj" },
    { UI_MD_RULE, TR_md_rule, 1, 0, CUI_ICON_MINUS, "hr divider line rule fengexian fgx" },
    { UI_MD_NOTE, TR_md_note, 2, 0, CUI_ICON_INFO, "callout note alert tishi shuoming ts" }, { UI_MD_TIP, TR_md_tip, 2, 0, CUI_ICON_SPARKLES, "callout tip alert tishi jiqiao ts" },
    { UI_MD_IMPORTANT, TR_md_important, 2, 0, CUI_ICON_MESSAGE_SQUARE, "callout important alert tishi zhongyao ts" },
    { UI_MD_WARNING, TR_md_warning, 2, 0, CUI_ICON_TRIANGLE_ALERT, "callout warning alert tishi jinggao ts" },
    { UI_MD_CAUTION, TR_md_caution, 2, 0, CUI_ICON_CIRCLE_ALERT, "callout caution danger alert tishi zhuyi ts" },
    { UI_MD_DETAILS, TR_md_details, 2, 0, CUI_ICON_CHEVRON_RIGHT, "details toggle fold zhedie zd" },
    { UI_MD_FLOW, TR_md_flow, 3, 0, CUI_ICON_GIT_BRANCH, "mermaid flowchart diagram chart liuchengtu tu" },
    { UI_MD_SEQUENCE, TR_md_sequence, 3, 0, CUI_ICON_SHUFFLE, "mermaid sequence diagram chart shixutu tu" },
    { UI_MD_GANTT, TR_md_gantt, 3, 0, CUI_ICON_CHART_BAR, "mermaid gantt schedule diagram chart gantetu tu" },
    { UI_MD_DATE, TR_md_date, 4, 0, CUI_ICON_CALENDAR, "date today time riqi rq" },
};
#define NALL ((int)(sizeof ALL / sizeof ALL[0]))
#define RECENT 3              /* first while nothing is typed after the "/" */
#define QUERY_CHARS 24        /* a longer one is no command: the list goes */
#define ROW 28.0f
#define ROWS 8                /* rows it is high; the rest scrolls */
#define LIST_W 264.0f

static struct {
    bool armed, moved;
    size_t at, end;           /* "/" and what follows it, to the caret */
    int mark;                 /* the "/"'s bytes ("、", the same key in a Chinese input method, is 3) */
    char q[QUERY_CHARS * 4 + 1];
    int hit[NALL], n, hl;
    int recent[RECENT], nrecent;
    cui_rect where;           /* where the "/" was drawn last */
    int shown;                /* rows built in the last frame (self test) */
} SL;

static bool word_starts(const char *s, const char *q) {
    size_t n = strlen(q);
    for (const char *w = s; w && *w; ) {
        if (!strncasecmp(w, q, n)) return true;
        w = strchr(w, ' ');
        if (w) w++;
    }
    return false;
}

static int rank(int i, const char *q) {   /* 0 best; -1 no match */
    if (!*q) {
        for (int k = 0; k < SL.nrecent; k++) if (SL.recent[k] == i) return k;
        return RECENT;
    }
    const char *name = yc_tr(ALL[i].name);
    if (!strncasecmp(name, q, strlen(q))) return 0;
    if (word_starts(name, q) || word_starts(ALL[i].words, q)) return 1;
    return (unsigned char)q[0] >= 0x80 && strstr(name, q) ? 2 : -1;
}

/* what is typed read again from the text; false: no "/" being typed any more */
static bool slash_now(void) {
    md_doc m;
    SL.n = 0;
    if (!SL.armed) return false;
    if (!md_live_focused() || !md_write_doc(&m) || m.a != m.b || m.a < SL.at + (size_t)SL.mark || m.a - SL.at - (size_t)SL.mark >= sizeof SL.q) return SL.armed = false;
    char s[sizeof SL.q + 4];
    size_t n = yb_text_read(m.t, SL.at, m.a - SL.at, s), chars = 0;
    s[n] = 0;
    for (size_t i = (size_t)SL.mark; i < n; i++) { if ((unsigned char)s[i] < 0x20) return SL.armed = false; chars += ((unsigned char)s[i] & 0xC0) != 0x80; }
    if (n < (size_t)SL.mark || memcmp(s, SL.mark == 1 ? "/" : "、", (size_t)SL.mark) || chars > QUERY_CHARS || s[SL.mark] == ' ') return SL.armed = false;
    if (strcmp(SL.q, s + SL.mark)) { yb_snprintf(SL.q, sizeof SL.q, "%s", s + SL.mark); SL.hl = 0; SL.moved = true; }
    SL.end = m.a;
    for (int r = 0; r <= RECENT; r++) for (int i = 0; i < NALL; i++) if (rank(i, SL.q) == r) SL.hit[SL.n++] = i;
    if (SL.hl >= SL.n) SL.hl = 0;
    return true;
}

void md_insert_typed(const char *s) {
    if (SL.armed || (strcmp(s, "/") && strcmp(s, "、"))) return;
    md_doc m;
    size_t n = strlen(s);
    if (!md_write_doc(&m) || m.a != m.b || m.a < n) return;
    size_t at = m.a - n;
    int before = at ? yb_text_byte(m.t, at - 1) : '\n';
    if (before != '\n' && before != ' ' && before != '\t') return;
    if (md_write_kind(&m, at) != YB_MD_PROSE || md_write_in_code(&m, at)) return;
    SL.armed = SL.moved = true;
    SL.at = at;
    SL.mark = (int)n;
    SL.q[0] = 0;
    SL.hl = 0;
}

static void take(int k) {
    if (k < 0 || k >= SL.n) return;
    int i = SL.hit[k], to = 0;
    SL.armed = false;
    if (!md_write_over_run(SL.at, SL.end, ALL[i].cmd)) return;
    while (to < SL.nrecent && SL.recent[to] != i) to++;   /* the first of the recent ones now */
    if (to == SL.nrecent && SL.nrecent < RECENT) SL.nrecent++;
    if (to == RECENT) to--;
    for (; to; to--) SL.recent[to] = SL.recent[to - 1];
    SL.recent[0] = i;
}

bool md_insert_key(int key, int mods) {
    if (!SL.armed || mods || !slash_now() || !SL.n) return false;
    switch (key) {
    case CUI_KEY_UP: SL.hl = (SL.hl + SL.n - 1) % SL.n; SL.moved = true; return true;
    case CUI_KEY_DOWN: SL.hl = (SL.hl + 1) % SL.n; SL.moved = true; return true;
    case CUI_KEY_ENTER: case CUI_KEY_TAB: take(SL.hl); return true;
    case CUI_KEY_ESCAPE: SL.armed = false; return true;
    default: return false;
    }
}

typedef struct { const char *mark, *name; char keys[32]; bool hl, hovered, line; } row_paint;

static void paint_mark(cui_ctx *ui, const char *mark, cui_rect r, cui_color c) {
    if ((unsigned char)mark[0] >= 0x80) { cui_draw_icon(ui, mark, r, 15, c); return; }
    float w = cui_measure_text(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, mark, -1).width;
    cui_draw_text(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, (cui_vec2){ r.x + (r.w - w) / 2, kit_text_top(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, r.y, r.h) }, c, mark, -1);
}

static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    const row_paint *w = user;
    const kit_palette *p = kit_pal();
    if (w->hl || w->hovered) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(w->hl ? p->selected_inactive : p->hover));
    if (w->line) cui_draw_rect(ui, (cui_rect){ r.x + 8, r.y, r.w - 16, 1 }, CUI_CORNERS(0), kit_c(p->border));
    paint_mark(ui, w->mark, (cui_rect){ r.x + 8, r.y, 22, r.h }, kit_c(p->text_muted));
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 38, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), w->name, -1);
    float kw = w->keys[0] ? cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, w->keys, -1).width : 0;
    if (kw > 0) cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + r.w - 10 - kw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), w->keys, -1);
}

static bool in_view(cui_rect r, cui_rect view) { return r.y + r.h > view.y && r.y < view.y + view.h; }

static void shut(cui_ctx *ui, const char *id) { if (cui_popover_is_open(ui, id)) cui_popover_close(ui, id); }

static void slash_view(cui_ctx *ui, cui_rect view) {
    cui_rect r;
    SL.shown = 0;
    bool on = slash_now() && SL.n;
    if (on && md_live_where(ui, SL.at, &r)) SL.where = (cui_rect){ r.x, r.y, r.w > 1 ? r.w : 1, r.h };
    if (!on || !in_view(SL.where, view)) { shut(ui, "md-slash"); return; }
    if (!cui_popover_is_open(ui, "md-slash")) cui_popover_open(ui, "md-slash");
    float h = (float)(SL.n < ROWS ? SL.n : ROWS) * ROW;
    int pick = -1;
    kit_popover(ui, "md-slash", .placement = CUI_PLACE_BOTTOM_START, .width = LIST_W, .pad = 6, .anchor = SL.where, .keep_open = true) {
        if (SL.moved) {   /* the picked one in view */
            cui_scroll_info si = cui_scroll_get(ui, "md-slash-list");
            float y = (float)SL.hl * ROW;
            if (y < si.y) cui_scroll_jump(ui, "md-slash-list", y);
            else if (y + ROW > si.y + h) cui_scroll_jump(ui, "md-slash-list", y + ROW - h);
            SL.moved = false;
        }
        cui_scroll(ui, .id = "md-slash-list", .width = CUI_FILL, .height = CUI_PX(h)) {
            for (int k = 0; k < SL.n; k++) {
                int i = SL.hit[k];
                row_paint w = { .mark = ALL[i].mark, .name = yc_tr(ALL[i].name), .hl = k == SL.hl };
                w.line = !SL.q[0] && k && ALL[SL.hit[k - 1]].group != ALL[i].group;
                if (ALL[i].key) yb_snprintf(w.keys, sizeof w.keys, "%s", ui_keys(ALL[i].key));
                cui_push_id_int(ui, i);
                w.hovered = kit_hovering(ui, "row");
                if (kit_painted(ui, "row", CUI_FILL, CUI_PX(ROW), paint_row, &w, sizeof w).clicked) pick = k;
                if (w.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                cui_pop_id(ui);
                SL.shown++;
            }
        }
    }
    if (pick >= 0) { take(pick); md_live_refocus(); }
}

/* ---- the bar over a selection ---- */

static const struct { int cmd, key, tip; const char *mark; } MARKS[] = {
    { UI_MD_BOLD, UI_K_MD_BOLD, TR_md_bold, CUI_ICON_BOLD }, { UI_MD_ITALIC, UI_K_MD_ITALIC, TR_md_italic, CUI_ICON_ITALIC },
    { UI_MD_STRIKE, UI_K_MD_STRIKE, TR_md_strike, "S" }, { UI_MD_CODE, UI_K_MD_CODE, TR_md_code, CUI_ICON_CODE }, { UI_MD_LINK, UI_K_MD_LINK, TR_md_link, CUI_ICON_LINK },
};
#define NMARKS ((int)(sizeof MARKS / sizeof MARKS[0]))

static struct { bool on, shown; size_t a, b; unsigned long ver; unsigned marked; cui_rect at[NMARKS]; } TB;   /* the selection it is for; marked: a bit each of MARKS (for a, b, ver) */

static void bar_for(const md_doc *m) {
    TB.on = true;
    TB.a = m->a;
    TB.b = m->b;
    TB.ver = m->d.version;
    TB.marked = 0;
    for (int i = 0; i < NMARKS; i++) if (MARKS[i].cmd != UI_MD_LINK && ui_md_marked(MARKS[i].cmd)) TB.marked |= 1u << i;
}

void md_insert_selected(void) {
    md_doc m;
    TB.on = false;
    if (!ui_pref(PREF_MD_TOOLBAR) || !md_write_doc(&m) || m.a == m.b || yb_text_line_of(m.t, m.a) != yb_text_line_of(m.t, m.b)) return;
    int kind = md_write_kind(&m, m.a);
    if (kind == YB_MD_PROSE || kind == YB_MD_TABLE) bar_for(&m);
}

typedef struct { const char *mark; bool on, hovered; } mark_paint;

static void paint_button(cui_ctx *ui, cui_rect r, void *user) {
    const mark_paint *w = user;
    const kit_palette *p = kit_pal();
    if (w->on || w->hovered) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(w->on ? p->selected_inactive : p->hover));
    cui_color c = kit_c(w->on ? p->accent : p->text_muted);
    paint_mark(ui, w->mark, r, c);
    if (w->mark[0] == 'S') cui_draw_rect(ui, (cui_rect){ r.x + r.w / 2 - 6, floorf(r.y + r.h / 2), 12, 1 }, CUI_CORNERS(0), c);
}

static void bar_view(cui_ctx *ui, cui_rect view) {
    md_doc m;
    cui_rect r, z;
    TB.shown = false;
    if (TB.on && (!md_live_on() || !md_write_doc(&m) || m.a != TB.a || m.b != TB.b || m.d.version != TB.ver)) TB.on = false;
    if (!TB.on || !md_live_where(ui, TB.a, &r) || !in_view(r, view)) { shut(ui, "md-marks"); return; }
    if (md_live_where(ui, TB.b, &z) && fabsf(z.y - r.y) < 1 && z.x > r.x) r.w = z.x - r.x;
    else if (r.w < 1) r.w = 1;
    if (!cui_popover_is_open(ui, "md-marks")) cui_popover_open(ui, "md-marks");
    int pick = -1;
    kit_popover(ui, "md-marks", .placement = CUI_PLACE_TOP, .width = (float)NMARKS * 30 + 8, .pad = 4, .anchor = r, .keep_open = true) {
        cui_row(ui, .width = CUI_FILL, .gap = 2) {
            for (int i = 0; i < NMARKS; i++) {
                mark_paint w = { MARKS[i].mark, (TB.marked >> i & 1) != 0, false };
                cui_push_id_int(ui, i);
                w.hovered = kit_hovering(ui, "mark");
                if (kit_painted(ui, "mark", CUI_PX(28), CUI_PX(26), paint_button, &w, sizeof w).clicked) pick = i;
                TB.at[i] = cui_get_rect(ui, cui_last_id(ui));
                if (w.hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); kit_tooltip(ui, yc_tr(MARKS[i].tip), MARKS[i].key); }
                cui_pop_id(ui);
            }
        }
        TB.shown = true;
    }
    if (pick < 0) return;
    ui_md_run(MARKS[pick].cmd);
    TB.on = false;
    if (MARKS[pick].cmd != UI_MD_LINK && md_write_doc(&m) && m.a != m.b) bar_for(&m);   /* it stays for another one; a link wants its address typed */
}

void md_insert_view(cui_ctx *ui, cui_rect view) {
    slash_view(ui, view);
    bar_view(ui, view);
}

int ui_mdinsert_test(bool *toolbar, int mark, cui_rect *r) {
    *toolbar = TB.shown;
    if (TB.shown && mark >= 0 && mark < NMARKS) *r = TB.at[mark];
    return SL.shown;
}
