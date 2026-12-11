/* tilefx.h: a tile's state and one-shot animations, pure. */
#include "ui/kit/tilefx.h"
#include <math.h>
#include <string.h>

int tile_state(int running, int waiting, int review, int error, int unseen) {
    return tile_top(tile_parts(running, waiting, review, error, unseen));
}

unsigned tile_parts(int running, int waiting, int review, int error, int unseen) {
    unsigned b = running > 0 ? TILE_BIT(TILE_RUNNING) : 0;
    if (waiting > 0) b |= TILE_BIT(TILE_WAITING);   /* the top corner: one of them */
    else if (error > 0) b |= TILE_BIT(TILE_ERROR);
    if (review > 0) b |= TILE_BIT(TILE_REVIEW);     /* the bottom corner: one of them */
    else if (unseen > 0) b |= TILE_BIT(TILE_UNSEEN);
    return b;
}

int tile_top(unsigned parts) {
    for (int st = TILE_WAITING; st > TILE_IDLE; st--) if (parts & TILE_BIT(st)) return st;
    return TILE_IDLE;
}

double tile_fx_length(int fx) {
    switch (fx) {
    case TILE_FX_SHAKE: return TILE_FX_SHAKE_S;
    case TILE_FX_POP: return TILE_FX_POP_S;
    case TILE_FX_RIPPLE: return TILE_FX_RIPPLE_S;
    case TILE_FX_RING_IN: return TILE_FX_RING_IN_S;
    default: return 0;
    }
}

static int entry_fx(int state) {
    switch (state) {
    case TILE_WAITING: return TILE_FX_NONE;   /* (12-11: its badge appears, no bouncing) */
    case TILE_ERROR: return TILE_FX_SHAKE;
    case TILE_REVIEW: return TILE_FX_POP;
    case TILE_UNSEEN: return TILE_FX_RIPPLE;
    case TILE_RUNNING: return TILE_FX_RING_IN;
    default: return TILE_FX_NONE;
    }
}

static tile_mem *find(tile_book *b, int64_t key) {
    for (int i = 0; i < b->n; i++) if (b->m[i].key == key) return &b->m[i];
    return NULL;
}

int tile_note(tile_book *b, int64_t key, unsigned parts, double now) {
    tile_mem *m = find(b, key);
    if (!m) {   /* first seen: what it is at now is not news */
        if (b->n == TILE_KEYS) return TILE_FX_NONE;
        m = &b->m[b->n++];
        memset(m, 0, sizeof *m);
        m->key = key;
        m->parts = parts;
        m->changed = now;
        return TILE_FX_NONE;
    }
    if (m->parts == parts) return TILE_FX_NONE;
    bool quiet = now - m->changed < TILE_QUIET_S;
    unsigned came = parts & ~m->parts;   /* (a part going plays nothing: it shrinks or fades on its own) */
    m->parts = parts;
    m->changed = now;
    int fx = TILE_FX_NONE;   /* the most pressing of those coming on that plays something (waiting plays nothing) */
    for (int st = TILE_WAITING; !quiet && st > TILE_IDLE && !fx; st--) if (came & TILE_BIT(st)) fx = entry_fx(st);
    if (fx) { m->fx = fx; m->fx_at = now; }
    return fx;
}

int tile_fx_now(tile_book *b, int64_t key, double now, float *t) {
    tile_mem *m = find(b, key);
    if (t) *t = 0;
    if (!m || !m->fx) return TILE_FX_NONE;
    double len = tile_fx_length(m->fx), e = now - m->fx_at;
    if (e >= len || e < 0) { m->fx = TILE_FX_NONE; return TILE_FX_NONE; }
    if (t) *t = (float)(e / len);
    return m->fx;
}

void tile_forget(tile_book *b, int64_t key) {
    tile_mem *m = find(b, key);
    if (!m) return;
    *m = b->m[--b->n];
}

float tile_beam_along(double t, double lap, float per) {
    if (lap <= 0 || per <= 0) return 0;
    double f = fmod(t / lap, 1.0);
    if (f < 0) f += 1;
    return (float)f * per;
}
