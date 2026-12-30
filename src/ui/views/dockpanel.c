/* The Dock's project panel (docs/design/product/spaces.md SP3, SP4): every project at once, by space. Two shapes of one
 * thing, so one table of rectangles, one canvas and one filter for both:
 * - over the status bar (dock.c's layer): a row a space, its name at the left, its projects beside it as cells of an icon
 *   and a name; folded, the names go and the icons stand side by side, as large as they were;
 * - out of the rail (dockpanel_side): a column of icons; the pointer resting on it widens it over the page, the icons
 *   where they were, their names beside them.
 * What it shows while something is dragged is dockdrag.c's. Only what is in view is built and painted; the table is worked
 * out each frame, over the projects the Dock shows (UI_DOCK_PROJECTS at most). */
#include "ui/views/dock_internal.h"
#include "client/spaces.h"
#include <math.h>
#include <stddef.h>
#include <string.h>

#define PAD 8.0f
#define TITLE_W 112.0f         /* a row's name, before its cells */
#define CELL_H 34.0f
#define CELL_MIN 180.0f        /* cells no narrower; as many across as fit */
#define CELL_MOST 210.0f
#define CELL_GAP 2.0f
#define CELL_ICON 24.0f
#define CELL_NAME 60.0f        /* a cell's name keeps this much, whatever is counted beside it */
#define ROW_SEP 9.0f           /* between two rows, a line in it */
#define LINES_FEW 2            /* a row's lines while not everything fits, the rest behind "N more" */
#define CELL_FOLDED 36.0f      /* a folded row's cell: its icon alone */
#define FOOT 42.0f
#define FILTER_W 190.0f
#define NAME_W 190.0f          /* a space's name being typed */
#define SIDE_W 264.0f          /* the rail widened */
#define SIDE_ROW 42.0f
#define SIDE_ICON 30.0f
#define SIDE_HEAD 28.0f        /* a space's name over its projects */
#define SIDE_DWELL 0.15        /* the pointer resting on the rail this long widens it */
#define SIDE_LEAVE 0.25        /* off it this long: narrow again */
#define GLIDE_AFTER 0.5        /* seconds after a drag its neighbours still glide; else a place is a place */
#define SCROLL_EDGE 26.0f      /* dragged this close to the view's top or bottom, it scrolls */
#define SCROLL_SPEED 420.0f    /* points a second */
#define ITEMS 512              /* parts painted at most (those in view: a window 3000 high holds some 500) */

/* ---- where everything is, in the content's coordinates ---- */

typedef struct { int64_t id; int first, n, shown, more; int fmore; bool folded; float y, h, k; cui_rect head; } prow;   /* k: 1 unfolded; more: hidden behind "N more"; fmore: the same, folded */
typedef struct { const ui_project *p; int row; cui_rect r; float a; } pcell;   /* p NULL: "N more"; a: less than 1 while it comes or goes with the fold */

static struct {
    prow r[YC_SPACES_MAX + 1];
    int nr;
    pcell c[UI_DOCK_PROJECTS + YC_SPACES_MAX + 1];
    int nc;
    const ui_project *ps[UI_DOCK_PROJECTS];   /* (this frame's: the read model's, not kept) */
    float w, content, view;
} T;

static struct {
    int cols; float cw, w;                 /* kept while something is dragged */
    bool none;                             /* the projects in no space have a row: as before a drag (else the foot takes one out) */
    struct { int64_t id; int lines; } most[YC_SPACES_MAX + 1];   /* each row's lines while dragging: they only grow */
    int nmost;
    float live;                            /* the live row over the rows: how high it is now, 0 none */
    float high;                            /* as high as it has been since it came up: folding a row moves nothing under the pointer */
    int64_t all[YC_SPACES_MAX + 1];        /* "N more" pressed since it came up */
    int nall;
    char filter[80];
    int sel;                               /* among the matching cells; -1 none */
    bool field, field_on;                  /* the keyboard to the filter as it came up; it has it */
    int64_t naming;
    char name[YCS_NAME_CAP];
    cui_rect name_r;
    int64_t reveal;                        /* to be scrolled to */
    bool top;                              /* it came up: from its top */
    bool menu, menu_was;
    int press_kind; int64_t press_id;      /* what the button went down on: one canvas for all, so a click is there again */
    int menu_kind; int64_t menu_id;        /* what the menu is of: DT_CELL, DT_HEAD, DT_ROW its own */
    double dragged_at;
    int built;                             /* self test: cells built last frame */
    cui_rect r; uint64_t frame;
} P = { .sel = -1 };

static bool on(cui_rect r, cui_vec2 m) { return r.w > 0 && m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h; }

static bool matches(const ui_project *p) { return ui_holds(p->name, P.filter) || ui_holds(p->label, P.filter) || ui_holds(p->path, P.filter); }

static bool whole(int64_t space) { for (int i = 0; i < P.nall; i++) if (P.all[i] == space) return true; return false; }

static int grown(int64_t space, int lines) {   /* while dragging: as many lines as it has had */
    int i = 0;
    while (i < P.nmost && P.most[i].id != space) i++;
    if (i > YC_SPACES_MAX) return lines;
    if (i == P.nmost) { P.most[P.nmost].id = space; P.most[P.nmost++].lines = 0; }
    if (lines > P.most[i].lines) P.most[i].lines = lines;
    return P.most[i].lines;
}

static const ui_space_sum *sum_of(int64_t space) { int i = 0; while (i < M.nspaces && M.spaces[i].id != space) i++; return &dock_sums()[i]; }

/* the lines n cells take, `across` in each; some: LINES_FEW at most, *more behind the last cell */
static int few(int n, int across, bool some, int *more) {
    int lines = (n + across - 1) / across;
    if (some && lines > LINES_FEW) { lines = LINES_FEW; *more = n - (LINES_FEW * across - 1); }
    return lines < 1 ? 1 : lines;
}

void dockpanel_layout(cui_ctx *ui, const dockpanel_at *at, float *w, float *h) {
    bool drag = dock_dragging(), side = at->side;
    dock_frame(ui);
    P.menu_was = P.menu;
    P.menu = false;
    if (drag) P.dragged_at = cui_time(ui);
    int64_t ids[YC_SPACES_MAX + 1];
    int nr = dock_spaces(ids), total = 0, widest = 0;
    ids[nr++] = 0;
    T.nr = T.nc = 0;
    if (!drag) { P.nmost = 0; P.none = false; }
    for (int i = 0; i < nr; i++) {
        prow *r = &T.r[T.nr];
        int n = dock_projects(ids[i], &T.ps[total], UI_DOCK_PROJECTS - total);
        if (!ids[i]) { if (!drag) P.none = n > 0; if (!P.none) break; }
        *r = (prow){ .id = ids[i], .first = total, .n = n };
        total += n;
        if (n > widest) widest = n;
        T.nr++;
    }
    /* across: as many cells as fit, no more than the longest row has */
    if (!drag || !P.cols) {
        float inner = at->width - 2 * PAD - TITLE_W;
        int fit = (int)floorf((inner + CELL_GAP) / (CELL_MIN + CELL_GAP));
        P.cols = fit < 1 ? 1 : fit;
        if (P.cols > widest) P.cols = widest < 2 ? 2 : widest;
        P.cw = floorf(fminf(CELL_MOST, (inner - (P.cols - 1) * CELL_GAP) / P.cols));
        P.w = 2 * PAD + TITLE_W + P.cols * P.cw + (P.cols - 1) * CELL_GAP;
    }
    if (side) T.w = 52 + (SIDE_W - 52) * at->wide; else T.w = P.w;
    /* the live row (docklive.c) stands over the rows. Its room is kept when it does not show too: as it comes and goes the
     * panel grows up and back, and nothing under it moves */
    float shown = side ? 0 : docklive_shown(ui), lines = 0;
    if (shown > 0) { docklive_layout(ui, T.w - 2 * PAD - TITLE_W); lines = docklive_high(ui); }
    P.live = roundf((lines + DOCKLIVE_SEP) * shown);
    float room = fmaxf(3 * CELL_H, at->room - FOOT - (side ? 0 : PAD + DOCKLIVE_ROW + DOCKLIVE_SEP));
    float all = 0;
    for (int i = 0; i < T.nr && !side; i++) { int l = (T.r[i].n + P.cols - 1) / P.cols; all += (i ? ROW_SEP : 0) + (l < 1 ? 1 : l) * (CELL_H + CELL_GAP) - CELL_GAP; }
    bool tight = all > room;   /* (whatever goes on: its second and third line do not lay the rows out anew) */
    room = fmaxf(3 * CELL_H, room - fmaxf(0, lines - DOCKLIVE_ROW) * shown);
    float y = 0;
    for (int i = 0; i < T.nr; i++) {
        prow *r = &T.r[i];
        bool hit = false;
        for (int k = 0; k < r->n && P.filter[0] && !hit; k++) hit = matches(T.ps[r->first + k]);
        r->folded = ui_dock_folded(r->id) && !hit && P.naming != r->id;
        char id[48];
        yb_snprintf(id, sizeof id, "dock-fold-%lld", (long long)r->id);
        r->k = kit_fold_progress(ui, id, !r->folded);
        r->y = y;
        if (side) {
            int lines = drag ? grown(r->id, r->n) : r->n;
            float head = SIDE_ROW + (SIDE_HEAD - SIDE_ROW) * r->k;
            r->shown = r->n;
            r->h = head + lines * SIDE_ROW * r->k;
            r->head = (cui_rect){ 0, y, SIDE_W, head };
            for (int k = 0; k < r->n && r->k > 0.002f; k++) T.c[T.nc++] = (pcell){ T.ps[r->first + k], i, { 0, y + head + k * SIDE_ROW, SIDE_W, SIDE_ROW }, 1 };
            y += r->h;
            continue;
        }
        /* the same cells folded and not, each in its place of both: as it folds they glide from one to the other, their
         * icons as large as they are, their names gone (k). Folded they stand side by side, up to what the row's states
         * take at its right */
        float inner = P.w - 2 * PAD - TITLE_W, sums = ui_counts_width(ui, sum_of(r->id));
        int across = (int)floorf((inner - (sums > 0 ? sums + 16 : 0) + CELL_GAP) / (CELL_FOLDED + CELL_GAP));
        if (across < 2) across = 2;
        bool some = tight && !hit && !whole(r->id);
        int lines = few(r->n, P.cols, some, &r->more), flines = few(r->n, across, some, &r->fmore);
        r->shown = r->n - r->more;
        if (drag) *(r->folded ? &flines : &lines) = grown(r->id, r->folded ? flines : lines);
        r->h = CELL_H + (CELL_H + CELL_GAP) * ((flines - 1) + (float)(lines - flines) * r->k);
        r->head = (cui_rect){ PAD, y, TITLE_W - 4, CELL_H };
        int fshown = r->n - r->fmore, most = fshown > r->shown ? fshown : r->shown;
        for (int k = 0; k <= most; k++) {
            bool more = k == most, open = more ? r->more > 0 : k < r->shown, shut = more ? r->fmore > 0 : k < fshown;
            if ((!open && r->k > 0.998f) || (!shut && r->k < 0.002f) || (!open && !shut)) continue;
            int o = more ? r->shown : k, f = more ? fshown : k;
            cui_rect a = { PAD + TITLE_W + (o % P.cols) * (P.cw + CELL_GAP), y + (o / P.cols) * (CELL_H + CELL_GAP), P.cw, CELL_H };
            cui_rect b = { PAD + TITLE_W + (f % across) * (CELL_FOLDED + CELL_GAP), y + (f / across) * (CELL_H + CELL_GAP), CELL_FOLDED, CELL_H };
            if (!open) a = b;
            if (!shut) b = a;
            float t = r->k;
            T.c[T.nc++] = (pcell){ more ? NULL : T.ps[r->first + k], i, { b.x + (a.x - b.x) * t, b.y + (a.y - b.y) * t, b.w + (a.w - b.w) * t, CELL_H }, open && shut ? 1 : open ? t : 1 - t };
        }
        y += r->h + (i + 1 < T.nr ? ROW_SEP : 0);
    }
    T.content = y;
    if (side) T.view = fminf(room, y);
    else { T.view = fminf(room, fmaxf(y, P.high)); P.high = T.view; }
    *w = roundf(T.w);
    *h = side ? at->room : roundf(PAD + P.live + T.view + FOOT);
}

const ui_project *dockpanel_nth(int place) {
    static const ui_project *ps[UI_DOCK_PROJECTS];
    int64_t ids[YC_SPACES_MAX + 1];
    int nr = dock_spaces(ids);
    ids[nr++] = 0;
    for (int i = 0; i < nr; i++) {
        if (ui_dock_folded(ids[i])) continue;
        int n = dock_projects(ids[i], ps, UI_DOCK_PROJECTS);
        if (place <= n) return ps[place - 1];
        place -= n;
    }
    return NULL;
}

/* ---- coming up, going ---- */

void dockpanel_opened(bool field) {
    P.high = 0; P.nall = 0; P.filter[0] = 0; P.sel = -1;
    P.field = field;
    P.top = true;
}

void dockpanel_closed(void) { P.naming = P.reveal = 0; P.filter[0] = 0; P.sel = -1; P.field = P.field_on = P.menu = P.menu_was = false; }
bool dockpanel_menu(void) { return P.menu || P.menu_was; }
bool dockpanel_busy(void) { return dockpanel_menu() || P.naming || P.reveal; }
bool dockpanel_has_esc(void) { return P.naming || P.filter[0]; }

bool dockpanel_reveal(int64_t space, bool name) {
    const ui_space *s = ui_space_get(space);
    if (!s) return false;
    ui_dock_fold(space, false);
    P.reveal = space;
    if (name) { P.naming = space; yb_snprintf(P.name, sizeof P.name, "%s", s->name); P.name_r = (cui_rect){ 0 }; }
    return true;
}

static void name_done(bool keep) {
    const ui_space *s = ui_space_get(P.naming);
    if (keep && s && P.name[0] && strcmp(P.name, s->name)) ui_space_rename(P.naming, P.name, UI_SPACE_SAY);   /* (refused: said, the name it had stays) */
    P.naming = 0;
}

/* ---- gliding: the cells and heads into their new places while one is dragged ---- */

typedef struct { int64_t key; float x, y, ox, oy; uint64_t frame; } glide;   /* key: a project; -1 - a space */
static struct { glide m[UI_DOCK_PROJECTS + YC_SPACES_MAX + 1]; int n; } glides;   /* (past it the oldest goes) */

static cui_vec2 glided(cui_ctx *ui, int64_t key, float x, float y, bool snap) {
    uint64_t f = cui_frame_count(ui);
    glide *g = NULL;
    for (int i = 0; i < glides.n; i++) if (glides.m[i].key == key) { g = &glides.m[i]; break; }
    if (!g) {
        if (glides.n < (int)(sizeof glides.m / sizeof *glides.m)) g = &glides.m[glides.n++];
        else { g = &glides.m[0]; for (int i = 1; i < glides.n; i++) if (glides.m[i].frame < g->frame) g = &glides.m[i]; }
        g->frame = 0;
        g->key = key;
    }
    if (g->frame + 2 < f || snap || !kit_motion_on()) { g->ox = g->oy = 0; g->x = x; g->y = y; }
    else if (g->frame != f) { g->ox = dock_ease_away(ui, g->ox); g->oy = dock_ease_away(ui, g->oy); }
    g->frame = f;
    g->ox += g->x - x; g->oy += g->y - y;
    g->x = x; g->y = y;
    if (hypotf(g->ox, g->oy) < 0.3f) g->ox = g->oy = 0; else cui_request_wakeup(ui, 0);
    return (cui_vec2){ g->ox, g->oy };
}

/* ---- painting ---- */

enum { IT_LINE = 0, IT_HEAD, IT_NOTE, IT_MORE, IT_CELL };
typedef struct {
    int kind;
    cui_rect r;
    float top, end;            /* its row's: what folds is cut there */
    float k, a, wide;          /* its row's fold (1 unfolded); how much of it is there; the side: how wide it is */
    bool side, first, folded, hovered, dim, lit, current;
    int n;
    ui_space_sum sum;
    kit_tile t;
    char name[160], small[YCS_SHORT_CAP];
} item;
static struct { int n; item it[ITEMS]; } buf;                      /* (one panel: no allocation a frame; kit_painted copies what is used) */

static cui_color faded(cui_color c, float k) { c.a = (uint8_t)(c.a * fmaxf(0, fminf(1, k))); return c; }

static void text_at(cui_ctx *ui, cui_font font, float size, const char *s, float x, float y, float h, float w, cui_color c) {
    char fit[200];
    if (w <= 8) return;
    kit_fit_text(ui, font, size, s, w, false, fit, sizeof fit);
    cui_draw_text(ui, font, size, (cui_vec2){ x, kit_text_top(ui, font, size, y, h) }, c, fit, -1);
}

/* a cell's name while its row folds: gone in the first part of it, back in the last */
static float named(float k) { return fmaxf(0, (k - 0.6f) / 0.4f); }

static void count_text(char *out, size_t cap, int n) { TRF(out, cap, space_projects, TN("n", n)); }

static void paint_side_head(cui_ctx *ui, const item *it, cui_rect r) {
    const kit_palette *p = kit_pal();
    float a = it->wide;
    if (it->folded) {   /* one tile for all of it, where a project's icon would be */
        if (a > 0.01f) kit_item_band(ui, (cui_rect){ r.x + 4, r.y + 1, r.w - 8, r.h - 2 }, it->current, false, it->hovered);
        cui_rect tile = { r.x + 11, r.y + (r.h - SIDE_ICON) / 2, SIDE_ICON, SIDE_ICON };
        kit_tile_paint(ui, &it->t, tile);
        char n[48];
        count_text(n, sizeof n, it->n);
        text_at(ui, CUI_FONT_MEDIUM, KIT_FONT, it->name, r.x + 52, r.y + 4, 18, r.w - 64, faded(kit_c(p->text), a));
        text_at(ui, CUI_FONT_BODY, KIT_FONT_SMALL, n, r.x + 52, r.y + 21, 16, r.w - 64, faded(kit_c(p->text_dim), a));
        return;
    }
    if (!it->first) cui_draw_rect(ui, (cui_rect){ r.x + 16, roundf(r.y + 3), 20 + (r.w - 52) * a, 1 }, CUI_CORNERS(0), kit_c(p->popup_border));
    float w = cui_measure_text(ui, CUI_FONT_BODY, 10, it->small, -1).width;
    if (a < 0.99f) text_at(ui, CUI_FONT_BODY, 10, it->small, r.x + 26 - fminf(w, 48) / 2, r.y + 5, r.h - 5, 49, faded(kit_c(p->text_dim), 1 - 2 * a));
    if (a < 0.01f) return;
    if (it->hovered) kit_item_band(ui, (cui_rect){ r.x + 4, r.y + 5, r.w - 8, r.h - 5 }, false, false, true);
    float x = kit_level_x((cui_rect){ r.x + 4, r.y, r.w - 8, r.h }, 0);
    kit_icon_chevron(ui, x - KIT_LEVEL_CONTENT + KIT_LEVEL_CHEVRON, r.y + 5 + (r.h - 5) / 2, 6, it->k * 1.57079633f, faded(kit_c(p->text_dim), a));
    text_at(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, it->name, x, r.y + 5, r.h - 5, r.x + r.w - 12 - x, faded(kit_c(p->text), 2 * a - 1));
}

static void paint_item(cui_ctx *ui, const item *it, cui_rect r) {
    const kit_palette *p = kit_pal();
    switch (it->kind) {
    case IT_LINE: cui_draw_rect(ui, r, CUI_CORNERS(0), kit_c(p->border)); break;
    case IT_NOTE: text_at(ui, CUI_FONT_BODY, KIT_FONT_SMALL, it->name, r.x, r.y, r.h, r.w, kit_c(p->text_dim)); break;
    case IT_MORE:
        kit_item_band(ui, r, false, false, it->hovered);
        text_at(ui, CUI_FONT_BODY, KIT_FONT_SMALL, it->name, r.x + 38, r.y, r.h, P.cw - 44, faded(kit_c(p->text_dim), named(it->k) * it->a));
        text_at(ui, CUI_FONT_BODY, KIT_FONT_SMALL, it->small, r.x + 6, r.y, r.h, CELL_FOLDED - 6, faded(kit_c(p->text_dim), (1 - 2 * it->k) * it->a));
        break;
    case IT_HEAD: {
        if (it->side) { paint_side_head(ui, it, r); break; }
        kit_item_band(ui, r, false, false, it->hovered);
        float x = kit_level_chevron(ui, r, 0, it->k);
        text_at(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, it->name, x, r.y, r.h, r.x + r.w - 4 - x, kit_c(p->text));
        if (it->k < 0.5f) ui_paint_counts(ui, r, r.x + T.w - 2 * PAD - 10, &it->sum, 1 - 2 * it->k);   /* folded: what its projects are at */
        break;
    }
    case IT_CELL: {
        if (it->t.gap) {   /* its place kept for it, empty */
            cui_rect g = { r.x + 1, r.y + 1, (it->side ? 50 : r.w - 2) + (it->side ? (r.w - 52) * it->wide : 0), r.h - 2 };
            cui_draw_rect_border(ui, g, CUI_CORNERS(7), faded(kit_c(p->accent), 0.10f), faded(kit_c(p->accent), 0.45f), 1);
            break;
        }
        bool band = !it->side || it->wide > 0.01f;
        cui_rect b = it->side ? (cui_rect){ r.x + 4, r.y + 1, r.w - 8, r.h - 2 } : r;
        if (band) kit_item_band(ui, b, it->current, false, it->hovered);
        float d = it->side ? SIDE_ICON : CELL_ICON, ix = r.x + (it->side ? 11 : 6);
        kit_tile_paint(ui, &it->t, (cui_rect){ ix, roundf(r.y + (r.h - d) / 2), d, d });
        cui_color c = kit_c(p->text);
        if (it->side) text_at(ui, CUI_FONT_BODY, KIT_FONT, it->name, r.x + 52, r.y, r.h, r.w - 64, faded(c, 2 * it->wide - 1));
        else {
            /* (folding: laid out as wide as unfolded, not cut anew each frame, and gone before the next one is over it) */
            float a = named(it->k), right = r.x + P.cw - 8;
            if (a > 0.99f) right = ui_paint_counts(ui, r, right, &it->sum, 1);
            else if (a > 0) { right -= ui_counts_width(ui, &it->sum); ui_paint_counts(ui, r, r.x + r.w - 8, &it->sum, a); }
            if (a > 0) text_at(ui, CUI_FONT_BODY, KIT_FONT, it->name, ix + d + 8, r.y, r.h, right - (ix + d + 8) - 2, faded(c, a));
        }
        if (it->a < 1) cui_draw_rect(ui, (cui_rect){ r.x, r.y - 2, r.w, r.h + 4 }, CUI_CORNERS(0), faded(kit_c(p->popup_bg), 1 - it->a));
        if (it->dim) cui_draw_rect(ui, r, CUI_CORNERS(6), faded(kit_c(p->popup_bg), 0.72f));   /* (does not match what is typed) */
        if (it->lit) cui_draw_rect_border(ui, b, CUI_CORNERS(7), (cui_color){ 0 }, kit_c(p->accent), 1.5f);
        break;
    }
    }
}

static void paint_items(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    for (int i = 0; i < buf.n; i++) {
        const item *it = &buf.it[i];
        bool cut = it->end > 0;
        if (cut) cui_push_clip(ui, (cui_rect){ r.x, r.y + it->top - 4, r.w, it->end - it->top + 6 });   /* (a badge reaches a little out) */
        paint_item(ui, it, (cui_rect){ r.x + it->r.x, r.y + it->r.y, it->r.w, it->r.h });
        if (cut) cui_pop_clip(ui);
    }
}

typedef struct { char text[96]; bool lit; } box_paint;
static void paint_box(cui_ctx *ui, cui_rect r, void *user) {   /* a dashed box something is let go in */
    const box_paint *b = user;
    const kit_palette *p = kit_pal();
    cui_color c = kit_c(b->lit ? p->accent : p->text_dim);
    if (b->lit) cui_draw_rect(ui, r, CUI_CORNERS(7), faded(kit_c(p->accent), 0.14f));
    for (float x = r.x + 5; x < r.x + r.w - 5; x += 9) {
        float e = fminf(x + 5, r.x + r.w - 5);
        cui_draw_line(ui, (cui_vec2){ x, r.y + 0.5f }, (cui_vec2){ e, r.y + 0.5f }, 1, c);
        cui_draw_line(ui, (cui_vec2){ x, r.y + r.h - 0.5f }, (cui_vec2){ e, r.y + r.h - 0.5f }, 1, c);
    }
    for (float y = r.y + 5; y < r.y + r.h - 5; y += 9) {
        float e = fminf(y + 5, r.y + r.h - 5);
        cui_draw_line(ui, (cui_vec2){ r.x + 0.5f, y }, (cui_vec2){ r.x + 0.5f, e }, 1, c);
        cui_draw_line(ui, (cui_vec2){ r.x + r.w - 0.5f, y }, (cui_vec2){ r.x + r.w - 0.5f, e }, 1, c);
    }
    float w = fminf(r.w - 12, cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, b->text, -1).width + 1);
    text_at(ui, CUI_FONT_BODY, KIT_FONT_SMALL, b->text, r.x + (r.w - w) / 2, r.y, r.h, w, kit_c(b->lit ? p->text : p->text_muted));
}

/* ---- building ---- */

static item *add(int kind, cui_rect r) {
    if (buf.n == ITEMS) return NULL;
    item *it = &buf.it[buf.n++];
    memset(it, 0, offsetof(item, name));
    it->name[0] = it->small[0] = 0;
    it->kind = kind;
    it->k = it->a = 1;
    it->r = r;
    return it;
}

static const char *space_name(int64_t id) { const ui_space *s = ui_space_get(id); return s ? s->name : TR(space_none); }

static cui_rect kept_in(cui_rect r, cui_rect in) {   /* the part of it in view, w 0 none */
    float t = fmaxf(r.y, in.y), e = fminf(r.y + r.h, in.y + in.h);
    if (e - t < 1) return (cui_rect){ 0 };
    return (cui_rect){ r.x, t, fminf(r.w, in.w), e - t };
}

/* the cell chosen in the filter: the k-th that matches (every one while nothing is typed) */
static const pcell *chosen(int k, int *count) {
    const pcell *hit = NULL;
    int n = 0;
    for (int i = 0; i < T.nc; i++) if (T.c[i].p && (!P.filter[0] || matches(T.c[i].p)) && n++ == k) hit = &T.c[i];
    if (count) *count = n;
    return hit;
}

/* what is in view: the parts to paint, and where a dragged one can go */
static void parts(cui_ctx *ui, const dockpanel_at *at, cui_rect area, cui_rect view, int hot_cell, int hot_row) {
    float lo = view.y - area.y - 40, hi = lo + view.h + 80;
    bool still = cui_time(ui) - P.dragged_at > GLIDE_AFTER, side = at->side;
    cui_color under = kit_c(side && at->wide < 0.5f ? kit_pal()->frame_bg : kit_pal()->popup_bg);
    const ui_project *cur = ui_list_project();
    bool group = cur && cur->group;
    const pcell *sel = P.sel >= 0 ? chosen(P.sel, NULL) : NULL;
    buf.n = P.built = 0;
    for (int i = 0; i < T.nr; i++) {
        const prow *r = &T.r[i];
        #define AT(b) ((cui_rect){ area.x + (b).x, area.y + (b).y, (b).w, (b).h })
        if (area.w > 0) dock_put(DT_ROW, r->id, r->id, kept_in(AT(((cui_rect){ 0, r->y, T.w, r->h + (side ? 0 : ROW_SEP) })), view));
        if (r->y > hi || r->y + r->h < lo) continue;
        if (area.w > 0 && r->id) dock_put(DT_HEAD, r->id, r->id, AT(r->head));
        item *it;
        if (!side && i) add(IT_LINE, (cui_rect){ PAD + 8, r->y - ROW_SEP / 2 - 0.5f, T.w - 2 * PAD - 16, 1 });
        cui_vec2 g = glided(ui, -1 - r->id, r->head.x, r->head.y, still);
        it = add(IT_HEAD, (cui_rect){ r->head.x + g.x, r->head.y + g.y, side ? T.w : r->head.w, r->head.h });
        if (it) {
            it->side = side; it->wide = at->wide; it->first = !i;
            it->folded = side ? r->k < 0.5f : r->folded && r->k < 0.5f; it->k = r->k;
            it->hovered = i == hot_row;
            it->n = r->n;
            it->sum = *sum_of(r->id);
            if (!side && r->k < 0.5f) ui_counts_wake(ui, &it->sum);
            yb_snprintf(it->name, sizeof it->name, "%s", space_name(r->id));
            if (r->id) ycs_short(it->name, it->small); else yb_snprintf(it->small, sizeof it->small, "%s", it->name);
            if (side && it->folded) {
                dock_space_tile(ui, r->id, &it->t, it->hovered, under);
                it->current = it->t.active;
                if (at->wide > 0.5f) it->t.active = false;
            }
        }
        if (!side && !r->n && r->k > 0.5f && (it = add(IT_NOTE, (cui_rect){ PAD + TITLE_W + 6, r->y, T.w - TITLE_W - 2 * PAD - 12, CELL_H })))
            yb_snprintf(it->name, sizeof it->name, "%s", TR(space_drop_here));
    }
    for (int pass = 0; pass < 2; pass++)   /* (first those that come or go with the fold: the others pass over them) */
    for (int i = 0; i < T.nc; i++) {
        const pcell *c = &T.c[i];
        const prow *r = &T.r[c->row];
        if ((c->a < 1) != !pass) continue;
        bool match = c->p && P.filter[0] && matches(c->p), lit = c == sel;
        if (c->r.y > hi || c->r.y + c->r.h < lo) continue;
        bool gap = c->p && dock_gap(false, c->p->id);
        cui_vec2 g = c->p ? glided(ui, c->p->id, c->r.x, c->r.y, still || gap) : (cui_vec2){ 0 };
        item *it = add(c->p ? IT_CELL : IT_MORE, (cui_rect){ c->r.x + g.x, c->r.y + g.y, side ? T.w : c->r.w, c->r.h });
        if (!it) break;
        if (r->k < 0.998f && (side || r->k > 0.002f)) { it->top = r->y; it->end = r->y + r->h; }
        it->k = side ? 1 : r->k; it->a = c->a;
        it->side = side; it->wide = at->wide;
        it->hovered = i == hot_cell;
        if (!c->p) { TRF(it->name, sizeof it->name, space_more_projects, TN("n", r->more)); yb_snprintf(it->small, sizeof it->small, "+%d", r->fmore); continue; }
        P.built++;
        dock_tile(ui, c->p, &it->t, it->hovered, under);
        it->t.gap = gap;
        it->current = dock_current(c->p);
        if (side ? at->wide > 0.5f : r->k > 0.5f || !group) it->t.active = false;   /* (the row's band says which is the current one; folded, the ring which are the group's) */
        if (!side) {
            it->t.parts = 0;
            it->sum = (ui_space_sum){ c->p->sum_running, c->p->sum_waiting, c->p->sum_review, c->p->sum_error, 1 };
            ui_counts_fit(ui, &it->sum, P.cw - 46 - CELL_NAME);   /* (its name is there still; resting on it, or its chip, says them all) */
            if (r->k > 0.5f) ui_counts_wake(ui, &it->sum);
        }
        it->dim = P.filter[0] && !match;
        it->lit = lit;
        yb_snprintf(it->name, sizeof it->name, "%s", c->p->name ? c->p->name : "");
        if (area.w > 0 && (r->k > 0.9f || (!side && r->k < 0.1f && c->a > 0.9f))) dock_put(DT_CELL, c->p->id, r->id, kept_in(AT(c->r), view));
    }
}

static void into_view(cui_ctx *ui, float y, float h) {
    cui_scroll_info s = cui_scroll_get(ui, "dock-panel-scroll");
    if (y < s.target_y) cui_scroll_to(ui, "dock-panel-scroll", y);
    else if (y + h > s.target_y + T.view) cui_scroll_to(ui, "dock-panel-scroll", y + h - T.view);
}

static int filter(cui_ctx *ui) {   /* the foot's field; what Enter went to */
    int f = kit_search_field(ui, "dock-filter", P.filter, sizeof P.filter, TR(space_filter), P.field, &P.field_on);
    int was = P.sel, n = 0;
    chosen(-1, &n);
    if (f & CUI_CHANGED) P.sel = -1;
    if (P.filter[0] && P.sel < 0 && n) P.sel = 0;   /* (a folded row opened for what is typed: its cells come a frame later) */
    if (P.field_on && n) {
        if (cui_key_pressed(ui, CUI_KEY_DOWN)) P.sel = (P.sel + 1) % n;
        if (cui_key_pressed(ui, CUI_KEY_UP)) P.sel = P.sel <= 0 ? n - 1 : P.sel - 1;
    }
    if (P.sel >= n) P.sel = n - 1;
    const pcell *c = chosen(P.sel, NULL);
    if (c && (P.sel != was || (f & CUI_CHANGED))) into_view(ui, c->r.y, c->r.h);
    if ((f & CUI_SUBMITTED) && c) { ui_dock_open(c->p->id); return DOCKPANEL_WENT; }
    return DOCKPANEL_NONE;
}

static void drop_box(cui_ctx *ui, const char *id, int kind, const char *text, bool lit) {
    box_paint b;
    yb_snprintf(b.text, sizeof b.text, "%s", text);
    b.lit = lit;
    dock_put(kind, 0, 0, kit_painted(ui, id, CUI_FILL, CUI_PX(FOOT - 12), paint_box, &b, sizeof b).rect);
}

static int foot(cui_ctx *ui, const dockpanel_at *at) {
    int did = DOCKPANEL_NONE;
    bool side = at->side, open = !side || at->wide > 0.6f;
    int64_t dragged = dock_dragged(false);
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(FOOT), .pad_x = side ? 8 : PAD, .gap = side ? 4 : 6, .align = CUI_ALIGN_CENTER, .clip = side) {
        bool make = M.nspaces < YC_SPACES_MAX, out = !P.none;
        if (dragged && open && (make || out)) {
            if (make) drop_box(ui, "dock-new", DT_NEW, TR(space_drop_new), dock_over(DROP_NEW, 0));
            if (out) drop_box(ui, "dock-out", DT_ROW, TR(space_take_out), dock_over(DROP_ORDER, 0));
        } else if (side) {
            cui_box(ui, .width = CUI_PX(36), .align = CUI_ALIGN_CENTER)
                if (ui_icon_button(ui, "dock-add", ICON_PLUS, KIT_BUTTON, TR(space_add_tip))) cui_popover_open(ui, "dock-add-menu");
            cui_rect r = cui_get_rect(ui, cui_make_id(ui, "dock-add"));
            kit_menu(ui, "dock-add-menu", .anchor = r, .placement = CUI_PLACE_RIGHT_START) {
                bool add = false;
                P.menu = true;
                int picked = dock_own_menu(ui, &add);
                if (picked != UI_PICKED_NONE) did = add ? DOCKPANEL_ADD : picked == UI_PICKED_DIALOG ? DOCKPANEL_DIALOG : DOCKPANEL_MENU;
            }
            if (open) { int f = filter(ui); if (f) did = f; }
        } else {
            if (kit_button(ui, "dock-add", TR(sidebar_add_project), KIT_BUTTON_GHOST, true)) did = DOCKPANEL_ADD;
            if (kit_button(ui, "dock-add-space", TR(space_new), KIT_BUTTON_GHOST, make)) { ui_space_new_open(0); did = DOCKPANEL_DIALOG; }
            cui_box(ui, .width = CUI_FILL) {}
            cui_box(ui, .width = CUI_PX(FILTER_W)) { int f = filter(ui); if (f) did = f; }
        }
    }
    return did;
}

static void naming(cui_ctx *ui, const dockpanel_at *at) {   /* the name typed where it stands */
    const prow *r = NULL;
    for (int i = 0; i < T.nr; i++) if (T.r[i].id == P.naming) r = &T.r[i];
    if (!r || (at->side && at->wide < 0.9f)) return;
    bool out = cui_mouse_clicked(ui, CUI_MOUSE_LEFT) && P.name_r.w > 0 && !on(P.name_r, cui_mouse_pos(ui));
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = at->side ? 24 : PAD, .pad_top = r->head.y + (r->head.h - 26) / 2 + (at->side ? 2 : 0))
        cui_box(ui, .id = "dock-name-box", .width = CUI_PX(NAME_W), .height = CUI_PX(26), .bg = kit_c(kit_pal()->popup_bg), .radius = 6) {
            int f = kit_input(ui, "dock-name", P.name, sizeof P.name, .framed = true, .autofocus = true, .height = 26);
            if (f & CUI_SUBMITTED) name_done(true);
        }
    P.name_r = cui_get_rect(ui, cui_make_id(ui, "dock-name-box"));
    if (P.naming && cui_key_pressed(ui, CUI_KEY_ESCAPE)) name_done(false);
    else if (P.naming && out) name_done(true);
}

int dockpanel_build(cui_ctx *ui, const dockpanel_at *at, cui_rect r) {
    int did = DOCKPANEL_NONE;
    bool side = at->side;
    P.r = r;
    P.frame = cui_frame_count(ui);
    if (!P.naming && P.filter[0] && !dock_held() && !dock_dropped() && cui_key_pressed(ui, CUI_KEY_ESCAPE)) { P.filter[0] = 0; P.sel = -1; }
    if (P.top) { cui_scroll_jump(ui, "dock-panel-scroll", 0); P.top = false; }
    if (P.reveal) {
        for (int i = 0; i < T.nr; i++) if (T.r[i].id == P.reveal) { into_view(ui, T.r[i].y, fminf(T.r[i].h, T.view)); P.reveal = 0; }
        if (P.reveal && !ui_space_get(P.reveal)) P.reveal = 0;
    }
    cui_rect view = { r.x, r.y + (side ? 0 : PAD + P.live), r.w, T.view };
    cui_vec2 m = cui_mouse_pos(ui);
    if (dock_dragging() && T.content > T.view + 1 && m.x >= view.x && m.x < view.x + view.w) {   /* held at an edge: it scrolls */
        cui_scroll_info s = cui_scroll_get(ui, "dock-panel-scroll");
        float d = m.y < view.y + SCROLL_EDGE ? -1 : m.y > view.y + view.h - SCROLL_EDGE && m.y < view.y + view.h ? 1 : 0;
        float to = fmaxf(0, fminf(T.content - T.view, s.y + d * SCROLL_SPEED * fminf(cui_delta_time(ui), 0.05f)));
        if (to != s.y) { cui_scroll_jump(ui, "dock-panel-scroll", to); cui_request_wakeup(ui, 0); }
    }
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_top = side ? 0 : PAD) {
        if (P.live > 0) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(P.live), .clip = true)
            if (docklive_build(ui, T.w, PAD + KIT_LEVEL_CONTENT, PAD + TITLE_W, true)) did = DOCKPANEL_WENT;
        cui_box(ui, .id = "dock-panel-scroll", .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(T.view), .scroll_y = T.content > T.view + 0.5f) {
            cui_rect area = cui_get_rect(ui, cui_make_id(ui, "dock-cells"));
            float x = m.x - area.x, y = m.y - area.y;
            int hot = -1, head = -1;
            if (area.w > 0 && !dock_dragging() && kit_hovering(ui, "dock-cells") && on(view, m)) {
                for (int i = 0; i < T.nc && hot < 0; i++) if (on(T.c[i].r, (cui_vec2){ x, y }) && T.c[i].a > 0.9f && (T.r[T.c[i].row].k > 0.9f || (!side && T.r[T.c[i].row].k < 0.1f))) hot = i;
                for (int i = 0; i < T.nr && hot < 0; i++) {
                    cui_rect h = T.r[i].head;
                    if (!side && T.r[i].folded) h.w = T.w - 2 * PAD;
                    if (on(h, (cui_vec2){ x, y })) head = i;
                }
            }
            parts(ui, at, area, view, hot, head);
            cui_canvas_result c = kit_painted(ui, "dock-cells", CUI_PX(roundf(T.w)), CUI_PX(fmaxf(T.content, 1)), paint_items, NULL, 0);
            const pcell *hc = hot >= 0 ? &T.c[hot] : NULL;
            const prow *hr = head >= 0 ? &T.r[head] : NULL;
            #define AT_AREA(b) ((cui_rect){ area.x + (b).x, area.y + (b).y, side ? T.w : (b).w, (b).h })
            int kind = hc ? DT_CELL : hr ? DT_HEAD : -1;
            int64_t id = hc ? (hc->p ? hc->p->id : -1 - T.r[hc->row].id) : hr ? hr->id : 0;
            if (c.pressed && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {   /* (pressed: as long as it is down; here the frame it went down) */
                P.press_kind = kind; P.press_id = id;
                if (hc && hc->p) dock_press(ui, false, hc->p->id, (cui_rect){ area.x + hc->r.x, area.y + hc->r.y, hc->r.w, hc->r.h });
                else if (hr && hr->id && M.nspaces > 1) dock_press(ui, true, hr->id, (cui_rect){ area.x + hr->head.x, area.y + hr->head.y, hr->head.w, hr->head.h });
            }
            if (c.clicked && !dock_dragging() && !dock_dropped() && kind == P.press_kind && id == P.press_id) {
                if (hc && hc->p) { ui_dock_open(hc->p->id); did = DOCKPANEL_WENT; }
                else if (hc) { if (P.nall < YC_SPACES_MAX + 1) P.all[P.nall++] = T.r[hc->row].id; }
                else if (hr) ui_dock_fold(hr->id, !hr->folded);
            }
            if (cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) {
                P.menu_kind = hc && hc->p ? DT_CELL : hr && hr->id ? DT_HEAD : DT_ROW;
                P.menu_id = hc && hc->p ? hc->p->id : hr ? hr->id : 0;
            }
            if (hc || hr) {
                cui_set_cursor(ui, CUI_CURSOR_HAND);
                char state[120], tip[320];
                const char *name = hc && hc->p ? hc->p->name : hr ? space_name(hr->id) : "";
                state[0] = 0;
                if (hc && hc->p) ui_space_sum_text(&(ui_space_sum){ hc->p->sum_running, hc->p->sum_waiting, hc->p->sum_review, hc->p->sum_error, 1 }, state, sizeof state);
                else if (hr && hr->folded) ui_space_sum_text(sum_of(hr->id), state, sizeof state);
                /* the name is beside it: said again only where it is cut there, or not shown (the rail at rest) */
                float most = !hc ? (side ? SIDE_W - 40 : TITLE_W - 28) : side ? SIDE_W - 64 : P.cw - 46;
                if (hc && hc->p && !side) most -= fminf(P.cw - 46 - CELL_NAME, ui_counts_width(ui, &(ui_space_sum){ hc->p->sum_running, hc->p->sum_waiting, hc->p->sum_review, hc->p->sum_error, 1 }));
                bool cut = (side ? at->wide < 0.5f : hc && T.r[hc->row].k < 0.5f) || cui_measure_text(ui, CUI_FONT_BODY, hc ? KIT_FONT : KIT_FONT_SMALL, name ? name : "", -1).width > most;
                yb_snprintf(tip, sizeof tip, "%s%s%s", cut && name ? name : "", cut && state[0] ? "\n" : "", state);
                if (tip[0] && !P.menu_was) kit_tooltip_rect(ui, tip, 0, AT_AREA(hc ? hc->r : hr->head));
            }
            #undef AT_AREA
            kit_context_menu(ui, "dock-panel-menu") {
                bool add = false;
                P.menu = true;
                const ui_project *p = P.menu_kind == DT_CELL ? model_project(P.menu_id) : NULL;
                int picked = p ? dock_project_menu(ui, p) : P.menu_kind == DT_HEAD ? ui_space_manage_menu(ui, P.menu_id, true) : dock_own_menu(ui, &add);
                if (picked == UI_PICKED_NAME) dockpanel_reveal(P.menu_id, true);
                if (picked != UI_PICKED_NONE) did = add ? DOCKPANEL_ADD : picked == UI_PICKED_DIALOG ? DOCKPANEL_DIALOG : DOCKPANEL_MENU;
            }
            if (P.naming) naming(ui, at);
        }
        int f = foot(ui, at);
        if (f) did = f;
    }
    if (P.naming && !ui_space_get(P.naming)) P.naming = 0;
    return did;
}

/* ---- out of the rail ---- */

static struct {
    bool open, sticky, met, dialog, quiet;   /* quiet: gone somewhere from it: narrow until the pointer has been off it */
    double on_since, out_since;
    float wide;                /* as built last frame */
} S;

static void side_shut(void) { S.open = S.sticky = S.dialog = false; S.on_since = S.out_since = 0; dockpanel_closed(); }
static void side_show(bool sticky, bool field) {
    if (!S.open) dockpanel_opened(field);
    S.open = true; S.sticky = sticky; S.met = false; S.out_since = 0;
}
void dockpanel_side_key(void) { if (S.open) side_shut(); else side_show(true, true); }

static void paint_side(cui_ctx *ui, cui_rect r, void *user) {
    float k = *(const float *)user;
    const kit_palette *p = kit_pal();
    cui_draw_shadow(ui, r, CUI_CORNERS(0), 22, 0, (cui_vec2){ 4, 0 }, (cui_color){ 0, 0, 0, (uint8_t)((p->dark ? 120 : 46) * k) });
    cui_draw_rect(ui, r, CUI_CORNERS(0), kit_c(p->popup_bg));
    cui_draw_rect(ui, (cui_rect){ r.x + r.w - 1, r.y, 1, r.h }, CUI_CORNERS(0), kit_over(p->popup_bg, p->popup_border));
}

void dockpanel_side(cui_ctx *ui, float rail) {
    if (rail <= 0 || !dock_panel()) { if (S.open) side_shut(); S.quiet = false; S.wide = 0; return; }
    cui_vec2 vp = cui_viewport_size(ui), m = cui_mouse_pos(ui);
    double now = cui_time(ui);
    bool mine = ui_dock_mode(ui) == UI_DOCK_RAIL, name = false;
    int64_t made = mine ? ui_space_open_wanted(&name) : 0;
    if (made) { side_show(true, false); dockpanel_reveal(made, name); }
    float k = kit_fold_progress(ui, "dock-side-wide", S.open && mine);
    dockpanel_at at = { .side = true, .width = SIDE_W, .room = vp.y - DOCK_RAIL_TOP - KIT_STATUS, .wide = k };
    float w, h;
    dockpanel_layout(ui, &at, &w, &h);
    if (rail < 52) w = rail;
    cui_rect r = { 0, DOCK_RAIL_TOP, w, h };
    /* wider: the pointer resting on it; a drag begun in it. Narrow again: SIDE_LEAVE after the pointer, a menu, a dialog,
     * the filter and a drag are all off it; Esc, a click elsewhere at once */
    bool focused = cui_window_focused(ui), over = focused && on(r, m), held = dockpanel_busy() || S.dialog || dock_held() || dock_dropped();
    if (S.dialog && !ui_project_dialog_open()) { S.dialog = false; S.sticky = true; S.met = false; }
    if (!over) S.quiet = false;
    if (!over || S.quiet || S.open) S.on_since = 0;
    else if (!S.on_since) S.on_since = now;
    if (mine && !S.open) {
        if (dock_dragging()) side_show(false, false);
        else if (S.on_since && !cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
            if (now - S.on_since >= SIDE_DWELL) side_show(false, false);
            else cui_request_wakeup(ui, (float)(SIDE_DWELL - (now - S.on_since)) + 0.01f);
        }
    } else if (S.open) {
        if (over) S.met = true;
        if (over || held || dockpanel_has_esc() || (S.sticky && !S.met)) S.out_since = 0;
        else if (S.out_since <= 0) S.out_since = now;
        else if (now - S.out_since > SIDE_LEAVE) side_shut();
        if (S.open && S.out_since > 0) cui_request_wakeup(ui, (float)(SIDE_LEAVE - (now - S.out_since)) + 0.01f);
        if (S.open && !held && ((!dockpanel_has_esc() && cui_key_pressed(ui, CUI_KEY_ESCAPE)) || (!over && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)))) side_shut();
    }
    S.wide = k;
    if (mine) dock_put_area((cui_rect){ 0, r.y, r.w + 8, r.h }, true, true);
    int did = DOCKPANEL_NONE;
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_top = r.y) {
        cui_push_disabled(ui, !mine);
        cui_box(ui, .dir = CUI_STACK, .width = CUI_PX(w), .height = CUI_PX(h)) {
            if (k > 0.002f) cui_canvas_ex(ui, "dock-side-panel", CUI_PX(w), CUI_PX(h), paint_side, &k, sizeof k, &(cui_canvas_opts){ .unclipped = true });
            cui_box(ui, .width = CUI_PX(w), .height = CUI_PX(h), .clip = true) { did = dockpanel_build(ui, &at, r); }
        }
        cui_pop_disabled(ui);
    }
    if (did == DOCKPANEL_WENT || did == DOCKPANEL_ADD) { side_shut(); S.quiet = true; }
    else if (did != DOCKPANEL_NONE && S.open) { S.sticky = true; S.met = false; S.dialog = did == DOCKPANEL_DIALOG; }
    if (did == DOCKPANEL_ADD) ui_add_project();
}

/* self test: the panel as built last frame (0: not): how many cells, where, how wide the rail's is (0..1); a name typed */
int ui_dock_test_panel(cui_ctx *ui, cui_rect *r, float *wide) {
    bool live = P.frame + 1 >= cui_frame_count(ui);
    if (r) *r = live ? P.r : (cui_rect){ 0 };
    if (wide) *wide = S.wide;
    return live ? P.built : 0;
}
bool ui_dock_test_naming(void) { return P.naming != 0; }
void ui_dock_test_filter(const char *text) { yb_snprintf(P.filter, sizeof P.filter, "%s", text); P.sel = text[0] ? 0 : -1; }
