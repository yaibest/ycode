/* What is in the Dock, and dragging in it (dock_internal.h; docs/design/product/spaces.md SP3, SP5). One drag at a time,
 * whichever Dock it starts in: a tile of the strip, a project's cell or a space's head of the panel. Each frame's builders
 * say where their parts are (dock_put); the next frame dock_drop (dockdrop.c) says where the dragged one would go, and
 * everything is built as if it had been let go there (the others glide aside); let go, it stays so until the core's word
 * is the same, a second at most. */
#include "ui/views/dock_internal.h"
#include "proto/link.h"
#include <math.h>
#include <string.h>

#define DRAG_AFTER 4.0f       /* a press moved this far is a drag */
#define PEND_S 1.0            /* what was dropped is shown so this long without the core's word, then as the core has it */
#define LAND_DONE 0.5f        /* points: a let-go one closer than this to its place is in it */
#define LAND_FRAMES 8         /* a place not laid out after so many frames is not to be seen: it is there */
#define LIFT_SCALE 1.08f      /* the dragged tile, lifted */
#define LIFT_ROOM 20.0f       /* round it, for its shadow */

#define PUTS (UI_DOCK_PROJECTS + 2 * (YC_SPACES_MAX + 1) + 2)
typedef struct { drop_tile t[PUTS]; int n; cui_rect area; bool vertical, panel; } places;

static struct {
    uint64_t frame;
    places now, was;                   /* this frame's as they are built, the last one's */
    bool held, dragging, dropped, spent;   /* spent: Esc ended a drag, the button still down: letting it go is no click */
    bool space;                        /* a space, by its head */
    int64_t id;
    cui_vec2 press, grab, at;          /* grab: the pointer from its middle as it was pressed; at: its middle now */
    float w, h;                        /* its size then */
    bool panel;                        /* from the panel: drawn as a card, its name in it */
    drop_out to;
    /* as if it were let go (while dragged), or let go and not yet the core's. into: DROP_NO_SPACE in the strip */
    struct { bool on, space, hidden; int64_t id, into, before; double since; } v;
    struct { bool on, space; int64_t id; cui_vec2 from, off; float off0; int frames; } land;
    int drags;
    ui_space_sum sums[YC_SPACES_MAX + 1], every, groups;
} G;

static bool docked(const ui_project *p) { return ui_project_plain(p); }

/* ---- what is in it ---- */

bool dock_panel(void) { return ui_spaces_on() && ui_pref(PREF_DOCK_SPACES); }

const ui_space_sum *dock_sums(void) { return G.sums; }
const ui_space_sum *dock_every(ui_space_sum *groups) { if (groups) *groups = G.groups; return &G.every; }

static int listed(int64_t space, const ui_project **out, int cap) {   /* a space's projects; DROP_NO_SPACE: every one */
    const ui_project *m = G.v.on && !G.v.space ? model_project(G.v.id) : NULL;
    bool put = !(m && G.v.into == space && !G.v.hidden);   /* (nothing to put in) */
    int n = 0;
    for (int i = 0; i < M.nprojects && n < cap; i++) {
        const ui_project *p = &M.projects[i];
        if (!docked(p) || p == m || (space != DROP_NO_SPACE && ui_space_of(p) != space)) continue;
        if (!put && p->id == G.v.before) { out[n++] = m; put = true; if (n == cap) break; }
        out[n++] = p;
    }
    if (!put && n < cap) out[n++] = m;
    return n;
}

int dock_projects(int64_t space, const ui_project **out, int cap) { return listed(space, out, cap); }
int dock_strip(const ui_project **out, int cap) { return listed(DROP_NO_SPACE, out, cap); }

int dock_spaces(int64_t *out) {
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

/* ---- where things are ---- */

void dock_put(int kind, int64_t id, int64_t space, cui_rect r) { if (G.now.n < PUTS && r.w > 0) G.now.t[G.now.n++] = (drop_tile){ kind, id, space, r }; }
void dock_put_area(cui_rect r, bool vertical, bool panel) { G.now.area = r; G.now.vertical = vertical; G.now.panel = panel; }

static bool put_of(const places *p, bool space, int64_t id, cui_rect *r) {   /* where it is */
    for (int i = 0; i < p->n; i++) {
        const drop_tile *t = &p->t[i];
        if (t->id != id || (space ? t->kind != DT_HEAD : t->kind != DT_PROJECT && t->kind != DT_CELL)) continue;
        *r = t->r;
        return true;
    }
    return false;
}

bool dock_held(void) { return G.held; }
bool dock_dragging(void) { return G.dragging; }
bool dock_drag_is(bool space, int64_t id) { return G.dragging && G.space == space && G.id == id; }
bool dock_dropped(void) { return G.dropped; }
bool dock_gap(bool space, int64_t id) { return dock_drag_is(space, id) || (G.land.on && G.land.space == space && G.land.id == id); }
bool dock_over(int kind, int64_t space) { return G.dragging && !G.space && G.to.kind == kind && G.to.space == space; }
int64_t dock_dragged(bool space) { return G.dragging && G.space == space ? G.id : 0; }
cui_rect ui_dock_test_tile(int kind, int64_t id) {   /* self test: a tile (DT_*) as laid out last frame, w 0 none */
    for (int i = 0; i < G.was.n; i++) if (G.was.t[i].kind == kind && G.was.t[i].id == id) return G.was.t[i].r;
    return (cui_rect){ 0 };
}
bool ui_dock_test_dragging(void) { return G.dragging; }
int dock_test_drags(void) { int n = G.drags; G.drags = 0; return n; }

void dock_press(cui_ctx *ui, bool space, int64_t id, cui_rect r) {
    if (G.held || r.w <= 0 || !cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) return;   /* (a canvas is "pressed" as long as the button is down: after Esc it would be held again) */
    cui_vec2 m = cui_mouse_pos(ui);
    G.held = true; G.dragging = false;
    G.space = space; G.id = id;
    G.press = m;
    G.grab = (cui_vec2){ m.x - (r.x + r.w / 2), m.y - (r.y + r.h / 2) };
    G.w = r.w; G.h = r.h;
    G.panel = G.was.panel || G.now.panel;
    G.to = (drop_out){ 0 };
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
    if (G.v.into != DROP_NO_SPACE && ui_space_of(p) != G.v.into) return false;
    for (int i = (int)(p - M.projects) + 1; i < M.nprojects; i++)
        if (docked(&M.projects[i]) && (G.v.into == DROP_NO_SPACE || ui_space_of(&M.projects[i]) == G.v.into)) return M.projects[i].id == G.v.before;
    return !G.v.before;
}

static void let_go(cui_ctx *ui) {
    const ui_project *p = G.space ? NULL : model_project(G.id);
    int64_t was = ui_space_of(p);
    bool lands = true;
    switch (G.to.kind) {
    case DROP_ORDER: case DROP_KEEP: case DROP_SPACES:
        if (!G.v.on || settled()) break;
        if (G.space) ui_space_move(G.id, G.v.before);
        else if (G.v.into != DROP_NO_SPACE && G.v.into != was) ui_project_to_space(G.id, G.v.into, G.v.before);
        else {
            yc_msg *mv = yc_msg_new(CMD_PROJECT_MOVE);
            mv->project = G.id;
            mv->ver = (uint64_t)G.v.before;
            yc_core_send(mv);
        }
        G.drags++;
        break;
    case DROP_NEW: {
        char name[YCS_NAME_CAP];
        ui_space_name_new(&G.id, 1, name);
        ui_space_new(name, &G.id, 1, 0, UI_SPACE_NAME);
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
    G.now.n = 0; G.now.area = (cui_rect){ 0 }; G.now.panel = false;
    G.dropped = G.spent;
    if (G.spent && !cui_mouse_down(ui, CUI_MOUSE_LEFT)) G.spent = false;
    double now = cui_time(ui);
    ui_space_sums(G.sums);
    ui_every_sum(&G.every, &G.groups);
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
        G.dropped = G.spent = true;
        return;
    }
    if (G.dragging) {
        drop_in in = { .t = G.was.t, .n = G.was.n, .panel = G.was.panel, .vertical = G.was.vertical, .dock = G.was.area, .space = G.space, .id = G.id,
                       .x = G.was.panel ? m.x : G.at.x, .y = G.was.panel ? m.y : G.at.y };
        G.to = dock_drop(&in);
        if (G.to.kind == DROP_ORDER || G.to.kind == DROP_SPACES) shown_as(G.to.space, G.to.before);
        else if (G.to.kind == DROP_NONE || G.to.kind == DROP_NEW) G.v.on = false;
        cui_set_cursor(ui, CUI_CURSOR_MOVE);
    }
    if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
        G.dropped = G.dragging;
        if (G.dragging) let_go(ui);
        G.held = G.dragging = false;
    }
}

/* ---- what is dragged, lifted: over the Dock, the window's last layer ---- */

typedef struct { kit_tile t; char name[160]; float w, h, k; bool card, icon; } lift_paint;   /* k: 1 lifted, to 0 set down in its place */
static void paint_lift(cui_ctx *ui, cui_rect r, void *user) {
    const lift_paint *l = user;
    const kit_palette *p = kit_pal();
    float scale = l->card ? 1 : 1 + (LIFT_SCALE - 1) * l->k, w = l->w * scale, h = l->h * scale;
    cui_rect box = { r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w, h };
    float round = l->card ? 8 : h * 0.28f;
    cui_draw_shadow(ui, box, CUI_CORNERS(round), 12, 1, (cui_vec2){ 0, 5 * l->k }, (cui_color){ 0, 0, 0, (uint8_t)((p->dark ? 160 : 90) * l->k) });
    kit_tile t = l->t;
    t.dx = t.dy = 0; t.gap = false; t.press = 0; t.hovered = false; t.bar = false; t.active = false;
    if (!l->card) { kit_tile_paint(ui, &t, box); return; }
    cui_draw_rect_border(ui, box, CUI_CORNERS(round), kit_c(p->popup_bg), kit_over(p->popup_bg, p->popup_border), 1);
    float x = box.x + 10;
    if (l->icon) {
        float d = fminf(24, box.h - 8);
        t.parts = 0;
        kit_tile_paint(ui, &t, (cui_rect){ box.x + 6, roundf(box.y + (box.h - d) / 2), d, d });
        x = box.x + 6 + d + 8;
    }
    char fit[180];
    if (box.x + box.w - 8 - x < 8) return;   /* (out of a folded row: the icon alone) */
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, l->name, box.x + box.w - 8 - x, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, box.y, box.h) }, kit_c(p->text), fit, -1);
}

void ui_dock_lift(cui_ctx *ui) {
    dock_frame(ui);
    lift_paint l;
    memset(&l, 0, sizeof l);
    l.k = 1;
    cui_vec2 c = G.at;
    bool space = G.space;
    int64_t id = G.id;
    if (G.dragging) { l.w = G.w; l.h = G.h; }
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
        l.w = tr.w; l.h = tr.h;
        c = (cui_vec2){ mid.x + G.land.off.x, mid.y + G.land.off.y };
        space = G.land.space;
        id = G.land.id;
    } else return;
    const ui_project *p = space ? NULL : model_project(id);
    const ui_space *s = space ? ui_space_get(id) : NULL;
    if (!p && !s) return;
    l.card = G.panel; l.icon = p != NULL;
    if (p) dock_tile(ui, p, &l.t, false, kit_c(kit_pal()->popup_bg));
    yb_snprintf(l.name, sizeof l.name, "%s", s ? s->name : p->name ? p->name : "");
    float rw = roundf(l.w * LIFT_SCALE) + 2 * LIFT_ROOM, rh = roundf(l.h * LIFT_SCALE) + 2 * LIFT_ROOM;
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = fmaxf(0, roundf(c.x - rw / 2)), .pad_top = fmaxf(0, roundf(c.y - rh / 2)))
        cui_canvas_ex(ui, "dock-lift", CUI_PX(rw), CUI_PX(rh), paint_lift, &l, sizeof l, &(cui_canvas_opts){ .no_input = true });
}
