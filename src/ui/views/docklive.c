/* The Dock's live row (动态; docs/design/product/spaces.md SP9): over the panel's rows, or in a card of its own over the
 * strip, a chip for each project and project group that has something going on: its icon, its name, what its most pressing
 * thread is at (stopped on an error, waiting, done and not looked at, running: ui_state_order) and since when, "+N" for
 * its other ones. A click goes to that thread. As many lines as they need, LINES at most: what does not fit then is behind
 * the last chip, "+N", which lists it.
 * Nothing going on: no row. The projects themselves never move for it.
 * From the projects' summaries (sum_list), put together again only when one of them changed. Bots' folders are not in it:
 * they are the Bots section's. */
#include "ui/views/dock_internal.h"
#include "base/util.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LIVE_MOST 64           /* projects listed; past them they are only in the last chip's number */
#define LINES 3                /* of chips at most (each a project with something going on: a dozen or so fit) */
#define CHIPS 48               /* chips at most (a line 1100 wide holds some ten) */
#define ROW_H DOCKLIVE_ROW
#define CHIP_H 28.0f
#define CHIP_GAP 6.0f
#define CHIP_TILE 18.0f
#define CHIP_MARK 14.0f
#define CHIP_NAME 150.0f       /* a name no wider */
#define CHIP_IN 7.0f           /* between a chip's parts */
#define REST_ROOM 60.0f        /* kept for the last chip, when not all fit */
#define LIST_W 320.0f
#define LIST_ROW 32.0f
#define LIST_MOST 10           /* rows of the list in view at most; then it scrolls */

typedef struct { int64_t project, thread, time; int rank, others; ui_space_sum sum; char title[YC_DOCK_TITLE + 8]; } live;   /* rank: in ui_state_order */
static struct {
    live e[LIVE_MOST];
    int n, over;               /* over: projects past LIVE_MOST */
    uint64_t of;               /* what it was put together of */
    bool made;
    int64_t press;             /* the chip the button went down on: its project, REST the last one; 0 none */
    bool want, open, open_was; /* the list: asked for, built this frame, the last */
    cui_rect rest_r;           /* the last chip, in the window */
    bool was_shown;            /* its height is from this showing (else it starts at what it is) */
    int builds;                /* self test */
} L;
#define REST (-1)

typedef struct { int64_t project; cui_rect r; int state, others; float name_w; kit_tile t; char name[160], when[40], more[16]; bool hovered; } chip;
static struct { int n, rest, lines; float w; chip c[CHIPS + 1]; char title[64]; float title_x, x; bool line; cui_rect at; } S;   /* the lines as laid out: painted from here (one Dock) */

/* the i-th chip's place, the lines at (x, y) */
static cui_rect place(int i, float x, float y) { return (cui_rect){ x + S.x + S.c[i].r.x, y + S.c[i].r.y + (ROW_H - CHIP_H) / 2, S.c[i].r.w, CHIP_H }; }

static uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * 1099511628211ull; }

static uint64_t key(void) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < M.nprojects; i++) h = mix(mix(mix(h, (uint64_t)M.projects[i].id), M.projects[i].sum_ver), (uint64_t)(uintptr_t)M.projects[i].sum_list);
    return mix(h, (uint64_t)M.nprojects);
}

static int rank_of(char kind) {
    int st = kind == 'e' ? TILE_ERROR : kind == 'w' ? TILE_WAITING : kind == 'r' ? TILE_REVIEW : TILE_RUNNING, i = 0;
    while (ui_state_order[i] != st) i++;
    return i;
}

static bool before(const live *a, const live *b) {   /* the more pressing; then the one just done, else the one at it longest */
    if (a->rank != b->rank) return a->rank < b->rank;
    if (a->time != b->time) return (a->time > b->time) == (ui_state_order[a->rank] == TILE_REVIEW);
    return a->project < b->project;
}

static void put_together(void) {
    L.n = L.over = 0;
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *p = &M.projects[i];
        if (p->bot) continue;
        live v = { .project = p->id, .rank = UI_STATES };
        int threads = p->sum_more;
        for (const char *s = p->sum_list; s && *s;) {
            const char *e = strchr(s, '\n');
            size_t len = e ? (size_t)(e - s) : strlen(s);
            long long th, when;
            char kind, title[YC_DOCK_TITLE + 8];
            if (dock_sum_line(s, len, &th, &kind, &when, title, sizeof title)) {
                int r = rank_of(kind);
                threads++;
                /* the first of its kind (waiting longest, done last); the running ones are listed the latest first: the last */
                if (r < v.rank || (r == v.rank && kind == 'u')) { v.rank = r; v.thread = th; v.time = when; memcpy(v.title, title, sizeof title); }
            }
            s = e ? e + 1 : s + len;
        }
        if (v.rank == UI_STATES) continue;
        v.others = threads - 1;
        v.sum = (ui_space_sum){ p->sum_running, p->sum_waiting, p->sum_review, p->sum_error, 1 };
        int at = L.n;
        while (at > 0 && before(&v, &L.e[at - 1])) at--;
        if (L.n == LIVE_MOST) { L.over++; if (at == L.n) continue; L.n--; }
        memmove(&L.e[at + 1], &L.e[at], sizeof L.e[0] * (size_t)(L.n - at));
        L.e[at] = v;
        L.n++;
    }
    L.builds++;
}

float docklive_shown(cui_ctx *ui) {
    uint64_t k = key();
    if (!L.made || k != L.of) { put_together(); L.made = true; L.of = k; }
    return kit_fold_progress(ui, "dock-live", L.n > 0);
}

static void when_text(const live *v, time_t now, char *out, size_t cap) {
    int st = ui_state_order[v->rank];
    if (st == TILE_ERROR) yb_snprintf(out, cap, "%s", TR(dock_card_failed));
    else if (st == TILE_WAITING) yb_snprintf(out, cap, "%s", TR(dock_card_waiting));
    else dock_time(st, v->time, now, out, cap);
}

static float small_width(cui_ctx *ui, const char *s) { return cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s, -1).width; }

static float when_width(cui_ctx *ui, const live *v, const char *s) {   /* a counting one: as with zeros, so a chip keeps its width from second to second */
    char z[40];
    yb_snprintf(z, sizeof z, "%s", s);
    if (ui_state_order[v->rank] == TILE_RUNNING) for (char *c = z; *c; c++) if (*c >= '0' && *c <= '9') *c = '0';
    return small_width(ui, z);
}

static void chip_of(cui_ctx *ui, const live *v, time_t now, chip *c, cui_color under) {
    const ui_project *p = model_project(v->project);
    memset(c, 0, sizeof *c);
    c->project = v->project;
    c->state = ui_state_order[v->rank];
    c->others = v->others;
    yb_snprintf(c->name, sizeof c->name, "%s", p && p->name ? p->name : "");
    c->name_w = fminf(CHIP_NAME, ceilf(cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, c->name, -1).width) + 1);
    when_text(v, now, c->when, sizeof c->when);
    if (v->others > 0) yb_snprintf(c->more, sizeof c->more, "+%d", v->others);
    if (p) dock_plain_tile(ui, p, &c->t, under);
    c->r.w = ceilf(5 + CHIP_TILE + CHIP_IN + c->name_w + CHIP_IN + CHIP_MARK + 5 + when_width(ui, v, c->when) + (c->more[0] ? CHIP_IN + small_width(ui, c->more) : 0) + 9);
    c->r.h = CHIP_H;
}

float docklive_layout(cui_ctx *ui, float room) {
    if (!L.n) return S.w;   /* (going: as it was) */
    time_t now = time(NULL);
    cui_color under = kit_c(kit_pal()->popup_bg);
    float x = 0, y = 0;
    S.n = S.rest = 0;
    S.lines = 1;
    S.w = 0;
    while (S.n < L.n && S.n < CHIPS) {
        chip *c = &S.c[S.n];
        chip_of(ui, &L.e[S.n], now, c, under);
        if (x > 0 && x + c->r.w > room) {
            if (S.lines == LINES) break;
            S.lines++;
            x = 0; y += ROW_H;
        }
        c->r.x = x; c->r.y = y;
        x += c->r.w + CHIP_GAP;
        S.w = fmaxf(S.w, x - CHIP_GAP);
        S.n++;
    }
    if (S.n < L.n || L.over) {   /* room made for the last chip */
        while (S.n > 1 && x + REST_ROOM > room && S.c[S.n - 1].r.y == y) x = S.c[--S.n].r.x;
        chip *c = &S.c[S.n];
        memset(c, 0, sizeof *c);
        c->project = REST;
        S.rest = L.n - S.n + L.over;
        yb_snprintf(c->more, sizeof c->more, "+%d", S.rest);
        c->r = (cui_rect){ x, y, ceilf(small_width(ui, c->more) + 18), CHIP_H };
        S.w = fmaxf(S.w, x + c->r.w);
    }
    return S.w;
}

float docklive_high(cui_ctx *ui) {   /* its lines, one more or fewer gliding */
    cui_id id = cui_make_id(ui, "dock-live-lines");
    float to = (S.lines < 1 ? 1 : S.lines) * ROW_H;
    if (!L.was_shown || !kit_motion_on()) { L.was_shown = true; return cui_animate_ease(ui, id, to, 0); }
    return cui_animate_ease(ui, id, to, 0.16f);
}

static void paint_chip(cui_ctx *ui, const chip *c, cui_rect r) {
    const kit_palette *p = kit_pal();
    cui_draw_rect_border(ui, r, CUI_CORNERS(8), kit_c(p->hover), kit_c(c->hovered ? p->text_dim : p->popup_border), 1);
    float ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h), cy = r.y + r.h / 2;
    if (c->project == REST) { cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + 9, ty }, kit_c(p->text_muted), c->more, -1); return; }
    float x = r.x + 5;
    kit_tile_paint(ui, &c->t, (cui_rect){ x, roundf(cy - CHIP_TILE / 2), CHIP_TILE, CHIP_TILE });
    x += CHIP_TILE + CHIP_IN;
    char fit[160];
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, c->name, c->name_w, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), fit, -1);
    x += c->name_w + CHIP_IN;
    ui_state_icon(ui, c->state, (cui_vec2){ x + CHIP_MARK / 2, cy }, CHIP_MARK, 1);
    x += CHIP_MARK + 5;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, ty }, kit_c(p->text_muted), c->when, -1);
    if (c->more[0]) cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + r.w - 9 - small_width(ui, c->more), ty }, kit_c(p->text_dim), c->more, -1);
}

static void paint_live(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    const kit_palette *p = kit_pal();
    cui_draw_text(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, (cui_vec2){ r.x + S.title_x, kit_text_top(ui, CUI_FONT_MEDIUM, KIT_FONT_SMALL, r.y, ROW_H) }, kit_c(p->text), S.title, -1);
    for (int i = 0; i < S.n + (S.rest > 0); i++) {
        paint_chip(ui, &S.c[i], place(i, r.x, r.y));
    }
    if (S.line) cui_draw_rect(ui, (cui_rect){ r.x + 16, r.y + r.h - DOCKLIVE_SEP / 2 - 0.5f, r.w - 32, 1 }, CUI_CORNERS(0), kit_c(p->border));
}

static bool on(cui_rect r, cui_vec2 m) { return m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h; }

static void go(int64_t project) {   /* to its most pressing thread */
    for (int i = 0; i < L.n; i++) {
        if (L.e[i].project != project) continue;
        if (model_thread(L.e[i].thread)) ui_select_thread(L.e[i].thread); else ui_open_project(project);
        return;
    }
}

bool docklive_build(cui_ctx *ui, float w, float title_x, float chips_x, bool line) {
    float h = docklive_high(ui) + (line ? DOCKLIVE_SEP : 0);
    bool went = false, runs = false;
    cui_rect at = cui_get_rect(ui, cui_make_id(ui, "dock-live"));
    cui_vec2 m = cui_mouse_pos(ui);
    bool live_now = L.n > 0 && at.w > 0 && !dock_dragging() && kit_hovering(ui, "dock-live");
    int hot = -1;
    S.line = line; S.title_x = title_x; S.x = chips_x; S.at = at;
    for (int i = 0; i < S.n + (S.rest > 0); i++) {
        chip *c = &S.c[i];
        if (live_now && on(place(i, at.x, at.y), m)) hot = i;
        c->hovered = i == hot;
        runs |= c->project != REST && c->state == TILE_RUNNING;
    }
    yb_snprintf(S.title, sizeof S.title, "%s", TR(activity_title));
    cui_canvas_result r = kit_painted(ui, "dock-live", CUI_PX(roundf(w)), CUI_PX(roundf(h)), paint_live, NULL, 0);
    chip *c = hot >= 0 ? &S.c[hot] : NULL;
    if (r.pressed && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) L.press = c ? c->project : 0;
    if (r.clicked && c && c->project == L.press) {
        if (c->project == REST) L.want = !L.open_was; else { go(c->project); went = true; }
    }
    if (S.rest) L.rest_r = place(S.n, at.x, at.y);
    if (c) {
        char sum[160], tip[320];
        ui_space_sum all = { 0 };
        const char *title = "";
        for (int i = 0; i < L.n; i++) {
            const live *v = &L.e[i];
            if (c->project == REST ? i < S.n : v->project != c->project) continue;
            all.running += v->sum.running; all.waiting += v->sum.waiting; all.review += v->sum.review; all.errors += v->sum.errors;
            if (c->project != REST) title = v->title[0] ? v->title : TR(common_thread);
        }
        ui_space_sum_text(&all, sum, sizeof sum);
        bool alone = c->project != REST && c->others <= 0;   /* (what it is at is in the chip) */
        yb_snprintf(tip, sizeof tip, "%s%s%s", title, title[0] && !alone ? "\n" : "", alone ? "" : sum);
        cui_set_cursor(ui, CUI_CURSOR_HAND);
        if (!L.open_was) kit_tooltip_rect(ui, tip, 0, place(hot, at.x, at.y));
    }
    if (runs) { kit_wake_anim(ui, 0); cui_request_wakeup(ui, 1.0f - (float)fmod(cui_time(ui), 1.0)); }   /* (the arc turns, the time counts) */
    return went;
}

/* ---- the list behind the last chip ---- */

static void paint_list_row(cui_ctx *ui, cui_rect r, void *user) {
    const chip *c = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, false, false, c->hovered);
    float cy = r.y + r.h / 2, ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h), x = r.x + 8, right = r.x + r.w - 8;
    kit_tile_paint(ui, &c->t, (cui_rect){ x, roundf(cy - CHIP_TILE / 2), CHIP_TILE, CHIP_TILE });
    x += CHIP_TILE + 8;
    if (c->more[0]) { right -= small_width(ui, c->more); cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right, ty }, kit_c(p->text_dim), c->more, -1); right -= CHIP_IN; }
    right -= small_width(ui, c->when);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right, ty }, kit_c(p->text_dim), c->when, -1);
    right -= 5 + CHIP_MARK;
    ui_state_icon(ui, c->state, (cui_vec2){ right + CHIP_MARK / 2, cy }, CHIP_MARK, 1);
    char fit[160];
    if (right - 10 <= x) return;
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, c->name, right - 10 - x, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), fit, -1);
}

bool docklive_list(cui_ctx *ui) {
    bool went = false;
    L.open_was = L.open;
    L.open = false;
    if (L.want) { cui_popover_open(ui, "dock-live-list"); L.want = false; }
    if (!L.n || !S.rest) { if (cui_popover_is_open(ui, "dock-live-list")) cui_popover_close(ui, "dock-live-list"); return false; }
    int rows = L.n - S.n;
    kit_popover(ui, "dock-live-list", .anchor = L.rest_r, .placement = CUI_PLACE_TOP_END, .width = LIST_W, .pad = 5, .gap = 0, .max_height = fmaxf(120, L.rest_r.y - 16)) {
        time_t now = time(NULL);
        bool runs = false;
        float most = fminf(LIST_MOST * LIST_ROW, fmaxf(3 * LIST_ROW, L.rest_r.y - 40));
        L.open = true;
        cui_box(ui, .id = "live-rows", .width = CUI_FILL, .height = CUI_PX(fminf(rows * LIST_ROW, most)), .scroll_y = true)
        for (int i = S.n; i < L.n; i++) {
            chip c;
            chip_of(ui, &L.e[i], now, &c, kit_c(kit_pal()->popup_bg));
            cui_push_id_int(ui, (int)c.project);
            c.hovered = kit_hovering(ui, "live-row");
            if (c.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
            runs |= c.state == TILE_RUNNING;
            if (kit_painted(ui, "live-row", CUI_FILL, CUI_PX(LIST_ROW), paint_list_row, &c, sizeof c).clicked) { go(c.project); went = true; }
            cui_pop_id(ui);
        }
        if (runs) { kit_wake_anim(ui, 0); cui_request_wakeup(ui, 1.0f - (float)fmod(cui_time(ui), 1.0)); }
    }
    if (went) cui_popover_close(ui, "dock-live-list");
    return went;
}

bool docklive_busy(void) { return L.open || L.open_was || L.want; }

void docklive_closed(cui_ctx *ui) {
    if (L.open || L.open_was) cui_popover_close(ui, "dock-live-list");
    L.open = L.open_was = L.want = false;
    L.press = 0;
    L.was_shown = false;
}

/* self test: the chips in the line, those behind the last one (0 none), a project's place (w 0: not in the line; REST -1: the last) */
int ui_dock_test_live(int64_t project, cui_rect *r, int *rest, int *state) {
    if (rest) *rest = L.n ? S.rest : 0;
    if (r) *r = (cui_rect){ 0 };
    for (int i = 0; i < S.n + (S.rest > 0) && L.n; i++) {
        if (S.c[i].project != project) continue;
        if (r) *r = place(i, S.at.x, S.at.y);
        if (state) *state = S.c[i].state;
    }
    return L.n ? S.n : 0;
}
bool ui_dock_test_live_list(void) { return L.open; }
