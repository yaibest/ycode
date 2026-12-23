/* A space's projects as a grid of icons over its tile in the Dock (docs/design/product/spaces.md SP4), and, while a
 * project is dragged onto the switch, the list of the spaces to let it go in (SP5). A layer of the window over the bottom
 * Dock's (dock.c says why not a popover: a menu opening would shut it), so when it comes and goes is this file's: shown by
 * the Dock (a tile rested on, clicked, a drag resting on one), kept while the pointer is on the tile or on it, while its
 * menu, a dialog of it, its name being typed or a drag goes on; gone POP_LEAVE after, on Esc, a click elsewhere, a
 * project picked. */
#include "ui/views/dock_internal.h"
#include <math.h>
#include <string.h>

#define POP_LEAVE 0.25         /* the pointer off the tile and the grid this long: it goes */
#define POP_WAIT_S 1.0         /* asked for with no tile laid out for it (scrolled away, another Dock): given up after */
#define POP_GAP 12.0f          /* from the tile (or the Dock's top) to it, its arrow in between */
#define POP_EDGE 12.0f         /* kept this far inside the window */
#define POP_PAD 10.0f
#define POP_HEAD 32.0f
#define POP_RISE 8.0f
#define POP_ARROW 7.0f
#define POP_EMPTY_H 116.0f
#define POP_EMPTY_W 260.0f
#define POP_SHOWN 128          /* cells laid out at a time: the rows in view (a window 2400 high at five a row); past it none */
#define LIST_W 240.0f
#define LIST_ROW 32.0f

static struct {
    bool open, list, beside;
    int64_t space;
    cui_rect tile;             /* the tile it belongs to, w 0: not known yet */
    double asked_at;
    bool stay, met;            /* stay: opened without the pointer on it: until the pointer has been on it and left */
    double out_since;
    cui_rect r;                /* as laid out last frame */
    bool menu, menu_was, dialog;
    int64_t menu_for;
    bool naming, name_new;     /* its name being typed; name_new: just made by dropping one project on another */
    char name[YCS_NAME_CAP];
    float cell_h;              /* a cell's height: two lines of a name only where one needs them */
    uint64_t names;            /* the names and their number it was worked out for */
    int cells;                 /* self test: cells laid out last frame */
} P;

bool spacepop_open(void) { return P.open; }
int64_t spacepop_space(void) { return P.open && !P.list ? P.space : 0; }
void spacepop_close(void) { P.open = false; P.naming = false; P.out_since = 0; }
bool spacepop_busy(void) { return P.open && (P.menu || P.menu_was || P.dialog || P.naming || (P.stay && !P.met)); }
static bool on(cui_rect r, cui_vec2 m) { return r.w > 0 && m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h; }

bool spacepop_has(cui_vec2 m) {
    if (!P.open || P.r.w <= 0) return false;
    cui_rect r = P.r;   /* (and the way there from its tile) */
    if (P.beside) { r.x -= POP_GAP + 4; r.w += POP_GAP + 4; } else r.h += POP_GAP + 4;
    return on(r, m);
}

void spacepop_show(cui_ctx *ui, int64_t space, bool list, cui_rect tile, bool beside, bool stay) {
    if (P.open && P.list == list && P.space == space) return;
    P.open = true; P.list = list; P.space = space;
    P.tile = tile; P.beside = beside;
    P.asked_at = cui_time(ui);
    P.stay = stay; P.met = false; P.out_since = 0;
    P.menu = P.menu_was = P.dialog = P.naming = false;
    P.r = (cui_rect){ 0 };
    cui_scroll_jump(ui, "space-pop-scroll", 0);
}

void spacepop_name(int64_t space) {
    const ui_space *s = ui_space_get(space);
    if (!s || !P.open || P.space != space) return;
    P.naming = P.name_new = true;
    yb_snprintf(P.name, sizeof P.name, "%s", s->name);
}

void spacepop_tile(int64_t space, bool list, cui_rect tile) {
    if (P.open && P.list == list && P.space == space && (P.beside || P.tile.w <= 0)) P.tile = tile;   /* (the bottom Dock's tiles grow and shrink: where it was as it opened) */
}

static void name_done(bool keep) {
    const ui_space *s = ui_space_get(P.space);
    if (keep && s && P.name[0] && strcmp(P.name, s->name)) ui_space_rename(P.space, P.name, UI_SPACE_SAY);   /* (refused: said, the name it had stays) */
    P.naming = P.name_new = false;
    P.stay = true; P.met = false; P.out_since = 0;
}

typedef struct { cui_rect r; float at; bool beside, bare; } pop_paint;   /* bare: no arrow.  at: the arrow's place along its edge, from the panel's corner */
static void paint_panel(cui_ctx *ui, cui_rect r, void *user) {
    const pop_paint *p = user;
    const kit_palette *c = kit_pal();
    cui_draw_shadow(ui, r, CUI_CORNERS(KIT_RADIUS_POPUP + 4), 24, 0, (cui_vec2){ 0, 8 }, (cui_color){ 0, 0, 0, c->dark ? 130 : 50 });
    kit_card(ui, r, KIT_RADIUS_POPUP + 4, 1);
    if (p->bare) return;
    /* its arrow: the panel's color over its border, then its two edges */
    float a = POP_ARROW;
    cui_vec2 t[3];
    if (p->beside) { t[0] = (cui_vec2){ r.x + 1, r.y + p->at - a }; t[1] = (cui_vec2){ r.x - a, r.y + p->at }; t[2] = (cui_vec2){ r.x + 1, r.y + p->at + a }; }
    else { float y = r.y + r.h; t[0] = (cui_vec2){ r.x + p->at - a, y - 1 }; t[1] = (cui_vec2){ r.x + p->at, y + a }; t[2] = (cui_vec2){ r.x + p->at + a, y - 1 }; }
    cui_draw_polygon(ui, t, 3, kit_c(c->popup_bg));
    cui_draw_polyline(ui, t, 3, 1, kit_over(c->popup_bg, c->popup_border), false);
}

/* ---- the cells ---- */

typedef struct { kit_tile t; char name[160]; cui_vec2 at; bool hovered, lit; } cell_paint;
typedef struct { int n; cell_paint c[POP_SHOWN]; } cells_paint;

static void paint_cells(cui_ctx *ui, cui_rect r, void *user) {
    const cells_paint *p = user;
    for (int i = 0; i < p->n; i++) {
        cui_rect cell = { r.x + p->c[i].at.x, r.y + p->c[i].at.y, DOCK_CELL_W, P.cell_h };
        kit_tile_cell_paint(ui, &p->c[i].t, p->c[i].name, cell, DOCK_CELL_ICON, p->c[i].hovered, p->c[i].lit);
        dock_group_edge(ui, &p->c[i].t, (cui_rect){ roundf(cell.x + (cell.w - DOCK_CELL_ICON) / 2), cell.y + KIT_TILE_CELL_TOP, DOCK_CELL_ICON, DOCK_CELL_ICON });
    }
}

/* the cells' height, worked out again (every name measured) only when the names change */
static void cell_height(cui_ctx *ui, const ui_project *const *ps, int n) {
    uint64_t h = 1469598103934665603ull ^ (uint64_t)n;
    for (int i = 0; i < n; i++) {
        for (const char *s = ps[i]->name ? ps[i]->name : ""; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ull;
        h = (h ^ 0xff) * 1099511628211ull;
    }
    if (P.cell_h > 0 && h == P.names) return;
    int lines = 1;
    for (int i = 0; i < n && lines < 2; i++) lines = kit_tile_cell_lines(ui, ps[i]->name, DOCK_CELL_W);
    P.names = h;
    P.cell_h = kit_tile_cell_height(DOCK_CELL_ICON, lines);
}

static int columns(int n, float room) {
    int c = n <= 2 ? 2 : n <= 4 ? n : n <= 6 ? 3 : n <= 12 ? 4 : 5;
    while (c > 1 && c * DOCK_CELL_W > room) c--;
    return c;
}

static cui_vec2 cell_at(float slot, int cols) {   /* a cell's corner, between two while it glides */
    if (slot < 0) slot = 0;
    int a = (int)floorf(slot);
    float k = slot - a;
    cui_vec2 p = { (a % cols) * DOCK_CELL_W, (a / cols) * P.cell_h }, q = { ((a + 1) % cols) * DOCK_CELL_W, ((a + 1) / cols) * P.cell_h };
    return (cui_vec2){ p.x + (q.x - p.x) * k, p.y + (q.y - p.y) * k };
}

static slide_book cell_slides;

/* the grid, scrolling past `view`; true: a project of it was gone to */
static bool cells(cui_ctx *ui, const ui_project *const *ps, int n, int cols, float view) {
    static cells_paint buf;   /* (one grid: no allocation a frame; kit_painted copies it) */
    int rows = (n + cols - 1) / cols;
    float content = rows * P.cell_h;
    cui_scroll_info si = cui_scroll_get(ui, "space-pop-scroll");
    int lo = (int)floorf(si.y / P.cell_h) - 1, hi = (int)ceilf((si.y + view) / P.cell_h) + 1;
    if (lo < 0) lo = 0;
    if (hi > rows) hi = rows;
    bool gone = false;
    cui_box(ui, .id = "space-pop-scroll", .width = CUI_PX(cols * DOCK_CELL_W), .height = CUI_PX(view), .scroll_y = content > view + 0.5f) {
        cui_rect area = cui_get_rect(ui, cui_make_id(ui, "space-cells"));
        cui_vec2 m = cui_mouse_pos(ui);
        int hot = -1;
        if (kit_hovering(ui, "space-cells") && on(area, m)) {
            int at = (int)((m.y - area.y) / P.cell_h) * cols + (int)((m.x - area.x) / DOCK_CELL_W);
            if (m.x - area.x < cols * DOCK_CELL_W && at < n) hot = at;
        }
        cui_color under = kit_c(kit_pal()->popup_bg);
        buf.n = 0;
        for (int i = lo * cols; i < hi * cols && i < n && buf.n < POP_SHOWN; i++) {
            cell_paint *c = &buf.c[buf.n++];
            memset(c, 0, offsetof(cell_paint, at));
            const ui_project *p = ps[i];
            bool gap = dock_gap(false, p->id);
            c->hovered = i == hot && !dock_dragging();
            c->lit = false;
            dock_entry_tile(ui, &(dock_entry){ ENT_PROJECT, p->id, p }, &c->t, c->hovered, under);
            c->t.gap = gap;
            yb_snprintf(c->name, sizeof c->name, "%s", p->name ? p->name : "");
            c->at = cell_at(i + dock_slide(ui, &cell_slides, p->id, (float)i, gap), cols);
            if (area.w > 0) dock_put(DT_CELL, p->id, P.space, (cui_rect){ area.x + (i % cols) * DOCK_CELL_W, area.y + (i / cols) * P.cell_h, DOCK_CELL_W, P.cell_h });
        }
        P.cells = buf.n;
        cui_canvas_result r = kit_painted(ui, "space-cells", CUI_PX(cols * DOCK_CELL_W), CUI_PX(content), paint_cells, &buf, offsetof(cells_paint, c) + sizeof(cell_paint) * (size_t)buf.n);
        if (hot >= 0) {
            const ui_project *p = ps[hot];
            cui_rect cell = { area.x + (hot % cols) * DOCK_CELL_W, area.y + (hot / cols) * P.cell_h, DOCK_CELL_W, P.cell_h };
            if (r.pressed) dock_press(ui, false, p->id, (cui_rect){ cell.x + (DOCK_CELL_W - DOCK_CELL_ICON) / 2, cell.y + DOCK_CELL_TOP, DOCK_CELL_ICON, DOCK_CELL_ICON });
            if (r.clicked && !dock_dragging() && !dock_dropped()) { ui_dock_open(p->id); gone = true; }
            if (cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) P.menu_for = p->id;
            if (!dock_dragging()) {
                cui_set_cursor(ui, CUI_CURSOR_HAND);
                char at[120], tip[320];
                ui_space_sum_text(&(ui_space_sum){ p->sum_running, p->sum_waiting, p->sum_review, p->sum_error, 1 }, at, sizeof at);
                /* the name is under the tile: said again only where it is cut there */
                bool cut = kit_tile_cell_lines(ui, p->name, DOCK_CELL_W) > 2;
                yb_snprintf(tip, sizeof tip, "%s%s%s", cut ? p->name : "", cut && at[0] ? "\n" : "", at);
                if (!P.menu_was && tip[0]) kit_tooltip_rect(ui, tip, 0, cell);
            }
        }
        kit_context_menu(ui, "space-cell-menu") {
            const ui_project *p = model_project(P.menu_for);
            P.menu = true;
            int picked = p ? dock_project_menu(ui, p) : UI_PICKED_NONE;
            if (picked != UI_PICKED_NONE) { P.stay = true; P.met = false; }   /* (the pointer is on the menu, off the grid) */
            if (picked == UI_PICKED_DIALOG) P.dialog = true;
        }
    }
    return gone;
}

/* ---- the list of spaces a dragged project goes in ---- */

typedef struct { char name[YCS_NAME_CAP], count[16]; bool lit, current; } list_row_paint;
static void paint_list_row(cui_ctx *ui, cui_rect r, void *user) {
    const list_row_paint *l = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, l->lit, l->lit, false);
    float cw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, l->count, -1).width;
    char fit[YCS_NAME_CAP + 4];
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, l->name, r.w - 28 - cw, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 10, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(l->current ? p->text_muted : p->text), fit, -1);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + r.w - 10 - cw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), l->count, -1);
}

static void list(cui_ctx *ui, float view) {
    int n = M.nspaces + 1;
    const ui_space_sum *sums = dock_sums();
    cui_box(ui, .id = "space-pop-scroll", .width = CUI_FILL, .height = CUI_PX(view), .scroll_y = n * LIST_ROW > view + 0.5f)
        for (int i = 0; i < n; i++) {   /* (65 at most) */
            int64_t id = i < M.nspaces ? M.spaces[i].id : 0;
            list_row_paint l;
            memset(&l, 0, sizeof l);
            yb_snprintf(l.name, sizeof l.name, "%s", id ? M.spaces[i].name : TR(space_none));
            yb_snprintf(l.count, sizeof l.count, "%d", sums[i].projects);
            l.lit = dock_lit(true, id);
            l.current = id == ui_dock_space();
            cui_push_id_int(ui, i);
            kit_painted(ui, "space-row", CUI_FILL, CUI_PX(LIST_ROW), paint_list_row, &l, sizeof l);
            dock_put(DT_SPACE, id, id, cui_last_rect(ui));
            cui_pop_id(ui);
        }
}

/* ---- the layer ---- */

static void head(cui_ctx *ui, const ui_space *s) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(POP_HEAD - 2), .align = CUI_ALIGN_CENTER, .pad_left = 6, .gap = 4) {
        if (P.naming) {
            int f = kit_input(ui, "space-pop-name", P.name, sizeof P.name, .framed = true, .autofocus = true);
            if (f & CUI_SUBMITTED) name_done(true);
        } else {
        kit_text(ui, s->name, .medium = true, .nowrap = true, .fill = true);
        kit_dropdown(ui, "space-pop-more", .icon = CUI_ICON_ELLIPSIS, .tip = TR(space_more)) {
            P.menu = true;
            int picked = ui_space_manage_menu(ui, s->id, true);
            if (picked != UI_PICKED_NONE) { P.stay = true; P.met = false; }
            if (picked == UI_PICKED_NAME) { P.naming = true; P.name_new = false; yb_snprintf(P.name, sizeof P.name, "%s", s->name); }
            if (picked == UI_PICKED_DIALOG) P.dialog = true;
        }
        }
    }
}

/* ---- "group by folder?" ---- */

#define HINT_PROJECTS 8        /* fewer are found without */
#define HINT_H 44.0f

static struct { cui_rect dock, r; bool beside, can, shown; uint64_t frame; int projects; } H;

void dockhint_at(cui_rect dock, bool beside) { H.dock = dock; H.beside = beside; }
bool dockhint_has(cui_vec2 m) { return H.shown && on((cui_rect){ H.r.x, H.r.y, H.r.w, H.r.h + 40 }, m); }   /* (and down to the Dock) */
bool ui_dock_test_hint(void) { return H.shown; }

static void hint(cui_ctx *ui) {
    int n = 0;
    for (int i = 0; i < M.nprojects && n < HINT_PROJECTS; i++) n += !M.projects[i].bot;
    if (M.nprojects != H.projects) { H.projects = M.nprojects; H.can = n >= HINT_PROJECTS && ui_space_tidy_can(); }   /* (looked at as projects come and go, not each frame) */
    bool want = H.can && n >= HINT_PROJECTS && M.spaces_known && !M.nspaces && !ui_spaces_tidy_off() && H.dock.w > 0 && !dock_dragging() && !ui_project_dialog_open();
    float t = kit_ease_progress(ui, "space-hint", want);
    H.shown = want;
    if (t <= 0.002f || H.r.w < 0) { H.dock = (cui_rect){ 0 }; return; }
    cui_vec2 vp = cui_viewport_size(ui);
    cui_rect at = cui_get_rect(ui, cui_make_id(ui, "space-hint-box"));
    float w = at.w > 0 ? at.w : 360;
    if (H.dock.w > 0) {
        float x = H.beside ? H.dock.x + H.dock.w + 6 : H.dock.x + H.dock.w / 2 - w / 2, y = H.beside ? H.dock.y + H.dock.h - HINT_H : H.dock.y - 36 - HINT_H;
        H.r = (cui_rect){ roundf(fmaxf(POP_EDGE, fminf(x, vp.x - POP_EDGE - w))), roundf(fmaxf(POP_EDGE, fminf(y, vp.y - POP_EDGE - HINT_H))), w, HINT_H };
    }
    H.dock = (cui_rect){ 0 };
    pop_paint pp = { .bare = true };
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = H.r.x, .pad_top = H.r.y, .opacity = t) {
        cui_push_disabled(ui, !want);
        cui_box(ui, .dir = CUI_STACK) {
            cui_canvas_ex(ui, "space-hint-panel", CUI_PX(w), CUI_PX(HINT_H), paint_panel, &pp, sizeof pp, &(cui_canvas_opts){ .unclipped = true });
            cui_row(ui, .id = "space-hint-box", .height = CUI_PX(HINT_H), .align = CUI_ALIGN_CENTER, .gap = 8, .pad_left = 14, .pad_right = 10) {
                kit_text(ui, TR(space_tidy_hint), .nowrap = true);
                if (kit_button(ui, "space-hint-no", TR(space_tidy_no), KIT_BUTTON_GHOST, true)) ui_spaces_tidy_dismiss();
                if (kit_button(ui, "space-hint-look", TR(space_tidy_look), KIT_BUTTON_PRIMARY, true)) { ui_space_tidy_open(); dock_leave(); }
            }
        }
        cui_pop_disabled(ui);
    }
}

void ui_dock_pop(cui_ctx *ui) {
    dock_frame(ui);
    hint(ui);
    P.menu_was = P.menu;
    P.menu = false;
    P.cells = 0;
    double now = cui_time(ui);
    const ui_space *s = ui_space_get(P.space);
    if (P.open && (P.list ? !dock_dragging() || !dock_one() : !s || dock_one())) spacepop_close();
    if (P.open && P.tile.w <= 0) {
        if (now - P.asked_at > POP_WAIT_S) spacepop_close();
        else cui_request_wakeup(ui, 0.1f);
    }
    if (P.open && P.dialog && !ui_project_dialog_open()) { P.dialog = false; P.stay = true; P.met = false; }
    if (P.open && P.r.w > 0) {
        cui_vec2 m = cui_mouse_pos(ui);
        bool focused = cui_window_focused(ui), over = focused && (spacepop_has(m) || on(P.tile, m));
        bool busy = P.menu_was || P.dialog || P.naming || dock_held();
        if (over) P.met = true;
        if (over || busy || (P.stay && !P.met)) P.out_since = 0;
        else if (P.out_since <= 0) P.out_since = now;
        else if (now - P.out_since > POP_LEAVE) spacepop_close();
        if (P.open && P.out_since > 0) cui_request_wakeup(ui, (float)(POP_LEAVE - (now - P.out_since)) + 0.01f);
        bool elsewhere = cui_mouse_clicked(ui, CUI_MOUSE_LEFT) && !on(P.r, m);
        if (P.naming) {
            if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) name_done(false);
            else if (elsewhere) { name_done(true); spacepop_close(); }
        } else if (P.open && !P.menu_was && !P.dialog && !dock_drag_escaped() && !dock_held() && (cui_key_pressed(ui, CUI_KEY_ESCAPE) || (elsewhere && !on(P.tile, m)))) spacepop_close();
    }
    float t = kit_ease_progress(ui, "space-pop-open", P.open && P.tile.w > 0);
    if (t <= 0.002f || P.tile.w <= 0 || (!P.list && !s)) { if (!P.open) P.r = (cui_rect){ 0 }; return; }
    cui_vec2 vp = cui_viewport_size(ui);
    float room_w = (P.beside ? vp.x - (P.tile.x + P.tile.w) - POP_GAP : vp.x - POP_EDGE) - POP_EDGE;
    float room_h = P.beside ? vp.y - 2 * POP_EDGE : P.tile.y - POP_GAP - POP_EDGE;
    float w, h, view = 0;
    int n = 0, cols = 1;
    static const ui_project *ps[UI_DOCK_PROJECTS];
    if (P.list) {
        w = LIST_W;
        view = fminf((M.nspaces + 1) * LIST_ROW, fmaxf(LIST_ROW, room_h - 2 * 6));
        h = view + 2 * 6;
    } else {
        n = dock_projects(P.space, ps, UI_DOCK_PROJECTS);
        cell_height(ui, ps, n);
        cols = columns(n, room_w - 2 * POP_PAD);
        view = fminf(((n + cols - 1) / cols) * P.cell_h, fmaxf(P.cell_h, room_h - POP_HEAD - 2 * POP_PAD));
        w = n ? cols * DOCK_CELL_W + 2 * POP_PAD : POP_EMPTY_W;
        h = POP_HEAD + (n ? view : POP_EMPTY_H - POP_HEAD) + 2 * POP_PAD;
    }
    float x, y;
    if (P.beside) { x = P.tile.x + P.tile.w + POP_GAP; y = P.tile.y + P.tile.h / 2 - fminf(h / 2, 60); }
    else { x = P.tile.x + P.tile.w / 2 - w / 2; y = P.tile.y - POP_GAP - h; }
    x = roundf(fmaxf(POP_EDGE, fminf(x, vp.x - POP_EDGE - w)));
    y = roundf(fmaxf(POP_EDGE, fminf(y, vp.y - POP_EDGE - h)));
    P.r = (cui_rect){ x, y, w, h };
    pop_paint pp = { .r = P.r, .beside = P.beside, .at = P.beside ? P.tile.y + P.tile.h / 2 - y : P.tile.x + P.tile.w / 2 - x };
    float most = P.beside ? h : w;
    pp.at = fmaxf(18, fminf(pp.at, most - 18));
    if (P.open) dock_put_grid(P.r, P.list ? 0 : P.space);   /* (what the next frame's drag goes by) */
    float off = POP_RISE * (1 - t);
    bool gone = false;
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = P.beside ? fmaxf(0, x - off) : x, .pad_top = P.beside ? y : y + off, .opacity = t) {
        cui_push_disabled(ui, !P.open);   /* (going: nothing in it answers) */
        cui_box(ui, .dir = CUI_STACK, .width = CUI_PX(w), .height = CUI_PX(h)) {
            cui_canvas_ex(ui, "space-pop-panel", CUI_PX(w), CUI_PX(h), paint_panel, &pp, sizeof pp, &(cui_canvas_opts){ .unclipped = true });
            float pad = P.list ? 6 : POP_PAD;
            cui_column(ui, .width = CUI_PX(w), .height = CUI_PX(h), .pad_left = pad, .pad_right = pad, .pad_top = P.list ? 6 : POP_PAD - 2, .pad_bottom = P.list ? 6 : POP_PAD) {
                if (P.list) list(ui, view);
                else {
                    head(ui, s);
                    cui_gap(ui, 4);
                    if (n) gone = cells(ui, ps, n, cols, view);
                    else cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .gap = 8) {
                        kit_text(ui, TR(space_drop_here), .small = true, .tone = KIT_TONE_DIM);
                        if (kit_button(ui, "space-pop-choose", TR(space_choose), KIT_BUTTON_NEUTRAL, true)) { ui_space_choose_open(P.space); P.dialog = true; }
                    }
                }
            }
        }
        cui_pop_disabled(ui);
    }
    if (gone) { spacepop_close(); dock_leave(); }
}

/* self test: the grid open (its space, 0 none), its place, the cells laid out last frame */
int64_t ui_dock_test_pop(cui_rect *r, int *n) { if (r) *r = P.r; if (n) *n = P.cells; return spacepop_space(); }
bool ui_dock_test_pop_naming(void) { return P.open && P.naming; }
