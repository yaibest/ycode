/* In the Markdown preview being edited (docs/design/editor/markdown-insert.md MI5, MI6): the buttons around a table and a
 * code block. The table under the pointer, else the caret's, has a "+" bar along its foot (a row more) and its right side
 * (a column more), and a handle at its row and over its column with what can be done to them; a code block has a button
 * with its language, which opens a list to pick from. They only run the commands of mdwrite.c, where the button is: the
 * preview need not have the caret yet. */
#include "ui/ui_internal.h"
#include "ui/editor/mdview.h"
#include "ui/lang/tr.h"
#include "syntax/syntax.h"
#include <cui/cui_icons.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define BAR 14.0f             /* how thick a "+" bar is, and how far from the table */
#define BAR_GAP 3.0f
#define HANDLE 14.0f
#define REACH 22.0f           /* the pointer this near a table still means it: over to its buttons */
#define CHIP_H 20.0f
#define LANG_W 240.0f
#define LANG_ROW 26.0f
#define LANG_ROWS 9           /* rows it is high; the rest scrolls */
#define LANG_MAX (YB_SYN_LANG_MAX + 8)
#define RECENT 4
#define WORD 40               /* a language's bytes; a longer one is cut in the button and not offered */

enum { PART_ROW, PART_COL, PART_ROW_MENU, PART_COL_MENU, PART_LANG, PARTS };

typedef struct { cui_md_block_info i; size_t base; } found;   /* base: its section's start: i's offsets are from there */

static struct {
    bool near;                /* the pointer is over a block, or on its way to its buttons */
    size_t shown;             /* the table whose buttons show: they fade in */
    bool any;
    kit_clock in;
    int menu;                 /* PART_ROW_MENU, PART_COL_MENU: open; 0 none */
    cui_md_block_info at;     /* what it was opened on */
    size_t base;
    cui_rect part[PARTS];     /* (self test) */
} TB;

static struct {
    int ask;                  /* frames left to find the block just put in, then its list opens */
    bool open, moved;
    size_t at;                /* in its code block */
    cui_rect where;
    char q[WORD], now[WORD];
    int hl, rows;
    char recent[RECENT][WORD];
    int nrecent;
} LG;

/* ---- which one ---- */

static bool block_at(cui_ctx *ui, const md_view *v, cui_vec2 p, float margin, found *f) {
    md_place s;
    float y = p.y - v->view.y + v->si.y;
    for (int k = 0; k < md_sections(); k++) {
        if (!md_section_at(k, &s) || y > s.y + s.h + margin) continue;
        if (s.y > y + margin) break;
        cui_push_id_scope(ui, s.scope);
        bool ok = cui_markdown_block_at(ui, s.id, p, margin, &f->i);
        cui_pop_id(ui);
        f->base = s.from;
        if (ok) return true;
    }
    return false;
}

static bool block_of(cui_ctx *ui, const md_view *v, size_t at, found *f) {   /* the one an offset is in */
    cui_rect r;
    return md_live_where(ui, at, &r) && block_at(ui, v, (cui_vec2){ r.x, r.y + r.h / 2 }, 2, f) && at >= f->base + (size_t)f->i.from && at <= f->base + (size_t)f->i.to;
}

/* ---- painting ---- */

typedef struct { const char *icon; float k; bool hovered; } bar_paint;

static cui_color faded(kit_color c, float k) { cui_color q = kit_c(c); q.a *= k; return q; }

static void paint_bar(cui_ctx *ui, cui_rect r, void *user) {
    const bar_paint *w = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect(ui, r, CUI_CORNERS(4), faded(w->hovered ? p->accent_fill : p->hover, w->k));
    cui_draw_icon(ui, w->icon, r, 12, faded(w->hovered ? p->text_on_accent : p->text_muted, w->k));
}

static void paint_handle(cui_ctx *ui, cui_rect r, void *user) {
    const bar_paint *w = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect_border(ui, r, CUI_CORNERS(4), cui_alpha(kit_over(p->popup_bg, w->hovered ? p->hover : p->popup_bg), w->k), faded(p->border, w->k), 1);
    cui_draw_icon(ui, w->icon, r, 11, faded(w->hovered ? p->text : p->text_muted, w->k));
}

typedef struct { char text[WORD]; bool hovered, none; } chip_paint;

static void paint_chip(cui_ctx *ui, cui_rect r, void *user) {
    const chip_paint *w = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect_border(ui, r, CUI_CORNERS(5), kit_over(p->popup_bg, w->hovered ? p->hover : p->popup_bg), kit_c(p->border), 1);
    cui_color c = kit_c(w->none ? p->text_muted : p->text);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + 8, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, c, w->text, -1);
    cui_draw_icon(ui, CUI_ICON_CHEVRON_DOWN, (cui_rect){ r.x + r.w - 20, r.y, 16, r.h }, 12, kit_c(p->text_muted));
}

/* a button at r (window coordinates), over the text: false while it is not wholly in view. True: clicked */
static bool put(cui_ctx *ui, const md_view *v, int part, cui_rect r, cui_paint_fn paint, void *w, size_t size, bool *hovered, const char *tip) {
    static const char *const ID[PARTS] = { "md-add-row", "md-add-col", "md-row-menu-at", "md-col-menu-at", "md-lang-at" };
    bool clicked = false;
    if (r.y < v->view.y || r.y + r.h > v->view.y + v->view.h || r.x < v->view.x || r.w < 8 || r.h < 8) return false;
    cui_rect area = cui_get_rect(ui, cui_make_id(ui, "md-area"));
    *hovered = kit_hovering(ui, ID[part]);
    cui_row(ui, .width = CUI_FILL, .pad_left = r.x - area.x, .pad_top = r.y - area.y) {
        clicked = kit_painted(ui, ID[part], CUI_PX(r.w), CUI_PX(r.h), paint, w, size).clicked;
        if (*hovered) { cui_set_cursor(ui, CUI_CURSOR_HAND); TB.near = true; if (tip) kit_tooltip(ui, tip, 0); }
    }
    TB.part[part] = r;
    return clicked;
}

/* ---- a table's ---- */

static void menu_items(cui_ctx *ui) {
    static const struct { int cmd, name; const char *icon; } ROW[] = {
        { UI_MD_ROW_ABOVE, TR_md_row_above, CUI_ICON_ARROW_UP }, { UI_MD_ROW_BELOW, TR_md_row_below, CUI_ICON_ARROW_DOWN }, { -1, 0, NULL }, { UI_MD_DEL_ROW, TR_md_del_row, CUI_ICON_TRASH_2 } },
        COL[] = { { UI_MD_COL_LEFT, TR_md_col_left, CUI_ICON_ARROW_LEFT }, { UI_MD_COL_RIGHT, TR_md_col_right, CUI_ICON_ARROW_RIGHT }, { -1, 0, NULL },
        { UI_MD_ALIGN_LEFT, TR_md_align_left, NULL }, { UI_MD_ALIGN_CENTER, TR_md_align_center, NULL }, { UI_MD_ALIGN_RIGHT, TR_md_align_right, NULL }, { UI_MD_ALIGN_NONE, TR_md_align_none, NULL }, { -1, 0, NULL },
        { UI_MD_DEL_COL, TR_md_del_col, CUI_ICON_TRASH_2 } };
    bool row = TB.menu == PART_ROW_MENU;
    int n = row ? (int)(sizeof ROW / sizeof ROW[0]) : (int)(sizeof COL / sizeof COL[0]);
    size_t cell = TB.base + (size_t)TB.at.cell;
    for (int i = 0; i < n; i++) {
        int cmd = row ? ROW[i].cmd : COL[i].cmd;
        if (cmd < 0) { kit_menu_separator(ui); continue; }
        bool no = (TB.at.row == 0 && (cmd == UI_MD_ROW_ABOVE || cmd == UI_MD_DEL_ROW)) || (TB.at.cols < 2 && cmd == UI_MD_DEL_COL);   /* the header stays */
        if (kit_menu_item(ui, yc_tr(row ? ROW[i].name : COL[i].name), .icon = row ? ROW[i].icon : COL[i].icon, .disabled = no)) md_live_do(ui, cell, cmd, NULL);
    }
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(md_del_table), .icon = CUI_ICON_TRASH_2, .danger = true)) md_live_do(ui, cell, UI_MD_DEL_TABLE, NULL);
}

static void table_view(cui_ctx *ui, const md_view *v, const found *f) {
    const cui_md_block_info *t = &f->i;
    cui_rect r = t->r;
    size_t id = f->base + (size_t)t->from;
    if (!TB.any || TB.shown != id) { TB.shown = id; TB.in = kit_clock_start(ui, 0.12f); }
    TB.any = true;
    bar_paint w = { CUI_ICON_PLUS, kit_clock_progress(ui, TB.in), false };
    bool over;
    found end;
    /* a bar along the part of the side that is in view */
    float x0 = fmaxf(r.x, v->view.x), x1 = fminf(r.x + r.w, v->view.x + v->view.w), y0 = fmaxf(r.y, v->view.y), y1 = fminf(r.y + r.h, v->view.y + v->view.h);
    w.hovered = kit_hovering(ui, "md-add-row");
    if (put(ui, v, PART_ROW, (cui_rect){ x0, r.y + r.h + BAR_GAP, x1 - x0, BAR }, paint_bar, &w, sizeof w, &over, TR(md_add_row)) && block_at(ui, v, (cui_vec2){ r.x + 1, r.y + r.h - 1 }, 0, &end)) md_live_do(ui, end.base + (size_t)end.i.cell, UI_MD_ROW_BELOW, NULL);   /* the caret in the new row's first cell */
    w.hovered = kit_hovering(ui, "md-add-col");
    if (put(ui, v, PART_COL, (cui_rect){ r.x + r.w + BAR_GAP, y0, BAR, y1 - y0 }, paint_bar, &w, sizeof w, &over, TR(md_add_col)) && block_at(ui, v, (cui_vec2){ r.x + r.w - 1, r.y + 1 }, 0, &end)) md_live_do(ui, end.base + (size_t)end.i.last_col, UI_MD_COL_RIGHT, NULL);   /* in its header */
    int open = 0;
    w.icon = CUI_ICON_ELLIPSIS_VERTICAL;
    w.hovered = kit_hovering(ui, "md-row-menu-at") || TB.menu == PART_ROW_MENU;
    cui_rect at = { r.x - HANDLE - BAR_GAP, floorf(t->row_r.y + (t->row_r.h - 20) / 2), HANDLE, 20 };
    if (put(ui, v, PART_ROW_MENU, at, paint_handle, &w, sizeof w, &over, TR(md_row_actions))) open = PART_ROW_MENU;
    w.icon = CUI_ICON_ELLIPSIS;
    w.hovered = kit_hovering(ui, "md-col-menu-at") || TB.menu == PART_COL_MENU;
    float cx = t->col_r.x + t->col_r.w / 2;
    at = (cui_rect){ floorf(cx - 14), r.y - HANDLE / 2, 28, HANDLE };
    if (cx > r.x && cx < r.x + r.w && put(ui, v, PART_COL_MENU, at, paint_handle, &w, sizeof w, &over, TR(md_col_actions))) open = PART_COL_MENU;
    if (open) { TB.menu = open; TB.at = *t; TB.base = f->base; cui_popover_open(ui, "md-table-menu"); }
}

/* ---- a code block's language ---- */

typedef struct { const char *name, *word; } lang_row;   /* word: what is written ("" none); name NULL: the words typed, as they are */

static void language_at(const char *text, size_t len, size_t at, char *out, size_t cap) {   /* the opening line at `at`: its first word */
    size_t i = at;
    while (i < len && text[i] == ' ') i++;
    char m = i < len ? text[i] : 0;
    while (i < len && text[i] == m) i++;
    while (i < len && (text[i] == ' ' || text[i] == '\t')) i++;
    size_t a = i;
    while (i < len && (unsigned char)text[i] > ' ') i++;
    yb_snprintf(out, cap, "%.*s", (int)(i - a < cap ? i - a : cap), text + a);
}

static const char *language_name(const char *word) {   /* as the list names it; the word itself when it knows none */
    if (!*word) return TR(md_lang_none);
    if (!strcmp(word, "mermaid")) return "Mermaid";
    char file[WORD + 2];
    const yb_language *l = yb_syn_set_find(ui_syn_set(), word);
    if (!l) { yb_snprintf(file, sizeof file, "a.%s", word); l = yb_syn_set_detect(ui_syn_set(), file, NULL); }
    return !l || yb_syn_is_plain(l) ? word : l->name;
}

static bool has_ext(const yb_language *l, const char *q) {
    for (const char *const *e = l->extensions; e && *e; e++) if (!strcasecmp(*e, q)) return true;
    return false;
}
static bool holds(const char *s, const char *q, size_t n) {
    for (; *s; s++) if (!strncasecmp(s, q, n)) return true;
    return false;
}
static int lang_rank(const yb_language *l, const char *q, size_t n) {   /* 0 best; -1 none */
    if (!strcasecmp(l->id, q) || !strcasecmp(l->name, q) || has_ext(l, q)) return 0;
    if (!strncasecmp(l->id, q, n) || !strncasecmp(l->name, q, n)) return 1;
    return holds(l->name, q, n) || holds(l->id, q, n) ? 2 : -1;
}
static int by_name(const void *a, const void *b) { return strcasecmp(((const lang_row *)a)->name, ((const lang_row *)b)->name); }

static int lang_rows(lang_row *out) {   /* nothing typed: the ones used last, none, then all by name; else the best first, the words as typed last */
    const yb_syn_set *set = ui_syn_set();
    int n = 0, count = yb_syn_set_count(set);
    size_t nq = strlen(LG.q);
    if (!nq) {
        for (int i = 0; i < LG.nrecent; i++) out[n++] = (lang_row){ language_name(LG.recent[i]), LG.recent[i] };
        out[n++] = (lang_row){ TR(md_lang_plain), "" };
    }
    for (int r = nq ? 0 : 2; r <= 2; r++) {
        int from = n;
        if (nq ? r == 1 && !strncasecmp("mermaid", LG.q, nq) : 1) out[n++] = (lang_row){ "Mermaid", "mermaid" };
        for (int i = 0; i < count && n < LANG_MAX - 1; i++) {
            const yb_language *l = yb_syn_set_at(set, i);
            if (!yb_syn_is_plain(l) && strlen(l->id) < WORD && (!nq || lang_rank(l, LG.q, nq) == r)) out[n++] = (lang_row){ l->name, l->id };
        }
        yb_qsort(out + from, (size_t)(n - from), sizeof *out, by_name);
    }
    if (nq && (!n || (strcasecmp(out[0].word, LG.q) && lang_rank(yb_syn_set_find(set, out[0].word) ? yb_syn_set_find(set, out[0].word) : yb_syn_plain(), LG.q, nq) != 0)) && !strpbrk(LG.q, " `\t")) out[n++] = (lang_row){ NULL, LG.q };
    return n;
}

typedef struct { char name[96], word[WORD]; bool hl, hovered, current; } lang_paint;

static void paint_lang(cui_ctx *ui, cui_rect r, void *user) {
    const lang_paint *w = user;
    const kit_palette *p = kit_pal();
    if (w->hl || w->hovered) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(w->hl ? p->selected_inactive : p->hover));
    if (w->current) cui_draw_icon(ui, CUI_ICON_CHECK, (cui_rect){ r.x + 4, r.y, 18, r.h }, 13, kit_c(p->accent));
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 26, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), w->name, -1);
    float ww = w->word[0] ? cui_measure_text(ui, CUI_FONT_MONO, KIT_FONT_SMALL, w->word, -1).width : 0;
    if (ww > 0) cui_draw_text(ui, CUI_FONT_MONO, KIT_FONT_SMALL, (cui_vec2){ r.x + r.w - 10 - ww, kit_text_top(ui, CUI_FONT_MONO, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), w->word, -1);
}

static void lang_open(cui_ctx *ui, size_t at, const char *now, cui_rect where) {
    LG.open = LG.moved = true;
    LG.at = at;
    LG.where = where;
    LG.q[0] = 0;
    LG.hl = 0;
    yb_snprintf(LG.now, sizeof LG.now, "%s", now);
    cui_popover_open(ui, "md-lang");
}

static void lang_take(cui_ctx *ui, const lang_row *w) {
    char word[WORD];
    yb_snprintf(word, sizeof word, "%s", w->word);   /* (it may be one of `recent`) */
    if (*word) {
        int to = 0;
        while (to < LG.nrecent && strcmp(LG.recent[to], word)) to++;
        if (to == LG.nrecent && LG.nrecent < RECENT) LG.nrecent++;
        if (to == RECENT) to--;
        for (; to; to--) memcpy(LG.recent[to], LG.recent[to - 1], WORD);
        memcpy(LG.recent[0], word, WORD);
    }
    md_live_do(ui, LG.at, -1, word);
    cui_popover_close(ui, "md-lang");
    LG.open = false;
}

static void lang_list(cui_ctx *ui) {
    LG.rows = 0;
    if (!LG.open) return;
    if (!cui_popover_is_open(ui, "md-lang")) { LG.open = false; return; }
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) md_live_refocus();
    lang_row *row = cui_frame_alloc(ui, sizeof *row * (LANG_MAX + RECENT + 2));
    kit_popover(ui, "md-lang", .placement = CUI_PLACE_BOTTOM_START, .width = LANG_W, .pad = 6, .gap = 4, .anchor = LG.where) {
        char was[WORD];
        memcpy(was, LG.q, WORD);
        bool enter = (kit_search_field(ui, "md-lang-search", LG.q, sizeof LG.q, TR(md_lang_search), true, NULL) & CUI_SUBMITTED) != 0;
        int n = lang_rows(row), first = 0, last = 0, pick = -1;
        if (strcmp(was, LG.q)) { LG.hl = 0; LG.moved = true; }
        if (cui_key_pressed(ui, CUI_KEY_DOWN) && n) { LG.hl = (LG.hl + 1) % n; LG.moved = true; }
        if (cui_key_pressed(ui, CUI_KEY_UP) && n) { LG.hl = (LG.hl + n - 1) % n; LG.moved = true; }
        if (LG.hl >= n) LG.hl = 0;
        if (!n) cui_box(ui, .width = CUI_FILL, .pad = 8) { kit_text(ui, TR(md_lang_no_match), .small = true, .tone = KIT_TONE_DIM); }
        else {
            float h = (float)(n < LANG_ROWS ? n : LANG_ROWS) * LANG_ROW, y = (float)LG.hl * LANG_ROW;
            if (LG.moved) {
                cui_scroll_info si = cui_scroll_get(ui, "md-lang-list");
                if (y < si.y) cui_scroll_jump(ui, "md-lang-list", y);
                else if (y + LANG_ROW > si.y + h) cui_scroll_jump(ui, "md-lang-list", y + LANG_ROW - h);
                LG.moved = false;
            }
            cui_virtual_list(ui, "md-lang-list", n, LANG_ROW, CUI_PX(h), &first, &last)
                for (int i = first; i < last; i++) {
                    lang_paint w = { .hl = i == LG.hl, .current = row[i].name && !strcasecmp(row[i].word, LG.now) };
                    if (row[i].name) { yb_snprintf(w.name, sizeof w.name, "%s", row[i].name); yb_snprintf(w.word, sizeof w.word, "%s", row[i].word); }
                    else TRF(w.name, sizeof w.name, md_lang_as_typed, TS("word", row[i].word));
                    cui_push_id_int(ui, i);
                    w.hovered = kit_hovering(ui, "lang");
                    if (kit_painted(ui, "lang", CUI_FILL, CUI_PX(LANG_ROW), paint_lang, &w, sizeof w).clicked) pick = i;
                    if (w.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                    cui_pop_id(ui);
                    LG.rows++;
                }
        }
        if (enter && n) pick = LG.hl;
        if (pick >= 0) lang_take(ui, &row[pick]);
    }
}

static void lang_chip(cui_ctx *ui, const md_view *v, const found *f, const char *text, size_t len) {
    const cui_md_block_info *b = &f->i;
    char now[WORD];
    size_t at = f->base + (size_t)b->from;
    language_at(text, len, at, now, sizeof now);
    if (!b->shown_open && !strcmp(now, "mermaid")) return;   /* a diagram: it has buttons of its own there */
    chip_paint w = { .none = !now[0] };
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, language_name(now), 140, false, w.text, sizeof w.text);
    float cw = ceilf(cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, w.text, -1).width) + 30;
    /* where the language is written: after the opening line's words (the caret is near), else over its name in the title bar */
    cui_rect r = { b->r.x + 32, b->r.y + 10, cw, CHIP_H }, e;
    if (b->shown_open) {
        const char *nl = memchr(text + at, '\n', len - at);
        size_t end = nl ? (size_t)(nl - text) : len;
        if (!md_live_where(ui, end, &e)) return;
        r.x = fmaxf(b->r.x, fminf(e.x + 10, b->r.x + b->r.w - cw));
        r.y = floorf(e.y + (e.h - CHIP_H) / 2);
    }
    w.hovered = kit_hovering(ui, "md-lang-at");
    bool over;
    if (put(ui, v, PART_LANG, r, paint_chip, &w, sizeof w, &over, TR(md_lang_tip))) lang_open(ui, at, now, r);
    if (LG.open) LG.where = r;
}

/* ---- the frame ---- */

void md_tools_ask_language(void) { LG.ask = 8; }
bool md_tools_busy(void) { return LG.open || LG.ask > 0 || TB.menu; }

void md_tools_view(cui_ctx *ui, const md_view *v, const char *text, size_t len) {
    found hover, caret, f;
    memset(TB.part, 0, sizeof TB.part);
    cui_vec2 m = cui_mouse_pos(ui);
    bool in_view = m.x >= v->view.x && m.x < v->view.x + v->view.w && m.y >= v->view.y && m.y < v->view.y + v->view.h;
    if (md_live_over()) TB.near = true;   /* over the text itself: nothing of the window's in between */
    bool has_hover = TB.near && in_view && !md_live_held() && (block_at(ui, v, m, 0, &hover) || block_at(ui, v, m, REACH, &hover));
    TB.near = has_hover;
    size_t at;
    bool has_caret = md_live_caret(&at) && block_of(ui, v, at, &caret);
    if (TB.menu && !cui_popover_is_open(ui, "md-table-menu")) TB.menu = 0;
    if (TB.menu) {   /* its table's buttons stay as they were pressed */
        f.i = TB.at;
        f.base = TB.base;
        table_view(ui, v, &f);
    } else if (has_hover && hover.i.kind == CUI_MD_TABLE) table_view(ui, v, &hover);
    else if (has_caret && caret.i.kind == CUI_MD_TABLE) table_view(ui, v, &caret);
    else TB.any = false;
    if (TB.menu) {
        cui_rect a = TB.part[TB.menu];
        kit_menu(ui, "md-table-menu", .placement = CUI_PLACE_BOTTOM_START, .anchor = a.w > 0 ? a : TB.at.r) menu_items(ui);
    }
    bool code = has_caret && caret.i.kind == CUI_MD_CODE;
    if (LG.open && block_of(ui, v, LG.at, &f) && f.i.kind == CUI_MD_CODE) lang_chip(ui, v, &f, text, len);
    else if (LG.open) {}
    else if (has_hover && hover.i.kind == CUI_MD_CODE) lang_chip(ui, v, &hover, text, len);
    else if (code) lang_chip(ui, v, &caret, text, len);
    if (LG.ask) {   /* put in just now, laid out by the next frame or so; the view may still be on its way to it */
        LG.ask--;
        if (code && caret.i.shown_open && TB.part[PART_LANG].w > 0) { LG.ask = 0; lang_open(ui, caret.base + (size_t)caret.i.from, "", TB.part[PART_LANG]); }
        cui_request_redraw(ui);
    }
    lang_list(ui);
}

int ui_mdtools_test(int part, cui_rect *r) {
    if (part >= 0 && part < PARTS) *r = TB.part[part]; else *r = (cui_rect){ 0 };
    return LG.open ? LG.rows : 0;
}
