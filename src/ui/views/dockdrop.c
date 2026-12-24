/* Where something dragged over the Dock goes (dockdrop.h). */
#include "ui/views/dockdrop.h"
#include <math.h>

static bool inside(cui_rect r, float x, float y) { return r.w > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static bool among(const drop_tile *t, int kind, int64_t space) { return t->kind == kind && (kind != DT_CELL || t->space == space); }

/* the next one after i in the same place (not the dragged one), 0 none */
static int64_t next_of(const drop_in *in, int i) {
    const drop_tile *t = &in->t[i];
    for (int k = i + 1; k < in->n; k++) if (among(&in->t[k], t->kind, t->space) && in->t[k].id != in->id) return in->t[k].id;
    return 0;
}

/* taking i's place: the others between shift towards the place it leaves (from elsewhere: before i) */
static int64_t slot_before(const drop_in *in, int i) {
    for (int k = 0; k < i; k++) if (among(&in->t[k], in->t[i].kind, in->t[i].space) && in->t[k].id == in->id) return next_of(in, i);
    return in->t[i].id;
}

static drop_out strip(const drop_in *in) {   /* the nearest tile along it (the gaps between are the nearest's) */
    int hit = -1;
    float best = 0;
    for (int i = 0; i < in->n; i++) {
        const drop_tile *t = &in->t[i];
        if (t->kind != DT_PROJECT) continue;
        float d = in->vertical ? fabsf(in->y - (t->r.y + t->r.h / 2)) - t->r.h / 2 : fabsf(in->x - (t->r.x + t->r.w / 2)) - t->r.w / 2;
        if (hit < 0 || d < best) { hit = i; best = d; }
    }
    if (hit < 0 || in->t[hit].id == in->id) return (drop_out){ DROP_KEEP, 0, 0 };
    return (drop_out){ DROP_ORDER, DROP_NO_SPACE, slot_before(in, hit) };
}

/* a space among the spaces' rows: past another's middle, so two rows of unequal height do not change places for ever.
 * The projects in none stay last */
static drop_out rows(const drop_in *in, int row) {
    drop_out keep = { DROP_KEEP, 0, 0 };
    if (row < 0 || !in->t[row].id || in->t[row].id == in->id) return keep;
    int own = -1;
    for (int i = 0; i < in->n; i++) if (in->t[i].kind == DT_ROW && in->t[i].id == in->id) own = i;
    float mid = in->t[row].r.y + in->t[row].r.h / 2;
    if (own >= 0 && (own < row ? in->y <= mid : in->y >= mid)) return keep;
    return (drop_out){ DROP_SPACES, 0, slot_before(in, row) };
}

drop_out dock_drop(const drop_in *in) {
    if (!inside(in->dock, in->x, in->y)) return (drop_out){ DROP_NONE, 0, 0 };
    if (!in->panel) return strip(in);
    int row = -1, cell = -1;
    for (int i = 0; i < in->n; i++) {
        const drop_tile *t = &in->t[i];
        if (!inside(t->r, in->x, in->y)) continue;
        if (t->kind == DT_NEW && !in->space) return (drop_out){ DROP_NEW, 0, 0 };
        if (t->kind == DT_ROW) row = i;
        if (t->kind == DT_CELL) cell = i;
    }
    if (in->space) return rows(in, row);
    if (row < 0) return (drop_out){ DROP_KEEP, 0, 0 };   /* (its edges, its foot) */
    int64_t space = in->t[row].id;
    if (cell >= 0 && in->t[cell].space == space) {
        if (in->t[cell].id == in->id) return (drop_out){ DROP_KEEP, 0, 0 };
        return (drop_out){ DROP_ORDER, space, slot_before(in, cell) };
    }
    for (int i = 0; i < in->n; i++) if (in->t[i].kind == DT_CELL && in->t[i].id == in->id && in->t[i].space == space) return (drop_out){ DROP_KEEP, 0, 0 };
    return (drop_out){ DROP_ORDER, space, 0 };   /* its head, the empty part of it: last */
}
