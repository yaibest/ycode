/* Tests of the core's parts that need all of it linked (state.c, res.c, ...), with no loop running and no agent: what
 * they check is data and calls. ycode_unit has the parts that stand alone. tests/run.sh and CI run it. */
#include "core/core_internal.h"
#include "core/store.h"
#include "core/lanes.h"
#include "proto/msg.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

extern long yc_items_saved;

/* SC19 (core/state.c): what a running command prints is not written until it ends, then whole */

static void test_tool_output(const char *dir) {
    char path[1100];
    snprintf(path, sizeof path, "%s/state.db", dir);
    CHECK(yc_store_open(path));
    int64_t project = yc_store_add_project("p", dir), id = yc_store_add_thread(project, "t", "a");
    yc_thread *t = calloc(1, sizeof *t);
    ya_driver drv = { 0 };
    t->id = id; t->project = project; t->status = TH_RUNNING; t->loaded = true; t->dirty_from = -1; t->drv = &drv;
    CORE.threads = t;
    yc_ev_tool(t, "c1", "make", "execute", TS_RUNNING, "{\"command\":\"make\"}", NULL);
    yc_flush_all();
    CHECK(yc_items_saved == 1);   /* its row, at once */

    enum { PIECE = 4096, PIECES = 2560 };   /* 10 MB */
    char *whole = malloc((size_t)PIECE * PIECES + 1);
    for (size_t i = 0; i < (size_t)PIECE * PIECES; i++) whole[i] = (char)(i % 80 == 79 ? '\n' : 'a' + (i / 80) % 26);
    whole[(size_t)PIECE * PIECES] = 0;
    double t0 = yb_now();
    for (int i = 0; i < PIECES; i++) {
        yc_ev_tool_output(t, "c1", whole + (size_t)i * PIECE, PIECE);
        if (i % 256 == 0) yc_flush_all();   /* as each second */
    }
    printf("  a tool's output, 10 MB in %d pieces: %.0f ms\n", PIECES, (yb_now() - t0) * 1000);
    yc_flush_all();
    CHECK(yc_items_saved == 1);   /* none while it runs */
    yc_item *it = &t->items[t->nitems - 1];
    size_t n = strlen(it->output);
    CHECK(n == it->live_len && n <= (256u << 10) && !strncmp(it->output, whole, 1000));
    CHECK(!strcmp(it->output + n - 5000, whole + (size_t)PIECE * PIECES - 5000));
    CHECK(strstr(it->output, "bytes of output left out here") != NULL);
    /* an agent that gives all of it so far each time: the same */
    for (int i = 1; i < 5; i++) { char *part = yb_strndup(whole, (size_t)i * 1000); yc_ev_tool(t, "c1", NULL, NULL, TS_RUNNING, NULL, part); free(part); yc_flush_all(); }
    CHECK(yc_items_saved == 1 && strlen(it->output) == 4000);
    yc_ev_tool_output(t, "c1", "a\0b", 3);   /* then pieces again, onto that; no NUL in it */
    CHECK(strlen(it->output) == 4003 && !strcmp(it->output + 4000, "a?b"));

    yc_ev_tool(t, "c1", NULL, NULL, TS_DONE, NULL, whole);
    yc_flush_all();
    CHECK(yc_items_saved == 2);   /* once, at its end */
    size_t got_n = 0;
    char *got = yc_store_read_output(id, it->seq, &got_n);
    CHECK(got && got_n == (size_t)PIECE * PIECES && !memcmp(got, whole, got_n));
    free(got);

    /* a change of its row meanwhile is written; and at shutdown all of it */
    yc_ev_tool(t, "c2", "ls", "execute", TS_RUNNING, "{}", NULL);
    yc_flush_all();
    yc_ev_tool_output(t, "c2", "one", 3);
    yc_ev_tool(t, "c2", "ls -l", NULL, TS_RUNNING, NULL, NULL);
    long before = yc_items_saved;
    yc_flush_all();
    CHECK(yc_items_saved == before + 1);
    yc_ev_tool_output(t, "c2", "two", 3);
    yc_flush_all();
    CHECK(yc_items_saved == before + 1);
    yc_flush_everything();
    got = yc_store_read_output(id, t->items[t->nitems - 1].seq, &got_n);
    CHECK(got && !strcmp(got, "onetwo"));
    free(got);
    free(whole);
    CORE.threads = NULL;
    t->drv = NULL;
    yc_thread_free(t);
    yc_store_close();
    remove(path);
}

/* SC20 (core/lanes.c): two checks of automations going for as long as they like: files are opened as before */
static double waited[100];
static int nwaited;
static void check_like(void *u) { (void)u; uv_sleep(700); }
static void nothing(void *u) { (void)u; }
static void nothing_after(void *u, bool ran) { (void)u; (void)ran; }
static void read_after(void *u, bool ran) { (void)ran; waited[nwaited++] = yb_now() - *(double *)u; free(u); }
static int by_size(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static void reads(uv_timer_t *t) {   /* 10 at once, each 50 ms: a folder's tree opened */
    for (int i = 0; i < 10; i++) {
        double *at = malloc(sizeof *at);
        *at = yb_now();
        yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE }, nothing, read_after, at);
    }
    if (nwaited >= 80) uv_close((uv_handle_t *)t, NULL);
}
static void test_lanes(void) {
    uv_loop_init(&CORE.loop);
    yb_sched_set_loop_thread();
    yc_core_sched_init(&CORE.loop);
    for (int i = 0; i < 2; i++) yb_sched(&(yb_task_opts){ .lane = YC_LANE_RUN, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP }, check_like, nothing_after, NULL);
    uv_timer_t t;
    uv_timer_init(&CORE.loop, &t);
    uv_timer_start(&t, reads, 50, 50);
    double t0 = yb_now();
    uv_run(&CORE.loop, UV_RUN_DEFAULT);
    CHECK(yb_now() - t0 >= 1.3);   /* (one place of the lane is kept for what someone waits for: one check after the other) */
    CHECK(nwaited == 100 || nwaited == 90);
    qsort(waited, (size_t)nwaited, sizeof *waited, by_size);
    double p95 = waited[nwaited * 95 / 100];
    printf("  %d reads while two checks run: p95 %.1f ms\n", nwaited, p95 * 1000);
    CHECK(p95 <= 0.05);
}

int main(void) {
    char tpl[1024], dir[1024];
    size_t n = sizeof tpl - 32;
    if (uv_os_tmpdir(tpl, &n)) return 1;
    snprintf(tpl + n, sizeof tpl - n, "/ycode-core-unit-XXXXXX");
    uv_fs_t r;
    if (uv_fs_mkdtemp(NULL, &r, tpl, NULL)) return 1;
    snprintf(dir, sizeof dir, "%s", r.path);
    uv_fs_req_cleanup(&r);
    uv_os_setenv("YCODE_DATA_DIR", dir);   /* never the person's */
    yc_yahost_install();
    test_tool_output(dir);
    test_lanes();
    yb_fs_rmtree(dir, 8, NULL);
    printf("core unit: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
