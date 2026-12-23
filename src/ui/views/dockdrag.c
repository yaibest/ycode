/* What is in the Dock, and dragging a tile over it (dock_internal.h; docs/design/product/spaces.md SP3, SP5). One drag at
 * a time, whichever of them it starts in: the rail, the bottom Dock, the open grid. Each frame's builders say where their
 * tiles are (dock_put); the next frame dock_drop (dockdrop.c) says where the dragged one would go, and everything is
 * built as if it had been let go there (the others glide aside); let go, it stays so until the core's word is the same,
 * a second at most. */
#include "ui/views/dock_internal.h"
#include "proto/link.h"
#include <math.h>
#include <string.h>

#define DRAG_AFTER 4.0f       /* a press moved this far is a drag */
#define PEND_S 1.0            /* what was dropped is shown so this long without the core's word, then as the core has it */
#define LAND_DONE 0.5f        /* points: a let-go tile closer than this to its place is in it */
#define LAND_FRAMES 8         /* a place not laid out after so many frames is not to be seen: it is there */
#define LIFT_SCALE 1.08f      /* the dragged tile, lifted */
#define LIFT_ROOM 20.0f       /* round the lifted tile, for its shadow */

#define PUTS (DOCK_ENTRIES + UI_DOCK_PROJECTS + YC_SPACES_MAX)
typedef struct { drop_tile t[PUTS]; int n; cui_rect area, grid; int64_t grid_space; bool vertical; } places;

static struct {
    uint64_t frame;
    places now, was;                   /* this frame's as they are built, the last one's */
    bool held, dragging, dropped, escaped;
    bool space;                        /* a space's tile */
    int64_t id;
    cui_vec2 press, grab, at;          /* grab: the pointer from its middle as it was pressed; at: its middle now */
    float d;                           /* its size then */
    drop_out to;
    int64_t rest_on;
    double rest_since;
    /* as if it were let go (while dragged), or let go and not yet the core's */
    struct { bool on, space, hidden; int64_t id, into, before; double since; } v;
    struct { bool on, space; int64_t id; cui_vec2 from, off; float off0; int frames; } land;
    int drags;
    ui_space_sum sums[YC_SPACES_MAX + 1];
} G;

static bool docked(const ui_project *p) { return !p->bot; }

/* ---- what is in it ---- */

bool dock_one(void) { return ui_spaces_on() && ui_pref(PREF_DOCK_SPACES) == 1; }

const ui_space_sum *dock_sums(void) { return G.sums; }

int dock_projects(int64_t space, const ui_project **out, int cap) {
    bool moved = G.v.on && !G.v.space;
    const ui_project *m = moved ? model_project(G.v.id) : NULL;
    bool put = !(m && G.v.into == space && !G.v.hidden);   /* (nothing to put in) */
    int n = 0;
    for (int i = 0; i < M.nprojects && n < cap; i++) {
        const ui_project *p = &M.projects[i];
        if (!docked(p) || p == m || ui_space_of(p) != space) continue;
        if (!put && p->id == G.v.before) { out[n++] = m; put = true; if (n == cap) break; }
        out[n++] = p;
    }
    if (!put && n < cap) out[n++] = m;
    return n;
}

static int spaces_shown(int64_t *out) {
    bool moved = G.v.on && G.v.space && ui_space_get(G.v.id);
    int n = 0;
    bool put = !moved;
    for (int i = 0; i < M.nspaces; i++) {
        if (moved && M.spaces[i].id == G.v.id) continue;
        if (!put && M.spaces[i].id == G.v.before) { out[n++] = G.v.id; put = true; }
        out[n++] = M.spaces[i].id;
    }
    if (!put) out[n++] = G.v.id;
    return n;
}

int dock_entries(dock_entry *out, int *line) {
    static const ui_project *ps[UI_DOCK_PROJECTS];
    int n = 0;
    *line = -1;
    int64_t of = 0;
    if (dock_one()) {
        of = ui_dock_space();
        out[n++] = (dock_entry){ ENT_SWITCH, of, NULL };
        *line = 1;
    } else if (ui_spaces_on()) {
        int64_t s[YC_SPACES_MAX];
        int k = spaces_shown(s);
        for (int i = 0; i < k; i++) out[n++] = (dock_entry){ ENT_SPACE, s[i], NULL };
        *line = n;
    }
    int k = dock_projects(of, ps, UI_DOCK_PROJECTS);
    for (int i = 0; i < k; i++) out[n++] = (dock_entry){ ENT_PROJECT, ps[i]->id, ps[i] };
    if (*line >= n) *line = -1;
    return n;
}

/* ---- where things are ---- */

void dock_put(int kind, int64_t id, int64_t space, cui_rect r) { if (G.now.n < PUTS && r.w > 0) G.now.t[G.now.n++] = (drop_tile){ kind, id, space, r }; }
void dock_put_area(cui_rect r, bool vertical) { G.now.area = r; G.now.vertical = vertical; }
void dock_put_grid(cui_rect r, int64_t space) { G.now.grid = r; G.now.grid_space = space; }

static bool put_of(const places *p, bool space, int64_t id, cui_rect *r) {   /* where its tile is */
    for (int i = 0; i < p->n; i++) {
        const drop_tile *t = &p->t[i];
        if (t->id != id || (space ? t->kind != DT_SPACE : t->kind != DT_PROJECT && t->kind != DT_CELL)) continue;
        *r = t->r;
        if (t->kind == DT_CELL) *r = (cui_rect){ t->r.x + (t->r.w - DOCK_CELL_ICON) / 2, t->r.y + DOCK_CELL_TOP, DOCK_CELL_ICON, DOCK_CELL_ICON };
        return true;
    }
    return false;
}

bool dock_held(void) { return G.held; }
bool dock_dragging(void) { return G.dragging; }
bool dock_drag_is(bool space, int64_t id) { return G.dragging && G.space == space && G.id == id; }
bool dock_dropped(void) { return G.dropped; }
bool dock_gap(bool space, int64_t id) { return dock_drag_is(space, id) || (G.land.on && G.land.space == space && G.land.id == id); }
bool dock_drag_escaped(void) { return G.escaped; }
cui_rect ui_dock_test_tile(int kind, int64_t id) {   /* self test: a tile (DT_*) as laid out last frame, w 0 none */
    for (int i = 0; i < G.was.n; i++) if (G.was.t[i].kind == kind && G.was.t[i].id == id) return G.was.t[i].r;
    return (cui_rect){ 0 };
}
bool ui_dock_test_dragging(void) { return G.dragging; }
int dock_test_drags(void) { int n = G.drags; G.drags = 0; return n; }

bool dock_lit(bool space, int64_t id) {
    if (!G.dragging) return false;
    if (space) return (G.to.kind == DROP_INTO || G.to.kind == DROP_OPEN) && G.to.space == id;
    return G.to.kind == DROP_MERGE && G.to.over == id;
}

void dock_press(cui_ctx *ui, bool space, int64_t id, cui_rect r) {
    if (G.held || r.w <= 0) return;
    cui_vec2 m = cui_mouse_pos(ui);
    G.held = true; G.dragging = false;
    G.space = space; G.id = id;
    G.press = m;
    G.grab = (cui_vec2){ m.x - (r.x + r.w / 2), m.y - (r.y + r.h / 2) };
    G.d = fminf(r.w, r.h);
    G.to = (drop_out){ 0 };
    G.rest_on = 0;
}

/* ---- dragging ---- */

static void shown_as(int64_t into, int64_t before) {
    G.v.on = true; G.v.space = G.space; G.v.hidden = false;
    G.v.id = G.id; G.v.into = into; G.v.before = before;
}

/* the core's own order has it as shown: into (a project's space), the next one after it */
static bool settled(void) {
    if (G.v.space) {
        for (int i = 0; i < M.nspaces; i++) if (M.spaces[i].id == G.v.id) return (i + 1 < M.nspaces ? M.spaces[i + 1].id : 0) == G.v.before;
        return true;
    }
    const ui_project *p = model_project(G.v.id);
    if (!p) return true;
    if (G.v.hidden) return ui_space_of(p) != G.v.into;   /* (into: where it was) */
    if (ui_space_of(p) != G.v.into) return false;
    for (int i = (int)(p - M.projects) + 1; i < M.nprojects; i++)
        if (docked(&M.projects[i]) && ui_space_of(&M.projects[i]) == G.v.into) return M.projects[i].id == G.v.before;
    return !G.v.before;
}

static void let_go(cui_ctx *ui) {
    const ui_project *p = G.space ? NULL : model_project(G.id);
    int64_t was = ui_space_of(p);
    bool lands = true;
    switch (G.to.kind) {
    case DROP_WAIT: shown_as(G.to.space, G.to.before);   /* fall through */
    case DROP_ORDER: case DROP_KEEP: case DROP_SPACES:
        if (!G.v.on || settled()) break;
        if (G.space) ui_space_move(G.id, G.v.before);
        else if (G.v.into != was) ui_project_to_space(G.id, G.v.into, G.v.before);
        else {
            yc_msg *mv = yc_msg_new(CMD_PROJECT_MOVE);
            mv->project = G.id;
            mv->ver = (uint64_t)G.v.before;
            yc_core_send(mv);
        }
        G.drags++;
        break;
    case DROP_INTO: case DROP_OPEN:
        if (G.to.space == was) { G.v.on = false; break; }
        shown_as(G.to.space, 0);
        ui_project_to_space(G.id, G.to.space, 0);
        G.drags++;
        lands = G.to.kind == DROP_OPEN;   /* (into the open grid; a shut space's tile takes it in) */
        break;
    case DROP_MERGE: {
        int64_t ids[2] = { G.to.over, G.id };
        char name[YCS_NAME_CAP];
        ui_space_name_new(ids, 2, name);
        ui_space_new(name, ids, 2, 0, UI_SPACE_NAME);
        shown_as(was, 0);
        G.v.hidden = true;
        G.drags++;
        lands = false;
        break;
    }
    default: G.v.on = false; break;
    }
    G.v.since = cui_time(ui);
    if (lands && kit_motion_on()) {
        memset(&G.land, 0, sizeof G.land);
        G.land.on = true; G.land.space = G.space; G.land.id = G.id; G.land.from = G.at;
    }
}

void dock_frame(cui_ctx *ui) {
    uint64_t f = cui_frame_count(ui);
    if (G.frame == f) return;
    G.frame = f;
    G.was = G.now;
    G.now.n = 0; G.now.area = G.now.grid = (cui_rect){ 0 }; G.now.grid_space = 0;
    G.dropped = G.escaped = false;
    double now = cui_time(ui);
    ui_space_sums(G.sums);
    if (!G.held) {
        if (G.v.on && (settled() || now - G.v.since > PEND_S)) G.v.on = false;
        else if (G.v.on) cui_request_wakeup(ui, (float)(PEND_S - (now - G.v.since)) + 0.01f);
        return;
    }
    if (G.space ? !ui_space_get(G.id) : !model_project(G.id)) { G.held = G.dragging = G.v.on = false; return; }   /* (gone meanwhile) */
    cui_vec2 m = cui_mouse_pos(ui);
    if (!G.dragging && hypotf(m.x - G.press.x, m.y - G.press.y) > DRAG_AFTER) { G.dragging = true; G.v.on = false; G.land.on = false; }
    G.at = (cui_vec2){ m.x - G.grab.x, m.y - G.grab.y };
    if (G.dragging && cui_key_pressed(ui, CUI_KEY_ESCAPE)) {   /* back to where it was */
        G.to = (drop_out){ 0 };
        let_go(ui);
        G.held = G.dragging = false;
        G.dropped = G.escaped = true;
        return;
    }
    if (G.dragging) {
        drop_in in = { .t = G.was.t, .n = G.was.n, .vertical = G.was.vertical, .dock = G.was.area, .grid = G.was.grid, .grid_space = G.was.grid_space,
                       .dock_space = dock_one() ? ui_dock_space() : 0, .merge = M.spaces_known && !dock_one() && M.nspaces < YC_SPACES_MAX,
                       .space = G.space, .id = G.id, .x = G.at.x, .y = G.at.y, .rest_on = G.rest_on, .rested = now - G.rest_since };
        G.to = dock_drop(&in);
        if (G.to.on != G.rest_on) { G.rest_on = G.to.on; G.rest_since = now; }
        if (G.to.on && now - G.rest_since < DROP_DWELL) cui_request_wakeup(ui, (float)(DROP_DWELL - (now - G.rest_since)) + 0.01f);
        if (G.to.kind == DROP_ORDER || G.to.kind == DROP_SPACES) shown_as(G.to.space, G.to.before);
        else if (G.to.kind == DROP_NONE) G.v.on = false;
        cui_rect tr;
        if (G.to.kind == DROP_OPEN) { if (spacepop_space() != G.to.space && put_of(&G.was, true, G.to.space, &tr)) spacepop_show(ui, G.to.space, false, tr, G.was.vertical, false); }
        else if (G.to.kind == DROP_LIST && !spacepop_open())
            for (int i = 0; i < G.was.n; i++) if (G.was.t[i].kind == DT_SWITCH) spacepop_show(ui, 0, true, G.was.t[i].r, G.was.vertical, false);
        cui_set_cursor(ui, CUI_CURSOR_MOVE);
    }
    if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
        G.dropped = G.dragging;
        if (G.dragging) let_go(ui);
        G.held = G.dragging = false;
    }
}

/* ---- the dragged tile, lifted: over the Dock and its grid, the window's last layer ---- */

typedef struct { kit_tile t; float d, k; } lift_paint;   /* k: 1 lifted, to 0 set down in its place */
static void paint_lift(cui_ctx *ui, cui_rect r, void *user) {
    const lift_paint *l = user;
    float d = l->d * (1 + (LIFT_SCALE - 1) * l->k);
    cui_rect box = { r.x + (r.w - d) / 2, r.y + (r.h - d) / 2, d, d };
    cui_draw_shadow(ui, box, CUI_CORNERS(d * 0.28f), 12, 1, (cui_vec2){ 0, 5 * l->k }, (cui_color){ 0, 0, 0, (uint8_t)((kit_pal()->dark ? 160 : 90) * l->k) });
    kit_tile t = l->t;
    t.dx = t.dy = 0; t.gap = false; t.press = 0; t.hovered = false; t.bar = false; t.active = false;
    dock_tile_paint(ui, &t, box);
}

void ui_dock_lift(cui_ctx *ui) {
    dock_frame(ui);
    lift_paint l = { .k = 1 };
    cui_vec2 c = G.at;
    dock_entry e = { G.space ? ENT_SPACE : ENT_PROJECT, G.id, NULL };
    if (G.dragging) l.d = G.d;
    else if (G.land.on) {
        cui_rect tr;
        if (!put_of(&G.now, G.land.space, G.land.id, &tr)) { if (++G.land.frames > LAND_FRAMES) G.land.on = false; else cui_request_wakeup(ui, 0); return; }
        cui_vec2 mid = { tr.x + tr.w / 2, tr.y + tr.h / 2 };
        if (G.land.off0 <= 0) { G.land.off = (cui_vec2){ G.land.from.x - mid.x, G.land.from.y - mid.y }; G.land.off0 = fmaxf(LAND_DONE, hypotf(G.land.off.x, G.land.off.y)); }
        G.land.off.x = dock_ease_away(ui, G.land.off.x);
        G.land.off.y = dock_ease_away(ui, G.land.off.y);
        cui_request_wakeup(ui, 0);
        if (hypotf(G.land.off.x, G.land.off.y) < LAND_DONE || !kit_motion_on()) { G.land.on = false; return; }
        l.k = fminf(1, hypotf(G.land.off.x, G.land.off.y) / G.land.off0);
        l.d = fminf(tr.w, tr.h);
        c = (cui_vec2){ mid.x + G.land.off.x, mid.y + G.land.off.y };
        e.kind = G.land.space ? ENT_SPACE : ENT_PROJECT;
        e.id = G.land.id;
    } else return;
    if (e.kind == ENT_PROJECT && !(e.p = model_project(e.id))) return;
    dock_entry_tile(ui, &e, &l.t, false, kit_c(kit_pal()->popup_bg));
    float room = roundf(l.d * LIFT_SCALE) + 2 * LIFT_ROOM;
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = fmaxf(0, roundf(c.x - room / 2)), .pad_top = fmaxf(0, roundf(c.y - room / 2)))
        cui_canvas_ex(ui, "dock-lift", CUI_PX(room), CUI_PX(room), paint_lift, &l, sizeof l, &(cui_canvas_opts){ .no_input = true });
}
