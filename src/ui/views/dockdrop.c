/* Where a dragged tile goes (dockdrop.h). */
#include "ui/views/dockdrop.h"
#include <math.h>

static bool inside(cui_rect r, float x, float y) { return r.w > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

/* an id of what it rests on, of its kind: a project and a space of one number are two */
static int64_t on_of(const drop_tile *t) { return t->id * 4 + (t->kind == DT_SPACE ? 1 : t->kind == DT_SWITCH ? 2 : 0) + 4; }

static bool of_dock(int kind) { return kind != DT_CELL; }

/* the next project after i in the same place (not the dragged one), 0 none */
static int64_t next_of(const drop_in *in, int i, int kind) {
    for (int k = i + 1; k < in->n; k++) if (in->t[k].kind == kind && in->t[k].id != in->id) return in->t[k].id;
    return 0;
}

static int place_of(const drop_in *in, int kind) {   /* the dragged one's own place among them, -1 it is not there */
    for (int i = 0; i < in->n; i++) if (in->t[i].kind == kind && in->t[i].id == in->id) return i;
    return -1;
}

/* taking i's place: the others between shift towards the place it leaves (from elsewhere: before i) */
static int64_t slot_before(const drop_in *in, int i, int kind) {
    int from = place_of(in, kind);
    return from >= 0 && from < i ? next_of(in, i, kind) : in->t[i].id;
}

drop_out dock_drop(const drop_in *in) {
    drop_out o = { DROP_NONE, 0, 0, 0, 0 };
    bool grid = !in->space && inside(in->grid, in->x, in->y), dock = !grid && inside(in->dock, in->x, in->y);
    /* the tile it is on: in the grid its cell; in the Dock the nearest along it (the gaps between are the nearest's) */
    int hit = -1;
    float best = 0;
    for (int i = 0; i < in->n; i++) {
        const drop_tile *t = &in->t[i];
        if (t->kind == DT_CELL ? !grid : grid) {
            if (!(grid && of_dock(t->kind) && inside(t->r, in->x, in->y) && t->kind == DT_SPACE)) continue;   /* (the list's rows lie in the grid's rectangle) */
        }
        if (inside(t->r, in->x, in->y)) { hit = i; break; }
        if (!dock || !of_dock(t->kind)) continue;
        float mid = in->vertical ? t->r.y + t->r.h / 2 : t->r.x + t->r.w / 2, len = in->vertical ? t->r.h : t->r.w;
        float d = fabsf((in->vertical ? in->y : in->x) - mid) - len / 2;
        if (hit < 0 || d < best) { hit = i; best = d; }
    }
    bool direct = hit >= 0 && inside(in->t[hit].r, in->x, in->y);
    if (in->space) {   /* a space's tile: among the spaces only */
        if (!dock) return o;
        o.kind = DROP_KEEP;
        if (hit < 0 || in->t[hit].kind != DT_SPACE || in->t[hit].id == in->id) return o;
        o.kind = DROP_SPACES;
        o.before = slot_before(in, hit, DT_SPACE);
        return o;
    }
    if (grid) {
        if (hit < 0) {   /* past the last cell, its title */
            if (!in->grid_space) return o;
            o.kind = place_of(in, DT_CELL) >= 0 ? DROP_KEEP : DROP_ORDER;
            o.space = in->grid_space;
            return o;
        }
        const drop_tile *t = &in->t[hit];
        if (t->kind == DT_SPACE) { o.kind = DROP_INTO; o.space = t->id; o.on = on_of(t); return o; }   /* a row of the list */
        if (t->id == in->id) { o.kind = DROP_KEEP; return o; }
        o.kind = DROP_ORDER;
        o.space = in->grid_space;
        o.before = slot_before(in, hit, DT_CELL);
        return o;
    }
    if (!dock) return o;
    if (hit < 0) { o.kind = DROP_ORDER; o.space = in->dock_space; return o; }   /* (an empty Dock) */
    const drop_tile *t = &in->t[hit];
    float at = in->vertical ? in->y - t->r.y : in->x - t->r.x, len = in->vertical ? t->r.h : t->r.w, k = len > 0 ? at / len : 0;
    bool rested = in->rest_on == on_of(t) && in->rested >= DROP_DWELL;
    if (t->kind == DT_SPACE || t->kind == DT_SWITCH) {
        if (!direct) {   /* past the last of them: among the projects in none, first; between two: nothing takes it */
            bool last = true;
            for (int i = hit + 1; i < in->n; i++) last &= in->t[i].kind != DT_SPACE;
            if (last && k > 1) { o.kind = DROP_ORDER; o.space = in->dock_space; o.before = next_of(in, hit, DT_PROJECT); }
            return o;
        }
        o.on = on_of(t);
        if (t->kind == DT_SWITCH) { o.kind = rested ? DROP_LIST : DROP_NONE; return o; }
        o.kind = rested ? DROP_OPEN : DROP_INTO;
        o.space = t->id;
        return o;
    }
    if (t->id == in->id) { o.kind = DROP_KEEP; return o; }
    o.kind = DROP_ORDER;
    o.space = in->dock_space;
    if (!in->merge) o.before = slot_before(in, hit, DT_PROJECT);
    else if (k < DROP_EDGE) o.before = t->id;
    else if (k > 1 - DROP_EDGE) o.before = next_of(in, hit, DT_PROJECT);
    else {
        o.on = on_of(t);
        o.over = t->id;
        o.before = slot_before(in, hit, DT_PROJECT);
        o.kind = rested ? DROP_MERGE : DROP_WAIT;
    }
    return o;
}
