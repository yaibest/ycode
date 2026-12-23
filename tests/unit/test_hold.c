/* A slow remote client's events, merged (proto/hold.c): it gets the latest, the order that matters kept. */
#include "unit.h"
#include "proto/hold.h"
#include "base/util.h"
#include <string.h>

static yc_msg *ev(int kind, int64_t thread, int seq, const char *s1) {
    yc_msg *m = yc_msg_new(kind);
    m->thread = thread;
    m->seq = seq;
    m->s1 = s1 ? yb_strdup(s1) : NULL;
    return m;
}

static yc_msg *res(int rk, int64_t id, int how, uint64_t ver, const char *data) {
    yc_msg *m = yc_msg_new(EV_RES);
    m->i1 = rk;
    m->thread = id;
    m->i3 = how;
    m->ver = ver;
    m->blob = yb_strdup(data);
    m->nblob = strlen(data);
    return m;
}

void test_hold(void) {
    yc_hold h = { 0 };
    /* a thread made, its item streamed, its title changed: the thread first (where it was), the item's text joined */
    CHECK(yc_hold_push(&h, ev(EV_THREAD, 7, 0, "first")));
    CHECK(yc_hold_push(&h, ev(EV_ITEM, 7, 3, "he")));
    for (int i = 0; i < 100; i++) { yc_msg *a = ev(EV_APPEND, 7, 3, "y"); a->ver = 10 + (uint64_t)i; CHECK(yc_hold_push(&h, a)); }
    CHECK(yc_hold_push(&h, ev(EV_THREAD, 7, 0, "renamed")));
    CHECK(h.count == 2);
    yc_msg *m = yc_hold_take(&h);
    CHECK(m && m->kind == EV_THREAD && !strcmp(m->s1, "renamed"));
    yc_msg_free(m);
    m = yc_hold_take(&h);
    CHECK(m && m->kind == EV_ITEM && strlen(m->s1) == 102 && m->ver == 109);
    yc_msg_free(m);
    CHECK(!yc_hold_take(&h) && h.bytes == 0);

    /* the item whole again supersedes its held steps, but not past a truncation of its thread */
    CHECK(yc_hold_push(&h, ev(EV_APPEND, 1, 2, "a")));
    CHECK(yc_hold_push(&h, ev(EV_TRUNCATE, 1, 2, NULL)));
    CHECK(yc_hold_push(&h, ev(EV_APPEND, 1, 2, "b")));   /* (after the truncation: not onto the one before it) */
    CHECK(yc_hold_push(&h, ev(EV_ITEM, 1, 2, "whole")));
    CHECK(h.count == 3);
    m = yc_hold_take(&h); CHECK(m->kind == EV_APPEND && !strcmp(m->s1, "a")); yc_msg_free(m);
    m = yc_hold_take(&h); CHECK(m->kind == EV_TRUNCATE); yc_msg_free(m);
    m = yc_hold_take(&h); CHECK(m->kind == EV_ITEM && !strcmp(m->s1, "whole")); yc_msg_free(m);

    /* a resource: deltas chain on; a snapshot drops what was held for its key, not another key's */
    CHECK(yc_hold_push(&h, res(RK_DIR, 1, RES_SNAP, 1, "a")));
    CHECK(yc_hold_push(&h, res(RK_DIR, 1, RES_DELTA, 2, "b")));
    CHECK(yc_hold_push(&h, res(RK_DIR, 2, RES_SNAP, 1, "other")));
    CHECK(yc_hold_push(&h, res(RK_DIR, 1, RES_SNAP, 3, "c")));
    CHECK(h.count == 2);
    m = yc_hold_take(&h); CHECK(m->thread == 2); yc_msg_free(m);
    m = yc_hold_take(&h); CHECK(m->thread == 1 && m->ver == 3); yc_msg_free(m);

    /* batch 23: the newest list of spaces alone */
    CHECK(yc_hold_push(&h, ev(EV_SPACES, 0, 0, NULL)) && yc_hold_push(&h, ev(EV_SPACES, 0, 0, "new")) && h.count == 1);
    m = yc_hold_take(&h); CHECK(m->kind == EV_SPACES && m->s1 && !strcmp(m->s1, "new")); yc_msg_free(m);

    /* a toast is not merged; past the budget the hold says so */
    CHECK(yc_hold_push(&h, ev(EV_TOAST, 0, 0, "x")) && yc_hold_push(&h, ev(EV_TOAST, 0, 0, "x")) && h.count == 2);
    yc_msg *big = yc_msg_new(EV_TOAST);
    big->blob = malloc(YC_HOLD_MAX + 1);
    memset(big->blob, 'x', YC_HOLD_MAX);
    big->blob[YC_HOLD_MAX] = 0;
    big->nblob = YC_HOLD_MAX;
    CHECK(!yc_hold_push(&h, big));
    CHECK(h.merged > 100);
    yc_hold_free(&h);
    CHECK(h.count == 0 && !h.head);
}
