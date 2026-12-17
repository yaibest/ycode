/* The UI's resource registry (ui/res.h), driven by hand: frames, the time, the core's answers. */
#include "unit.h"
#include "base/util.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static yc_msg *sent[64];
static int nsent;

static void capture(yc_msg *m) { if (nsent < 64) sent[nsent++] = m; else yc_msg_free(m); }

static void clear_sent(void) {
    for (int i = 0; i < nsent; i++) yc_msg_free(sent[i]);
    nsent = 0;
}

static int decoded, changed;
static void *decode(const ui_res *r) { decoded++; return yc_strdup(r->blob); }
static void changed_fn(const ui_res *r) { (void)r; changed++; }

static void answer_on(yc_rkey k, int op, uint64_t base, uint64_t ver, const char *data) {
    yc_msg *m = yc_msg_new(EV_RES);
    yc_msg_set_key(m, k);
    m->i3 = op;
    m->ver = ver;
    m->base = base;
    if (data) { m->blob = yc_strdup(data); m->nblob = strlen(data); }
    ui_res_apply(m);
    yc_msg_free(m);
}

static void answer(yc_rkey k, int op, uint64_t ver, const char *data) { answer_on(k, op, 0, ver, data); }

/* a streamed kind's data: the lengths it was given, the bytes appended */
static size_t appended_from[8];
static int nappended;
static void append_fn(const ui_res *r, void *data, size_t from) { (void)r; (void)data; if (nappended < 8) appended_from[nappended++] = from; }

/* one frame built at `now` that uses k (or not) */
static double frame(double now, yc_rkey k, int prio, bool use) {
    ui_res_frame_begin();
    if (use) ui_res_use(k, prio);
    return ui_res_frame_end(now);
}

void test_res(void) {
    ui_res_test_reset();
    ui_res_hooks(capture);
    ui_res_kind_set(RK_BRANCHES, &(ui_res_kind){ .decode = decode, .free_data = free, .changed = changed_fn });
    yc_rkey k = ui_rkey(RK_BRANCHES, 3);

    /* first use: subscribed at the frame's end, loading */
    ui_res_frame_begin();
    const ui_res *r = ui_res_use(k, YC_PRIO_BACKGROUND);
    ui_res_use(k, YC_PRIO_VISIBLE);   /* used twice in a frame: the better priority */
    ui_res_frame_end(10.0);
    CHECK(nsent == 1 && sent[0]->kind == CMD_SUB && sent[0]->i1 == RK_BRANCHES && sent[0]->thread == 3 && sent[0]->i3 == YC_PRIO_VISIBLE && sent[0]->ver == 0);
    CHECK(r->state == RS_LOADING && r->loading_since == 10.0);
    clear_sent();

    /* the data: ready, decoded once; an older version late changes nothing */
    CHECK(r->asked_at > 0);   /* V3: timed from the ask */
    answer(k, RES_SNAP, 2, "l\tmain\t*\n");
    CHECK(r->state == RS_READY && r->ver == 2 && decoded == 1 && changed == 1 && r->data && !strcmp(r->data, "l\tmain\t*\n"));
    { ui_res_stats s0; ui_res_get_stats(&s0); CHECK(s0.first.count == 1 && s0.refresh.count == 0 && r->asked_at == 0); }   /* nothing was shown: a first look */
    answer(k, RES_SNAP, 1, "old");
    CHECK(r->ver == 2 && decoded == 1);

    /* a new priority is told; the same one is not told again */
    frame(10.1, k, YC_PRIO_BACKGROUND, true);
    CHECK(nsent == 1 && sent[0]->kind == CMD_SUB && sent[0]->i3 == YC_PRIO_BACKGROUND && r->asked_at == 0);   /* (a priority asks for nothing) */
    clear_sent();
    frame(10.2, k, YC_PRIO_BACKGROUND, true);
    CHECK(nsent == 0);

    /* unused: kept for UI_RES_GRACE of built frames, then let go */
    double due = frame(11.0, k, 0, false);
    CHECK(nsent == 0 && due > 1.9 && due <= UI_RES_GRACE);
    frame(12.5, k, 0, false);
    CHECK(nsent == 0);
    frame(13.1, k, 0, false);
    CHECK(nsent == 1 && sent[0]->kind == CMD_UNSUB && r->state == RS_READY);   /* the copy stays */
    clear_sent();

    /* used again: subscribed with the version held; RES_SAME makes it current, nothing decoded again */
    frame(20.0, k, YC_PRIO_VISIBLE, true);
    CHECK(nsent == 1 && sent[0]->kind == CMD_SUB && sent[0]->ver == 2 && r->refreshing);
    clear_sent();
    answer(k, RES_SAME, 2, NULL);
    CHECK(r->state == RS_READY && !r->refreshing && decoded == 1);

    /* an idle window builds no frames: the grace starts with the first frame built without the key */
    frame(20.1, k, YC_PRIO_VISIBLE, true);
    due = frame(100.0, k, 0, false);   /* 80 s idle, then a frame that does not use it */
    CHECK(nsent == 0 && due > 1.9);
    frame(100.5, k, YC_PRIO_VISIBLE, true);   /* back in time: never let go */
    CHECK(nsent == 0);

    /* asked again (the files behind it changed): RES_FRESH with the version held */
    ui_res_refresh(k);
    CHECK(nsent == 1 && (sent[0]->i3 & RES_FRESH) && sent[0]->ver == 2 && r->refreshing);
    clear_sent();
    answer(k, RES_SNAP, 3, "l\tdev\t*\n");
    CHECK(r->ver == 3 && decoded == 2 && !r->refreshing && !strcmp(r->data, "l\tdev\t*\n"));

    /* an error keeps what was there; gone drops it */
    answer(k, RES_ERROR, 3, "git failed");
    CHECK(r->state == RS_ERROR && r->error && !strcmp(r->error, "git failed") && r->blob && r->ver == 3);
    answer(k, RES_GONE, 0, NULL);
    CHECK(r->state == RS_IDLE && !r->blob && !r->data && r->ver == 0);

    /* a SAME for a version not held here (the copy went): asked again from nothing */
    yc_rkey k2 = ui_rkey(RK_BRANCHES, 9);
    frame(20.05, k2, YC_PRIO_VISIBLE, true);
    clear_sent();
    answer(k2, RES_SAME, 4, NULL);
    CHECK(nsent == 1 && sent[0]->kind == CMD_SUB && (sent[0]->i3 & RES_FRESH) && sent[0]->ver == 0);
    clear_sent();
    answer(k2, RES_SNAP, 4, "l\tx\t*\n");
    CHECK(ui_res_peek(k2)->state == RS_READY && ui_res_peek(k2)->ver == 4);

    /* let go of keys over the cache's bytes: the oldest go */
    ui_res_test_reset();
    ui_res_hooks(capture);
    char *big = malloc(UI_RES_CACHE_BYTES / 3 + 1);
    memset(big, 'x', UI_RES_CACHE_BYTES / 3);
    big[UI_RES_CACHE_BYTES / 3] = 0;
    double t = 200;
    for (int i = 1; i <= 5; i++) {
        yc_rkey ki = ui_rkey(RK_REPOS, i);
        frame(t, ki, YC_PRIO_VISIBLE, true);
        answer(ki, RES_SNAP, 1, big);
        t += 0.1;
        frame(t, ki, 0, false);
        t += UI_RES_GRACE + 0.1;
        frame(t, ki, 0, false);   /* let go */
    }
    ui_res_stats st;
    ui_res_get_stats(&st);
    CHECK(st.cached_bytes <= UI_RES_CACHE_BYTES && !ui_res_peek(ui_rkey(RK_REPOS, 1)) && ui_res_peek(ui_rkey(RK_REPOS, 5)));
    free(big);
    clear_sent();
    ui_res_test_reset();

    /* a streamed kind: a snapshot, then deltas on it; one that does not follow asks again from nothing */
    ui_res_hooks(capture);
    ui_res_kind_set(RK_SEARCH, &(ui_res_kind){ .decode = decode, .free_data = free, .append = append_fn });
    yc_rkey ks = { RK_SEARCH, 7, 1, "\x1f\x1f\x1fneedle" };
    frame(300, ks, YC_PRIO_VISIBLE, true);
    clear_sent();
    const ui_res *rs = ui_res_peek(ks);
    answer(ks, RES_SNAP, 5, "a\t1\t0\t1\t0\tx\n");
    answer_on(ks, RES_DELTA, 5, 6, "b\t2\t0\t1\t0\ty\n");
    answer_on(ks, RES_DELTA, 6, 7, "\tdone\n");
    CHECK(rs->ver == 7 && nappended == 2 && appended_from[0] == 12 && appended_from[1] == 24 && rs->n == 30 && !strncmp(rs->blob + 12, "b\t2", 3));
    ui_res_stats st2;
    ui_res_get_stats(&st2);
    CHECK(st2.deltas == 2 && st2.resyncs == 0 && nsent == 0);
    answer_on(ks, RES_DELTA, 9, 10, "lost\n");   /* a gap: not applied, asked again */
    ui_res_get_stats(&st2);
    CHECK(rs->ver == 7 && rs->n == 30 && st2.resyncs == 1 && nsent == 1 && sent[0]->kind == CMD_SUB && (sent[0]->i3 & RES_FRESH) && sent[0]->ver == 0);
    clear_sent();

    /* let go of at once (a new query): unsubscribed now, the copy kept; used again it subscribes with its version */
    frame(300.1, ks, YC_PRIO_VISIBLE, true);
    ui_res_let_go(ks);
    CHECK(nsent == 1 && sent[0]->kind == CMD_UNSUB && rs->state == RS_READY);
    clear_sent();
    frame(300.2, ks, 0, false);
    CHECK(nsent == 0);
    /* refreshed while let go of: the next subscription asks for it computed again */
    ui_res_refresh(ks);
    frame(300.3, ks, YC_PRIO_VISIBLE, true);
    CHECK(nsent == 1 && sent[0]->kind == CMD_SUB && (sent[0]->i3 & RES_FRESH) && sent[0]->ver == 7);
    clear_sent();
    frame(300.4, ks, YC_PRIO_VISIBLE, true);
    CHECK(nsent == 0);
    ui_res_test_reset();

    /* a file's text handed over: the copy keeps its version, holds no bytes; the same version again is
     * RES_SAME (nothing to take); refetched, the same version comes whole and is taken in */
    ui_res_hooks(capture);
    ui_res_kind_set(RK_FILE, &(ui_res_kind){ .decode = decode, .free_data = free });
    yc_rkey kf = { RK_FILE, 9, 0, "src/a.c" };
    frame(400, kf, YC_PRIO_VISIBLE, true);
    clear_sent();
    answer(kf, RES_SNAP, 3, "int a;\n");
    size_t tn = 0;
    char *taken = ui_res_take(kf, &tn);
    const ui_res *rf = ui_res_peek(kf);
    CHECK(taken && tn == 7 && !strcmp(taken, "int a;\n") && rf->ver == 3 && rf->taken && !rf->blob && rf->n == 0 && rf->data);
    CHECK(!ui_res_take(kf, &tn));
    free(taken);
    answer(kf, RES_SNAP, 3, "late");   /* the same version, unasked: taken, so it is the data again */
    CHECK(rf->blob && !rf->taken && !strcmp(rf->blob, "late"));
    free(ui_res_take(kf, NULL));
    ui_res_refetch(kf);
    CHECK(nsent == 1 && sent[0]->kind == CMD_SUB && (sent[0]->i3 & RES_FRESH) && sent[0]->ver == 0);
    clear_sent();
    answer(kf, RES_SAME, 3, NULL);
    CHECK(rf->state == RS_READY && rf->taken && !rf->blob);
    answer(kf, RES_SNAP, 2, "older");
    CHECK(!rf->blob);   /* older than what was taken: dropped */
    answer(kf, RES_SNAP, 4, "int b;\n");
    CHECK(rf->ver == 4 && !rf->taken && !strcmp(rf->blob, "int b;\n"));

    /* forgotten: unsubscribed and dropped, a use later starts from nothing */
    ui_res_forget(kf);
    CHECK(nsent == 1 && sent[0]->kind == CMD_UNSUB && !ui_res_peek(kf));
    clear_sent();
    frame(400.1, kf, YC_PRIO_VISIBLE, true);
    CHECK(nsent == 1 && sent[0]->kind == CMD_SUB && sent[0]->ver == 0 && ui_res_peek(kf)->state == RS_LOADING);
    clear_sent();
    ui_res_test_reset();

    /* B3: full, the key let go of longest ago makes room; all in use, an error (not a skeleton forever) */
    ui_res_hooks(capture);
    ui_res_frame_begin();
    for (int i = 0; i < UI_RES_MAX; i++) ui_res_use(ui_rkey(RK_BRANCHES, 1000 + i), YC_PRIO_VISIBLE);
    const ui_res *full = ui_res_use(ui_rkey(RK_BRANCHES, 99999), YC_PRIO_VISIBLE);   /* every one used this frame */
    CHECK(full->state == RS_ERROR && full->error && !ui_res_peek(ui_rkey(RK_BRANCHES, 99999)));
    ui_res_frame_end(500.0);
    clear_sent();
    for (int f = 0; f < 3; f++) { ui_res_frame_begin(); ui_res_frame_end(500.0 + UI_RES_GRACE + 1 + f); clear_sent(); }   /* none used: let go of */
    ui_res_frame_begin();
    const ui_res *room = ui_res_use(ui_rkey(RK_BRANCHES, 99999), YC_PRIO_VISIBLE);
    CHECK(room->state != RS_ERROR && ui_res_peek(ui_rkey(RK_BRANCHES, 99999)) == room);
    ui_res_stats kstat;
    ui_res_get_stats(&kstat);
    CHECK(kstat.keys == UI_RES_MAX && kstat.keys_peak == UI_RES_MAX);
    ui_res_frame_end(600.0);
    clear_sent();
    ui_res_test_reset();
}

/* this computer's kinds (proto/route.h yc_res_home_kind: the update) in a remote environment: asked of the home core,
 * kept across a switch, a remote host's own answer not taken, the home's is (the remote host's update prompt once
 * showed in the window, 2026-12-15) */
static yc_msg *home_sent[16];
static int nhome;
static bool remote_now;
static void capture_home(yc_msg *m) { if (nhome < 16) home_sent[nhome++] = m; else yc_msg_free(m); }
static bool remote_on(void) { return remote_now; }

void test_res_home(void) {
    ui_res_test_reset();
    ui_res_hooks(capture);
    ui_res_home_hook(capture_home, remote_on);
    ui_res_kind_set(RK_UPDATE, &(ui_res_kind){ .decode = decode, .free_data = free });
    ui_res_kind_set(RK_BRANCHES, &(ui_res_kind){ .decode = decode, .free_data = free });
    yc_rkey u = ui_rkey(RK_UPDATE, 0), b = ui_rkey(RK_BRANCHES, 1);
    remote_now = true;
    ui_res_frame_begin();
    const ui_res *ru = ui_res_use(u, YC_PRIO_BACKGROUND), *rb = ui_res_use(b, YC_PRIO_VISIBLE);
    ui_res_frame_end(1.0);
    CHECK(nhome == 1 && home_sent[0]->kind == CMD_SUB && home_sent[0]->i1 == RK_UPDATE);   /* the home core asked */
    CHECK(nsent == 1 && sent[0]->kind == CMD_SUB && sent[0]->i1 == RK_BRANCHES);           /* the current (remote) one */
    yc_msg *m = yc_msg_new(EV_RES);                                                        /* the remote host's own update */
    yc_msg_set_key(m, u); m->i3 = RES_SNAP; m->ver = 3; m->blob = yc_strdup("{\"state\":\"available\"}"); m->nblob = strlen(m->blob);
    ui_res_apply(m);
    CHECK(ru->state != RS_READY);
    m->from = YC_FROM_HOME;                                                                 /* this computer's */
    ui_res_apply(m);
    yc_msg_free(m);
    CHECK(ru->state == RS_READY && ru->ver == 3);
    clear_sent();
    for (int i = 0; i < nhome; i++) yc_msg_free(home_sent[i]);
    nhome = 0;
    ui_res_switch();                                                                        /* to another environment */
    CHECK(ru->state == RS_READY && ru->subscribed && rb->state == RS_IDLE);                 /* the update kept, the rest dropped */
    CHECK(nhome == 0 && nsent == 1 && sent[0]->kind == CMD_UNSUB && sent[0]->i1 == RK_BRANCHES);
    clear_sent();
    ui_res_home_hook(NULL, NULL);
    ui_res_test_reset();
}
