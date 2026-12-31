/* Tests of the core's parts that need all of it linked (state.c, res.c, ...), with no loop running and no agent: what
 * they check is data and calls. ycode_unit has the parts that stand alone. tests/run.sh and CI run it. */
#include "core/core_internal.h"
#include "core/agent/errand.h"
#include "core/store.h"
#include "core/lanes.h"
#include "core/git/gitops.h"
#include "core/git/wttrees.h"
#include "core/agent/tasks.h"
#include "core/lead/leads.h"
#include "core/group/group.h"
#include "core/mcp/leadtool.h"
#include "core/mcp/mcp.h"
#include "core/mcp/searchtool.h"
#include "proto/msg.h"
#include "base/util.h"
#include "os/env.h"
#include "os/fs.h"
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

extern long yc_items_saved;
extern yc_queue *yc_core_out;   /* (core.c: what goes to the window) */

/* the conversations and projects the test before left, freed (LeakSanitizer looks at the end, on Linux): each test begins with none. Their
 * drivers are the tests' own, on a stack that is gone: not called */
static void start_over(void) {
    for (yc_thread *t = CORE.threads, *n; t; t = n) { n = t->next; t->drv = NULL; yc_thread_free(t); }
    for (yc_project *q = CORE.projects, *n; q; q = n) {
        n = q->next;
        yc_projsum_forget(q);
        free(q->name); free(q->path); free(q->icon); free(q);
    }
    CORE.threads = NULL;
    CORE.projects = NULL;
}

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
enum { READS = 100 };
static double waited[READS];
static int nasked, nwaited;
static void check_like(void *u) { (void)u; uv_sleep(700); }
static void nothing(void *u) { (void)u; }
static void nothing_after(void *u, bool ran) { (void)u; (void)ran; }
static void read_after(void *u, bool ran) { (void)ran; waited[nwaited++] = yb_now() - *(double *)u; free(u); }
static int by_size(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static void reads(uv_timer_t *t) {   /* 10 at once, each 50 ms: a folder's tree opened */
    for (int i = 0; i < 10; i++, nasked++) {
        double *at = malloc(sizeof *at);
        *at = yb_now();
        yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE }, nothing, read_after, at);
    }
    if (nasked == READS) uv_close((uv_handle_t *)t, NULL);   /* (by what was asked: on a busy machine more is on its way than has come) */
}
/* plan 29 BR1: what search_threads is asked with */
static void test_search_words(const char *dir) {
    (void)dir;
    const char *w[YC_SEARCH_TERMS + 1];
    char a[] = "  \xe9\x83\xa8\xe7\xbd\xb2\xe3\x80\x80token expired\n", b[] = "a b c d e f g h", c[] = "a b c d e f g h i", d[] = " \xe3\x80\x80 ";
    CHECK(yc_search_words(a, w) == 3 && !strcmp(w[0], "\xe9\x83\xa8\xe7\xbd\xb2") && !strcmp(w[1], "token") && !strcmp(w[2], "expired"));
    CHECK(yc_search_words(b, w) == YC_SEARCH_TERMS && !strcmp(w[7], "h"));
    CHECK(yc_search_words(c, w) == YC_SEARCH_TERMS + 1);
    CHECK(yc_search_words(d, w) == 0);
    struct tm tm;
    yb_localtime(yc_search_since("2026-12-01"), &tm);
    CHECK(tm.tm_year == 126 && tm.tm_mon == 11 && tm.tm_mday == 1 && tm.tm_hour == 0);
    CHECK(yc_search_since("2026-12-01 09:00") > 0 && yc_search_since("2026-13-01") == -1 && yc_search_since("last week") == -1 && yc_search_since("2026-12-01x") == -1);
}

static void test_lanes(const char *dir) {
    (void)dir;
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
    CHECK(nwaited == READS);
    qsort(waited, (size_t)nwaited, sizeof *waited, by_size);
    double p95 = waited[nwaited * 95 / 100];
    printf("  %d reads while two checks run: p95 %.1f ms\n", nwaited, p95 * 1000);
    CHECK(p95 <= 0.05);
}

/* batch 23: spaces -- the commands as a client's, what is kept, and what a later start reads back */
static void space_cmd(int what, int64_t id, const char *name, const char *ids, int64_t before) {
    yc_msg *m = yc_msg_new(CMD_SPACE);
    m->i1 = what; m->ver = (uint64_t)id; m->base = (uint64_t)before;
    m->s1 = yb_strdup(name); m->s2 = yb_strdup(ids);
    yc_core_handle(m);
    yc_msg_free(m);
}
static void into(int64_t project, int64_t space, int64_t before) {
    yc_msg *m = yc_msg_new(CMD_PROJECT_SPACE);
    m->project = project; m->ver = (uint64_t)space; m->base = (uint64_t)before;
    yc_core_handle(m);
    yc_msg_free(m);
}
static struct { int n; int64_t id[8]; char name[8][32]; } kept;
static void on_space(void *u, int64_t id, const char *name) { (void)u; kept.id[kept.n] = id; snprintf(kept.name[kept.n++], 32, "%s", name); }
static void spaces_kept(void) { memset(&kept, 0, sizeof kept); yc_store_load_spaces(on_space, NULL); }
static int64_t kept_in[16];
static void on_proj(void *u, const yc_project_row *r) { (void)u; if (r->id < 16) kept_in[r->id] = r->space; }
static void on_thr(void *u, const yc_thread_row *r) { (void)u; (void)r; }

static void test_spaces(const char *dir) {
    char path[1100], a[1100], b[1100], c[1100], ids[64];
    snprintf(path, sizeof path, "%s/spaces.db", dir);
    snprintf(a, sizeof a, "%s/pa", dir); snprintf(b, sizeof b, "%s/pb", dir); snprintf(c, sizeof c, "%s/pc", dir);
    start_over();
    if (!yc_core_out) yc_core_out = yc_queue_new();   /* (what it tells the window: nobody reads it here) */
    CHECK(yc_store_open(path));
    yc_spaces_load();
    yc_project *pa = yc_add_project_named(a, NULL), *pb = yc_add_project_named(b, NULL), *pc = yc_add_project_named(c, NULL);
    CHECK(pa && pb && pc);
    if (!pa || !pb || !pc) return;
    snprintf(ids, sizeof ids, "[%lld,%lld,999,\"x\"]", (long long)pa->id, (long long)pb->id);
    space_cmd(YC_SPACE_NEW, 0, "  Work ", ids, 0);
    spaces_kept();
    CHECK(kept.n == 1 && !strcmp(kept.name[0], "Work") && pa->space == kept.id[0] && pb->space == kept.id[0] && !pc->space);
    int64_t work = kept.id[0];
    space_cmd(YC_SPACE_NEW, 0, "wORK", NULL, 0);        /* taken */
    space_cmd(YC_SPACE_NEW, 0, "", NULL, 0);
    space_cmd(YC_SPACE_NEW, 0, "a\nb", NULL, 0);
    space_cmd(YC_SPACE_NEW, 0, "12345678901234567890123456789012345678901", NULL, 0);   /* 41 */
    spaces_kept();
    CHECK(kept.n == 1);
    space_cmd(YC_SPACE_NEW, 0, "Play", NULL, work);     /* before Work */
    spaces_kept();
    CHECK(kept.n == 2 && !strcmp(kept.name[0], "Play"));
    int64_t play = kept.id[0];
    space_cmd(YC_SPACE_MOVE, play, NULL, NULL, 0);
    space_cmd(YC_SPACE_RENAME, play, "Games", NULL, 0);
    space_cmd(YC_SPACE_RENAME, play, "Work", NULL, 0);  /* taken: as it was */
    spaces_kept();
    CHECK(kept.id[0] == work && !strcmp(kept.name[1], "Games"));
    into(pc->id, work, pa->id);                         /* in, and first */
    CHECK(pc->space == work && pc->sort_order == 1 && pa->sort_order == 2);
    into(pc->id, play, 0);
    CHECK(pc->space == play && pc->sort_order == 3);
    into(pc->id, 12345, 0);                             /* none such: as it was */
    CHECK(pc->space == play);
    snprintf(ids, sizeof ids, "[%lld]", (long long)pb->id);
    space_cmd(YC_SPACE_SET, work, NULL, "nonsense", 0); /* not a list: nobody out */
    CHECK(pa->space == work);
    space_cmd(YC_SPACE_SET, work, NULL, ids, 0);
    CHECK(!pa->space && pb->space == work);
    int64_t bid = pb->id, cid = pc->id;
    yc_remove_project(cid, true);                       /* set aside in Games, back in it */
    pc = yc_add_project_named(c, NULL);
    CHECK(pc && pc->id == cid && pc->space == play);
    yc_remove_project(bid, true);                       /* set aside in Work, which goes: back in none */
    space_cmd(YC_SPACE_DISBAND, work, NULL, NULL, 0);
    pb = yc_add_project_named(b, NULL);
    CHECK(pb && pb->id == bid && !pb->space);
    spaces_kept();
    CHECK(kept.n == 1 && kept.id[0] == play);
    for (int i = 0; i < YC_SPACES_MAX + 3; i++) { char nm[16]; snprintf(nm, sizeof nm, "s%d", i); if (i < YC_SPACES_MAX - 1) space_cmd(YC_SPACE_NEW, 0, nm, NULL, 0); }
    space_cmd(YC_SPACE_NEW, 0, "one more", NULL, 0);    /* full */
    CHECK(!yc_space_known(play + 1000) && yc_space_known(play));
    yc_store_close();
    CHECK(yc_store_open(path));                         /* a later start */
    yc_spaces_load();
    CHECK(yc_space_known(play) && !yc_space_known(work));
    yc_store_load(&(yc_store_load_cb){ on_proj, on_thr }, NULL);
    CHECK(kept_in[cid] == play && kept_in[bid] == 0);
    space_cmd(YC_SPACE_NEW, 0, "one more", NULL, 0);
    space_cmd(YC_SPACE_DISBAND, play, NULL, NULL, 0);
    space_cmd(YC_SPACE_NEW, 0, "one more", NULL, 0);
    CHECK(!yc_space_known(play));                       /* its id not given again */
    yc_store_close();
}

/* a picture pasted into a Markdown file: beside it, in "images", in "assets" before that; no file there is touched */
static void test_picture(const char *dir) {
    char root[1200], p[1400];
    snprintf(root, sizeof root, "%s/pic", dir);
    snprintf(p, sizeof p, "%s/docs", root);
    CHECK(yb_fs_mkdirs(p, YB_FS_SHARED, NULL));
    char *made = NULL;
    CHECK(yc_picture_put(root, "docs/a b.md", "one", 3, &made) == 0 && made && !strcmp(made, "docs/a b-1.png")); free(made);
    CHECK(yc_picture_put(root, "docs/a b.md", "two", 3, &made) == 0 && made && !strcmp(made, "docs/a b-2.png")); free(made);
    snprintf(p, sizeof p, "%s/docs/a b-1.png", root);
    size_t n = 0;
    char *s = yb_fs_read(p, 100, &n);
    CHECK(s && n == 3 && !memcmp(s, "one", 3)); free(s);
    snprintf(p, sizeof p, "%s/docs/images", root);
    CHECK(yb_fs_mkdirs(p, YB_FS_SHARED, NULL));
    CHECK(yc_picture_put(root, "docs/笔记.md", "x", 1, &made) == 0 && made && !strcmp(made, "docs/images/笔记-1.png")); free(made);
    snprintf(p, sizeof p, "%s/assets", root);
    CHECK(yb_fs_mkdirs(p, YB_FS_SHARED, NULL));
    CHECK(yc_picture_put(root, "README.md", "x", 1, &made) == 0 && made && !strcmp(made, "assets/README-1.png")); free(made);
    CHECK(yc_picture_put(root, "none/a.md", "x", 1, &made) < 0 && !made);
}

static void says(yc_thread *t, int kind, const char *text) {
    yc_item *it = yc_item_new(t, kind);
    yb_buf_puts(&it->text, text);
    yc_item_save(t, it);
}
static void tick(uv_timer_t *h) { (void)h; }
static bool loop_until(bool (*ok)(void)) {   /* the loop turned until then, 8 s at most */
    uv_timer_t on;   /* (the core's own timers do not keep a loop going) */
    uv_timer_init(&CORE.loop, &on);
    uv_timer_start(&on, tick, 2, 2);
    for (const double end = yb_now() + 8; !ok() && yb_now() < end;) uv_run(&CORE.loop, UV_RUN_ONCE);
    uv_close((uv_handle_t *)&on, NULL);
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    return ok();
}

/* a conversation that no window ever showed (one the program or another agent sent out, a sub-agent's) leaves memory as the others do, a while after
 * it is at rest; and so does one that was read because a command needed it */
static bool read_in(void) { return CORE.threads->loaded; }
static void test_unload(const char *dir) {
    char path[1100];
    snprintf(path, sizeof path, "%s/unload.db", dir);
    if (!yc_core_out) yc_core_out = yc_queue_new();   /* (run alone, by its name) */
    start_over();
    CHECK(yc_store_open(path));
    const int64_t project = yc_store_add_project("p", dir);
    yc_thread *t = yc_thread_alloc(yc_store_add_thread(project, "t", "a"), project);
    CORE.threads = t;
    says(t, IT_USER, "one");
    yc_flush_all();
    CHECK(t->loaded && t->nitems == 1 && t->unwatched_since > 0);
    t->list_seen = yb_strdup("The list");
    t->unwatched_since -= YC_UNLOAD_SECONDS + 1;
    t->status = TH_RUNNING;
    yc_flush_all();
    CHECK(t->loaded);
    t->status = TH_IDLE;
    yc_flush_all();
    CHECK(!t->loaded && !t->nitems && t->last_seq == 1 && t->list_seen);   /* (what its session saw it saw) */
    yc_thread_load(t);
    CHECK(loop_until(read_in) && t->nitems == 1 && !strcmp(t->items[0].text.p, "one"));
    yc_flush_all();
    CHECK(t->loaded);   /* (not at once again: what it was read for may take a while) */
    t->unwatched_since -= YC_UNLOAD_SECONDS + 1;
    yc_flush_all();
    CHECK(!t->loaded);
    start_over();
    yc_store_close();
}

/* plan 30 (core/lead/): a project's list of work -- the commands as a client's, what comes back, what is kept over an end of the app, and what
 * the program finds by itself in a repository. Its conversations are made by hand here: no agent is started (WORKLIST does that) */
static struct { int done, why; int64_t item, thread, since; int lists, mode, running, asks, left, look, base, waiting; char call[200], sum[400]; } heard;   /* since, call: the one that waits (EV_LEAD's s1); waiting, sum: of its project's EV_PROJECT_SUMMARY */
static void hear(void) {   /* what the clients were told since the last time */
    memset(&heard, 0, sizeof heard);
    heard.why = -1;
    for (yc_msg *m = yc_queue_take_all(yc_core_out), *n; m; m = n) {
        n = m->next;
        if (m->kind == EV_LEAD_DONE) { heard.done = m->seq; heard.why = (int)m->i1; heard.item = (int64_t)m->ver; }
        if (m->kind == EV_LEAD) { heard.lists++; heard.thread = m->thread; heard.mode = (int)m->i1; heard.running = (int)m->i2; heard.asks = (int)m->i3; heard.left = m->seq; heard.look = (int)m->ver; heard.base = (int)m->base;
                                  const char *tab = m->s1 ? strchr(m->s1, '\t') : NULL; heard.since = tab ? atoll(m->s1) : 0; snprintf(heard.call, sizeof heard.call, "%s", tab ? tab + 1 : ""); }
        if (m->kind == EV_PROJECT_SUMMARY) { heard.waiting = (int)m->i2; snprintf(heard.sum, sizeof heard.sum, "%.*s", (int)m->nblob, m->blob ? m->blob : ""); }
        yc_msg_free(m);
    }
}
static int lead_seq, lead_how;   /* lead_how: the next one's i2 */
static int lead_cmd(int kind, int64_t project, int what, int64_t item, int64_t thread, const char *s1) {   /* the answer (YC_LEADNO_*) */
    yc_msg *m = yc_msg_new(kind);
    m->i2 = lead_how;
    lead_how = 0;
    m->project = project; m->i1 = what; m->ver = (uint64_t)item; m->thread = thread; m->seq = ++lead_seq;
    m->s1 = yb_strdup(s1);
    yc_core_handle(m);
    yc_msg_free(m);
    hear();
    CHECK(heard.done == lead_seq);
    return heard.why;
}
#define WORK(what, item, s1) lead_cmd(CMD_WORK, lp, what, item, 0, s1)
#define KEEP(thread) lead_cmd(CMD_LEAD, lp, YC_LEADCMD_KEEPER, 0, thread, NULL)
#define RUN(what, how) (lead_how = (how), lead_cmd(CMD_LEAD, lp, YC_LEADCMD_##what, 0, 0, NULL))
static int64_t lp;
static bool list_has(const char *what) {
    size_t n = 0;
    char *err = NULL, *json = yc_res_lead_now((yc_rkey){ RK_LEAD, lp, 0, NULL }, &n, &err);
    const bool yes = json && strstr(json, what);
    free(json); free(err);
    return yes;
}
static bool list_says(const char *what) {   /* RK_LEAD has this in it */
    size_t n = 0;
    char *err = NULL, *json = yc_res_lead_now((yc_rkey){ RK_LEAD, lp, 0, NULL }, &n, &err);
    const bool yes = json && strlen(json) == n && strstr(json, what);
    if (!yes) printf("  (the list: %s)\n", json ? json : err);
    free(json);
    free(err);
    return yes;
}
static yc_thread *a_thread(int64_t project, const char *title) {
    yc_thread *t = yc_thread_alloc(yc_store_add_thread(project, title, "claude-code"), project);
    t->title = yb_strdup(title);
    t->agent = yb_strdup("claude-code");
    t->driver = &YA_DRIVER_CLAUDE;
    t->next = CORE.threads;
    CORE.threads = t;
    return t;
}
static void run_git(const char *dir, const char *cmds) {
    char *line = yb_printf("cd '%s' && export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@t GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@t && { %s; } >/dev/null 2>&1", dir, cmds);
    CHECK(system(line) == 0);
    free(line);
}
static yc_work *lw;   /* the item looked at */
static bool w_back(void) { return lw->state == YC_WORK_BACK; }
static bool w_asks(void) { return lw->command != NULL; }
static bool none_left(void) { return !yc_lead_of(lp)->nworks; }
static bool w_failed(void) { return lw->state == YC_WORK_STUCK; }

static void stage(const char *dir) {   /* what those from here on need of the core, once */
    if (!yc_core_out) yc_core_out = yc_queue_new();
    if (!yb_env_ready()) { yb_env_prepare(); yb_env_init(); }   /* (git is found through PATH, as the core's) */
    if (CORE.data_dir) return;
    CORE.data_dir = yb_strdup(dir);
    /* an agent that can be sent to look something up, the same on every machine: a stand-in found before the PATH's (which
     * may have none, or the person's own), that says nothing if it is started */
    char bin[1100], path[1200];
    snprintf(bin, sizeof bin, "%s/bin", dir);
    CHECK(yb_fs_mkdirs(bin, YB_FS_SHARED, NULL));
    static const char *const stand_in[] = { "claude", "codex" };   /* (codex: the lists here give work to it) */
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof path, "%s/%s", bin, stand_in[i]);
        FILE *f = fopen(path, "w");
        CHECK(f != NULL);
        if (f) { fputs("#!/bin/sh\nexit 1\n", f); fclose(f); }
        uv_fs_t r;
        uv_fs_chmod(NULL, &r, path, 0755, NULL);
        uv_fs_req_cleanup(&r);
    }
    uv_os_setenv("YCODE_TEST_BIN", bin);
    yc_agents_load();   /* (which there are to be: none of the others is started) */
}
static void test_leads(const char *dir) {
    char path[1100], root[1100], tree[1200], text[1400];
    snprintf(path, sizeof path, "%s/leads.db", dir);
    snprintf(root, sizeof root, "%s/repo", dir);
    snprintf(tree, sizeof tree, "%s/tree", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path));
    CHECK(yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    run_git(root, "git init -q -b main && git config user.name t && git config user.email t@t && echo one > a.txt && git add -A && git commit -qm one");
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_leads_init(&CORE.loop);

    /* none yet; the person's first item makes it */
    CHECK(list_says("{}") && WORK(YC_WORKCMD_YES, 1, NULL) == YC_LEADNO_GONE && !yc_lead_of(lp));
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"title\":\"Faster list\",\"said\":\"make it faster\"},{\"title\":\"Docs\"}]}") == YC_LEADNO_OK && heard.item == 1);
    CHECK(heard.lists == 1 && heard.left == 2 && !heard.asks && heard.mode == YC_LEAD_AUTO && heard.base == YC_LEADF_RESTS && !heard.since);
    yc_lead *l = yc_lead_of(lp);
    CHECK(l && l->together == 3 && list_says("\"together\":3"));   /* a new list's */
    CHECK(l && l->nworks == 2 && l->works[0]->state == YC_WORK_QUEUED && l->works[0]->source == YC_WORK_SAID && list_says("\"title\":\"Faster list\"") && list_says("\"whom\":1,\"why\":9"));
    CHECK(WORK(YC_WORKCMD_SET, 0, "nonsense") == YC_LEADNO_BAD && WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"said\":\"no title\"}]}") == YC_LEADNO_BAD && l->nworks == 2);
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"change\":[{\"id\":1,\"who\":\"nobody-of-that-name\"}]}") == YC_LEADNO_WHO && !l->works[0]->who);
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"change\":[{\"id\":1,\"who\":\"{\\\"agent\\\":\\\"claude-code\\\",\\\"model\\\":\\\"haiku\\\",\\\"x\\\":1}\"}]}") == YC_LEADNO_OK && l->works[0]->who && !strcmp(l->works[0]->who, "{\"agent\":\"claude-code\",\"model\":\"haiku\"}"));
    CHECK(lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"together\":2,\"who\":{\"agent\":\"codex-cli\"}}") == YC_LEADNO_OK && l->together == 2 && list_says("\"together\":2,\"who\":{\"agent\":\"codex-cli\"}"));
    CHECK(lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"together\":33}") == YC_LEADNO_BAD && lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"together\":0}") == YC_LEADNO_BAD && lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"together\":\"8\"}") == YC_LEADNO_BAD && lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"who\":{\"agent\":\"none\"}}") == YC_LEADNO_WHO && l->together == 2);
    CHECK(WORK(YC_WORKCMD_LATER, 2, NULL) == YC_LEADNO_OK && WORK(YC_WORKCMD_LATER, 2, NULL) == YC_LEADNO_OK && WORK(YC_WORKCMD_READY, 2, NULL) == YC_LEADNO_OK && WORK(YC_WORKCMD_READY, 2, NULL) == YC_LEADNO_NOW);
    CHECK(WORK(YC_WORKCMD_LOOKED, 2, NULL) == YC_LEADNO_NOW && WORK(YC_WORKCMD_SAY, 2, "go on") == YC_LEADNO_NOW && WORK(YC_WORKCMD_MERGED, 2, NULL) == YC_LEADNO_NOW && WORK(77, 2, NULL) == YC_LEADNO_BAD);

    /* who keeps it: a conversation of that project, sent out by nobody */
    yc_thread *k = a_thread(lp, "main"), *sent = a_thread(lp, "sent"), *t = a_thread(lp, "does #1");
    sent->driven = sent->origin = k->id;
    CHECK(KEEP(9999) == YC_LEADNO_GONE && KEEP(sent->id) == YC_LEADNO_KEEPER && KEEP(k->id) == YC_LEADNO_OK && heard.thread == k->id && l->thread == k->id);
    CHECK(yc_lead_kept_by(k) == l && !yc_lead_kept_by(sent) && yc_thread_can_dispatch(k) && !yc_thread_can_dispatch(sent));

    /* over an end of the app: as it was */
    yc_leads_free();
    CHECK(!yc_lead_of(lp));
    yc_leads_load(0);
    l = yc_lead_of(lp);
    CHECK(l && l->nworks == 2 && l->thread == k->id && l->together == 2 && !strcmp(l->works[1]->title, "Docs") && *yc_works_last() == 2);

    /* one done by a conversation, in a worktree: what it left there comes back with it */
    run_git(root, "git worktree add -q -b ycode/one '../tree'");
    lw = l->works[0];
    size_t len = 0;
    snprintf(text, sizeof text, "%s/.git/refs/heads/main", root);
    char *base = yb_fs_read(text, 100, &len);
    if (base) base[strcspn(base, "\n")] = 0;
    lw->state = YC_WORK_DOING;
    lw->thread = t->id;
    lw->started = 5;
    yb_replace(&lw->tree, tree); yb_replace(&lw->branch, "ycode/one"); yb_replace(&lw->base, base);
    t->worktree = yb_strdup(tree);
    t->driven = t->origin = k->id;
    t->turn = 1;
    CHECK(yc_lead_work_of(t, NULL) == lw && !yc_thread_can_dispatch(t) && yc_lead_goes_on(t));
    says(t, IT_USER, "do it"); says(t, IT_TEXT, "Looking."); says(t, IT_TEXT, "Done: it is fast now.");
    run_git(tree, "printf 'one\\ntwo\\n' > a.txt && printf 'x\\ny\\n' > 'new file.txt' && git add a.txt && git commit -qm two");
    CHECK(WORK(YC_WORKCMD_LATER, 2, NULL) == YC_LEADNO_OK);   /* (or, on a busy computer, it is begun once #1 is held up, with an agent of its own that outlives this test) */
    yc_leads_start();
    t->ended_at = yb_now();
    t->last_end = YC_END_DONE;
    t->turn_spent.out = 1234;
    k->turn = 1; k->status = TH_RUNNING;   /* (the report waits in its queue) */
    yc_lead_turn_ended(t);
    CHECK(loop_until(w_back));
    CHECK(lw->tokens == 1234 && lw->report && !strcmp(lw->report, "Done: it is fast now.") && lw->files && !strcmp(lw->files, "a.txt +1 -0\nnew file.txt +2 -0") && lw->tip && base && strcmp(lw->tip, base));
    CHECK(k->nqueue == 1 && k->queue[0].reports == 1 && strstr(k->queue[0].text, "item #1 of the list is back") && strstr(k->queue[0].text, "Commits: 2. Files changed and not committed: 0."));   /* (what it left is committed for it) */
    CHECK(list_says("\"whom\":2,\"why\":17") && list_says("\"today\":{\"done\":0,\"tokens\":1234}"));

    /* the person says what is wrong, to it itself: it goes on. (Nobody runs it here: only what is told of it) */
    yc_lead_turn_began(t, true, "no, faster");
    CHECK(lw->state == YC_WORK_DOING && !(lw->flags & YC_WORKF_EMPTY));
    t->last_end = YC_END_ERROR;
    says(t, IT_USER, "no, faster"); says(t, IT_ERROR, "the network is down");
    yc_lead_turn_ended(t);
    CHECK(loop_until(w_failed) && lw->report && !strcmp(lw->report, "the network is down") && lw->fails == 1);
    CHECK(k->nqueue == 1 && k->queue[0].reports == 2 && strstr(k->queue[0].text, "item #1 of the list is held up"));   /* (the two reports in one message) */

    /* the main conversation looked at one while it was at work, and judged it: its account is not said to it once more. Of three in one message the others stay whole, each card at
     * its own words */
    static const char *const accounts[] = { "Account of 7: fine.", "Account of 8: fine too.", "Account of 7 again." };
    for (int i = 0; i < 3; i++) yc_queue_report(k, accounts[i], &(yc_card){ .kind = YC_CARD_REPORT, .from = t, .end = YC_END_DONE, .files = -1, .work = i == 1 ? 8 : 7, .body_at = 11, .body_len = strlen(accounts[i]) - 11 });
    CHECK(k->nqueue == 1 && k->queue[0].reports == 5);
    yc_queue_unreport(k, 7);
    CHECK(k->nqueue == 1 && k->queue[0].reports == 3 && !strstr(k->queue[0].text, "Account of 7") && strstr(k->queue[0].text, "\n\nAccount of 8: fine too.") && strstr(k->queue[0].text, "is held up"));
    yyjson_doc *cd = yyjson_read(k->queue[0].cards, strlen(k->queue[0].cards), 0);
    yyjson_val *c8 = yyjson_arr_get(yyjson_doc_get_root(cd), 2);
    CHECK(yyjson_arr_size(yyjson_doc_get_root(cd)) == 3 && !strcmp(k->queue[0].text + yyjson_get_uint(yyjson_obj_get(c8, "body_at")), "8: fine too."));
    yyjson_doc_free(cd);
    yc_queue_unreport(k, 8);
    CHECK(k->queue[0].reports == 2 && !strstr(k->queue[0].text, "Account of"));
    yc_queue_unreport(k, 1);   /* (both of #1's: nothing is left to say) */
    CHECK(!k->nqueue);

    /* merged by hand, however: found in the main branch */
    run_git(root, "git merge -q --no-ff -m merged ycode/one");
    yc_leads_stats before, now;
    yc_leads_get_stats(&before);
    yc_lead_turn_ended(k);   /* (it may have been the main conversation) */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":2}]}") == YC_LEADNO_OK);
    CHECK(loop_until(none_left));
    lw = NULL;
    yc_leads_get_stats(&now);
    CHECK(now.merged == before.merged + 1 && now.works == 0 && now.lists == 1 && !now.unwritten && !now.notes_lost);
    size_t n = 0;
    char *done = yc_store_lead_done_json(lp, NULL, 0, &n), *log = yc_store_lead_log_json(lp, 0, &n);
    CHECK(done && strstr(done, "\"total\":2") && log && strstr(log, "\"text\":\"no, faster\"") && strstr(log, "\"text\":\"the network is down\""));
    free(done); free(log);

    /* its repository's setup: what is not agreed to is not run, and nothing is started before */
    run_git(root, "mkdir .ycode && printf '{\"worktree\":{\"setup\":\"touch ready\"}}' > .ycode/run.json");
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"title\":\"Next\",\"ref\":\"n\"}],\"start\":[\"n\"]}") == YC_LEADNO_OK && heard.item == 3);
    lw = l->nworks ? l->works[0] : NULL;
    CHECK(lw && lw->id == 3 && loop_until(w_asks) && lw->state == YC_WORK_QUEUED && !lw->thread && !strcmp(lw->command, "touch ready"));
    CHECK(list_says("\"command\":\"touch ready\"") && l->now->sent.asks == 1);
    CHECK(WORK(YC_WORKCMD_AGREE, 3, "touch other") == YC_LEADNO_NOW && !yc_store_consented(lp, YC_CONSENT_SETUP, "touch ready"));
    CHECK(WORK(YC_WORKCMD_AGREE, 3, "touch ready") == YC_LEADNO_OK && yc_store_consented(lp, YC_CONSENT_SETUP, "touch ready") && !lw->command);
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":3}]}") == YC_LEADNO_OK && !l->nworks);   /* (before the loop turns: it would be started) */

    /* its conversations deleted: the main one, the one that does an item */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"title\":\"Last\",\"said\":\"last\"}]}") == YC_LEADNO_OK && heard.item == 4);
    lw = l->works[0];
    lw->state = YC_WORK_DOING; lw->thread = t->id; lw->started = 5; lw->changed = true;
    yc_thread_delete(k);
    CHECK(!l->thread && !t->driven);
    yc_thread_delete(t);
    CHECK(lw->state == YC_WORK_STUCK && !lw->thread && lw->report && strstr(lw->report, "core-work-lost"));
    yc_leads_run();
    hear();
    CHECK(heard.asks == 1 && heard.left == 1 && heard.since == l->works[0]->asked && heard.since && !strcmp(heard.call, "4\t18\tLast"));

    /* the project taken off the list and added again: its list with it */
    yc_remove_project(lp, true);
    CHECK(!yc_lead_of(lp));
    p = yc_add_project_named(root, NULL);
    l = yc_lead_of(lp);
    CHECK(p && p->id == lp && l && l->nworks == 1 && l->works[0]->state == YC_WORK_STUCK);
    hear();
    CHECK(heard.lists == 1 && heard.asks == 1 && !strcmp(heard.call, "4\t18\tLast"));

    yc_leads_close();
    yc_leads_free();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    free(base);
    yc_store_close();
}

/* plan 30: the conversation that keeps the list (core/lead/keeper.c, core/mcp/leadtool.c): whose words an item is asked for with, who has which
 * tools and what they answer, what its agent is told and when. Nothing is started: the lists are not begun (yc_leads_start) */
static int wrote(yc_thread *t, int kind, const char *text, const char *input) {
    yc_item *it = yc_item_new(t, kind);
    yb_buf_puts(&it->text, text);
    it->input = yb_strdup(input);
    it->status = TS_DONE;
    return it->seq;
}
static char *answered;   /* what the last one was, whole */
static bool tool_says(yc_thread *t, const char *tool, const char *args, bool refused, const char *begins, const char *has) {
    yyjson_doc *d = yyjson_read(args, strlen(args), 0);
    bool error = false;
    char *s = yc_leadtool_call(t, tool, yyjson_doc_get_root(d), &error);
    const bool ok = d && error == refused && !strncmp(s, begins, strlen(begins)) && (!has || strstr(s, has));
    if (!ok) printf("  (%s: %s)\n", error ? "refused" : "done", s);
    free(answered);
    answered = s;
    yyjson_doc_free(d);
    return ok;
}
static bool schema_ok(yyjson_val *o) {   /* each object's `required` are of its properties, all the way down */
    size_t i, n;
    yyjson_val *k, *v, *of = yyjson_obj_get(o, "properties"), *need = yyjson_obj_get(o, "required");
    if (yyjson_get_str(yyjson_obj_get(o, "type")) && !strcmp(yyjson_get_str(yyjson_obj_get(o, "type")), "object") && !yyjson_is_obj(of)) return false;
    yyjson_arr_foreach(need, i, n, v) if (!yyjson_obj_get(of, yyjson_get_str(v))) return false;
    if (of) yyjson_obj_foreach(of, i, n, k, v) if (!schema_ok(v)) return false;
    v = yyjson_obj_get(o, "items");
    return !v || schema_ok(v);
}
static bool tools_are(const yc_thread *t, const char *with, const char *without) {   /* their names, a space after each */
    char *all = yc_mcp_tools(t), names[4096] = " ", one[80];
    yyjson_doc *d = yyjson_read(all, strlen(all), 0);
    size_t i, n;
    yyjson_val *x;
    bool ok = d != NULL;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "tools"), i, n, x) {
        const char *name = yyjson_get_str(yyjson_obj_get(x, "name"));
        if (!name || !yyjson_get_str(yyjson_obj_get(x, "description")) || !schema_ok(yyjson_obj_get(x, "inputSchema"))) { ok = false; printf("  (tool %d is not right)\n", (int)i); continue; }
        snprintf(names + strlen(names), sizeof names - strlen(names), "%s ", name);
    }
    for (int k = 0; k < 2; k++)
        for (const char *p = k ? without : with; *p; p += strcspn(p, " "), p += strspn(p, " ")) {
            snprintf(one, sizeof one, " %.*s ", (int)strcspn(p, " "), p);
            if (!strstr(names, one) == !k) { ok = false; printf("  (%s%s)\n", k ? "there is" : "no", one); }
        }
    yyjson_doc_free(d);
    free(all);
    return ok;
}
static bool tells(char *s, const char *has, const char *hasnt) {   /* (taken) */
    const bool ok = s && strstr(s, has) && (!hasnt || !strstr(s, hasnt));
    if (!ok) printf("  (told: %s)\n", s ? s : "nothing");
    free(s);
    return ok;
}
static bool in_order(char *s, const char *const *parts, int n) {   /* one after the other, each once (taken) */
    const char *at = s;
    bool ok = s != NULL;
    for (int i = 0; ok && i < n; i++) ok = (at = strstr(at, parts[i])) && !strstr(at + 1, parts[i]);
    if (!ok) printf("  (told: %s)\n", s ? s : "nothing");
    free(s);
    return ok;
}
#define IN_ORDER(s, ...) in_order(s, (const char *const[]){ __VA_ARGS__ }, (int)(sizeof((const char *const[]){ __VA_ARGS__ }) / sizeof(char *)))
static int told_kept;   /* what the database has of what a conversation was told */
static void on_told(void *u, const yc_thread_row *r) { if (r->id == ((const yc_thread *)u)->id) told_kept = r->part_told; }
static bool was_told(yc_thread *t, int part) {
    told_kept = -1;
    yc_store_load_project(t->project, &(yc_store_load_cb){ on_proj, on_told }, t);
    if (t->part_told != part || told_kept != part) printf("  (told %d, kept %d)\n", t->part_told, told_kept);
    return t->part_told == part && told_kept == part;
}
static yc_project *grouped(void) { for (yc_project *p = CORE.projects; p; p = p->next) if (p->group) return p; return NULL; }
static bool group_made(void) { return grouped() != NULL; }

/* what git is told in the environment of its agent about pushing: the words that stop it, after what the person has there */
static bool push_stops(const yc_thread *t, const char *mine) {
    char *err = NULL;
    yc_agent *a = (yc_agent *)yc_agent_find("claude-code");
    a->env[0] = mine ? yb_printf("GIT_CONFIG_PARAMETERS=%s", mine) : NULL;
    char **env = YA_HOST.agent_env(a, t, NULL, &err), *want = yb_printf("GIT_CONFIG_PARAMETERS=%s%s'url./ask-the-person-before-you-push/.pushInsteadOf='", mine ? mine : "", mine ? " " : "");
    int n = 0, there = 0;
    for (char **e = env; e && *e; e++) if (!strncmp(*e, "GIT_CONFIG_PARAMETERS=", 22)) { n++; there += !strcmp(*e, want); }
    if (n > 1) there = -1;
    yb_replace(&a->env[0], NULL);
    yb_env_free_list(env);
    free(want);
    free(err);
    return there == 1;
}

/* the files to begin with are in this one's worktree: they are looked at there, as `seen` */
static bool begins_in(const yc_thread *from, const char *start_at, const yc_thread *in, const char *seen) {
    char *begin = NULL;
    const bool ok = yc_errand_tree(from, from->project, start_at, &begin) == in && (in ? begin && !strcmp(begin, seen) : !begin);
    if (!ok) fprintf(stderr, "begins in: %s: %s\n", start_at, begin ? begin : "(none)");
    free(begin);
    return ok;
}

static void test_keeper(const char *dir) {
    char path[1100], root[1100], text[400];
    snprintf(path, sizeof path, "%s/keeper.db", dir);
    snprintf(root, sizeof root, "%s/kept", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    yc_settings_set("intros.auto", "false", 0);   /* (no agent is to write what a project is) */
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_leads_init(&CORE.loop);
    yc_thread *k = a_thread(lp, "main"), *o = a_thread(lp, "another"), *sent = a_thread(lp, "sent"), *does = a_thread(lp, "does #1");
    sent->driven = sent->origin = o->id;

    /* who has which tools; each one's schema holds together */
    CHECK(tools_are(o, "list_threads read_thread start_thread wait_thread send_to_thread list_roles stop_thread create_worktree", "worklist set_work tell_driver list_projects"));
    CHECK(tool_says(o, "worklist", "{}", true, "This project has no list of work", NULL));
    CHECK(KEEP(k->id) == YC_LEADNO_OK);
    yc_lead *l = yc_lead_of(lp);
    CHECK(l && yc_lead_keeps(k) && !yc_lead_keeps(o) && !yc_lead_keeps(sent));
    CHECK(tools_are(k, "worklist set_work list_threads read_thread wait_thread send_to_thread list_roles stop_thread", "start_thread create_worktree tell_driver"));
    CHECK(tools_are(o, "worklist set_work start_thread create_worktree", "tell_driver") && tools_are(sent, "tell_driver start_thread", "worklist set_work"));
    CHECK(tells(yc_mcp_tools(k), "\"judge\":", NULL) && tells(yc_mcp_tools(k), "anthropic/alwaysLoad", "\"project\":{\"type\":\"string\"") && tells(yc_mcp_tools(o), "\"add\":", "\"judge\":") && tells(yc_mcp_tools(o), "set_work", NULL));
    char *all = yc_mcp_tools(o);   /* (of what another conversation has, only start_task is always listed whole) */
    CHECK(strstr(all, "alwaysLoad") > strstr(all, "\"name\":\"start_task\"") && tools_are(k, "start_task check_task", "") && tools_are(sent, "start_task check_task", ""));
    free(all);
    CHECK(tells(yc_mcp_instructions(k), "set_work's who", "create_worktree") && tells(yc_mcp_instructions(o), "start_thread's role", "set_work"));
    CHECK(tells(yc_mcp_instructions(k), "send it out with look_into", "about to change") && tells(yc_mcp_instructions(o), "Read for yourself what you are about to change.", NULL));   /* (it changes nothing itself) */
    CHECK(tool_says(sent, "set_work", "{\"add\":[{\"title\":\"a\",\"done\":\"b\"}]}", true, "This project's list of work is not for this conversation", NULL));

    /* the person's own words, wherever they said them; not the agent's, not a report's */
    CHECK(lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"together\":1}") == YC_LEADNO_OK);
    int first = wrote(k, IT_USER, "\xe7\x99\xbb\xe5\xbd\x95\xe9\xa1\xb5\xe7\x9a\x84\xe8\xbf\x87\xe6\x9c\x9f\xe6\x8f\x90\xe7\xa4\xba\xe6\x94\xb9\xe6\x88\x90\xe4\xb8\xad\xe6\x96\x87\xef\xbc\x8c\n\xe9\xa1\xba\xe4\xbe\xbf\xe5\x8a\xa0\xe4\xb8\x80\xe4\xb8\xaa\xe5\xaf\xbc\xe5\x87\xba\xe6\x8c\x89\xe9\x92\xae\xe3\x80\x82", NULL);   /* 登录页的过期提示改成中文，⏎顺便加一个导出按钮。 */
    wrote(k, IT_TEXT, "I could rename the button besides.", NULL);
    wrote(k, IT_USER, "[A report from ycode] the words of a report", "[{\"kind\":\"report\",\"from\":9}]");
    CHECK(!yc_lead_person_spoke(k));
    CHECK(tool_says(k, "set_work", "{\"add\":[{\"title\":\"A\",\"done\":\"x\",\"ref\":\"a\"}],\"start\":[\"a\"]}", true, "Nothing was changed:\n- start 1: ", "nobody asked for it yet"));
    int steered = wrote(k, IT_STEER, "The dark theme is too bright.", NULL);
    CHECK(yc_lead_person_spoke(k));
    int last = wrote(k, IT_USER, "Also: sort by date, please!", "[{\"path\":\"/x/kind.png\",\"name\":\"a \\\"kind\\\"\"}]");   /* (files, no cards) */
    CHECK(yc_lead_person_spoke(k));
    k->turn_from = YC_FROM_AGENT;
    CHECK(!yc_lead_person_spoke(k));
    k->turn_from = YC_FROM_OWNER;
    static const struct { const char *words; int in; } SAID[] = {   /* in: 1 the first message, 2 the one put in, 3 the last; 0 not theirs */
        { "\xe8\xbf\x87\xe6\x9c\x9f\xe6\x8f\x90\xe7\xa4\xba\xe6\x94\xb9\xe6\x88\x90\xe4\xb8\xad\xe6\x96\x87, \xe9\xa1\xba\xe4\xbe\xbf\xe5\x8a\xa0\xe4\xb8\x80\xe4\xb8\xaa", 1 },   /* over the line's end */
        { "the dark theme is too bright", 2 }, { "Sort by date", 3 }, { "date", 3 },
        { "\xe5\xaf\xbc\xe5\x87\xba", 0 },   /* 导出: so few hold for the last message only */
        { "rename the button", 0 }, { "the words of a report", 0 }, { "please sort by date", 0 }, { "?!", 0 } };
    yc_lead_heard h;
    yc_lead_hear(&h, l, k);
    for (size_t i = 0; i < sizeof SAID / sizeof SAID[0]; i++) {
        int64_t in = 0;
        int seq = 0;
        const bool found = yc_lead_heard_words(&h, SAID[i].words, &in, &seq);
        CHECK(found == (SAID[i].in > 0) && (!found || (in == k->id && seq == (SAID[i].in == 1 ? first : SAID[i].in == 2 ? steered : last))));
    }
    yc_lead_heard_free(&h);
    yc_item *asked = yc_item_get(k, wrote(k, IT_PERMISSION, "{\"" YC_QUESTIONS_KEY "\":[{\"question\":\"Which?\"}]}", NULL));
    asked->resolved = 1;
    asked->output = yb_strdup("Which? The blue one of the two");
    yc_item *tr = yc_item_get(k, wrote(k, IT_STEER, "\xe5\xbf\xab\xe4\xb8\x80\xe7\x82\xb9", NULL));   /* 快一点, sent translated */
    tr->detail = yc_send_detail(YC_SEND_DONE, "en", "Make it a good deal faster", 26, "a", "m", NULL);

    /* set_work: what came of each, then the list */
    CHECK(tool_says(k, "set_work", "{\"add\":[{\"title\":\"Export\",\"done\":\"a file\",\"said\":\"The blue one of the two\",\"ref\":\"a\"},{\"title\":\"Faster\",\"done\":\"1 s\",\"said\":\"make it a good deal faster\"},"
        "{\"title\":\"Tests\",\"done\":\"green\",\"said\":\"write tests for it\",\"after\":[\"a\"]},{\"title\":\"Docs\",\"done\":\"there\"}],\"start\":[\"a\"],\"decided\":[{\"what\":\"CSV\",\"why\":\"usual\",\"undo\":\"say so\"}]}", false,
        "#1 added\n#2 added\n#3 added: the words in said are not in what the person wrote, so it waits for their yes\n#4 added: nobody asked for it, so it waits for the person's yes\n#1 set to start\nnoted what you decided\n\n", "#2 Faster"));
    static const char more[] = "\nOnly what is in this list is kept. Something else the person asked for that is not in it: add it now.\n";
    CHECK(!strcmp(answered + strlen(answered) - (sizeof more - 1), more));   /* (to the one that adds what the person says to it, when it added) */
    CHECK(l->nworks == 4 && l->works[0]->state == YC_WORK_QUEUED && (l->works[0]->flags & YC_WORKF_GO) && l->works[2]->state == YC_WORK_IDEA && l->works[2]->source == YC_WORK_ADDED);
    CHECK(tool_says(k, "set_work", "{\"judge\":[{\"id\":1,\"verdict\":\"pass\"}],\"drop\":[{\"id\":9,\"why\":\"x\"}],\"change\":[{\"id\":2,\"who\":\"nobody\"}]}", true, "Nothing was changed:\n- ", "\n- drop #9: there is no #9 in this list\n") && l->nworks == 4);
    CHECK(tool_says(k, "set_work", "{\"change\":[{\"id\":2,\"who\":\"claude code\"}]}", false, "#2 changed\n", NULL) && !strstr(answered, more) && l->works[1]->who && !strcmp(l->works[1]->who, "{\"agent\":\"claude-code\"}"));
    CHECK(tool_says(k, "worklist", "{\"id\":\"#1\"}", false, "#1 Export", "> The blue one of the two") && tool_says(k, "worklist", "{\"id\":77}", true, "There is no #77 in this list.", NULL));
    CHECK(tool_says(k, "worklist", "{\"done\":true}", false, "Nothing is finished yet.", NULL));
    CHECK(tool_says(k, "set_work", "{\"drop\":[{\"id\":4,\"why\":\"not now\"}]}", false, "#4 dropped\n", NULL) && tool_says(k, "worklist", "{\"done\":true}", false, "Finished, the last first:\n#4 Docs | dropped", NULL));
    CHECK(tool_says(k, "worklist", "{\"id\":4}", false, "#4 Docs | dropped", NULL));

    /* another conversation of the project: it adds, no more */
    wrote(o, IT_USER, "make the search box wider", NULL);
    CHECK(tool_says(o, "set_work", "{\"start\":[1]}", true, "Nothing was changed:\n- start: only the conversation that keeps this list may", NULL));
    CHECK(tool_says(o, "set_work", "{\"add\":[{\"title\":\"Wider\",\"done\":\"w\",\"said\":\"the search box wider\"},{\"title\":\"Leak\",\"done\":\"none\"}]}", false, "#5 added\n#6 added: nobody asked", "#5 Wider | starts when one being done is finished\n") && !strstr(answered, more));
    CHECK(l->nworks == 5 && l->works[3]->said[0].thread == o->id && l->works[4]->state == YC_WORK_IDEA);
    CHECK(tool_says(k, "set_work", "{\"add\":[{\"title\":\"Wider still\",\"done\":\"w\",\"said\":\"the search box wider\"}]}", false, "#7 added\n", NULL));   /* (the list has those words already) */

    /* the one that does an item has neither; stopped by the main conversation, it is held up, not halted */
    l->works[0]->state = YC_WORK_DOING;
    l->works[0]->thread = does->id;
    CHECK(tools_are(does, "start_thread set_steps", "worklist set_work") && !yc_lead_stop(o) && yc_lead_stop(does) && !l->works[0]->stopping);
    does->status = TH_RUNNING;
    CHECK(yc_lead_stop(does) && l->works[0]->stopping);
    does->status = TH_IDLE;
    /* sent out for an item it cannot push; the person's own can, and it too once they took it over */
    CHECK(!push_stops(does, NULL) && !does->no_push);
    does->driven = k->id;
    CHECK(push_stops(does, NULL) && does->no_push && push_stops(does, "'core.pager=cat'") && !push_stops(k, NULL) && !push_stops(sent, "'core.pager=cat'"));
    does->driven = 0;
    CHECK(!push_stops(does, NULL) && !does->no_push);
    /* its session is told which language the person reads, where their words say it */
    CHECK(!yc_session_instructions(does));
    char *in_english = l->works[0]->said[0].text;
    l->works[0]->said[0].text = "\xe5\xaf\xbc\xe5\x87\xba\xe6\x88\x90\xe6\x96\x87\xe4\xbb\xb6";   /* 导出成文件 */
    CHECK(tells(yc_session_instructions(does), "The person you work for reads Chinese.", "# You lead") && tells(yc_session_instructions(k), "# You lead this project for the person", "reads Chinese"));
    l->works[0]->said[0].text = in_english;

    /* what it made is looked into where it is */
    does->worktree = yb_printf("%s/.worktrees/one", root);
    o->worktree = yb_printf("%s/.worktrees/two", root);
    snprintf(text, sizeof text, "%s/.worktrees/one/src/a.c, src/b.c", root);
    CHECK(begins_in(k, text, does, "src/a.c, src/b.c") && begins_in(k, ".worktrees/two", o, "./") && begins_in(k, "src/a.c", NULL, NULL) && begins_in(k, NULL, NULL, NULL));
    CHECK(begins_in(k, ".worktrees/one/a.c .worktrees/two/a.c", NULL, NULL));
    does->wt_state = YC_WT_MISSING;
    CHECK(begins_in(k, text, NULL, NULL) && begins_in(k, ".worktrees/one/a.c .worktrees/two/a.c", o, ".worktrees/one/a.c a.c"));
    does->wt_state = YC_WT_READY;
    l->works[0]->state = YC_WORK_QUEUED;
    l->works[0]->thread = 0;
    l->works[0]->stopping = false;

    /* it says how far it is, on its conversation's own plan and the item's */
    yc_work *const iw = l->works[0];
    iw->thread = does->id;
    CHECK(tools_are(k, "set_work", "set_steps") && tools_are(o, "set_work", "set_steps") && tool_says(o, "set_steps", "{\"at\":1,\"steps\":[\"a\"]}", true, "set_steps is for", NULL));
    CHECK(tool_says(does, "set_steps", "{\"at\":1}", true, "There are no steps yet", NULL) && tool_says(does, "set_steps", "{\"at\":1,\"steps\":[3,\" \",\"\"]}", true, "There is no step in it", NULL) &&
          tool_says(does, "set_steps", "{\"at\":1,\"steps\":\"look\"}", true, "steps is a list", NULL) && !iw->steps && does->plan_seq < 0);
    CHECK(tool_says(does, "set_steps", "{\"steps\":[\"Look\",\" Write it\\nas asked\",7,\"Try it\"],\"at\":1}", false, "Step 1 of 3.", NULL) && iw->steps && !strcmp(iw->steps, ">Look\n-Write it\n-Try it"));
    yc_item *const plan = yc_item_get(does, does->plan_seq);
    CHECK(plan && plan->kind == IT_PLAN && strstr(plan->text.p, "{\"content\":\"Write it\",\"status\":\"pending\"}"));
    CHECK(tool_says(does, "set_steps", "{\"at\":3}", false, "Step 3 of 3, the last.", NULL) && !strcmp(iw->steps, "+Look\n+Write it\n>Try it") && tool_says(does, "set_steps", "{\"at\":\"2\"}", false, "Step 2 of 3.", NULL));
    CHECK(tool_says(does, "set_steps", "{\"at\":4}", false, "All 3 steps done.", NULL) && !strcmp(iw->steps, "+Look\n+Write it\n+Try it") && yc_item_get(does, does->plan_seq) == plan);
    CHECK(tool_says(does, "set_steps", "{\"at\":-9,\"steps\":[\"Again\"]}", false, "Step 1 of 1, the last.", NULL) && !strcmp(iw->steps, ">Again"));
    CHECK(yc_leadtool_unasked(does, "set_steps") && !yc_leadtool_unasked(does, "set_work") && !yc_leadtool_unasked(k, "set_steps") && !yc_leadtool_unasked(o, "set_steps"));
    iw->thread = 0;

    /* not asked about each time, unless the person wants to be */
    CHECK(yc_leadtool_unasked(k, "set_work") && yc_leadtool_unasked(k, "worklist") && !yc_leadtool_unasked(k, "stop_thread") && !yc_leadtool_unasked(o, "set_work"));
    yc_settings_set("agents.stillAsk", "\"rm -rf\\nset_work\"", 0);
    CHECK(!yc_leadtool_unasked(k, "set_work") && yc_leadtool_unasked(k, "worklist"));
    yc_settings_set("agents.stillAsk", NULL, 0);

    /* before a message: the list to a session that has not seen it, then what is other than it saw, then nothing */
    CHECK(was_told(k, YC_PART_NONE) && k->list_seen);
    CHECK(tells(yc_lead_delta(k), "[From ycode: the list of work, as it is now. It is not a message of the person.\n", "# You lead") && k->list_seen && was_told(k, YC_PART_KEEPS));   /* (no session yet: what the last one saw does not count, and its start tells it its part) */
    k->session = yb_strdup("s1");
    CHECK(!yc_lead_delta(k));
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":3}],\"add\":[{\"title\":\"By hand\"}]}") == YC_LEADNO_OK);
    CHECK(tells(yc_lead_delta(k), "other than when you last saw it. It is not a message of the person.\n#3 Tests | dropped\n#8 By hand | ", "#1 ") && !yc_lead_delta(k));
    CHECK(tool_says(k, "set_work", "{\"change\":[{\"id\":8,\"title\":\"By hand still\"}]}", false, "#8 changed\n", NULL) && !yc_lead_delta(k));   /* (its own change: it was answered with it) */
    yb_replace(&k->list_seen, NULL);   /* (the app was closed meanwhile: its session has its part, the list may be another) */
    CHECK(tells(yc_lead_delta(k), "as it is now.", "# You lead") && !yc_lead_delta(k));
    yc_lead_unseen(k);   /* compacted, gone back to a turn before, another session: all of it again */
    CHECK(was_told(k, YC_PART_LOST));
    yc_lead_unseen(k);
    CHECK(IN_ORDER(yc_lead_delta(k), "[From ycode: the person has this conversation keep the project's list of work.", "# You lead this project for the person", "\n## The list, as it is now\n", "#1 Export") && !yc_lead_delta(k) && was_told(k, YC_PART_KEEPS));

    /* its part: with its session's start; an agent of ACP's has it in its first message */
    CHECK(tells(yc_session_instructions(k), "# You lead this project for the person", NULL) && !yc_lead_brief(o) && !yc_role_preamble(o, "hello"));
    k->driver = &YA_DRIVER_ACP;
    yc_lead_unseen(k);
    char *delta = yc_lead_delta(k), *with = yb_printf("%shello", delta ? delta : "");
    CHECK(delta && strstr(delta, "# You lead this project for the person") && strstr(delta, "#1 Export") && !yc_role_preamble(k, with));
    free(delta);
    free(with);
    yb_replace(&k->session, NULL);
    CHECK(tells(yc_lead_delta(k), "as it is now.", "# You lead") && tells(yc_role_preamble(k, "hello"), "[ycode list of work]\n# You lead this project for the person", NULL));
    k->driver = &YA_DRIVER_CLAUDE;
    k->session = yb_strdup("s2");
    const char *named[] = { "claude-code" };
    CHECK(tells(yc_role_named_note(named, 1, true), "(set_work)", "start_thread") && tells(yc_role_named_note(named, 1, false), "start_thread", "set_work"));

    /* another one keeps it: the one that did is told so, once (and again when it may have lost that); the one that does now had begun before: its agent
     * has the system prompt it began with, so it is told its part here */
    o->session = yb_strdup("o1");
    CHECK(!yc_lead_delta(o) && KEEP(o->id) == YC_LEADNO_OK && tells(yc_lead_delta(k), "you no longer keep this project's list of work", "#1") && !yc_lead_delta(k) && !k->list_seen && tools_are(k, "start_thread create_worktree set_work", ""));
    CHECK(was_told(k, YC_PART_OVER));
    yc_lead_unseen(k);
    CHECK(tells(yc_lead_delta(k), "you no longer keep this project's list of work", "# This project group") && !yc_lead_delta(k) && was_told(k, YC_PART_OVER));
    CHECK(IN_ORDER(yc_lead_delta(o), "the person has this conversation keep", "# You lead this project for the person", "#1 Export") && !yc_lead_delta(o) && was_told(o, YC_PART_KEEPS));
    CHECK(KEEP(k->id) == YC_LEADNO_OK && IN_ORDER(yc_lead_delta(k), "the person has this conversation keep", "# You lead this project for the person", "#1 Export") && tells(yc_lead_delta(o), "you no longer keep", NULL));
    CHECK(KEEP(0) == YC_LEADNO_OK && !yc_lead_keeps(k));
    yb_replace(&k->session, NULL);   /* (its agent switched: the new one has read what was said here) */
    CHECK(tells(yc_lead_delta(k), "you no longer keep", NULL) && !yc_lead_brief(k));

    /* a project group's: each item is done in a member, named */
    yc_msg *m = yc_msg_new(CMD_GROUP);
    m->i1 = YC_GROUP_NEW;
    m->s1 = yb_strdup("shop");
    snprintf(text, sizeof text, "[%lld]", (long long)lp);
    m->s2 = yb_strdup(text);
    yc_core_handle(m);
    yc_msg_free(m);
    CHECK(loop_until(group_made));
    yc_project *g = grouped();
    if (g) {
        yc_thread *gk = a_thread(g->id, "the shop"), *go = a_thread(g->id, "beside it");
        CHECK(lead_cmd(CMD_LEAD, g->id, YC_LEADCMD_KEEPER, 0, gk->id, NULL) == YC_LEADNO_OK);
        CHECK(tools_are(gk, "worklist set_work list_projects", "start_thread create_worktree") && tells(yc_mcp_tools(gk), "\"required\":[\"title\",\"done\",\"project\"]", NULL) && tells(yc_mcp_tools(go), "\"required\":[\"title\",\"done\",\"project\"]", "\"judge\""));
        CHECK(tool_says(gk, "set_work", "{\"add\":[{\"title\":\"A\",\"done\":\"x\"}]}", true, "Nothing was changed:\n- add 1: ", "project"));
        CHECK(tool_says(gk, "set_work", "{\"add\":[{\"title\":\"A\",\"done\":\"x\",\"project\":\"api\"}]}", false, "#9 added: nobody asked", "[api]"));
        CHECK(tells(yc_group_brief(gk), "## Across members", "## Working") && tells(yc_group_brief(go), "## Working", "## Across members"));
        CHECK(tells(yc_session_instructions(gk), "name it in set_work's merge", "with git"));
        gk->session = yb_strdup("g1");   /* (it began as any other of the group's: "Make the changes yourself") */
        CHECK(IN_ORDER(yc_lead_delta(gk), "in place of", "# This project group", "## Across members", "# You lead this project for the person", "#9 A") && !yc_lead_delta(gk) && !yc_knows_news(gk));
        CHECK(lead_cmd(CMD_LEAD, g->id, YC_LEADCMD_KEEPER, 0, 0, NULL) == YC_LEADNO_OK && IN_ORDER(yc_lead_delta(gk), "you no longer keep", "# This project group", "## Working") && !yc_lead_delta(gk));
        snprintf(text, sizeof text, "%s/.worktrees/one/src/a.c", root);
        CHECK(begins_in(gk, text, does, "src/a.c") && !yc_group_has(lp, g->id));   /* (a member's) */
    }
    yc_leads_close();
    yc_leads_free();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* plan 30 LD9 (core/lead/handover.c): a conversation of the person's handed over to the main one -- which can be, what stops it in the project's own
 * folder, what the item is then, what the one that takes over is told. Nothing is started here (WORKLIST=hand does that) */
static struct { int seq, why, n; int64_t item; char files[400]; } handed;
static bool hand_answered(void) {
    for (yc_msg *m = yc_queue_take_all(yc_core_out), *n; m; m = n) {
        n = m->next;
        if (m->kind == EV_LEAD_DONE) {
            handed.seq = m->seq; handed.why = (int)m->i1; handed.n = (int)m->i2; handed.item = (int64_t)m->ver;
            snprintf(handed.files, sizeof handed.files, "%s", m->s1 ? m->s1 : "");
        }
        yc_msg_free(m);
    }
    return handed.seq == lead_seq;
}
static void hand_ask(int64_t thread, int how) {   /* YC_HAND_* */
    yc_msg *m = yc_msg_new(CMD_WORK);
    m->project = lp; m->i1 = YC_WORKCMD_HAND; m->thread = thread; m->i2 = how; m->seq = ++lead_seq;
    yc_core_handle(m);
    yc_msg_free(m);
}
static int hand_over(int64_t thread, int how) {   /* the answer (YC_LEADNO_*); handed has the rest of it */
    memset(&handed, 0, sizeof handed);
    hand_ask(thread, how);
    CHECK(loop_until(hand_answered));
    return handed.why;
}
static bool stopped_by(int64_t thread, int how, int why, const char *files, int n) {
    const bool ok = hand_over(thread, how) == why && !handed.item && !strcmp(handed.files, files) && handed.n == n;
    if (!ok) printf("  (why %d, item %d, %d files: %s)\n", handed.why, (int)handed.item, handed.n, handed.files);
    return ok;
}
static bool taken_as(int64_t thread, int how, int64_t item) {   /* it is that item now: lw */
    const bool ok = hand_over(thread, how) == YC_LEADNO_OK && handed.item == item && (lw = yc_lead_work(yc_lead_of(lp), item));
    if (!ok) printf("  (why %d, item %d, %d files: %s)\n", handed.why, (int)handed.item, handed.n, handed.files);
    return ok;
}
static yc_thread *new_one;
static bool one_told(void) { return new_one->nitems > 0; }

static void test_handover(const char *dir) {
    char path[1100], root[1100], real[1100], tree[1200], other[1200], plain[1100], text[2400];
    snprintf(path, sizeof path, "%s/handover.db", dir);
    snprintf(root, sizeof root, "%s/theirs", dir);   /* a link to where it is */
    snprintf(real, sizeof real, "%s/theirs-one", dir);
    snprintf(plain, sizeof plain, "%s/notes", dir);
    snprintf(tree, sizeof tree, "%s/theirs-two", dir);
    snprintf(other, sizeof other, "%s/theirs-three", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(real, YB_FS_SHARED, NULL) && yb_fs_mkdirs(plain, YB_FS_SHARED, NULL));
    yc_settings_set("intros.auto", "false", 0);
    run_git(dir, "ln -s theirs-one theirs");
    uv_fs_t rq;
    CHECK(uv_fs_realpath(NULL, &rq, root, NULL) == 0 && rq.ptr && strcmp((const char *)rq.ptr, root));
    snprintf(real, sizeof real, "%s", rq.ptr ? (const char *)rq.ptr : "");
    uv_fs_req_cleanup(&rq);
    run_git(root, "git init -q -b main && mkdir src && echo one > src/a.c && echo one > b.txt && git add -A && git commit -qm one");
    yc_project *p = yc_add_project_named(root, "api"), *q = yc_add_project_named(plain, "notes");
    CHECK(p && q);
    if (!p || !q) return;
    lp = p->id;
    yc_leads_init(&CORE.loop);
    yc_thread *k = a_thread(lp, "main"), *sent = a_thread(lp, "sent"), *t = a_thread(lp, "Dark theme"), *far = a_thread(q->id, "Letters");
    sent->driven = sent->origin = t->id;

    /* which can be: there is a main conversation, it is not that one nor another's, it was asked for something, and it is at rest */
    says(t, IT_USER, "Make the dark theme less bright.");
    CHECK(stopped_by(t->id, false, YC_LEADNO_GONE, "", 0) && KEEP(k->id) == YC_LEADNO_OK && stopped_by(9999, false, YC_LEADNO_GONE, "", 0));
    CHECK(stopped_by(k->id, false, YC_LEADNO_KEEPER, "", 0) && stopped_by(sent->id, false, YC_LEADNO_KEEPER, "", 0) && stopped_by(far->id, false, YC_LEADNO_KEEPER, "", 0));
    yc_lead *l = yc_lead_of(lp);
    yc_thread *silent = a_thread(lp, "nothing said");
    CHECK(stopped_by(silent->id, false, YC_LEADNO_NOW, "", 0));
    t->turn = 1;
    t->ended_at = yb_now();
    t->last_end = YC_END_DONE;
    t->status = TH_RUNNING;
    CHECK(stopped_by(t->id, false, YC_LEADNO_NOW, "", 0));
    t->status = TH_IDLE;
    sent->status = TH_RUNNING;
    CHECK(stopped_by(t->id, false, YC_LEADNO_NOW, "", 0));
    sent->status = TH_IDLE;
    t->nqueue = 1; t->queue_held = true; t->queue[0].text = yb_strdup("and then");
    CHECK(stopped_by(t->id, false, YC_LEADNO_NOW, "", 0));
    yb_replace(&t->queue[0].text, NULL); t->nqueue = 0; t->queue_held = false;
    t->nsubs = 1; t->subs[0].ended_ms = 0;
    CHECK(stopped_by(t->id, false, YC_LEADNO_NOW, "", 0));
    t->nsubs = 0;
    t->wt_state = YC_WT_MISSING;
    CHECK(stopped_by(t->id, false, YC_LEADNO_NOW, "", 0) && !l->nworks);
    t->wt_state = YC_WT_NONE;

    /* in the project's own folder: what its agent's tools wrote is to be committed first; what else changed while it was at work is asked about
     * once; what is only there is not its business */
    yc_item *wrote_it = yc_item_get(t, wrote(t, IT_TOOL, "Edit src/a.c", NULL));
    snprintf(text, sizeof text, "{\"files\":[{\"path\":\"src/a.c\",\"op\":\"edit\"},{\"path\":\"%s/src/new file.c\",\"op\":\"add\"},{\"path\":\"%s/d.txt\",\"op\":\"add\"},{\"path\":\"/elsewhere/c.txt\",\"op\":\"edit\"},{\"path\":\"clean.c\",\"op\":\"edit\"}]}", root, real);
    wrote_it->detail = yb_strdup(text);
    yc_item_save(t, wrote_it);
    says(t, IT_TEXT, "It is darker now.");
    says(t, IT_USER, "Now the borders.");
    snprintf(text, sizeof text, "git update-ref refs/ycode/checkpoints/%d/0 HEAD && echo two > b.txt && cp -p .git/index .git/ix && GIT_INDEX_FILE=.git/ix git add b.txt &&"
             " git update-ref refs/ycode/checkpoints/%d/1 $(git commit-tree -m t $(GIT_INDEX_FILE=.git/ix git write-tree)) && echo two > src/a.c && echo new > 'src/new file.c' && echo new > d.txt && echo mine > c.txt", (int)t->id, (int)t->id);
    run_git(root, text);
    CHECK(stopped_by(t->id, false, YC_LEADNO_DIRTY, "src/a.c\nd.txt\nsrc/new file.c", 3) && stopped_by(t->id, true, YC_LEADNO_DIRTY, "src/a.c\nd.txt\nsrc/new file.c", 3));
    run_git(root, "git add src d.txt && git commit -qm two");
    CHECK(stopped_by(t->id, false, YC_LEADNO_MAYBE, "b.txt", 1) && !l->nworks);
    t->config_json = yb_strdup("[{\"id\":\"model\",\"category\":\"model\",\"currentValue\":\"haiku\"},{\"id\":\"effort\",\"category\":\"thought_level\",\"currentValue\":\"low\"},{\"id\":\"mode\",\"category\":\"mode\",\"currentValue\":\"plan\"}]");
    t->spent.out = 70;
    CHECK(taken_as(t->id, true, 1));
    CHECK(lw && lw->state == YC_WORK_QUEUED && lw->source == YC_WORK_HANDED && (lw->flags & YC_WORKF_TELL) && !lw->thread && lw->was == t->id && !lw->tree && lw->project == lp && !strcmp(lw->title, "Dark theme"));
    CHECK(lw && lw->nsaid == 2 && lw->told == 2 && !strcmp(lw->said[0].text, "Make the dark theme less bright.") && !strcmp(lw->said[1].text, "Now the borders.") && lw->said[0].thread == t->id);
    CHECK(lw && lw->who && !strcmp(lw->who, "{\"agent\":\"claude-code\",\"model\":\"haiku\",\"thought_level\":\"low\"}"));   /* (planning is not how it is to be done) */
    CHECK(!t->driven && t->items[t->nitems - 1].kind == IT_INFO && strstr(t->items[t->nitems - 1].text.p, "core-work-handed") && strstr(t->items[t->nitems - 1].text.p, "1"));
    size_t n = 0;
    char *log = yc_store_lead_log_json(lp, 0, &n);
    snprintf(text, sizeof text, "\"kind\":%d,\"whose\":%d,\"n\":%d", YC_WL_HANDED, YC_BY_PERSON, (int)t->id);
    CHECK(tells(log, text, NULL));
    const int notes = t->nitems;
    CHECK(taken_as(t->id, false, 1) && l->nworks == 1 && t->nitems == notes);   /* once more: it is that already */

    /* the one that takes over: what was said and done there, and what of it is not here. (It has a worktree that is still being made to its side: the
     * message waits for that, no agent is started) */
    new_one = a_thread(lp, "takes over");
    new_one->wt_state = YC_WT_PREPARING;
    lw->state = YC_WORK_DOING;
    lw->thread = new_one->id;
    lw->started = 5;
    CHECK(WORK(YC_WORKCMD_SAY, 1, "go on") == YC_LEADNO_NOW);   /* (it does not know of anything yet) */
    yc_lead_take_over(l, lw, new_one);
    CHECK(loop_until(one_told) && !(lw->flags & YC_WORKF_TELL) && lw->was == t->id && new_one->wt_wait);
    const char *first = new_one->nitems ? new_one->items[0].text.p : "";
    snprintf(text, sizeof text, "%d", (int)t->id);
    CHECK(strstr(first, "Make the dark theme less bright.") && strstr(first, "It is darker now.") && strstr(first, "Now the borders.") && strstr(first, "b.txt") && !strstr(first, "c.txt") && strstr(first, text));
    CHECK(new_one->turn_from == YC_FROM_AGENT);

    /* one that works in a worktree of its own goes on itself, and is the main conversation's from then on; the turn that runs is not in the way */
    run_git(root, "git worktree add -q -b ycode/two ../theirs-two && git worktree add -q -b ycode/three ../theirs-three && git commit -q --allow-empty -m three");
    run_git(tree, "echo three > src/a.c && git commit -qam work");
    snprintf(text, sizeof text, "%s/.git/refs/heads/ycode/three", root);
    char *base = yb_fs_read(text, 100, &n);
    if (base) base[strcspn(base, "\n")] = 0;
    yc_thread *t2 = a_thread(lp, YC_T("core-new-thread"));
    t2->worktree = yb_strdup(tree);
    t2->wt_state = YC_WT_READY;
    t2->branch = yb_strdup("ycode/before-it-was-renamed");
    t2->archived = true;
    t2->turn = 1;
    t2->turn_open = 1;
    t2->status = TH_RUNNING;
    says(t2, IT_USER, "  Sort the list by date\nthe newest first");
    CHECK(taken_as(t2->id, false, 2));
    CHECK(lw && lw->state == YC_WORK_DOING && (lw->flags & YC_WORKF_TELL) && lw->thread == t2->id && !lw->was && !lw->plain && lw->tree && !strcmp(lw->tree, tree) && lw->branch && !strcmp(lw->branch, "ycode/two") && lw->base && base && !strcmp(lw->base, base) && !lw->who);
    CHECK(lw && !strcmp(lw->title, "Sort the list by date") && t2->driven == k->id && !t2->archived && yc_lead_work_of(t2, NULL) == lw && l->nworks == 2);
    CHECK(WORK(YC_WORKCMD_SAY, 2, "go on") == YC_LEADNO_OK && t2->nqueue == 1 && taken_as(t2->id, false, 2) && l->nworks == 2);   /* (what the person says is for the one they said it to) */

    /* one worktree attached to it: that is where it works. With two it is not known which: the project's own folder then */
    yc_thread *t3 = a_thread(lp, "In one its agent made"), *t4 = a_thread(lp, "In two of them");
    says(t3, IT_USER, "three");
    says(t4, IT_USER, "four");
    const int64_t w2 = yc_store_wt_add_found(lp, tree, "ycode/two", "main", base), w3 = yc_store_wt_add_found(lp, other, "ycode/three", "main", base);
    CHECK(yc_tree_attach(t3, w3, YC_TREE_FOUND) && yc_tree_attach(t4, w2, YC_TREE_FOUND) && yc_tree_attach(t4, w3, YC_TREE_FOUND));
    CHECK(taken_as(t3->id, false, 3) && lw->thread == t3->id && lw->tree && !strcmp(lw->tree, other) && lw->branch && !strcmp(lw->branch, "ycode/three") && t3->driven == k->id);
    CHECK(stopped_by(t4->id, false, YC_LEADNO_MAYBE, "b.txt\nc.txt", 2));   /* (it has no checkpoints: whatever is not committed may be its) */
    CHECK(taken_as(t4->id, true, 4) && lw->was == t4->id && !lw->thread && lw->state == YC_WORK_QUEUED);

    /* over an end of the app that came between the list and the conversation: it is the main one's all the same */
    t2->driven = 0;
    t2->status = TH_IDLE;
    t2->interrupted = true;
    yc_leads_free();
    yc_leads_load(0);
    l = yc_lead_of(lp);
    lw = yc_lead_work(l, 2);
    CHECK(lw && lw->thread == t2->id && (lw->flags & YC_WORKF_TELL) && !lw->making && t2->driven == k->id && l->nworks == 4);

    /* one that is not in memory is read first; one that cannot be read is answered too */
    yc_thread *t5 = a_thread(lp, "Long ago"), *t6 = a_thread(lp, "Damaged");
    says(t5, IT_USER, "five");
    says(t6, IT_USER, "six");
    yc_flush_all();
    t5->unwatched_since -= YC_UNLOAD_SECONDS + 1;
    yc_flush_all();
    CHECK(!t5->loaded && taken_as(t5->id, true, 5) && lw->nsaid == 1 && !strcmp(lw->said[0].text, "five"));
    memset(&handed, 0, sizeof handed);
    t6->loaded = false;
    t6->loading = true;   /* (being read) */
    hand_ask(t6->id, true);
    CHECK(!hand_answered() && t6->deferred);
    yc_load_failed(t6);
    CHECK(hand_answered() && handed.why == YC_LEADNO_NOW && !t6->deferred);
    t6->loaded = true;
    t6->loading = false;

    /* they had told it to wait, and it has changed nothing since -- a plan is written elsewhere, a change that failed is none: asked about, in their words. Another one is
     * to take over from it: only once they say so. Told in the call that it begins now, it does; so without a question, when it had begun */
    static const char *const WAITS[] = { "Slow lists", "Slow pages", "Slow starts" };
    yc_item *change = NULL;
    for (int i = 0; i < 3; i++) {
        yc_thread *w = a_thread(lp, WAITS[i]);
        says(w, IT_USER, "It is slow.\nTell me first how you would do it. It is the one of notes.");
        says(w, IT_TEXT, "With an index.");
        change = yc_item_get(w, wrote(w, IT_TOOL, "Write plan.md", NULL));
        change->detail = yb_strdup("{\"files\":[{\"path\":\"/elsewhere/plans/plan.md\",\"op\":\"add\"}]}");
        yc_item_save(w, change);
        change = yc_item_get(w, wrote(w, IT_TOOL, "Edit src/a.c", NULL));
        change->detail = yb_strdup("{\"files\":[{\"path\":\"src/a.c\",\"op\":\"edit\"}]}");
        change->status = TS_FAILED;
        yc_item_save(w, change);
        says(w, IT_USER, "What does an index cost?");
        CHECK(stopped_by(w->id, 0, YC_LEADNO_MAYBE, "b.txt\nc.txt", 2) && stopped_by(w->id, YC_HAND_SURE, YC_LEADNO_HELD, "Tell me first how you would do it.", 0) && l->nworks == 5 + i);
        if (i == 2) { change = yc_item_get(w, change->seq); change->status = TS_DONE; yc_item_save(w, change); }
        CHECK(taken_as(w->id, YC_HAND_SURE | (i == 0 ? YC_HAND_LATER : i == 1 ? YC_HAND_NOW : 0), 6 + i) && lw->state == YC_WORK_QUEUED && lw->was == w->id);
        CHECK(lw && lw->flags == (unsigned)(YC_WORKF_TELL | (i == 0 ? YC_WORKF_LATER : i == 1 ? YC_WORKF_GO | YC_WORKF_GOAHEAD : YC_WORKF_GO)));
    }
    lw = yc_lead_work(l, 6);
    log = yc_store_lead_log_json(lp, 0, &n);
    snprintf(text, sizeof text, "\"kind\":%d,\"whose\":%d,\"text\":\"Tell me first how you would do it.\"", YC_WL_LATER, YC_BY_PERSON);
    CHECK(tells(log, text, NULL) && yc_lead_next(l) != lw && WORK(YC_WORKCMD_READY, 6, NULL) == YC_LEADNO_OK && lw->flags == (YC_WORKF_TELL | YC_WORKF_GO | YC_WORKF_GOAHEAD));

    /* as many as a list holds */
    while (l->nworks < YC_WORKS_MAX && WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"title\":\"More\",\"said\":\"more\"}]}") == YC_LEADNO_OK) {}
    CHECK(l->nworks == YC_WORKS_MAX && stopped_by(t6->id, true, YC_LEADNO_FULL, "", 0));

    /* a project that is no repository: it goes on in the folder it is in */
    yc_thread *qk = a_thread(q->id, "main of the notes");
    says(far, IT_USER, "Write the letter.");
    lp = q->id;
    CHECK(KEEP(qk->id) == YC_LEADNO_OK && taken_as(far->id, false, *yc_works_last() + 1));
    CHECK(lw && lw->state == YC_WORK_DOING && lw->thread == far->id && !lw->tree && lw->plain && far->driven == qk->id);

    yc_leads_close();
    yc_leads_free();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    free(base);
    yc_store_close();
}

/* plan 30: what an agent is given with a message, whole (the driver here only keeps it: nothing is started). The conversation that keeps the list has it said
 * right before the person's words who does the work: after all else that goes in front of them, the conversation so far too; not before a command, not before
 * what ycode itself tells it */
#define REMINDS "[From ycode: you keep the list of work: what the person asks here to have done goes on it (set_work: more about something done before goes to that item, by change), one word changed in a file too, and what they only ask or mention does not: those who do the items change the files.]\n\n"
static char *given;
static void keep_prompt(ya_conv *t, const char *text, const ya_files *files) { (void)t; (void)files; yb_replace(&given, text); }
static bool keep_steer(ya_conv *t, const char *text, const ya_files *files) { (void)t; (void)files; yb_replace(&given, text); return true; }
static bool was_given(void) { return given != NULL; }
static void they_say(yc_thread *t, const char *text, const char *named, bool into) {   /* the person, there; into: the turn that runs. It is only sent */
    yb_replace(&given, NULL);
    yc_msg *m = yc_msg_new(CMD_PROMPT);
    m->thread = t->id; m->s1 = yb_strdup(text); m->s3 = yb_strdup(named); m->i1 = into;
    yc_core_handle(m);
    yc_msg_free(m);
}
static void send_to(yc_thread *t, const char *text, const char *named) {   /* ... a turn of its own, or put into the one that runs */
    const bool in_turn = t->status == TH_RUNNING;
    they_say(t, text, named, in_turn);
    CHECK(loop_until(was_given));
    if (!in_turn) yc_ev_turn_ended(t, "end_turn", NULL);
}
static bool given_as(const char *begins, const char *ends) {   /* ends NULL: it is begins, no more */
    const size_t n = given ? strlen(given) : 0, b = strlen(begins), e = ends ? strlen(ends) : 0;
    const bool ok = given && (ends ? n >= b + e && !strncmp(given, begins, b) && !strcmp(given + n - e, ends) : !strcmp(given, begins));
    if (!ok) printf("  (given: %s)\n", given ? given : "nothing");
    return ok;
}
#define GIVES(t, text, whole) (send_to(t, text, NULL), given_as(whole, NULL))

static bool kept_anew(void) { return given != NULL && yc_lead_of(lp)->thread == CORE.threads->id; }
static void opened_to_keep(int64_t project, const char *choices, const char *text) {   /* the draft's first message */
    yb_replace(&given, NULL);
    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
    m->project = project; m->s1 = yb_strdup("claude-code"); m->s2 = yb_strdup(text); m->s4 = yb_strdup(choices);
    yc_core_handle(m);
    yc_msg_free(m);
}

static void test_reminder(const char *dir) {
    char path[1100], root[1100];
    snprintf(path, sizeof path, "%s/reminder.db", dir);
    snprintf(root, sizeof root, "%s/reminded", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_leads_init(&CORE.loop);
    ya_driver keeps_it = YA_DRIVER_CLAUDE;
    keeps_it.prompt = keep_prompt;
    keeps_it.steer = keep_steer;
    yc_thread *k = a_thread(lp, "main"), *o = a_thread(lp, "another");
    k->driver = o->driver = &keeps_it;
    k->session = yb_strdup("k1");
    o->session = yb_strdup("o1");
    CHECK(GIVES(k, "Make it blue.", "Make it blue.") && KEEP(k->id) == YC_LEADNO_OK);
    send_to(k, "Make it red.", NULL);
    CHECK(given_as("[From ycode: the person has this conversation keep the project's list of work.", "]\n\n" REMINDS "Make it red."));   /* (its part and the list first) */
    CHECK(GIVES(k, "Make it blue.", REMINDS "Make it blue.") && GIVES(o, "Make it blue.", "Make it blue.") && GIVES(k, "/compact", "/compact"));
    yb_replace(&given, NULL);
    k->queue_held = true;   /* (what starts the next of a queue by itself is a timer of the core's own, which is not begun here) */
    yc_queue_now(k, "#1 is back.", NULL);
    yc_msg *m = yc_msg_new(CMD_QUEUE);
    m->thread = k->id; m->i1 = YC_QUEUE_RESUME;
    yc_core_handle(m);
    yc_msg_free(m);
    CHECK(loop_until(was_given) && given_as("#1 is back.", NULL));
    CHECK(tells(yc_session_lost(k, "gone"), "\n\nThe new message:\n\n#1 is back.", REMINDS));   /* (what is being sent when the session turns out to be gone) */
    yc_ev_turn_ended(k, "end_turn", NULL);
    k->handoff_from = -1;
    k->session = yb_strdup("k2");

    /* with what else goes around it */
    send_to(k, "Make it blue.", "claude-code");
    CHECK(given_as(REMINDS "Make it blue.\n\n[ycode: the person named ", "(set_work), and start it if they said so.]"));
    k->interrupted = true;
    send_to(k, "Go on.", NULL);
    CHECK(given_as("[From ycode: the app was restarted", "]\n\n" REMINDS "Go on."));
    k->handoff_from = 0;   /* (another agent than before) */
    send_to(k, "And green.", NULL);
    CHECK(given_as("You are taking over this conversation", "\n\nThe new message:\n\n" REMINDS "And green.") && strstr(given, "Go on.") && !strstr(given, REMINDS "Go on."));
    k->status = TH_RUNNING;
    CHECK(tells(yc_session_lost(k, "gone"), "\n\nThe new message:\n\n" REMINDS "And green.", REMINDS "Go on."));
    k->session = yb_strdup("k3");

    /* put into the turn that runs; when that had ended, the person's words wait for one of their own */
    k->drv = &keeps_it;
    CHECK(GIVES(k, "No, teal.", REMINDS "No, teal.") && k->items[k->nitems - 1].kind == IT_STEER && !k->nqueue);
    char *was = yb_strdup(given);
    yc_ev_steer_failed(k, was);
    free(was);
    CHECK(k->nqueue == 1 && !strcmp(k->queue[0].text, "No, teal.") && k->items[k->nitems - 1].status == TS_SKIPPED);
    k->keeps = false;   /* (made the main one while its agent works: that has none of the tools yet) */
    CHECK(GIVES(k, "Or grey.", "Or grey."));
    k->drv = NULL;
    k->status = TH_IDLE;
    m = yc_msg_new(CMD_GROUP);   /* (a project group's: a member's file went by its folder) */
    m->i1 = YC_GROUP_NEW;
    m->s1 = yb_strdup("shop");
    m->s2 = yb_printf("[%lld]", (long long)lp);
    yc_core_handle(m);
    yc_msg_free(m);
    CHECK(loop_until(group_made));
    yc_thread *g = grouped() ? a_thread(grouped()->id, "the shop") : NULL;
    if (g) {
        CHECK(lead_cmd(CMD_LEAD, g->project, YC_LEADCMD_KEEPER, 0, g->id, NULL) == YC_LEADNO_OK);
        g->driver = &keeps_it;
        g->drv = &keeps_it;
        g->status = TH_RUNNING;
        g->keeps = true;
        was = yb_printf(REMINDS "See @%s/a.c", p->path);
        CHECK(GIVES(g, "See @api/a.c", was));
        yc_ev_steer_failed(g, was);
        free(was);
        CHECK(g->nqueue == 1 && !strcmp(g->queue[0].text, "See @api/a.c") && g->items[g->nitems - 1].status == TS_SKIPPED);
        g->drv = NULL;
        g->status = TH_IDLE;
    }

    /* one opened to keep it: the main conversation before its first words, so its agent begins with its part (in its system prompt: nothing but the line stands
     * before them); whoever it was before is told with its next message. Not asked for: a conversation as any */
    ya_agent *its = (ya_agent *)yc_agent_find("claude-code");
    const ya_driver *real = its->driver;
    its->driver = &keeps_it;
    opened_to_keep(lp, "{\"model\":\"haiku\",\"keeps\":true}", "Make it pink.");
    CHECK(loop_until(kept_anew) && given_as(REMINDS "Make it pink.", NULL) && CORE.threads->keeps && tells(yc_lead_brief(CORE.threads), "You lead this project for the person", NULL));
    k->handoff_from = -1;   /* (its session came back) */
    they_say(k, "Make it blue.", NULL, false);   /* (its turn is not ended: what waits in its queue would begin, by that timer) */
    CHECK(loop_until(was_given) && given_as("[From ycode: you no longer keep this project's list of work", "]\n\nMake it blue."));
    const int64_t keeper = yc_lead_of(lp)->thread;
    opened_to_keep(lp, "{\"model\":\"haiku\"}", "Make it black.");
    CHECK(loop_until(was_given) && given_as("Make it black.", NULL) && yc_lead_of(lp)->thread == keeper && CORE.threads->id != keeper);
    its->driver = real;
    yb_replace(&given, NULL);
    yc_leads_close();
    yc_leads_free();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* plan 30: what was done and is not committed could not be merged. The program commits it at the end of its turn, with the message the one who did it wrote; what is no work of its own,
 * or not to be committed unasked, it leaves. When nothing is committed then, that one is told, once, before anyone is asked to judge it; and as long as it is so it does not pass, whoever
 * says so. Seen to by somebody else: found by the next look */
static bool w_loose(void) { return lw->state == YC_WORK_BACK && (lw->flags & YC_WORKF_LOOSE); }
static bool w_whole(void) { return lw->state == YC_WORK_BACK && !(lw->flags & YC_WORKF_LOOSE); }
static void ends(yc_thread *t, const char *words) {   /* the turn that runs, with these; what is given to it after that is new */
    says(t, IT_TEXT, words);
    yb_replace(&given, NULL);
    yc_ev_turn_ended(t, "end_turn", NULL);
}
static const char *setup;   /* what a worktree's setup does there before the work begins, NULL nothing */
static yc_thread *does_one(yc_lead *l, yc_thread *k, ya_driver *d, const char *title, const char *root, const char *tree, const char *branch) {   /* an item of that title, being done in that worktree: lw */
    char cmds[1500], *add = yb_printf("{\"add\":[{\"title\":\"%s\",\"said\":\"make it %s\"}]}", title, title);
    snprintf(cmds, sizeof cmds, "git worktree add -q -b %s '%s'", branch, tree);
    run_git(root, cmds);
    CHECK(WORK(YC_WORKCMD_SET, 0, add) == YC_LEADNO_OK);
    free(add);
    yc_thread *t = a_thread(lp, title);
    t->driver = d;
    t->worktree = yb_strdup(tree);
    t->driven = t->origin = k->id;
    t->report_quiet = true;   /* (as yc_work_thread's: the list says how it ends) */
    lw = l->works[l->nworks - 1];
    lw->state = YC_WORK_DOING;
    lw->thread = t->id;
    lw->tree = yb_strdup(tree); lw->branch = yb_strdup(branch); lw->base = yc_git_head_oid(tree, NULL);
    lw->changed = true;
    lw->untold = 0;
    lw->told = lw->nsaid;
    yc_lead_save(l);
    if (setup) run_git(tree, setup);
    yb_replace(&given, NULL);
    yc_work_say(t, "Do it.", YC_CARD_TASK);
    CHECK(loop_until(was_given) && !strcmp(given, "Do it."));
    return t;
}
static bool says_git(const char *dir, const char *cmd, const char *what) {   /* git, asked that there, says so */
    char *line = yb_printf("git -C '%s' %s", dir, cmd), *out = NULL, *argv[] = { "sh", "-c", line, NULL };
    yb_run(dir, argv, NULL, &out, 1 << 16);
    size_t n = out ? strlen(out) : 0;
    while (n && out[n - 1] == '\n') out[--n] = 0;
    const bool ok = out ? !strcmp(out, what) : !*what;
    if (!ok) printf("  (git %s: %s)\n", cmd, out ? out : "nothing");
    free(out);
    free(line);
    return ok;
}
static bool log_has(int kind, int whose, int times) {   /* the list's record has so many of these */
    size_t n = 0;
    char *log = yc_store_lead_log_json(lp, 0, &n), one[60];
    int found = 0;
    snprintf(one, sizeof one, whose ? "\"kind\":%d,\"whose\":%d," : "\"kind\":%d,", kind, whose);
    for (const char *p = log; p && (p = strstr(p, one)); p += strlen(one)) found++;
    if (found != times) printf("  (%s %d times: %s)\n", one, found, log ? log : "no log");
    free(log);
    return found == times;
}

static bool log_says(const char *what) {
    size_t n = 0;
    char *log = yc_store_lead_log_json(lp, 0, &n);
    const bool yes = log && strstr(log, what);
    if (!yes) printf("  (no %s: %s)\n", what, log ? log : "no log");
    free(log);
    return yes;
}

static void test_uncommitted(const char *dir) {
    char path[1100], root[1100], tree[1200], other[1200];
    snprintf(path, sizeof path, "%s/loose.db", dir);
    snprintf(root, sizeof root, "%s/loose", dir);
    snprintf(tree, sizeof tree, "%s/loose-blue", dir);
    snprintf(other, sizeof other, "%s/loose-green", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    run_git(root, "git init -q -b main && git config user.name t && git config user.email t@t && echo one > a.txt && echo 1 > lock.txt && git add -A && git commit -qm one");
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_leads_init(&CORE.loop);
    ya_driver keeps_it = YA_DRIVER_CLAUDE;
    keeps_it.prompt = keep_prompt;
    yc_thread *k = a_thread(lp, "main");
    CHECK(KEEP(k->id) == YC_LEADNO_OK);
    yc_lead *l = yc_lead_of(lp);
    k->turn = 1; k->status = TH_RUNNING;   /* (its reports wait in its queue) */
    yc_leads_start();

    /* its turn ends with files changed: committed for it, with the message it wrote, which is no part of its account */
    yc_thread *t = does_one(l, k, &keeps_it, "blue", root, tree, "ycode/blue");
    run_git(tree, "echo blue >> a.txt && echo new > b.txt");
    /* (a task it started that goes on: it is not done with it, however long that takes; docs/design/agent/tasks.md TK7) */
    char *no = NULL;
    yb_replace(&t->config_json, "[{\"id\":\"mode\",\"category\":\"mode\",\"currentValue\":\"bypassPermissions\"}]");
    yc_queues_init(&CORE.loop);   /* (its end is a report) */
    yc_tasks_go();
    yc_task *task = yc_task_start(t, "the tests", "sleep 60", 0, 5, &no);
    CHECK(task && yc_tasks_on(t));
    if (task) yc_task_heard(task, false);   /* (its call has been answered) */
    ends(t, "It is blue.\n\nCommit message:\n\nMake it blue\n\nIt was one before.");
    t->ended_at = yb_now() - 3600;
    for (const double end = yb_now() + 1.5; yb_now() < end; uv_sleep(5)) uv_run(&CORE.loop, UV_RUN_NOWAIT);
    CHECK(lw->state == YC_WORK_DOING && yc_tasks_on(t) && !lw->report);
    if (task) yc_task_stop(task, false);   /* (it is told how it ended, and says its last word then) */
    CHECK(loop_until(was_given) && strstr(given, "was stopped by the person") && lw->state == YC_WORK_DOING);
    ends(t, "It is blue.\n\nCommit message:\n\nMake it blue\n\nIt was one before.");
    yc_queues_close();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    CHECK(loop_until(w_whole) && !given && says_git(tree, "log -1 --format=%an/%B", "t/Make it blue\n\nIt was one before.") && says_git(tree, "status --porcelain", "") && says_git(tree, "show --name-only --format= HEAD", "a.txt\nb.txt"));
    CHECK(lw->report && !strcmp(lw->report, "It is blue.") && lw->begun && strlen(lw->begun) == 40 && log_has(YC_WL_URGED, YC_BY_APP, 0) && log_has(YC_WL_BACK, YC_BY_WORKER, 1) && !strcmp(lw->files, "a.txt +1 -0\nb.txt +1 -0"));
    CHECK(k->nqueue == 1 && strstr(k->queue[0].text, "Commits: 1. Files changed and not committed: 0.") && strstr(k->queue[0].text, " one\n+blue\n") && !strstr(k->queue[0].text, "Commit message") && !strstr(k->queue[0].text, "hooks"));
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":1,\"verdict\":\"return\",\"wrong\":\"Bluer.\"}]}") == YC_LEADNO_OK && loop_until(was_given) && given_as("Bluer.", NULL));   /* (the person's own words) */
    /* without a message: the item's title. The repository's hooks are not run: said */
    run_git(root, "printf '#!/bin/sh\\necho ran > \"$(git rev-parse --show-toplevel)/hook-ran\"\\nexit 1\\n' > .git/hooks/pre-commit && chmod +x .git/hooks/pre-commit");
    run_git(tree, "echo bluer >> a.txt && git add a.txt");
    ends(t, "Bluer.");
    CHECK(loop_until(w_whole) && says_git(tree, "log -1 --format=%B", "blue") && says_git(tree, "status --porcelain", "") && says_git(tree, "rev-list --count main..HEAD", "2") && strstr(k->queue[0].text, "Commits: 2. ") && strstr(k->queue[0].text, "none of the repository's git hooks run"));
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":1,\"verdict\":\"pass\"}]}") == YC_LEADNO_OK && lw->state == YC_WORK_DONE);
    run_git(root, "rm .git/hooks/pre-commit");

    /* what its setup changed is not its own, and what may be a key is not committed unasked: named, for the one who judges it */
    setup = "echo locked >> lock.txt && echo made > made.txt";
    t = does_one(l, k, &keeps_it, "green", root, other, "ycode/green");
    setup = NULL;
    run_git(other, "echo green >> a.txt && echo KEY=1 > .env");
    ends(t, "It is green.");
    CHECK(loop_until(w_whole) && !given && says_git(other, "show --name-only --format= HEAD", "a.txt") && says_git(other, "status --porcelain", " M lock.txt\n?? .env\n?? made.txt"));
    CHECK(strstr(k->queue[0].text, "Commits: 1. Files changed and not committed: 1.\n  a.txt +1 -0\nNot committed, and so not part of what would be merged:\n  .env: by its name, a key or a password is in it\nNot counted: 2 not committed either"));
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":2}]}") == YC_LEADNO_OK);

    /* nothing of it can be committed (a signature nobody gives): told to see to it, once; then it is back, and does not pass */
    snprintf(tree, sizeof tree, "%s/loose-teal", dir);
    run_git(root, "git config commit.gpgsign true && git config gpg.program false");
    t = does_one(l, k, &keeps_it, "teal", root, tree, "ycode/teal");
    run_git(tree, "echo teal >> a.txt && echo new > b.txt");
    ends(t, "It is teal.");
    CHECK(loop_until(was_given) && given_as("[From ycode: nothing of item #3 is committed.", "add only what is new.") && strstr(given, "\n  a.txt +1 -0\n  b.txt +1 -0\n\nycode could not commit it: error: gpg failed to sign") && strstr(given, ", branch ycode/teal, and"));
    CHECK(lw->state == YC_WORK_DOING && (lw->flags & YC_WORKF_URGED) && log_has(YC_WL_URGED, YC_BY_APP, 1) && list_says("\"flags\":512") && says_git(tree, "status --porcelain", " M a.txt\n?? b.txt"));
    ends(t, "I may not either.");
    CHECK(loop_until(w_loose) && !(lw->flags & YC_WORKF_URGED) && lw->report && !strcmp(lw->report, "It is teal.\n\n---\n\nI may not either.") && !given && log_has(YC_WL_URGED, YC_BY_APP, 1));
    CHECK(strstr(k->queue[0].text, "Commits: 0. Files changed and not committed: 2.") && strstr(k->queue[0].text, "it cannot pass"));
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":3,\"verdict\":\"pass\"}]}") == YC_LEADNO_BAD && w_loose() && list_says("\"flags\":256"));
    /* returned, and still not: the main conversation's to deal with, not told by ycode again */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":3,\"verdict\":\"return\",\"wrong\":\"Commit it.\"}]}") == YC_LEADNO_OK && loop_until(was_given) && strstr(given, "Commit it."));
    ends(t, "I still may not.");
    CHECK(loop_until(w_loose) && !lw->job && !strcmp(lw->report, "I still may not.") && !given && log_has(YC_WL_URGED, YC_BY_APP, 1));
    /* somebody else commits it: what is asked for next is looked at anew (the main conversation had said nothing of it: it is another thing now) */
    lw->flags |= YC_WORKF_SILENT;
    run_git(tree, "git add -A && git -c commit.gpgsign=false commit -qm teal");
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":3,\"verdict\":\"pass\"}]}") == YC_LEADNO_BAD && w_loose() && loop_until(w_whole) && lw->tip && strcmp(lw->tip, lw->base) && !(lw->flags & (YC_WORKF_EMPTY | YC_WORKF_SILENT)));
    /* ... and the main conversation told of it anew, with the change itself: it was told that it cannot pass */
    CHECK(strstr(k->queue[0].text, "I still may not.\n\nIts change:\n\n```diff\ndiff --git a/a.txt b/a.txt\n") && strstr(k->queue[0].text, "+new\n```\n\nJudge it with"));
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":3,\"verdict\":\"pass\"}]}") == YC_LEADNO_OK && lw->state == YC_WORK_DONE);
    /* changed once more, and it still cannot be committed: there is something of it that could be merged; whoever judges it is told why the rest is not in it */
    yb_replace(&given, NULL);
    yc_work_say(t, "And more teal.", NULL);
    CHECK(loop_until(was_given) && lw->state == YC_WORK_DOING);
    run_git(tree, "echo tealer >> a.txt");
    ends(t, "Tealer.");
    CHECK(loop_until(w_whole) && !given && !strcmp(lw->report, "Tealer.") && strstr(k->queue[0].text, "Commits: 1. Files changed and not committed: 1.") && strstr(k->queue[0].text, "ycode could not commit it: ") && !strstr(k->queue[0].text, "+tealer\n"));   /* (what would be merged: its commits) */
    run_git(root, "git config commit.gpgsign false");

    /* asked of the pool's side alone: how it was is not known, and the worktree was not made for the item; in the middle of a merge */
    yc_lead_commits c = { .tree = tree, .index = path, .message = "x" };
    snprintf(path, sizeof path, "%s/loose.idx", dir);
    yc_lead_commit(&c);
    CHECK(c.dirty == 1 && !c.took && c.why && strstr(c.why, "not known which of these") && !c.began && !c.since && !yb_fs_exists(path));
    yc_lead_commits_free(&c);
    run_git(tree, "echo tealer | git hash-object -w --stdin > $(git rev-parse --absolute-git-dir)/MERGE_HEAD");
    c = (yc_lead_commits){ .tree = tree, .index = path, .message = "x", .whole = true };
    yc_lead_commit(&c);
    CHECK(c.dirty == 1 && !c.took && c.why && strstr(c.why, "a merge") && says_git(tree, "status --porcelain", " M a.txt"));
    yc_lead_commits_free(&c);
    run_git(tree, "rm $(git rev-parse --absolute-git-dir)/MERGE_HEAD");
    /* only looked at: how many are its own. Then committed; and nothing is left to be */
    c = (yc_lead_commits){ .tree = tree, .index = path, .whole = true };
    yc_lead_commit(&c);
    CHECK(c.dirty == 1 && !c.took && !c.why);
    yc_lead_commits_free(&c);
    c = (yc_lead_commits){ .tree = tree, .index = path, .message = "# tealer\n\nwith \"quotes\"", .whole = true };
    yc_lead_commit(&c);
    CHECK(!c.dirty && c.took == 1 && !c.why && !c.hooks && says_git(tree, "log -1 --format=%B", "# tealer\n\nwith \"quotes\""));
    yc_lead_commits_free(&c);

    /* it only changed what is not its own, and puts it back: nothing of it is to be merged */
    snprintf(other, sizeof other, "%s/loose-red", dir);
    t = does_one(l, k, &keeps_it, "red", root, other, "ycode/red");
    run_git(other, "echo TOKEN=1 > .env");
    ends(t, "It is red already.");
    CHECK(loop_until(was_given) && strstr(given, "\nycode does not commit this by itself:\n  .env: by its name, a key or a password is in it\n"));
    run_git(other, "rm .env");
    ends(t, "Put back.");
    CHECK(loop_until(w_whole) && (lw->flags & YC_WORKF_EMPTY) && WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":4,\"verdict\":\"pass\"}]}") == YC_LEADNO_OK && !yc_lead_work(l, 4) && log_has(YC_WL_MERGED, YC_BY_APP, 1));

    yb_replace(&given, NULL);
    yc_leads_close();
    yc_leads_free();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

static bool waits_why(yc_lead *l, int whom, int why) { const yc_wait q = yc_work_waits(l, lw); if (q.whom != whom || q.why != why) printf("  (whom %d, why %d)\n", q.whom, q.why); return q.whom == whom && q.why == why; }
/* what passed goes into the main branch (core/lead/land.c; docs/design/lead/merge.md MG0) */
static void none_wait(yc_thread *t) { while (t->nqueue) { t->nqueue--; free(t->queue[t->nqueue].text); free(t->queue[t->nqueue].files); free(t->queue[t->nqueue].cards); } }
static int64_t landing_item;
static yc_thread *landing_keeper;   /* at work while something comes back to it: its reports wait in its queue */
static bool is_in(void) { return !yc_lead_work(yc_lead_of(lp), landing_item); }
static bool w_unmerged(void) { return lw->land && lw->land != YC_LAND_BUSY && !lw->job; }
static bool w_passed_on(void) { return lw->state != YC_WORK_DONE; }
static bool w_busy(void) { return lw->land == YC_LAND_BUSY; }
static bool w_refused(void) { return !is_in() && w_unmerged(); }   /* (it may have gone in after all, and lw with it) */
static bool w_in_the_way(void) { return w_refused() && strstr(lw->unmerged, "\x1f" "c.txt"); }
static yc_thread *landing_does(yc_lead *l, yc_thread *k, ya_driver *d, const char *title, const char *root, char *tree, size_t cap) {
    char branch[80];
    snprintf(tree, cap, "%s-%s", root, title);
    snprintf(branch, sizeof branch, "ycode/%s", title);
    yc_thread *t = does_one(l, k, d, title, root, tree, branch);
    yb_replace(&lw->main, "main");
    landing_item = lw->id;
    return t;
}
static void landing_passes(yc_thread *t, const char *tree, const char *cmds, const char *said) {   /* it does that, and it passes */
    char judge[100];
    landing_keeper->status = TH_RUNNING;
    run_git(tree, cmds);
    ends(t, said);
    CHECK(loop_until(w_whole) && !given);
    snprintf(judge, sizeof judge, "{\"judge\":[{\"id\":%lld,\"verdict\":\"pass\"}]}", (long long)landing_item);
    CHECK(WORK(YC_WORKCMD_SET, 0, judge) == YC_LEADNO_OK && lw->state == YC_WORK_DONE);
    landing_keeper->status = TH_IDLE;
}
#define LAND_IT WORK(YC_WORKCMD_LAND, landing_item, NULL)

static void test_landing(const char *dir) {
    char path[1100], root[1100], tree[1300];
    snprintf(path, sizeof path, "%s/landing.db", dir);
    snprintf(root, sizeof root, "%s/landing", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
#define SUB "git -c protocol.file.allow=always submodule "
    run_git(root, "git init -q -b main ../landing-lib && cd ../landing-lib && git config user.name t && git config user.email t@t && echo 1 > lib.txt && git add -A && git commit -qm lib && cd - && git init -q -b main && "
                  "git config user.name t && git config user.email t@t && printf 'one\\n' > a.txt && echo b > b.txt && " SUB "add ../landing-lib deps/lib && git -C deps/lib config user.name t && git -C deps/lib config user.email t@t && git add -A && git commit -qm one");
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_leads_init(&CORE.loop);
    ya_driver keeps_it = YA_DRIVER_CLAUDE;
    keeps_it.prompt = keep_prompt;
    yc_thread *k = landing_keeper = a_thread(lp, "main");
    CHECK(KEEP(k->id) == YC_LEADNO_OK);
    yc_lead *l = yc_lead_of(lp);
    k->turn = 1; k->status = TH_RUNNING;   /* (its reports wait in its queue) */
    yc_leads_start();
    const unsigned long landed = yc_leads_count.landed, came = yc_leads_count.brought;

    /* the main branch is where it was: a fast-forward. While something is at work in the project's folder it waits for that, but where the person has it done now */
    yc_thread *t = landing_does(l, k, &keeps_it, "ff", root, tree, sizeof tree);
    landing_passes(t, tree, "echo two >> a.txt", "Done.");
    k->status = TH_RUNNING;
    CHECK(waits_why(l, YC_FOR_PERSON, YC_WAIT_MERGE) && LAND_IT == YC_LEADNO_OK && loop_until(w_busy) && waits_why(l, YC_FOR_APP, YC_WAIT_BUSY) && says_git(root, "log --format=%s", "one") && list_says("\"land\":1"));
    lead_how = 1;
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "log --format=%s", "ff\none") && says_git(root, "status --porcelain", "") && says_git(root, "symbolic-ref --short HEAD", "main") && log_has(YC_WL_MERGED, YC_BY_APP, 1) && log_has(YC_WL_BROUGHT, YC_BY_APP, 0));

    /* it had moved: brought into its worktree, whoever did it is asked, and it is merged when that ends. Nobody is told, nobody judges it */
    t = landing_does(l, k, &keeps_it, "moved", root, tree, sizeof tree);
    landing_passes(t, tree, "echo c > c.txt", "Done.");
    run_git(root, "echo theirs >> b.txt && git commit -qam 'Their b'");
    k->status = TH_IDLE;
    const int told = k->nqueue;
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(was_given) && strstr(given, "What came in, 1 commit:") && strstr(given, " Their b\n") && !strstr(given, "In conflict") && !strstr(given, "both of you changed") && waits_why(l, YC_FOR_WORKER, YC_WAIT_CATCH) && log_has(YC_WL_BROUGHT, YC_BY_APP, 1));
    CHECK(says_git(root, "log -1 --format=%s", "Their b") && says_git(tree, "log -1 --format=%s", "Merge branch 'main' into ycode/moved"));
    run_git(tree, "echo cc >> c.txt");   /* (it mends something: committed, and merged with it) */
    ends(t, "It holds; I ran the tests.");
    CHECK(loop_until(is_in) && says_git(root, "show HEAD:c.txt", "c\ncc") && says_git(root, "show HEAD:b.txt", "b\ntheirs") && says_git(root, "status --porcelain", "") && log_has(YC_WL_HOLDS, YC_BY_WORKER, 1) && k->nqueue == told);

    /* the same line changed on both sides: settled in the file, no git of its own */
    t = landing_does(l, k, &keeps_it, "both", root, tree, sizeof tree);
    landing_passes(t, tree, "echo mine > a.txt", "Done.");
    run_git(root, "echo theirs > a.txt && git commit -qam 'Their a'");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(was_given) && strstr(given, "Files that both of you changed:\n") && strstr(given, "In conflict:\n") && strstr(given, "a.txt\n") && says_git(tree, "status --porcelain", "UU a.txt"));
    ends(t, "I looked at it.");   /* (the marks are there still: back, as anything that is not right) */
    k->status = TH_RUNNING;
    CHECK(loop_until(w_whole) && k->nqueue && strstr(k->queue[k->nqueue - 1].text, "the conflict in a.txt is not settled") && strstr(k->queue[k->nqueue - 1].text, "It had passed and was to be merged") && says_git(root, "log -1 --format=%s", "Their a"));
    char judge[160];
    snprintf(judge, sizeof judge, "{\"judge\":[{\"id\":%lld,\"verdict\":\"return\",\"wrong\":\"Settle it.\"}]}", (long long)landing_item);
    CHECK(WORK(YC_WORKCMD_SET, 0, judge) == YC_LEADNO_OK && loop_until(was_given));
    run_git(tree, "echo both > a.txt");
    ends(t, "Settled.");
    CHECK(loop_until(w_whole));
    CHECK(!yc_lead_half(tree) && says_git(tree, "status --porcelain", "") && says_git(tree, "log -1 --format=%s", "Merge branch 'main' into ycode/both"));
    k->status = TH_IDLE;
    snprintf(judge, sizeof judge, "{\"judge\":[{\"id\":%lld,\"verdict\":\"pass\"}]}", (long long)landing_item);
    CHECK(WORK(YC_WORKCMD_SET, 0, judge) == YC_LEADNO_OK && waits_why(l, YC_FOR_PERSON, YC_WAIT_MERGE) && LAND_IT == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "show HEAD:a.txt", "both"));   /* (it was the person who returned it: said once more) */

    /* what the person has there and did not commit is not written over: said, and merged by itself once that is away */
    t = landing_does(l, k, &keeps_it, "dirty", root, tree, sizeof tree);
    landing_passes(t, tree, "echo more >> b.txt && echo d > d.txt", "Done.");
    run_git(root, "echo mine > d.txt && echo other > untouched.txt");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(w_unmerged) && lw->land == YC_LAND_DIRTY && strstr(lw->unmerged, "core-land-dirty\x1f" "1\x1f" "d.txt") && waits_why(l, YC_FOR_PERSON, YC_WAIT_UNMERGED) && lw->asked && says_git(root, "status --porcelain", "?? d.txt\n?? untouched.txt"));
    run_git(root, "rm d.txt");
    yc_git_changed_at(root);
    CHECK(loop_until(is_in) && says_git(root, "log -1 --format=%s", "dirty") && says_git(root, "status --porcelain", "?? untouched.txt"));
    run_git(root, "rm untouched.txt");

    /* its folder is at another branch: not into that one unasked */
    t = landing_does(l, k, &keeps_it, "branch", root, tree, sizeof tree);
    landing_passes(t, tree, "echo e > e.txt", "Done.");
    run_git(root, "git checkout -q -b elsewhere");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(w_unmerged) && lw->land == YC_LAND_BRANCH && strstr(lw->unmerged, "elsewhere\x1f" "main") && says_git(root, "log -1 --format=%s", "dirty"));
    lead_how = 1;
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "log -1 --format=%s elsewhere", "branch") && says_git(root, "log -1 --format=%s main", "dirty"));
    run_git(root, "git checkout -q main && git merge -q elsewhere");

    /* in the main branch, and it does not hold after all (CI, once it was pushed): the main conversation returns it, whoever did it goes on. Not one that never was; refused, it stays where it is */
    char red[200];
    CHECK(tool_says(k, "set_work", "{\"judge\":[{\"id\":77,\"verdict\":\"return\",\"wrong\":\"x\"}]}", true, "", "there is no #77"));
    snprintf(red, sizeof red, "{\"judge\":[{\"id\":%lld,\"verdict\":\"return\"}]}", (long long)landing_item);
    CHECK(tool_says(k, "set_work", red, true, "", "say in wrong what is wrong") && is_in() && yc_store_work_state(l->id, landing_item) == YC_WORK_MERGED);
    snprintf(red, sizeof red, "{\"judge\":[{\"id\":%lld,\"verdict\":\"return\",\"wrong\":\"CI: e is not E\"}]}", (long long)landing_item);
    CHECK(tool_says(k, "set_work", red, false, "", " returned, though it was finished: its conversation goes on with it") && !is_in());
    lw = yc_lead_work(l, landing_item);
    CHECK(loop_until(was_given) && given_as("[From ycode: the main conversation on item #", "and the message.") && strstr(given, "in the main branch since: it does not hold after all") && strstr(given, "CI: e is not E\n\nBefore anything else merge") &&
          lw->thread == t->id && lw->backs == 1 && !lw->again && !lw->ended && log_has(YC_WL_RETURNED, YC_BY_LEAD, 1));
    landing_passes(t, tree, "git merge -q main && echo E > e.txt", "Mended.");
    /* merged with something to follow: the main conversation is told once it is in, and only then */
    lw->then = yb_strdup("push it");
    lw->changed = true;
    k->queue_held = true;   /* (what is told waits in its queue) */
    CHECK(lw->files && !strcmp(lw->files, "e.txt +1 -1") && LAND_IT == YC_LEADNO_OK && !k->nqueue && loop_until(is_in) && says_git(root, "show HEAD:e.txt", "E"));
    CHECK(k->nqueue == 1 && strstr(k->queue[0].text, " is in the main branch now.") && strstr(k->queue[0].text, "\n> push it\n") && strstr(k->queue[0].cards, "\"kind\":\"merged\"") && !yc_lead_woke(k, k->queue[0].cards));
    none_wait(k);
    k->queue_held = false;

    /* a submodule's commit that is nowhere but in its worktree: brought along, and the branch that is checked out there goes with it. By itself, as the list is set to */
    CHECK(lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"lands\":true}") == YC_LEADNO_OK && l->lands && list_says("\"lands\":true"));
    t = landing_does(l, k, &keeps_it, "sub", root, tree, sizeof tree);
    run_git(tree, SUB "update -q --init && cd deps/lib && git config user.name t && git config user.email t@t && echo 2 >> lib.txt && git commit -qam 'Lib two'");
    ends(t, "Done.");
    k->status = TH_RUNNING;
    CHECK(loop_until(w_whole));
    k->status = TH_IDLE;
    snprintf(judge, sizeof judge, "{\"judge\":[{\"id\":%lld,\"verdict\":\"pass\"}]}", (long long)landing_item);
    CHECK(WORK(YC_WORKCMD_SET, 0, judge) == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "log -1 --format=%s", "sub") && says_git(root, "-C deps/lib log -1 --format=%D/%s", "HEAD -> main/Lib two") && says_git(root, "-C deps/lib for-each-ref '--format=%(refname) %(subject)' refs/ycode", "refs/ycode/list/6 Lib two") && says_git(root, "status --porcelain", ""));
    CHECK(lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"lands\":false}") == YC_LEADNO_OK && !l->lands);

    /* both sides moved it: a conflict that no file has. Not settled until what is checked out there has both; then it goes in, and the person's own copy stays where it is, as they changed something in it */
    t = landing_does(l, k, &keeps_it, "subs", root, tree, sizeof tree);
    landing_passes(t, tree, "git clone -q ../landing/deps/lib deps/lib && cd deps/lib && git config user.name t && git config user.email t@t && echo mine > mine.txt && git add -A && git commit -qm 'Lib mine'", "Done.");
    run_git(root, "cd deps/lib && echo theirs > theirs.txt && git add -A && git commit -qm 'Lib theirs' && cd ../.. && git commit -qam 'Their lib'");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(was_given) && strstr(given, "In conflict:\n") && strstr(given, "deps/lib\n") && says_git(tree, "-C deps/lib log -1 --format=%s", "Lib mine"));
    k->status = TH_RUNNING;
    ends(t, "Fine.");
    CHECK(loop_until(w_whole) && strstr(k->queue[k->nqueue - 1].text, "the conflict in the submodule deps/lib is not settled"));
    snprintf(judge, sizeof judge, "{\"judge\":[{\"id\":%lld,\"verdict\":\"return\",\"wrong\":\"Settle it.\"}]}", (long long)landing_item);
    CHECK(WORK(YC_WORKCMD_SET, 0, judge) == YC_LEADNO_OK && loop_until(was_given));
    run_git(tree, "cd deps/lib && git merge -q --no-edit $(git -C ../.. ls-tree MERGE_HEAD deps/lib | cut -d' ' -f3 | cut -f1)");
    ends(t, "Settled.");
    snprintf(judge, sizeof judge, "{\"judge\":[{\"id\":%lld,\"verdict\":\"pass\"}]}", (long long)landing_item);
    CHECK(loop_until(w_whole) && !yc_lead_half(tree) && WORK(YC_WORKCMD_SET, 0, judge) == YC_LEADNO_OK);
    k->status = TH_IDLE;
    run_git(root, "echo wip >> deps/lib/lib.txt");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "log -1 --format=%s", "Merge branch 'main' into ycode/subs") && says_git(root, "-C deps/lib log -1 --format=%s", "Lib theirs"));
    run_git(root, "cd deps/lib && git checkout -q lib.txt && git merge -q --ff-only refs/ycode/list/7 && test -f mine.txt && test -f theirs.txt && cd ../.. && test -z \"$(git status --porcelain)\"");

    /* its branch is not what was judged (the main branch was brought in, and the app went before anybody was told): whoever did it is asked */
    t = landing_does(l, k, &keeps_it, "later", root, tree, sizeof tree);
    landing_passes(t, tree, "echo f > f.txt", "Done.");
    run_git(tree, "echo g > g.txt && git add -A && git commit -qm g");
    k->status = TH_IDLE;
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(was_given) && strstr(given, "otherwise than when you finished"));
    ends(t, "Not ready: g is not mine.");
    k->status = TH_RUNNING;
    CHECK(loop_until(w_whole) && WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":8}]}") == YC_LEADNO_OK);

    /* the main branch moves each time: brought in so many times, then it is the person's to say. Its conversation deleted: another one's, in the same worktree */
    t = landing_does(l, k, &keeps_it, "chase", root, tree, sizeof tree);
    landing_passes(t, tree, "echo h > h.txt", "Done.");
    run_git(root, "git commit -q --allow-empty -m 0");
    CHECK(LAND_IT == YC_LEADNO_OK);
    for (int i = 0; i < YC_LAND_TRIES; i++) {
        CHECK(loop_until(was_given) && strstr(given, "What came in, 1 commit:"));
        run_git(root, "git commit -q --allow-empty -m more");
        ends(t, "It holds.");
    }
    CHECK(loop_until(w_unmerged) && lw->land == YC_LAND_MOVING && lw->moved == YC_LAND_TRIES && !given);
    yc_thread_delete(t);
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(w_passed_on) && lw->report && !strcmp(lw->report, YC_T("core-land-anew")) && log_has(YC_WL_AGAIN, YC_BY_APP, 1) && (lw->flags & YC_WORKF_LAND));
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":9}]}") == YC_LEADNO_OK);

    CHECK(yc_leads_count.landed == landed + 8 && yc_leads_count.brought >= came + 3);
    yb_replace(&given, NULL);
    yc_leads_close();
    yc_leads_free();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* ... with a submodule that the project's folder does not have yet: its repository goes there with it. Its remote is nowhere: the commit is in the item's worktree and in no other place */
#define NEW_SUB(at) "git init -q -b main " at " && git -C " at " config user.name t && git -C " at " config user.email t@t && echo " at " > " at "/x.txt && git -C " at " add -A && git -C " at " commit -qm 'First " at "' && "
#define NOWHERE "https://nowhere.invalid/"
static void test_landing_new_subs(const char *dir) {
    char path[1100], root[1100], tree[1300], in[1400];
    snprintf(path, sizeof path, "%s/newsubs.db", dir);
    snprintf(root, sizeof root, "%s/newsubs", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    run_git(root, "git init -q -b main && git config user.name t && git config user.email t@t && echo a > a.txt && git add -A && git commit -qm one");
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_leads_init(&CORE.loop);
    ya_driver keeps_it = YA_DRIVER_CLAUDE;
    keeps_it.prompt = keep_prompt;
    yc_thread *k = landing_keeper = a_thread(lp, "main");
    CHECK(KEEP(k->id) == YC_LEADNO_OK);
    yc_lead *l = yc_lead_of(lp);
    k->turn = 1; k->status = TH_RUNNING;
    yc_leads_start();

    /* one with another in it: both are checked out there, at their commits, with the addresses that .gitmodules has, and hold when the worktree is gone */
    yc_thread *t = landing_does(l, k, &keeps_it, "kit", root, tree, sizeof tree);
    landing_passes(t, tree, NEW_SUB("deps/kit") "cd deps/kit && " NEW_SUB("in") "git submodule add " NOWHERE "in.git in && git commit -qam 'Kit with in' && cd ../.. && git submodule add " NOWHERE "old.git deps/kit && git config -f .gitmodules submodule.deps/kit.url " NOWHERE "kit.git", "Done.");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "log -1 --format=%s", "kit"));
    run_git(root, "git worktree remove --force ../newsubs-kit && test -f deps/kit/.git && test -f deps/kit/in/x.txt && test -z \"$(git submodule status --recursive | grep '^[-+U]')\" && git -C deps/kit fsck && git -C deps/kit/in fsck");
    CHECK(says_git(root, "status --porcelain", "") && says_git(root, "-C deps/kit log -1 --format=%s", "Kit with in") && says_git(root, "-C deps/kit log -1 --format=%s main", "Kit with in") && says_git(root, "-C deps/kit/in log -1 --format=%s", "First in"));
    CHECK(says_git(root, "-C deps/kit remote get-url origin", NOWHERE "kit.git") && says_git(root, "-C deps/kit/in remote get-url origin", NOWHERE "in.git") && says_git(root, "-C deps/kit branch -r", ""));

    /* the main branch got one meanwhile: it is in the item's worktree too when that is brought in */
    t = landing_does(l, k, &keeps_it, "other", root, tree, sizeof tree);
    landing_passes(t, tree, "echo b > b.txt", "Done.");
    run_git(root, NEW_SUB("deps/two") "git submodule add " NOWHERE "two.git deps/two && git submodule absorbgitdirs && git commit -qam 'Their two'");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(was_given) && says_git(tree, "-C deps/two log -1 --format=%s", "First deps/two") && says_git(tree, "status --porcelain", ""));
    ends(t, "It holds.");
    CHECK(loop_until(is_in) && says_git(root, "log -1 --format=%s", "Merge branch 'main' into ycode/other") && says_git(root, "status --porcelain", ""));

    /* it is nowhere: which one and which commit is said, and nothing is changed. There again, it goes in */
    t = landing_does(l, k, &keeps_it, "gone", root, tree, sizeof tree);
    landing_passes(t, tree, NEW_SUB("deps/here") NEW_SUB("deps/gone") "git submodule add " NOWHERE "here.git deps/here && git submodule add " NOWHERE "gone.git deps/gone && git add -A && git commit -qm gone && mv deps/gone ../newsubs-aside && mkdir deps/gone", "Done.");
    char *oid = NULL, *rp[] = { "git", "rev-parse", "--short=12", "HEAD:deps/gone", NULL };
    CHECK(yb_run(tree, rp, NULL, &oid, 100) == 0 && oid);
    if (oid) oid[strcspn(oid, "\n")] = 0;
    snprintf(in, sizeof in, "core-land-sub\x1f" "deps/gone\x1f%s", oid ? oid : "?");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(w_refused) && lw->land == YC_LAND_FAILED && strstr(lw->unmerged, in) && waits_why(l, YC_FOR_PERSON, YC_WAIT_UNMERGED));
    CHECK(says_git(root, "log -1 --format=%s", "Merge branch 'main' into ycode/other") && says_git(root, "status --porcelain --ignored", ""));
    run_git(root, "test ! -e deps/gone && test ! -e deps/here && test ! -e .git/modules/deps/gone && test ! -e .git/modules/deps/here && test ! -e .git/ycode-sub");
    free(oid);
    run_git(tree, "rmdir deps/gone && mv ../newsubs-aside deps/gone");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "-C deps/gone log -1 --format=%s", "First deps/gone") && says_git(root, "-C deps/here log -1 --format=%s", "First deps/here") && says_git(root, "status --porcelain", ""));

    /* its worktree is gone, and the address has it: from there */
    t = landing_does(l, k, &keeps_it, "far", root, tree, sizeof tree);
    landing_passes(t, tree, NEW_SUB("../newsubs-far.git") "git -c protocol.file.allow=always submodule add \"$(cd ../newsubs-far.git && pwd)\" deps/far", "Done.");
    run_git(root, "git worktree remove --force ../newsubs-far");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(w_refused) && strstr(lw->unmerged, "core-land-sub\x1f" "deps/far\x1f"));   /* (a repository does not get to name a folder of this computer: git's own rule) */
    run_git(root, "git config --file ../gitconfig protocol.file.allow always");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "-C deps/far log -1 --format=%s", "First ../newsubs-far.git") && says_git(root, "-C deps/far branch -r --contains HEAD", "  origin/HEAD -> origin/main\n  origin/main") && says_git(root, "status --porcelain", ""));
    run_git(root, "rm ../gitconfig");

    /* something of the person's is where it goes (git would merge around it), then where a file of it goes: as it was, and by itself once that is away */
    t = landing_does(l, k, &keeps_it, "way", root, tree, sizeof tree);
    landing_passes(t, tree, NEW_SUB("deps/way") "git submodule add " NOWHERE "way.git deps/way && echo c > c.txt", "Done.");
    run_git(root, "mkdir -p deps/way && echo mine > deps/way/mine.txt");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(w_refused) && lw->land == YC_LAND_DIRTY && strstr(lw->unmerged, "core-land-dirty\x1f" "1\x1f" "deps/way") && says_git(root, "status --porcelain", "?? deps/way/"));
    run_git(root, "rm -r deps/way && echo mine > c.txt");
    yc_git_changed_at(root);
    CHECK(loop_until(w_in_the_way) && says_git(root, "status --porcelain", "?? c.txt"));
    run_git(root, "test ! -e .git/modules/deps/way && rm c.txt");
    yc_git_changed_at(root);
    CHECK(loop_until(is_in) && says_git(root, "-C deps/way log -1 --format=%s", "First deps/way") && says_git(root, "status --porcelain", ""));

    /* a folder of the project's own that is a submodule now */
    run_git(root, "mkdir own && echo own > own/own.txt && git add own && git commit -qm 'A folder'");
    t = landing_does(l, k, &keeps_it, "own", root, tree, sizeof tree);
    landing_passes(t, tree, "git rm -qr own && " NEW_SUB("own") "git submodule add " NOWHERE "own.git own && git commit -qm own", "Done.");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "-C own log -1 --format=%s", "First own") && says_git(root, "status --porcelain", ""));

    /* one put elsewhere: what the person has in the old folder is not touched, and that it did not go along is said */
    t = landing_does(l, k, &keeps_it, "put", root, tree, sizeof tree);
    landing_passes(t, tree, "git clone -q \"$(git -C ../newsubs rev-parse --absolute-git-dir)/../deps/two\" deps/two && git mv deps/two two && echo 2 > two/x.txt && git -C two config user.name t && git -C two config user.email t@t && git -C two commit -qam Second && git add two", "Done.");
    run_git(root, "echo mine > deps/two/mine.txt && git -C deps/two add mine.txt");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(is_in) && says_git(root, "-C deps/two status --porcelain", "A  mine.txt") && says_git(root, "-C deps/two log -1 --format=%s", "First deps/two") && log_says("core-land-left\\u001Ftwo"));

    /* a repository in it that .gitmodules does not name */
    t = landing_does(l, k, &keeps_it, "loose", root, tree, sizeof tree);
    landing_passes(t, tree, NEW_SUB("loose") "git add loose && git commit -qm loose", "Done.");
    CHECK(LAND_IT == YC_LEADNO_OK && loop_until(w_refused) && lw->land == YC_LAND_FAILED && strstr(lw->unmerged, "core-land-sub-unnamed\x1f" "loose"));

    yb_replace(&given, NULL);
    yc_leads_close();
    yc_leads_free();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

static bool at_work(const yc_thread *t) { return t->status == TH_STARTING || t->status == TH_RUNNING; }
static bool quiet(yc_lead *l, yc_thread *k, double secs) {   /* so many seconds later: the list looked at; whether nobody was told anything */
    if (k->ended_at > 0) k->ended_at -= secs;
    for (int i = 0; i < l->nworks; i++) if (l->works[i]->left > 0) l->works[i]->left -= secs;
    yb_replace(&given, NULL);
    yc_lead_due(l);
    yc_leads_run();
    return !given && !k->nqueue && !k->queue_due;
}
/* plan 30 LD9: a conversation of theirs that they had told to wait, handed over. It begins when they say so: not by the main conversation, not by what comes to it, nor when
 * its account's limit resets. Where that was not seen as they handed it over, it says itself that it waits: nothing of it is committed then, nobody has it to judge */
static yc_thread *theirs(ya_driver *d, const char *title, const char *root, const char *tree, const char *branch, const char *said) {
    char cmds[1500];
    snprintf(cmds, sizeof cmds, "git worktree add -q -b %s '%s'", branch, tree);
    run_git(root, cmds);
    yc_thread *t = a_thread(lp, title);
    t->driver = d;
    t->worktree = yb_strdup(tree);
    t->wt_state = YC_WT_READY;
    t->branch = yb_strdup(branch);
    t->turn = 1;
    says(t, IT_USER, said);
    says(t, IT_TEXT, "I would write it in a.txt.");
    return t;
}
static bool w_held(void) { return lw->flags & YC_WORKF_WAITS; }
static bool no_limit(void) { return !new_one->limit_until; }

/* one of ycode's own tools, called as an agent's client calls it: over HTTP, with the token of its conversation */
static struct { uv_tcp_t tcp; uv_connect_t con; char *req; yb_buf in; bool closed; } call;
static void call_room(uv_handle_t *h, size_t want, uv_buf_t *b) { static char room[16384]; (void)h; (void)want; *b = uv_buf_init(room, sizeof room); }
static void call_reads(uv_stream_t *s, ssize_t n, const uv_buf_t *b) { (void)s; if (n > 0) yb_buf_append(&call.in, b->base, (size_t)n); }
static void call_open(uv_connect_t *c, int status) {
    uv_buf_t b = uv_buf_init(call.req, (unsigned)strlen(call.req));
    if (status || uv_try_write(c->handle, &b, 1) != (int)b.len || uv_read_start(c->handle, call_room, call_reads)) printf("  (the tool could not be called)\n");
}
static void call_closes(uv_handle_t *h) { (void)h; call.closed = true; }
static bool call_closed(void) { return call.closed; }
static void (*meanwhile)(void);   /* done over and over until it is answered, NULL nothing */
static bool call_answered(void) {
    if (meanwhile) meanwhile();
    const char *body = call.in.p ? strstr(call.in.p, "\r\n\r\n") : NULL, *len = body ? strstr(call.in.p, "Content-Length: ") : NULL;
    return len && strlen(body + 4) >= (size_t)atoi(len + 16);
}
static char *tool(yc_thread *t, const char *name, const char *args, bool *no) {   /* what it says (and the rest of its answer), malloc'd; no: it is refused */
    struct sockaddr_in to;
    char *body = yb_printf("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s}}", name, args);
    memset(&call, 0, sizeof call);
    call.req = yb_printf("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer %s\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n%s", yc_mcp_token(t->id), (int)strlen(body), body);
    uv_ip4_addr("127.0.0.1", yc_mcp_port(), &to);
    uv_tcp_init(&CORE.loop, &call.tcp);
    uv_tcp_connect(&call.con, &call.tcp, (const struct sockaddr *)&to, call_open);
    CHECK(loop_until(call_answered));
    uv_close((uv_handle_t *)&call.tcp, call_closes);
    CHECK(loop_until(call_closed));
    free(body);
    free(call.req);
    char *said = yb_buf_take(&call.in);
    *no = strstr(said, "\"isError\":true") != NULL;
    return said;
}

static struct { int64_t id, driven; int seen, taken, cap; char *queue; } row;   /* what the database has of a conversation */
static void on_row(void *u, const yc_thread_row *r) { (void)u; if (r->id == row.id) { row.driven = r->driven; row.seen = r->seen_turn; row.taken = r->taken; row.cap = r->cap_wait; yb_replace(&row.queue, r->queue); } }
#define row_of(t) (row.id = (t)->id, row.driven = row.seen = row.taken = -1, yc_store_load_project((t)->project, &(yc_store_load_cb){ on_proj, on_row }, NULL), row)
static bool no_items(void) { return !yc_lead_of(lp)->nworks; }

static void test_waits(const char *dir) {
    char path[1100], root[1100], tree[1200], other[1200], third[1200], fourth[1200];
    snprintf(path, sizeof path, "%s/waits.db", dir);
    snprintf(root, sizeof root, "%s/waits", dir);
    snprintf(tree, sizeof tree, "%s/waits-blue", dir);
    snprintf(other, sizeof other, "%s/waits-green", dir);
    snprintf(third, sizeof third, "%s/waits-teal", dir);
    snprintf(fourth, sizeof fourth, "%s/waits-pink", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    run_git(root, "git init -q -b main && git config user.name t && git config user.email t@t && echo one > a.txt && git add -A && git commit -qm one");
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_leads_init(&CORE.loop);
    yc_queues_init(&CORE.loop);
    ya_driver keeps_it = YA_DRIVER_CLAUDE;
    keeps_it.prompt = keep_prompt;
    keeps_it.steer = keep_steer;
    yc_thread *k = a_thread(lp, "main");
    CHECK(KEEP(k->id) == YC_LEADNO_OK);
    yc_lead *l = yc_lead_of(lp);
    k->turn = 1; k->status = TH_RUNNING;   /* (its reports wait in its queue) */
    yc_leads_start();

    /* put off as it is handed over, with a turn of it running and a message of theirs in its queue: neither that nor the limit that turn meets has it go on */
    yc_thread *t = new_one = theirs(&keeps_it, "blue", root, tree, "ycode/blue", "Make it blue. Tell me first how you would do it.");
    t->turn_open = 1; t->status = TH_RUNNING;
    they_say(t, "And b.txt.", NULL, false);
    CHECK(t->nqueue == 1 && !given && stopped_by(t->id, 0, YC_LEADNO_HELD, "Tell me first how you would do it.", 0) && !l->nworks);
    enum { PUT_OFF = YC_WORKF_TELL | YC_WORKF_LATER | YC_WORKF_HALT | YC_WORKF_WAITS };
    CHECK(taken_as(t->id, YC_HAND_LATER, 1) && lw->flags == PUT_OFF && lw->state == YC_WORK_DOING && lw->thread == t->id && t->driven == k->id && t->queue_held && log_has(YC_WL_LATER, YC_BY_PERSON, 1) && waits_why(l, YC_FOR_PERSON, YC_WAIT_LATER) && !yc_lead_for_person(l));
    t->limit_until = (int64_t)yb_now() + 5;
    ends(t, "I looked.");   /* (that one went well) */
    t->status = TH_RUNNING;
    t->limit_until = (int64_t)yb_now() + 5;
    yc_ev_turn_ended(t, "error", "You have hit your limit.");
    CHECK(t->limit_until && loop_until(no_limit) && t->items[t->nitems - 1].kind == IT_ERROR && !strcmp(t->items[t->nitems - 1].input, "{\"continue_at\":0}"));
    CHECK(quiet(l, k, 5000) && t->nqueue == 1 && lw->flags == PUT_OFF && !yc_lead_goes_on(t));
    /* the main conversation would have it go on: that is not its to say. Nor does it by itself, or by what comes to it */
    CHECK(tool_says(k, "set_work", "{\"start\":[1]}", true, "", "the person put it off: it begins when they say so") && tells(yc_lead_stays(t, k), "Thread ", NULL) && lw->flags == PUT_OFF);
    yc_ev_turn_unasked(t);
    ends(t, "What I had left running is done.");
    yc_queue_report(t, "[A report from ycode: x]", &(yc_card){ .kind = YC_CARD_REPORT, .end = -1, .files = -1 });
    CHECK(quiet(l, k, 5000) && t->nqueue == 2 && lw->flags == PUT_OFF && !lw->job);
    /* over an end of the app */
    yc_lead_save(l);
    yc_leads_free();
    yc_leads_load(0);
    l = yc_lead_of(lp);
    lw = yc_lead_work(l, 1);
    CHECK(lw && lw->flags == PUT_OFF && lw->thread == t->id && quiet(l, k, 0));
    /* they say so: now it is told what it does, and that they said so; then what they had in its queue */
    CHECK(WORK(YC_WORKCMD_READY, 1, NULL) == YC_LEADNO_OK && lw->flags == (YC_WORKF_TELL | YC_WORKF_GOAHEAD) && log_has(YC_WL_GO, YC_BY_PERSON, 1) && loop_until(was_given));
    CHECK(strstr(given, "item #1 of ") && strstr(given, "They have said since that it is to be done now") && !strstr(given, "Waiting for the person") && lw->flags == YC_WORKF_GOAHEAD && waits_why(l, YC_FOR_WORKER, YC_WAIT_WORK));
    run_git(tree, "echo blue >> a.txt");
    ends(t, "It is blue.\n\nCommit message:\n\nMake it blue");
    CHECK(loop_until(was_given) && given_as("And b.txt.", NULL));
    run_git(tree, "echo blue > b.txt");
    ends(t, "Both are.\n\nCommit message:\n\nMake both blue");
    CHECK(loop_until(was_given) && strstr(given, "[A report from ycode: x]"));
    ends(t, "Waiting for the person: no, that is over");   /* (they had said so: whatever it says) */
    CHECK(loop_until(w_whole) && says_git(tree, "status --porcelain", "") && says_git(tree, "log -1 --format=%an", "t") && k->nqueue == 1);

    /* they had said it in other words: it was not seen, and it is told that this holds. It says itself that it waits: nothing of it is committed, nobody is told */
    t = theirs(&keeps_it, "green", root, other, "ycode/green", "Make it green. Walk me through it before you touch a file.");
    CHECK(taken_as(t->id, 0, 2) && loop_until(was_given) && strstr(given, "item #2 of ") && strstr(given, "the files stay as they are until they do. Handing this over is not their answer.") && !strstr(given, "They have said since"));
    run_git(other, "echo half >> a.txt");
    ends(t, "**Waiting for the person:** your yes to this: a line in a.txt.");
    CHECK(loop_until(w_held) && lw->flags == (YC_WORKF_HALT | YC_WORKF_WAITS) && lw->state == YC_WORK_DOING && !strcmp(lw->report, "your yes to this: a line in a.txt.") && log_has(YC_WL_HELD, YC_BY_WORKER, 1) && log_has(YC_WL_BACK, YC_BY_WORKER, 1));
    CHECK(waits_why(l, YC_FOR_PERSON, YC_WAIT_HELD) && yc_lead_for_person(l) == 1 && lw->asked > 0 && k->nqueue == 1 && says_git(other, "status --porcelain", " M a.txt") && !given);
    CHECK(tool_says(k, "set_work", "{\"start\":[2]}", true, "", "the person had told its conversation to wait") && tells(yc_lead_stays(t, k), "the person had told its conversation to wait", NULL));
    /* what is asked of it changes meanwhile: told with their word */
#define LATER_ON(secs) (quiet(l, k, secs), !given)   /* so many seconds later: nobody who does one was told anything */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"change\":[{\"id\":2,\"done\":\"Both are green.\"}]}") == YC_LEADNO_OK && LATER_ON(5000) && lw->untold && w_held());
    CHECK(WORK(YC_WORKCMD_READY, 2, NULL) == YC_LEADNO_OK && loop_until(was_given) && given_as("[From ycode: the person says that item #2 begins now.", "end your turn as you were told to.") && strstr(given, "Both are green."));
    CHECK(lw->flags == YC_WORKF_GOAHEAD && !lw->untold && log_has(YC_WL_GO, YC_BY_PERSON, 2) && at_work(t));
    ends(t, "It is green.");
    CHECK(loop_until(w_whole) && says_git(other, "log -1 --format=%B", "green") && k->nqueue == 1 && strstr(k->queue[0].text, "item #2 of the list is back"));

    /* they say so in it themselves; it may have to ask once more. Or to the main conversation, which writes to it */
    t = theirs(&keeps_it, "teal", root, third, "ycode/teal", "Make it teal. Walk me through it before you touch a file.");
    CHECK(taken_as(t->id, 0, 3) && loop_until(was_given));
    ends(t, "Waiting for the person: which teal?");
    CHECK(loop_until(w_held));
    they_say(t, "The dark one.", NULL, false);
    CHECK(loop_until(was_given) && given_as("The dark one.", NULL) && !lw->flags && log_has(YC_WL_SPOKE, YC_BY_PERSON, 2));
    ends(t, "Waiting for the person: this dark?");
    CHECK(loop_until(w_held) && !strcmp(lw->report, "this dark?") && log_has(YC_WL_HELD, YC_BY_WORKER, 3));
    char to[96];
    bool no = false;
    snprintf(to, sizeof to, "{\"thread_id\":%d,\"message\":\"They say: that dark.\"}", (int)t->id);
    yc_mcp_start();
    CHECK(tells(tool(k, "send_to_thread", to, &no), "#3, and the person had told its conversation to wait", NULL) && no && w_held() && LATER_ON(0));
    says(k, IT_USER, "Yes, that dark.");
    CHECK(tells(tool(k, "send_to_thread", to, &no), "Sent to thread", NULL) && !no && lw->flags == YC_WORKF_GOAHEAD);
    CHECK(loop_until(was_given) && given_as("They say: that dark.", NULL) && lw->flags == YC_WORKF_GOAHEAD && waits_why(l, YC_FOR_WORKER, YC_WAIT_WORK) && log_has(YC_WL_GO, YC_BY_LEAD, 1));

    /* stopped by them: what wakes it does not have the item go on, nor does the main conversation by itself; what they put into that turn does */
    yc_ev_turn_ended(t, "cancelled", NULL);
    CHECK(LATER_ON(0) && lw->flags == (YC_WORKF_HALT | YC_WORKF_GOAHEAD) && waits_why(l, YC_FOR_PERSON, YC_WAIT_STOPPED));
    k->turn_from = YC_FROM_AGENT;   /* (what it answers now is not them) */
    CHECK(tells(tool(k, "send_to_thread", to, &no), "#3, and the person stopped it: it goes on when they say so", NULL) && no && LATER_ON(0) && waits_why(l, YC_FOR_PERSON, YC_WAIT_STOPPED));
    yc_ev_turn_unasked(t);
    CHECK(LATER_ON(0) && lw->flags == (YC_WORKF_HALT | YC_WORKF_GOAHEAD));
    t->drv = &keeps_it;   /* (there is a process it can be put into) */
    they_say(t, "Go on.", NULL, true);
    CHECK(given_as("Go on.", NULL) && lw->flags == YC_WORKF_GOAHEAD && LATER_ON(0) && log_has(YC_WL_SPOKE, YC_BY_PERSON, 3) && waits_why(l, YC_FOR_WORKER, YC_WAIT_WORK));
    t->drv = NULL;
    run_git(third, "echo teal >> a.txt");
    ends(t, "It is teal.");
    CHECK(loop_until(w_whole) && says_git(third, "log -1 --format=%B", "teal"));
#undef LATER_ON

    /* over, however: put away, merged. The conversation they had handed over is theirs again, with nothing of it to be looked at; one the list began is not. One they had
     * taken over is no more to be given back. As it is read, too: the app went right then, or it was over before that was so */
    yc_thread *one[4] = { NULL };
    for (int i = 1; i <= 3; i++) one[i] = yc_thread_get(yc_lead_work(l, i)->thread);
    setup = NULL;
    yc_thread *its = does_one(l, k, &keeps_it, "pink", root, fourth, "ycode/pink");
    CHECK(one[1]->driven == k->id && one[2]->driven == k->id && one[3]->driven == k->id && its->driven == k->id);
    one[2]->turn = 7; one[2]->seen_turn = 5;
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":2}]}") == YC_LEADNO_OK && !yc_lead_work(l, 2) && !one[2]->driven && one[2]->seen_turn == 7 && row_of(one[2]).driven == 0 && row_of(one[2]).seen == 7 && one[1]->driven == k->id && one[3]->driven == k->id);
    yc_msg *m = yc_msg_new(CMD_TAKEOVER);
    m->thread = one[3]->id;
    yc_core_handle(m);
    yc_msg_free(m);
    one[3]->seen_turn = 0;
    CHECK(!one[3]->driven && one[3]->taken && WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":3},{\"id\":4}]}") == YC_LEADNO_OK && !one[3]->taken && !row_of(one[3]).taken && !one[3]->seen_turn && its->driven == k->id);
    one[1]->turn = 9; one[1]->seen_turn = 1;
    run_git(root, "git merge -q --no-ff -m merged ycode/blue");
    yc_lead_turn_ended(k);
    CHECK(loop_until(no_items) && !one[1]->driven && one[1]->seen_turn == 9);
    one[1]->turn = 11; one[1]->status = TH_RUNNING;   /* (at work: how that ends is theirs to see) */
    one[1]->driven = k->id;
    yc_store_set_driven(one[1]->id, k->id);
    yc_leads_free();
    yc_leads_load(0);
    CHECK(!one[1]->driven && one[1]->seen_turn == 10 && !row_of(one[1]).driven && its->driven == k->id);
    one[1]->status = TH_IDLE;

    yb_replace(&given, NULL);
    yc_mcp_stop();
    yc_leads_close();
    yc_leads_free();
    yc_queues_close();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* whose words a message is: kept over an end of the app with what waits; of one put into the turn that runs too, as it is drawn and as the list takes it */
static struct { int n; char *text[16]; } asked_for;
static void on_prompt(void *u, int64_t thread, const char *text) { (void)u; (void)thread; if (asked_for.n < 16) asked_for.text[asked_for.n++] = yb_strdup(text); }
static void queue_cmd(yc_thread *t, int op, int id) {
    yc_msg *m = yc_msg_new(CMD_QUEUE);
    m->thread = t->id; m->i1 = op; m->seq = id;
    yb_replace(&given, NULL);
    yc_core_handle(m);
    yc_msg_free(m);
}
static bool waits_as(const yc_thread *t, int i, const char *text, int from, bool cards) {   /* the i-th of its queue */
    const bool ok = i < t->nqueue && !strcmp(t->queue[i].text, text) && t->queue[i].from == from && !t->queue[i].cards == !cards;
    if (!ok) printf("  (%d of %d: from %d: %s)\n", i, t->nqueue, i < t->nqueue ? t->queue[i].from : -1, i < t->nqueue ? t->queue[i].text : "");
    return ok;
}
static void test_whose(const char *dir) {
    char path[1100], root[1100];
    snprintf(path, sizeof path, "%s/whose.db", dir);
    snprintf(root, sizeof root, "%s/whose", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_queues_init(&CORE.loop);
    ya_driver takes = YA_DRIVER_CLAUDE;   /* (it is only kept what it is given) */
    takes.prompt = keep_prompt;
    takes.steer = keep_steer;
    yc_thread *o = a_thread(lp, "main"), *t = a_thread(lp, "does it");
    o->driver = t->driver = &takes;
    t->driven = t->origin = o->id;
    t->turn = 1;
    t->status = TH_RUNNING;

    /* what waits: each with whom it is from, in its row too */
    they_say(t, "Mine.", NULL, false);
    yc_driven_send(t, "The other one's.", false);
    yc_bot_send(t, "One on a channel.", YC_FROM_CHANNEL);
    yc_queue_now(t, "[A report from ycode: x]", &(yc_card){ .kind = YC_CARD_REPORT, .end = -1, .files = -1 });
    for (int k = 0; k < 2; k++) {
        yc_thread *x = k ? a_thread(lp, "after a restart") : t;
        if (k) yc_queue_read(x, row_of(t).queue);
        CHECK(x->nqueue == 4 && waits_as(x, 0, "Mine.", YC_FROM_OWNER, false) && waits_as(x, 1, "The other one's.", YC_FROM_AGENT, true) && waits_as(x, 2, "One on a channel.", YC_FROM_CHANNEL, false) && x->queue[3].reports == 1);
        if (k) none_wait(x);
    }
    yc_thread *old = a_thread(lp, "kept by one before");
    yc_queue_read(old, "[{\"text\":\"a\"},{\"text\":\"b\",\"cards\":\"[{}]\"},{\"text\":\"c\",\"from\":77},{\"no\":1},{\"text\":\"d\",\"from\":\"x\",\"files\":\"[1]\"}]");
    CHECK(old->nqueue == 4 && waits_as(old, 0, "a", YC_FROM_OWNER, false) && waits_as(old, 1, "b", YC_FROM_AGENT, true) && waits_as(old, 2, "c", YC_FROM_AGENT, false) && waits_as(old, 3, "d", YC_FROM_OWNER, false) && !strcmp(old->queue[3].files, "[1]"));
    none_wait(old);
    yc_queue_read(old, "{");
    yc_queue_read(old, NULL);
    CHECK(!old->nqueue);

    /* sent now by the person: it stays the other one's, whether the turn takes it or it goes first */
    queue_cmd(t, YC_QUEUE_SEND_NOW, t->queue[1].id);   /* (no process of it: not taken) */
    CHECK(!given && t->nqueue == 4 && waits_as(t, 0, "The other one's.", YC_FROM_AGENT, true) && waits_as(t, 1, "Mine.", YC_FROM_OWNER, false) && waits_as(t, 2, "One on a channel.", YC_FROM_CHANNEL, false) && t->queue[3].reports == 1);
    t->drv = &takes;
    queue_cmd(t, YC_QUEUE_SEND_NOW, t->queue[0].id);
#define LAST (&t->items[t->nitems - 1])
    CHECK(given_as("The other one's.", NULL) && t->nqueue == 3 && LAST->kind == IT_STEER && yc_item_carded(LAST));
    queue_cmd(t, YC_QUEUE_SEND_NOW, t->queue[0].id);
    CHECK(given_as("Mine.", NULL) && t->nqueue == 2 && LAST->kind == IT_STEER && !LAST->input);
    queue_cmd(t, YC_QUEUE_SEND_NOW, t->queue[0].id);
    CHECK(given_as("One on a channel.", NULL) && t->nqueue == 1);
    yc_ev_steer_failed(t, "One on a channel.");   /* (come too late: still not the person's) */
    CHECK(t->nqueue == 2 && waits_as(t, 0, "One on a channel.", YC_FROM_CHANNEL, false));
    none_wait(t);

    /* put into the turn that runs: with its card. Come too late: first in the queue, as it was; what the person sent with their files */
    yc_driven_send(t, "Look at b too.", true);
    CHECK(given_as("Look at b too.", NULL) && LAST->kind == IT_STEER && yc_item_carded(LAST) && strstr(LAST->input, "\"title\":\"main\"") && !t->nqueue);
    yc_ev_steer_failed(t, "Look at b too.");
    CHECK(LAST->status == TS_SKIPPED && t->nqueue == 1 && waits_as(t, 0, "Look at b too.", YC_FROM_AGENT, true) && !t->queue[0].files);
    none_wait(t);
    yc_msg *m = yc_msg_new(CMD_PROMPT);
    m->thread = t->id; m->s1 = yb_strdup("As in this picture."); m->s2 = yb_strdup("[{\"path\":\"/none/a.png\"}]"); m->i1 = 1;
    yc_core_handle(m);
    yc_msg_free(m);
    CHECK(LAST->kind == IT_STEER && LAST->input && !yc_item_carded(LAST) && !t->nqueue);
    yc_ev_steer_failed(t, "As in this picture.");
    CHECK(t->nqueue == 1 && waits_as(t, 0, "As in this picture.", YC_FROM_OWNER, false) && t->queue[0].files && !strcmp(t->queue[0].files, "[{\"path\":\"/none/a.png\"}]"));
    none_wait(t);
#undef LAST

    /* the person's words, and only those: for the item it would be, for Up in the message box */
    yc_thread *h = a_thread(lp, "handed over later");
    says(h, IT_USER, "Make it blue.");
    says(h, IT_STEER, "Darker.");
    yc_item *it = yc_item_get(h, wrote(h, IT_STEER, "Not that way.", "[{\"kind\":\"more\",\"thread\":1}]"));
    yc_item_save(h, it);
    yc_said said[YC_LEAD_HANDED_SAIDS];
    int n = yc_lead_their_words(h, said);
    CHECK(n == 2 && !strcmp(said[0].text, "Make it blue.") && !strcmp(said[1].text, "Darker."));
    while (n) free(said[--n].text);
    CHECK(yc_store_prompts(lp, 16, on_prompt, NULL));
    int others = 0, theirs_too = 0;
    for (int i = 0; i < asked_for.n; i++) {
        others += !strcmp(asked_for.text[i], "Not that way.") || !strcmp(asked_for.text[i], "Look at b too.") || !strcmp(asked_for.text[i], "The other one's.");
        theirs_too += !strcmp(asked_for.text[i], "Darker.") || !strcmp(asked_for.text[i], "As in this picture.") || !strcmp(asked_for.text[i], "Make it blue.");
        free(asked_for.text[i]);
    }
    CHECK(!others && theirs_too == 3);

    t->drv = NULL;
    t->status = TH_IDLE;
    yb_replace(&given, NULL);
    yb_replace(&row.queue, NULL);
    yc_queues_close();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* what is sent to one that waits for a place among the agents (agents.startedAtOnce, G46) goes after what it was sent before, whoever says it: when a place frees, over
 * an end of the app, and as its items are read. Stopped as it waits, it does not begin by itself */
static yc_thread *waiter;
static bool waiter_in(void) { return waiter->loaded; }
static bool waiter_reads(void) { return waiter->loading || waiter->loaded; }
static void place(yc_thread *other, bool free) {   /* one more at work, or it ended */
    other->status = free ? TH_IDLE : TH_RUNNING;
    yb_replace(&given, NULL);
    if (free) yc_queue_room();
}
static bool goes(yc_thread *t, const char *text) {   /* that is what its agent is given next; and it ends */
    const bool ok = loop_until(was_given) && given_as(text, NULL);
    yb_replace(&given, NULL);
    if (at_work(t)) yc_ev_turn_ended(t, "end_turn", NULL);
    return ok;
}
static void test_room(const char *dir) {
    char path[1100], root[1100], args[200];
    snprintf(path, sizeof path, "%s/room.db", dir);
    snprintf(root, sizeof root, "%s/room", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    yc_settings_set("intros.auto", "false", 0);
    yc_settings_set("agents.startedAtOnce", "1", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_queues_init(&CORE.loop);
    yc_mcp_start();
    ya_driver takes = YA_DRIVER_CLAUDE;   /* (it is only kept what it is given) */
    takes.prompt = keep_prompt;
    yc_thread *o = a_thread(lp, "main"), *t = a_thread(lp, "sent out");
    o->driver = t->driver = &takes;
    t->driven = t->origin = o->id;
    t->report_quiet = true;
    waiter = t;

    /* the task waits; then the one that drives it says more, and the person does: all in the order they were sent, one turn each */
    place(o, false);
    yc_driven_send(t, "The task.", false);
    CHECK(t->cap_wait && !at_work(t) && t->nqueue == 1);
    bool no = false;
    snprintf(args, sizeof args, "{\"thread_id\":%lld,\"message\":\"And this.\"}", (long long)t->id);
    CHECK(tells(tool(o, "send_to_thread", args, &no), "it waits for a place", "it starts now") && !no);
    t->report_quiet = true;   /* (that turned its reports on: they would have the other one work) */
    they_say(t, "Mine.", NULL, false);
    CHECK(!given && !at_work(t) && t->cap_wait && t->nqueue == 3 && waits_as(t, 0, "The task.", YC_FROM_AGENT, true) && waits_as(t, 1, "And this.", YC_FROM_AGENT, true) && waits_as(t, 2, "Mine.", YC_FROM_OWNER, false));
    yc_queue_room();   /* (looked at, and still no place) */
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    CHECK(!at_work(t) && t->cap_wait && t->nqueue == 3 && waits_as(t, 0, "The task.", YC_FROM_AGENT, true));
    place(o, true);
    they_say(t, "Mine too.", NULL, false);   /* (there is a place, and it has not begun yet) */
    CHECK(goes(t, "The task.") && goes(t, "And this.") && goes(t, "Mine.") && goes(t, "Mine too.") && !t->nqueue && !t->cap_wait);

    /* over an end of the app: its row has the order; what is said as its items are read goes after */
    place(o, false);
    yc_driven_send(t, "The task.", false);
    yc_driven_send(t, "And this.", false);
    yc_thread *x = a_thread(lp, "after a restart");
    yc_queue_read(x, row_of(t).queue);
    CHECK(x->nqueue == 2 && waits_as(x, 0, "The task.", YC_FROM_AGENT, true) && waits_as(x, 1, "And this.", YC_FROM_AGENT, true));
    none_wait(x);
    if (!t->unwatched_since) yc_flush_all();
    t->unwatched_since -= YC_UNLOAD_SECONDS + 1;
    yc_flush_all();
    CHECK(!t->loaded);
    place(o, true);
    CHECK(loop_until(waiter_reads));
    they_say(t, "Mine.", NULL, false);
    CHECK(loop_until(waiter_in) && goes(t, "The task.") && goes(t, "And this.") && goes(t, "Mine.") && !t->nqueue);

    /* stopped as it waits: held, whoever frees a place; what it is sent then goes, and what waited after it */
    place(o, false);
    yc_driven_send(t, "The task.", false);
    snprintf(args, sizeof args, "{\"thread_id\":%lld}", (long long)t->id);
    CHECK(tells(tool(o, "stop_thread", args, &no), "was not at work", "is being stopped") && !no);
    CHECK(t->queue_held && !t->cap_wait && t->nqueue == 1);
    place(o, true);
    for (int i = 0; i < 20; i++) uv_run(&CORE.loop, UV_RUN_NOWAIT);
    CHECK(!given && !at_work(t) && t->nqueue == 1);
    they_say(t, "Do this instead.", NULL, false);
    CHECK(goes(t, "Do this instead.") && goes(t, "The task.") && !t->nqueue);

    /* sent now by the person: that one first, the others as they were; there is still to be a place */
    place(o, false);
    yc_driven_send(t, "The task.", false);
    they_say(t, "Mine.", NULL, false);
    queue_cmd(t, YC_QUEUE_SEND_NOW, t->queue[1].id);
    CHECK(!at_work(t) && t->cap_wait && t->nqueue == 2 && waits_as(t, 0, "Mine.", YC_FROM_OWNER, false) && waits_as(t, 1, "The task.", YC_FROM_AGENT, true));
    place(o, true);
    CHECK(goes(t, "Mine.") && goes(t, "The task.") && !t->nqueue);

    yc_settings_set("agents.startedAtOnce", NULL, 0);
    yb_replace(&row.queue, NULL);
    yc_mcp_stop();
    yc_queues_close();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* what came of the last turn is on the message that began it, one the list woke it for (lead/woke.c): the window folds them by that */
static yc_woke woke_of(const yc_thread *t) {
    for (int i = t->nitems - 1; i >= 0; i--) if (t->items[i].kind == IT_USER) return yc_woke_get(t->items[i].resolved);
    return (yc_woke){ 0 };
}
static bool woken(const yc_thread *t, bool says, int came, int passed, int back) {
    const yc_woke w = woke_of(t);
    const bool ok = w.woke && w.says == says && w.came == came && w.passed == passed && w.back == back && !w.off;
    if (!ok) printf("  (woke %d, says %d, came %d, passed %d, back %d, off %d)\n", w.woke, w.says, w.came, w.passed, w.back, w.off);
    return ok;
}

/* plan 30: what is left to the main conversation, and that says nothing of it though it is at rest: it is told once more, then it is the person's to decide.
 * One that reads nothing now is not told: the person's at once. Whoever keeps the list next is asked anew */
static void test_silent(const char *dir) {
    char path[1100], root[1100], tree[1200], other[1200];
    snprintf(path, sizeof path, "%s/silent.db", dir);
    snprintf(root, sizeof root, "%s/silent", dir);
    snprintf(tree, sizeof tree, "%s/silent-blue", dir);
    snprintf(other, sizeof other, "%s/silent-green", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    run_git(root, "git init -q -b main && echo one > a.txt && git add -A && git commit -qm one");
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    uv_os_setenv("YCODE_REPORT_THROTTLE_SECS", "0");
    yc_leads_init(&CORE.loop);
    yc_queues_init(&CORE.loop);
    ya_driver keeps_it = YA_DRIVER_CLAUDE;
    keeps_it.prompt = keep_prompt;
    yc_thread *k = a_thread(lp, "main"), *o = a_thread(lp, "another");
    k->driver = o->driver = &keeps_it;
    k->session = yb_strdup("k1");
    o->session = yb_strdup("o1");
    CHECK(KEEP(k->id) == YC_LEADNO_OK);
    yc_lead *l = yc_lead_of(lp);
    yc_leads_start();
    yc_leads_stats was, now;
    yc_leads_get_stats(&was);

    /* back, and told so; its turn ends without a word of it */
    yc_thread *t = does_one(l, k, &keeps_it, "blue", root, tree, "ycode/blue");
    run_git(tree, "echo blue >> a.txt && git commit -qam blue");
    ends(t, "It is blue.");
    CHECK(loop_until(was_given) && strstr(given, "item #1 of the list is back") && lw->state == YC_WORK_BACK && at_work(k) && woken(k, false, 1, 0, 0));
    CHECK(quiet(l, k, 5000) && !(lw->flags & YC_WORKF_NUDGED));   /* (it is at work) */
    ends(k, "This is a list of notes.");
    CHECK(woken(k, true, 1, 0, 0));   /* (decided nothing: what it said is to be seen) */
    lw->left = yb_now();
    CHECK(quiet(l, k, 0) && quiet(l, k, YC_LEAD_JUDGE_SECS - 5) && !(lw->flags & YC_WORKF_NUDGED) && log_has(YC_WL_NUDGED, YC_BY_APP, 0));
    char *no = NULL;                                               /* (what it asked somebody to look up is still to come) */
    const yc_errand_ask ask = { .kind = YC_ERRAND_CODE, .question = "Where is it?" };
    CHECK(yc_errands_send(k, &ask, 1, 0, &no));   /* (stage's stand-in) */
    CHECK(yc_errands_of(k) && !yc_errands_of(o) && quiet(l, k, 10) && !(lw->flags & YC_WORKF_NUDGED));
    yc_errands_drop_of(k);
    free(no);
    CHECK(!yc_errands_of(k));
    CHECK(!quiet(l, k, 0) && (lw->flags & YC_WORKF_NUDGED) && lw->state == YC_WORK_BACK && list_says("\"flags\":1024") && log_has(YC_WL_NUDGED, YC_BY_APP, 1));
    CHECK(loop_until(was_given) && given_as("[From ycode: this item of the list still waits for you. This is not a message of the person.]\n\n#1 blue | back: waits for your verdict (thread ", "it is put before them next.") && at_work(k) && woken(k, false, 0, 0, 0));
    ends(k, "Yes.");
    CHECK(woken(k, true, 0, 0, 0));
    lw->left = yb_now();
    CHECK(quiet(l, k, YC_LEAD_JUDGE_SECS - 5) && !(lw->flags & YC_WORKF_SILENT) && !yc_lead_for_person(l));
    CHECK(quiet(l, k, 10) && lw->flags == YC_WORKF_SILENT && yc_lead_for_person(l) == 1 && lw->asked > 0 && log_has(YC_WL_SILENT, YC_BY_APP, 1) && log_has(YC_WL_NUDGED, YC_BY_APP, 1));
    CHECK(list_says("\"whom\":1,\"why\":17") && quiet(l, k, 100000) && log_has(YC_WL_SILENT, YC_BY_APP, 1));   /* (the person's: and nobody is told again) */
    lw->asked -= 60;
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":1,\"verdict\":\"pass\"}]}") == YC_LEADNO_OK && lw->state == YC_WORK_DONE && !lw->flags && !yc_lead_for_person(l));
    size_t nlog = 0;
    char *log = yc_store_lead_log_json(lp, 0, &nlog);
    CHECK(log && strstr(log, "\"waited\":6"));   /* (seconds it went no further without the person: this week's) */
    free(log);

    /* its turn was stopped, and its queue is held: it does not read that one is back */
    t = does_one(l, k, &keeps_it, "green", root, other, "ycode/green");
    run_git(other, "echo green >> a.txt && git commit -qam green");
    k->queue_held = true;
    ends(t, "It is green.");
    CHECK(loop_until(w_back) && k->nqueue == 1 && !given);
    quiet(l, k, YC_LEAD_JUDGE_SECS - 5);
    CHECK(!(lw->flags & YC_WORKF_SILENT));
    quiet(l, k, 10);
    CHECK(lw->flags == YC_WORKF_SILENT && k->nqueue == 1 && k->queue[0].reports == 1 && !given && log_has(YC_WL_SILENT, YC_BY_APP, 2) && log_has(YC_WL_NUDGED, YC_BY_APP, 1) && yc_lead_for_person(l) == 1);
    /* another one keeps the list: that is asked, after as long */
    CHECK(KEEP(o->id) == YC_LEADNO_OK && !lw->flags && !yc_lead_for_person(l) && quiet(l, o, 0) && lw->left > 0 && quiet(l, o, YC_LEAD_JUDGE_SECS - 5) && !lw->flags);
    CHECK(!quiet(l, o, 10) && lw->flags == YC_WORKF_NUDGED && loop_until(was_given) && strstr(given, "[From ycode: this item of the list still waits for you.") && at_work(o) && k->nqueue == 1);
    ends(o, "Hm.");
    /* over an end of the app: that it was told is known, and it has as long again */
    yc_lead_save(l);
    yc_leads_free();
    yc_leads_load(0);
    l = yc_lead_of(lp);
    lw = yc_lead_work(l, 2);
    o->ended_at = 0;
    CHECK(lw && lw->flags == YC_WORKF_NUDGED && lw->left == 0 && quiet(l, o, 0) && quiet(l, o, YC_LEAD_JUDGE_SECS - 5) && lw->flags == YC_WORKF_NUDGED && quiet(l, o, 10) && lw->flags == YC_WORKF_SILENT);
    /* it has no tools of ycode's any more: it could decide nothing */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":2,\"verdict\":\"return\",\"wrong\":\"greener\"}]}") == YC_LEADNO_OK && loop_until(was_given) && !lw->flags);
    ends(t, "Greener.");
    CHECK(loop_until(was_given) && strstr(given, "item #2 of the list is back"));
    ends(o, "Hm.");
    lw->left = yb_now();
    yc_settings_set("agents.ycodeTools", "false", 0);
    CHECK(quiet(l, o, YC_LEAD_JUDGE_SECS + 1) && lw->flags == YC_WORKF_SILENT && log_has(YC_WL_NUDGED, YC_BY_APP, 2) && log_has(YC_WL_SILENT, YC_BY_APP, 4));
    yc_settings_set("agents.ycodeTools", NULL, 0);
    /* two of them: told of both at once. The person stopped that turn: it does not begin again by itself */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"title\":\"red\",\"said\":\"red\"}]}") == YC_LEADNO_OK && KEEP(k->id) == YC_LEADNO_OK && !lw->flags);
    yc_work *red = l->works[l->nworks - 1];
    red->state = YC_WORK_BACK;
    red->changed = true;
    none_wait(k);
    k->queue_held = false;
    k->ended_at = 0;
    CHECK(quiet(l, k, 0) && !quiet(l, k, YC_LEAD_JUDGE_SECS + 1) && lw->flags == YC_WORKF_NUDGED && red->flags == YC_WORKF_NUDGED && k->nqueue == 1 && k->queue[0].reports == 1);
    CHECK(loop_until(was_given) && strstr(given, "[From ycode: these 2 items of the list still wait for you.") && at_work(k));
    yb_replace(&given, NULL);
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":2,\"verdict\":\"return\",\"wrong\":\"greener still\"}]}") == YC_LEADNO_OK && loop_until(was_given) && !lw->flags && red->flags == YC_WORKF_NUDGED);
    ends(t, "Greener still.");
    CHECK(loop_until(w_back) && k->nqueue == 1);
    none_wait(k);
    yc_ev_turn_ended(k, "cancelled", NULL);
    lw->left = red->left = yb_now();
    CHECK(quiet(l, k, YC_LEAD_JUDGE_SECS + 1) && lw->flags == YC_WORKF_SILENT && red->flags == YC_WORKF_SILENT && yc_lead_for_person(l) == 2);
    yc_leads_get_stats(&now);
    CHECK(now.nudged - was.nudged == 4 && now.silent - was.silent == 6 && log_has(YC_WL_NUDGED, YC_BY_APP, 4) && log_has(YC_WL_SILENT, YC_BY_APP, 6));
    /* its account is at its limit, for hours maybe: not told, and theirs meanwhile. What it reads next says so, and that it still may decide */
    CHECK(KEEP(o->id) == YC_LEADNO_OK && !lw->flags && !red->flags && quiet(l, o, 0));
    o->limit_until = (int64_t)yb_now() + 5;
    CHECK(quiet(l, o, YC_LEAD_JUDGE_SECS - 5) && !lw->flags && quiet(l, o, 10) && lw->flags == YC_WORKF_SILENT && red->flags == YC_WORKF_SILENT && log_has(YC_WL_NUDGED, YC_BY_APP, 4));
    o->limit_until = 0;
    send_to(o, "How is it?", NULL);
    CHECK(given && strstr(given, "\n#2 green | back: to be judged (thread ") && strstr(given, "; put before the person, as you said nothing of it: your verdict still counts)\n") && !woke_of(o).woke);

    /* woken, and it decides: what it decided; its words are for the person when it asks something, or its turn went wrong. One it is woken for by another conversation is as any */
    yb_replace(&given, NULL);
    lw->backs = 0;   /* (it may return one three times) */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"judge\":[{\"id\":2,\"verdict\":\"return\",\"wrong\":\"greener\"}]}") == YC_LEADNO_OK && loop_until(was_given));
    ends(t, "Greenest.");
    CHECK(loop_until(was_given) && woken(o, false, 1, 0, 0));
    yb_replace(&given, NULL);
    CHECK(tool_says(o, "set_work", "{\"judge\":[{\"id\":2,\"verdict\":\"return\",\"wrong\":\"darker\"}]}", false, "#2 returned", NULL) && woken(o, false, 1, 0, 1) && loop_until(was_given));
    ends(o, "Told it. Which green do you want?");
    CHECK(woken(o, true, 1, 0, 1));
    ends(t, "Dark green.");
    CHECK(loop_until(was_given) && tool_says(o, "set_work", "{\"judge\":[{\"id\":2,\"verdict\":\"pass\"},{\"id\":3,\"verdict\":\"pass\"}]}", false, "#2 passed", NULL) && woken(o, false, 1, 2, 0));
    ends(o, "It is dark green, and red is red.");
    CHECK(woken(o, false, 1, 2, 0) && lw->state == YC_WORK_DONE);
    yc_queue_report(o, "[A report from ycode: x]", &(yc_card){ .kind = YC_CARD_REPORT, .end = -1, .files = -1 });
    CHECK(loop_until(was_given) && strstr(given, "[A report from ycode: x]") && !woke_of(o).woke);
    ends(o, "Seen.");

    yb_replace(&given, NULL);
    yc_leads_close();
    yc_leads_free();
    yc_queues_close();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    uv_os_unsetenv("YCODE_REPORT_THROTTLE_SECS");
    yc_store_close();
}

/* plan 30: how a list goes on (lead.c run, works.c). By itself, once it has a main conversation; stopped by the person; or by itself, after three in a row were held up. What the clients
 * are told of it, what an end of the app leaves of it, and what its project's summary counts. Nothing new begins here: there is no room for another agent (agents.startedAtOnce) */
static void fails(yc_work *w, yc_thread *k) {   /* its conversation, made by hand, ends in an error */
    yc_thread *t = a_thread(lp, w->title);
    t->driven = t->origin = k->id;
    t->turn = 1;
    t->turn_spent.out = 100;
    t->last_end = YC_END_ERROR;
    says(t, IT_USER, "do it"); says(t, IT_ERROR, "the network is down");
    lw = w;
    w->state = YC_WORK_DOING;
    w->thread = t->id;
    w->changed = true;
    yc_lead_turn_ended(t);
    CHECK(loop_until(w_failed) && !strcmp(w->report, "the network is down"));
}
static int noted(int kind, int whose) {   /* how many rows the list's record has of it (whose -1: anyone's) */
    size_t len = 0, i, n;
    char *log = yc_store_lead_log_json(lp, 0, &len);
    yyjson_doc *d = log ? yyjson_read(log, len, 0) : NULL;
    yyjson_val *x;
    int found = 0;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "rows"), i, n, x)
        found += yyjson_get_int(yyjson_obj_get(x, "kind")) == kind && (whose < 0 || yyjson_get_int(yyjson_obj_get(x, "whose")) == whose);
    yyjson_doc_free(d);
    free(log);
    return found;
}
static void test_going(const char *dir) {
    char path[1100], root[1100], tree[1200], text[80];
    snprintf(path, sizeof path, "%s/going.db", dir);
    snprintf(root, sizeof root, "%s/going", dir);
    snprintf(tree, sizeof tree, "%s/going-four", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    run_git(root, "git init -q -b main && echo one > a.txt && git add -A && git commit -qm one");
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_leads_init(&CORE.loop);
    yc_thread *k = a_thread(lp, "main");

    /* as long as nobody keeps it the person starts each; then it goes by itself, as every list from the first */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"title\":\"One\",\"said\":\"one\"},{\"title\":\"Two\",\"said\":\"two\"},{\"title\":\"Three\",\"said\":\"three\"},{\"title\":\"Four\",\"said\":\"four\"},{\"title\":\"Five\",\"said\":\"five\"}]}") == YC_LEADNO_OK);
    CHECK(heard.mode == YC_LEAD_AUTO && heard.base == YC_LEADF_RESTS && !heard.asks && list_says("\"mode\":1") && list_says("\"whom\":1,\"why\":9"));
    yc_lead *l = yc_lead_of(lp);
    CHECK(lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"together\":1}") == YC_LEADNO_OK);
    CHECK(KEEP(k->id) == YC_LEADNO_OK && !heard.base && list_says("\"whom\":4,\"why\":13") && yc_lead_next(l) == yc_lead_work(l, 1));

    /* stopped by the person, but for what they start all the same; it goes on. By hand, and by itself again; not in a way there is none of */
    CHECK(RUN(PAUSE, 1) == YC_LEADNO_OK && heard.base == (YC_LEAD_PAUSED | YC_LEADF_RESTS) && !heard.asks && list_says("\"pause\":1") && list_says("\"whom\":1,\"why\":22") && !yc_lead_next(l));
    CHECK(tool_says(k, "worklist", "{}", false, "The list is stopped: nothing new starts until the person says that it goes on.", "#1 One | waits: the list is stopped"));
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"start\":[4]}") == YC_LEADNO_OK && yc_lead_next(l) == yc_lead_work(l, 4) && l->works[0]->id == 4 && heard.base == YC_LEAD_PAUSED);
    CHECK(RUN(PAUSE, 0) == YC_LEADNO_OK && !heard.base && RUN(PAUSE, 0) == YC_LEADNO_OK && !heard.lists && noted(YC_WL_PAUSE, YC_BY_PERSON) == 2);
    CHECK(RUN(MODE, YC_LEAD_HAND) == YC_LEADNO_OK && heard.mode == YC_LEAD_HAND && heard.base == YC_LEADF_RESTS && !yc_lead_next(l) && list_says("\"mode\":0") && RUN(PAUSE, 1) == YC_LEADNO_OK && !heard.lists);
    CHECK(RUN(MODE, YC_LEAD_FULL) == YC_LEADNO_BAD && RUN(MODE, 7) == YC_LEADNO_BAD && l->mode == YC_LEAD_HAND && noted(YC_WL_PAUSE, -1) == 2 && noted(YC_WL_MODE, YC_BY_PERSON) == 1);
    CHECK(RUN(MODE, YC_LEAD_AUTO) == YC_LEADNO_OK && heard.mode == YC_LEAD_AUTO && !heard.base && yc_lead_next(l) == yc_lead_work(l, 4) && noted(YC_WL_MODE, YC_BY_PERSON) == 2);
    /* the main conversation says it for them: it may stop it by itself, no more */
    says(k, IT_USER, "What is in the list?");
    k->turn_from = YC_FROM_AGENT;
    CHECK(tool_says(k, "set_work", "{\"run\":\"stop\"}", false, "the list is stopped: nothing new starts, what is being done is finished\n\nThe list is stopped: ", NULL) && l->paused && noted(YC_WL_PAUSE, YC_BY_LEAD) == 1);
    CHECK(tool_says(k, "set_work", "{\"run\":\"go\"}", true, "Nothing was changed:\n- run: only when the person says so", NULL) && l->paused);
    k->turn_from = YC_FROM_OWNER;
    CHECK(tool_says(k, "set_work", "{\"run\":\"go\"}", false, "the list goes on\n\nItems start by themselves, in this order, one at a time.\nThe list, in order (5 unfinished):\n#4 Four", NULL) && !l->paused);
    CHECK(tool_says(k, "set_work", "{\"run\":\"go\"}", false, "the list was not stopped\n", NULL) && tool_says(k, "set_work", "{\"run\":\"hand\"}", false, "from now on an item waits until the person starts it\n\nThe person starts the items", NULL));
    CHECK(tool_says(k, "set_work", "{\"run\":\"stop\"}", false, "nothing of this list starts by itself: there is nothing to stop\n", NULL) && tool_says(k, "set_work", "{\"run\":\"auto\"}", false, "items start by themselves from now on\n", NULL));
    /* noted, not begun: put off, as they do it in the list */
    CHECK(tool_says(k, "set_work", "{\"add\":[{\"title\":\"Six\",\"done\":\"six\",\"said\":\"what is in the list\",\"later\":true}]}", false, "#6 added, and put off: it begins when the person says so\n", "#6 Six | put off by the person"));
    CHECK(tool_says(k, "set_work", "{\"change\":[{\"id\":6,\"later\":false}]}", false, "#6 changed: it is put off no more\n", "#6 Six | starts when one being done is finished") && tool_says(k, "set_work", "{\"change\":[{\"id\":6,\"later\":true}]}", false, "#6 put off: it begins when the person says so\n", NULL));
    CHECK(tool_says(k, "set_work", "{\"change\":[{\"id\":2,\"later\":false}]}", false, "#2 is as it was: that needs no change of it\n", NULL));
    CHECK(noted(YC_WL_LATER, YC_BY_LEAD) == 2 && noted(YC_WL_READY, YC_BY_LEAD) == 1 && !noted(YC_WL_CHANGED, -1));

    /* three in a row are held up: it stops by itself, and that is before the person, once; one that they stopped was not */
    yc_settings_set("agents.startedAtOnce", "1", 0);
    k->status = TH_RUNNING;
    yc_thread *has = a_thread(lp, "has the only place");   /* (one that an agent started: the main conversation takes none of the items') */
    has->origin = k->id;
    has->status = TH_RUNNING;
    yc_leads_start();
    fails(yc_lead_work(l, 1), k);
    fails(yc_lead_work(l, 2), k);
    hear();
    CHECK(!yc_lead_paused(l) && !(heard.base & YC_LEADF_PAUSE) && !heard.asks && !heard.since && list_says("\"whom\":4,\"why\":29"));   /* (no place among all the agents) */
    fails(yc_lead_work(l, 3), k);
    hear();
    CHECK(yc_lead_paused(l) == YC_LEAD_BROKEN && heard.base == YC_LEAD_BROKEN && heard.asks == 1 && heard.since && !strcmp(heard.call, "0\t22\t") && list_says("\"pause\":2") && list_says("\"whom\":1,\"why\":22") && noted(YC_WL_PAUSE, YC_BY_APP) == 1);
    CHECK(tool_says(k, "worklist", "{}", false, "The list stopped by itself, as 3 items in a row were held up: nothing new starts until one of them is back", NULL));
    /* the project's summary has it, in the line of its main conversation */
    CHECK(p->sum_dirty);
    snprintf(text, sizeof text, "%d\tw\t", (int)k->id);
    yc_projsum_all();
    hear();
    CHECK(heard.waiting == 1 && !strncmp(heard.sum, text, strlen(text)));
    /* over an end of the app: it is stopped still; and today's tokens are what they were, of every kind */
    yc_lead_log(l, yc_lead_work(l, 1), YC_WL_URGED, YC_BY_APP, 7, NULL);
    yc_lead_log(l, yc_lead_work(l, 1), YC_WL_HELD, YC_BY_WORKER, 5, NULL);
    yc_lead_save(l);
    CHECK(l->now->tokens == 312);
    yc_leads_free();
    yc_leads_load(0);
    l = yc_lead_of(lp);
    yc_leads_emit();   /* (as a client that comes is told) */
    hear();
    CHECK(l->mode == YC_LEAD_AUTO && yc_lead_paused(l) == YC_LEAD_BROKEN && l->nstuck == 3 && l->stuck[0] == 1 && l->now->tokens == 312 && heard.base == YC_LEAD_BROKEN && noted(YC_WL_PAUSE, YC_BY_APP) == 1);
    size_t n = 0;
    char *log = yc_store_lead_log_json(lp, 0, &n);
    CHECK(log && strstr(log, "\"tokens\":312"));
    free(log);

    /* one that waits in its conversation is counted there: the summary has it once. It is back: the list goes on by itself */
    yc_thread *t = a_thread(lp, "Four");
    snprintf(text, sizeof text, "git worktree add -q -b ycode/four '%s'", "../going-four");
    run_git(root, text);
    t->driven = t->origin = k->id;
    t->turn = 1;
    t->status = TH_RUNNING;
    t->pending = 1;
    lw = yc_lead_work(l, 4);
    lw->state = YC_WORK_DOING;
    lw->thread = t->id;
    lw->tree = yb_strdup(tree); lw->branch = yb_strdup("ycode/four"); lw->base = yc_git_head_oid(tree, NULL);
    lw->changed = true;
    yc_lead_due(l);
    yc_leads_run();
    hear();
    CHECK(heard.asks == 2 && heard.base == (YC_LEAD_BROKEN | 1 << YC_LEADF_ASKED) && !heard.running && !strcmp(heard.call, "0\t22\t"));   /* (what its conversation asks, that says) */
    yc_projsum_all();
    hear();
    CHECK(heard.waiting == 2);
    t->pending = 0;
    yc_lead_changed(t);
    t->status = TH_IDLE;
    t->last_end = YC_END_DONE;
    says(t, IT_USER, "do it"); says(t, IT_TEXT, "Done.");
    run_git(tree, "echo four >> a.txt && git commit -qam four");
    yc_lead_turn_ended(t);
    CHECK(loop_until(w_back) && !yc_lead_paused(l) && list_says("\"whom\":4,\"why\":29") && noted(YC_WL_PAUSE, YC_BY_APP) == 2);
    hear();
    CHECK(!heard.base && !heard.asks && !heard.since);
    yc_projsum_all();
    hear();
    CHECK(!heard.waiting);

    /* stopped when the app ends: so it is after it */
    CHECK(RUN(PAUSE, 1) == YC_LEADNO_OK);
    yc_leads_free();
    yc_leads_load(0);
    l = yc_lead_of(lp);
    CHECK(l->paused && list_says("\"pause\":1") && KEEP(0) == YC_LEADNO_OK && list_says("\"whom\":1,\"why\":9"));   /* (without a main conversation the person starts each: that they do) */

    lw = NULL;
    yc_settings_set("agents.startedAtOnce", NULL, 0);
    yc_leads_close();
    yc_leads_free();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* agent/knows.h: what a conversation's session was told of itself, and what goes before the next message when that is otherwise now. The driver here is as Claude Code's:
 * a process is started with the instructions as they are (begun), and the session it goes on with has those it began with */
static char *begun;
static int starts;
static const char *session_is;
static void goes_in(ya_conv *t, const char *text, const ya_files *files) {
    (void)files;
    if (!t->drv) {
        free(begun);
        begun = yc_session_instructions(t);
        starts++;
        t->drv = &starts;
        yc_ev_session(t, session_is);
    }
    yb_replace(&given, text);
}
static void goes_out(ya_conv *t) { t->drv = NULL; }
static void part_is(const char *background) {   /* the role's, saved with that */
    char *json = yb_printf("{\"id\":\"rev\",\"name\":\"Rev\",\"agent\":\"claude-code\",\"background\":\"%s\"}", background);
    yc_role_command(YC_ROLE_SET, NULL, NULL, NULL, NULL, 0, json, strlen(json));
    free(json);
}
static void ends_badly(yc_thread *t, const char *text, const char *said) {   /* sent, and the turn fails: after the agent said that, NULL nothing at all */
    yb_replace(&given, NULL);
    yc_msg *m = yc_msg_new(CMD_PROMPT);
    m->thread = t->id; m->s1 = yb_strdup(text);
    yc_core_handle(m);
    yc_msg_free(m);
    CHECK(loop_until(was_given));
    if (said) says(t, IT_TEXT, said);
    yc_ev_turn_ended(t, NULL, "the network is down");
}
static bool kept_of(const yc_thread *t, const char *has) {   /* its row has that in it; NULL: there is none */
    char *s = yc_store_told(t->id);
    const bool ok = has ? s && strstr(s, has) : !s;
    if (!ok) printf("  (kept: %s)\n", s ? s : "no row");
    free(s);
    return ok;
}
#define CHANGED "[From ycode: your part in this conversation was changed. It is not a message of the person. From here on it is this, in place of what you were told before:\n\n"
#define STANDS "[From ycode: your part in this conversation, as it stands now. It is not a message of the person:\n\n"
static void test_knows(const char *dir) {
    char path[1100], root[1100];
    snprintf(path, sizeof path, "%s/knows.db", dir);
    snprintf(root, sizeof root, "%s/knows", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    run_git(root, "git init -q -b main && echo one > a.txt && git add -A && git commit -qm one");
    yc_settings_set("intros.auto", "false", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    ya_driver claude = YA_DRIVER_CLAUDE, pi = YA_DRIVER_PI, acp = YA_DRIVER_ACP;
    claude.prompt = pi.prompt = goes_in;
    claude.shutdown = pi.shutdown = acp.shutdown = goes_out;
    acp.prompt = keep_prompt;
    yc_knows_stats was = yc_knows_count;
    yc_thread *t = a_thread(lp, "reviews"), *plain = a_thread(lp, "plain");
    t->driver = plain->driver = &claude;
    t->role = yb_strdup("rev");

    /* a session that begins has it with its instructions; while it runs, what is changed goes before the next message, once */
    part_is("Be A.");
    session_is = "s1";
    CHECK(GIVES(t, "One.", "One.") && starts == 1 && begun && strstr(begun, "Be A.") && kept_of(t, "\"part\":\"") && GIVES(t, "Two.", "Two."));
    part_is("Be B.");
    CHECK(GIVES(t, "Three.", CHANGED "Be B.]\n\nThree.") && GIVES(t, "Four.", "Four.") && starts == 1);
    /* changed while it sleeps, over an end of the app: the process that goes on with it is given the new one, but the session does not have it from that */
    goes_out(t);
    yc_knows_free(t);
    part_is("Be C.");
    CHECK(GIVES(t, "Five.", CHANGED "Be C.]\n\nFive.") && starts == 2 && strstr(begun, "Be C.") && GIVES(t, "Six.", "Six."));
    goes_out(t);
    yc_knows_free(t);
    CHECK(GIVES(t, "Seven.", "Seven.") && starts == 3);
    /* one of the CLI's own commands: nothing before it, it waits for the next */
    part_is("Be D.");
    CHECK(GIVES(t, "/context", "/context") && GIVES(t, "Eight.", CHANGED "Be D.]\n\nEight."));
    /* it failed before the agent said anything: told again; after it did: not */
    part_is("Be E.");
    ends_badly(t, "Nine.", NULL);
    CHECK(given_as(CHANGED "Be E.]\n\nNine.", NULL) && GIVES(t, "Ten.", CHANGED "Be E.]\n\nTen."));
    part_is("Be F.");
    ends_badly(t, "Eleven.", "Hm.");
    CHECK(given_as(CHANGED "Be F.]\n\nEleven.", NULL) && GIVES(t, "Twelve.", "Twelve."));
    /* compacted: it has what this process was started with (C), and what was said since is gone; the next process is started with the new one */
    yc_ev_compact(t, 1, "auto", 100, 10);
    CHECK(GIVES(t, "Thirteen.", CHANGED "Be F.]\n\nThirteen."));
    goes_out(t);
    CHECK(GIVES(t, "Fourteen.", "Fourteen.") && strstr(begun, "Be F."));
    yc_ev_compact(t, 1, "auto", 100, 10);
    CHECK(GIVES(t, "Fifteen.", "Fifteen."));
    /* the conversation goes back: only what came with a message may be gone, and which of it is not known: all of it then */
    yc_knows_back(t);
    CHECK(GIVES(t, "Sixteen.", "Sixteen."));
    part_is("Be G.");
    CHECK(GIVES(t, "Seventeen.", CHANGED "Be G.]\n\nSeventeen."));
    yc_knows_back(t);
    CHECK(kept_of(t, NULL) && GIVES(t, "Eighteen.", STANDS "Be G.]\n\nEighteen.") && kept_of(t, "\"said\":true"));
    /* it goes on in a copy of the session (a new name as the process starts): it has all the other had; and in a new one in the same process: what that was started with (G) */
    goes_out(t);
    session_is = "s2";
    CHECK(GIVES(t, "Nineteen.", "Nineteen.") && !strcmp(t->session, "s2") && kept_of(t, "\"said\":true"));
    part_is("Be H.");
    CHECK(GIVES(t, "Twenty.", CHANGED "Be H.]\n\nTwenty."));
    yc_ev_session(t, "s3");
    CHECK(GIVES(t, "Twenty-one.", CHANGED "Be H.]\n\nTwenty-one."));
    /* the app went in the middle of a turn: not known what it got */
    yc_knows_free(t);
    t->cut_off = true;
    CHECK(GIVES(t, "Again.", STANDS "Be H.]\n\nAgain."));
    yc_knows_free(t);
    CHECK(GIVES(t, "And on.", "And on."));
    /* taken away; and given one again */
    part_is("");
    CHECK(GIVES(t, "Now?", "[From ycode: the part you were given in this conversation holds no more: the person took it away. This is not a message of the person.]\n\nNow?") && GIVES(t, "Yes.", "Yes."));
    part_is("Be I.");
    CHECK(GIVES(t, "And now?", STANDS "Be I.]\n\nAnd now?"));

    /* pi takes the new instructions as it goes on; one that is running is told */
    yc_thread *q = a_thread(lp, "pi's");
    q->driver = &pi;
    q->role = yb_strdup("rev");
    session_is = "p1";
    CHECK(GIVES(q, "One.", "One.") && strstr(begun, "Be I."));
    part_is("Be J.");
    CHECK(GIVES(q, "Two.", CHANGED "Be J.]\n\nTwo."));
    goes_out(q);
    part_is("Be K.");
    CHECK(GIVES(q, "Three.", "Three.") && strstr(begun, "Be K.") && GIVES(q, "Four.", "Four."));

    /* an ACP agent is given nothing as it starts: its first message has it, and later ones what changed; compacted, that is gone */
    yc_thread *a = a_thread(lp, "acp's");
    a->driver = &acp;
    a->role = yb_strdup("rev");
    CHECK(GIVES(a, "One.", "One."));
    char *first = yc_role_preamble(a, "One.");
    CHECK(first && strstr(first, "Be K.") && kept_of(a, "\"part\":\""));
    free(first);
    yc_ev_session(a, "a1");
    CHECK(GIVES(a, "Two.", "Two."));
    yc_knows_free(a);
    part_is("Be L.");
    CHECK(GIVES(a, "Three.", CHANGED "Be L.]\n\nThree.") && GIVES(a, "Four.", "Four."));
    yc_ev_compact(a, 1, "auto", 100, 10);
    CHECK(GIVES(a, "Five.", STANDS "Be L.]\n\nFive."));

    /* one whose driver puts it among the agent's instructions (Codex): not in front of the message, asked for by it, once, and in words nobody says */
    yc_thread *x = a_thread(lp, "codex's");
    ya_driver codex = YA_DRIVER_CODEX;
    codex.prompt = goes_in;
    codex.shutdown = goes_out;
    x->driver = &codex;
    x->role = yb_strdup("rev");
    session_is = "c1";
    CHECK(GIVES(x, "One.", "One.") && !YA_HOST.instructed(x));
    part_is("Be M.");
    CHECK(GIVES(x, "Two.", "Two."));
    char *told = YA_HOST.instructed(x);
    CHECK(told && !strcmp(told, "Your instructions for this conversation were changed. The earlier ones hold no more, whatever was answered by them so far. These hold now:\n\nBe M.") && !YA_HOST.instructed(x));
    free(told);
    CHECK(GIVES(x, "Three.", "Three.") && !YA_HOST.instructed(x));
    part_is("");
    CHECK(GIVES(x, "Four.", "Four."));
    told = YA_HOST.instructed(x);
    CHECK(told && !strcmp(told, "The instructions you were given for this conversation hold no more: the person took them away."));
    free(told);
    part_is("Be L.");
    CHECK(GIVES(x, "Five.", "Five."));   /* (not asked for: the session was gone, and the new one began with it) */
    yb_replace(&x->session, NULL);
    goes_out(x);
    session_is = "c2";
    CHECK(GIVES(x, "Six.", "Six.") && strstr(begun, "Be L.") && !YA_HOST.instructed(x));

    /* another agent, or the same as another role: whatever one it goes back to was told, it is told all of it */
    yc_knows_lost(a);
    CHECK(GIVES(a, "Six.", STANDS "Be L.]\n\nSix."));
    /* one with nothing of the kind has no row, and is told nothing */
    session_is = "x1";
    CHECK(GIVES(plain, "One.", "One.") && GIVES(plain, "Two.", "Two.") && kept_of(plain, NULL));
    CHECK(yc_knows_count.told > was.told && yc_knows_count.whole > was.whole && yc_knows_count.lost > was.lost);

    /* a project group's conversation: its members, changed while it slept */
    snprintf(root + strlen(root), sizeof root - strlen(root), "-web");
    CHECK(yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    const yc_project *web = yc_add_project_named(root, "web");
    yc_msg *m = yc_msg_new(CMD_GROUP);
    m->i1 = YC_GROUP_NEW;
    m->s1 = yb_strdup("shop");
    m->s2 = yb_printf("[%lld]", (long long)lp);
    yc_core_handle(m);
    yc_msg_free(m);
    CHECK(loop_until(group_made) && web);
    yc_thread *g = grouped() && web ? a_thread(grouped()->id, "the shop") : NULL;
    if (g) {
        g->driver = &claude;
        session_is = "g1";
        CHECK(GIVES(g, "One.", "One.") && begun && strstr(begun, "# This project group") && !strstr(begun, "] web"));
        goes_out(g);
        yc_knows_free(g);
        m = yc_msg_new(CMD_GROUP);
        m->i1 = YC_GROUP_SET;
        m->project = g->project;
        m->s2 = yb_printf("[%lld,%lld]", (long long)lp, (long long)web->id);
        yc_core_handle(m);
        yc_msg_free(m);
        send_to(g, "Two.", NULL);
        CHECK(given_as("[ycode: the members of this project group changed. They are now:\n- [", "]\n\nTwo.") && strstr(given, "] web  ") && GIVES(g, "Three.", "Three."));
        yc_knows_lost(g);
        send_to(g, "Four.", NULL);
        CHECK(given_as("[ycode: this conversation works on a project group, as it is now:\n\n# This project group", "]\n\nFour.") && strstr(given, "] web  "));
        g->driver = &codex;
        m = yc_msg_new(CMD_GROUP);
        m->i1 = YC_GROUP_SET;
        m->project = g->project;
        m->s2 = yb_printf("[%lld]", (long long)lp);
        yc_core_handle(m);
        yc_msg_free(m);
        CHECK(GIVES(g, "Five.", "Five."));
        told = YA_HOST.instructed(g);
        CHECK(told && !strncmp(told, "The members of this project group changed. They are now:\n- [", 60) && !strstr(told, "] web") && told[strlen(told) - 1] != ']' && told[strlen(told) - 1] != '\n');
        free(told);
    }

    /* its row goes with it */
    const int64_t id = t->id;
    yc_thread_delete(t);
    while (yc_store_purge_step()) {}
    char *left = yc_store_told(id);
    CHECK(!left);
    free(left);

    yb_replace(&given, NULL);
    yb_replace(&begun, NULL);
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* plan 25 AW1: a worktree an agent asks for, stopped before git has said anything. That is what it hears: not what a git that was stopped looks like (there is no
 * repository, and so it would go on without one). Where there is none, or no commit in it, it hears that */
static yc_thread *asks_for_it;
static void stops_it(void) { yc_tree_make_cancel_of(asks_for_it); }
static void test_stopped(const char *dir) {
    char path[1100], root[1100], bare[1100], empty[1100];
    snprintf(path, sizeof path, "%s/stopped.db", dir);
    snprintf(root, sizeof root, "%s/stopped", dir);
    snprintf(bare, sizeof bare, "%s/no-git", dir);
    snprintf(empty, sizeof empty, "%s/no-commit", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL) && yb_fs_mkdirs(bare, YB_FS_SHARED, NULL) && yb_fs_mkdirs(empty, YB_FS_SHARED, NULL));
    run_git(root, "git init -q -b main && echo one > a.txt && git add -A && git commit -qm one");
    run_git(empty, "git init -q -b main");
    yc_settings_set("intros.auto", "false", 0);
    yc_mcp_start();
    bool no = false;
    yc_project *p = yc_add_project_named(root, "api"), *q = yc_add_project_named(bare, "notes"), *e = yc_add_project_named(empty, "new");
    CHECK(p && q && e);
    if (!p || !q || !e) return;
    asks_for_it = a_thread(p->id, "one");
    meanwhile = stops_it;
    CHECK(tells(tool(asks_for_it, "create_worktree", "{\"name\":\"never\"}", &no), "could not be made: it was cancelled, or took too long. Nothing of it was left.", NULL) && no);
    CHECK(tells(tool(asks_for_it, "create_worktree", "{\"name\":\"never\",\"base\":\"main\",\"carry\":true}", &no), "could not be made: it was cancelled", NULL) && no);
    meanwhile = NULL;
    CHECK(says_git(root, "branch --format='%(refname:short)'", "main") && says_git(root, "worktree list --porcelain | grep -c ^worktree", "1"));
    CHECK(tells(tool(asks_for_it, "create_worktree", "{\"name\":\"blue\"}", &no), "The worktree is ready: ", NULL) && !no);
    CHECK(tells(tool(asks_for_it, "create_worktree", "{\"base\":\"nowhere\"}", &no), "there is no branch or commit named nowhere here.", NULL) && no);
    CHECK(tells(tool(a_thread(q->id, "two"), "create_worktree", "{}", &no), "this project is not a git repository.", NULL) && no);
    CHECK(tells(tool(a_thread(e->id, "three"), "create_worktree", "{}", &no), "the repository has no commit yet", NULL) && no);
    yc_mcp_stop();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* Several wait for a place (G46): the one that has waited longest begins first, however old its conversation is, over an end of the app too, and one that comes just as a
 * place frees goes behind them. A report that waits so is a report still. An item of the list is stopped as it waits, by the person, by the main conversation, or dropped:
 * it does not begin when a place frees, nor is it told its task again; and it goes on with that task when they say so */
static yc_thread *turn_of;
static bool its_turn(void) { return at_work(turn_of); }
static bool begins_now(yc_thread *t, const char *text) {   /* it does, with that; and it ends */
    turn_of = t;
    const bool ok = loop_until(its_turn) && loop_until(was_given) && given_as(text, NULL);
    if (!ok) printf("  (thread %lld: %s)\n", (long long)t->id, given ? given : "nothing");
    yb_replace(&given, NULL);
    if (at_work(t)) yc_ev_turn_ended(t, "end_turn", NULL);
    return ok;
}
static bool stays_idle(const yc_thread *t) {   /* however often it is looked at */
    for (int i = 0; i < 30; i++) { yc_queue_room(); uv_run(&CORE.loop, UV_RUN_NOWAIT); uv_sleep(1); }
    if (given) printf("  (thread %lld was idle; given: %.300s)\n", (long long)t->id, given);
    return !given && !at_work(t) && !t->cap_wait;
}
static yc_thread *item_waits(yc_lead *l, yc_thread *k, ya_driver *d, int64_t id) {   /* that item is begun, as the list begins one, and there is no place: its task waits */
    yc_work *w = yc_lead_work(l, id);
    yc_thread *t = a_thread(lp, w->title);
    t->driver = d;
    t->driven = t->origin = k->id;
    t->report_quiet = true;
    w->state = YC_WORK_DOING;
    w->thread = t->id;
    w->plain = w->changed = true;
    yc_lead_due(l);
    yc_leads_run();
    CHECK(t->cap_wait && t->nqueue == 1 && strstr(t->queue[0].text, w->title) && w->state == YC_WORK_DOING);
    return t;
}
static bool begins_with_task(yc_thread *t) {   /* its turn, with what the list had it told; it goes on */
    turn_of = t;
    const bool ok = loop_until(its_turn) && loop_until(was_given) && strstr(given, t->title) && strstr(given, "[From ycode: item #");
    if (!ok) printf("  (%s: %s)\n", t->title, given ? given : "nothing");
    yb_replace(&given, NULL);
    return ok;
}
static void test_places(const char *dir) {
    char path[1100], root[1100], args[200];
    snprintf(path, sizeof path, "%s/places.db", dir);
    snprintf(root, sizeof root, "%s/places", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path) && yb_fs_mkdirs(root, YB_FS_SHARED, NULL));
    yc_settings_set("intros.auto", "false", 0);
    yc_settings_set("agents.startedAtOnce", "1", 0);
    yc_project *p = yc_add_project_named(root, "api");
    CHECK(p != NULL);
    if (!p) return;
    lp = p->id;
    yc_queues_init(&CORE.loop);
    yc_leads_init(&CORE.loop);
    yc_mcp_start();
    ya_driver takes = YA_DRIVER_CLAUDE;   /* (it is only kept what it is given) */
    takes.prompt = keep_prompt;
    yc_thread *k = a_thread(lp, "main"), *t[4];
    k->driver = &takes;
    for (int i = 0; i < 4; i++) {
        char name[8];
        snprintf(name, sizeof name, "t%d", i);
        t[i] = a_thread(lp, name);
        t[i]->driver = &takes;
        t[i]->driven = t[i]->origin = k->id;
        t[i]->report_quiet = true;
    }

    /* neither the newest nor the oldest conversation, but the one that has waited longest */
    static const int came[3] = { 1, 0, 2 };
    place(k, false);
    for (int i = 0; i < 3; i++) yc_driven_send(t[came[i]], "Yours.", false);
    CHECK(t[0]->cap_wait && t[1]->cap_wait && t[2]->cap_wait);
    CHECK(stays_idle(t[3]));   /* (looked at in between: they keep their places in the row) */
    place(k, true);
    yc_driven_send(t[3], "Yours.", false);   /* there is a place now, and it is not this one's */
    CHECK(!at_work(t[3]) && t[3]->cap_wait);
    for (int i = 0; i < 3; i++) CHECK(begins_now(t[came[i]], "Yours."));
    CHECK(begins_now(t[3], "Yours."));

    /* over an end of the app: the row has it, and what comes after goes behind */
    place(k, false);
    for (int i = 0; i < 3; i++) yc_driven_send(t[came[i]], "Yours.", false);
    int kept[3];
    for (int i = 0; i < 3; i++) kept[i] = row_of(t[came[i]]).cap;
    CHECK(kept[0] > 0 && kept[0] < kept[1] && kept[1] < kept[2]);
    /* its items not in memory: the place is its as they are read, and nobody passes it by */
    if (!t[1]->unwatched_since) yc_flush_all();
    t[1]->unwatched_since -= YC_UNLOAD_SECONDS + 1;
    yc_flush_all();
    CHECK(!t[1]->loaded && t[0]->loaded);
    place(k, true);
    for (int i = 0; i < 3; i++) CHECK(begins_now(t[came[i]], "Yours."));

    /* the one at work is deleted: its place is free */
    yc_thread *gone = a_thread(lp, "gone");
    place(gone, false);
    yc_driven_send(t[1], "Yours.", false);
    CHECK(t[1]->cap_wait && !at_work(t[1]));
    yc_thread_delete(gone);
    CHECK(begins_now(t[1], "Yours."));

    /* the reports of those it sent out wait so too: reports they stay, and the next one goes with them */
    place(k, false);
    yc_queue_now(t[0], "[A report from ycode: one]", &(yc_card){ .kind = YC_CARD_REPORT, .end = -1, .files = -1 });
    for (int i = 0; i < 5; i++) uv_run(&CORE.loop, UV_RUN_NOWAIT);
    CHECK(t[0]->cap_wait && t[0]->nqueue == 1 && t[0]->queue[0].reports == 1);
    yc_queue_now(t[0], "[A report from ycode: two]", &(yc_card){ .kind = YC_CARD_REPORT, .end = -1, .files = -1 });
    for (int i = 0; i < 5; i++) uv_run(&CORE.loop, UV_RUN_NOWAIT);
    CHECK(t[0]->cap_wait && t[0]->nqueue == 1 && t[0]->queue[0].reports == 2);
    place(k, true);
    CHECK(begins_now(t[0], "[A report from ycode: one]\n\n[A report from ycode: two]"));
    const yc_item *last = NULL;
    for (int i = 0; i < t[0]->nitems; i++) if (t[0]->items[i].kind == IT_USER) last = &t[0]->items[i];
    CHECK(last && last->title && !strcmp(last->title, "report"));

    /* the items */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"title\":\"Alpha\",\"said\":\"one\"},{\"title\":\"Beta\",\"said\":\"two\"},{\"title\":\"Gamma\",\"said\":\"three\"},{\"title\":\"Delta\",\"said\":\"four\"}]}") == YC_LEADNO_OK && KEEP(k->id) == YC_LEADNO_OK && RUN(MODE, YC_LEAD_HAND) == YC_LEADNO_OK);
    yc_lead *l = yc_lead_of(lp);
    yc_leads_start();
    k->turn = 1;
    yc_thread *has = a_thread(lp, "has the only place");   /* (for an item: one that an agent started. The main conversation, or the person's own, at work take none of theirs) */
    has->origin = k->id;

    /* the person stops it: theirs to go on with, with its task as it was told */
    place(has, false);
    yc_thread *a = item_waits(l, k, &takes, 1);
    yc_msg *m = yc_msg_new(CMD_CANCEL);
    m->thread = a->id;
    yc_core_handle(m);
    yc_msg_free(m);
    yc_leads_run();
    CHECK(a->queue_held && !a->cap_wait && a->nqueue == 1 && yc_lead_work(l, 1)->state == YC_WORK_DOING && (yc_lead_work(l, 1)->flags & YC_WORKF_HALT) && noted(YC_WL_STOPPED, YC_BY_PERSON) == 1);
    place(has, true);
    yc_lead_due(l);
    CHECK(stays_idle(a) && a->nqueue == 1);
    queue_cmd(a, YC_QUEUE_RESUME, 0);
    CHECK(begins_with_task(a) && !(yc_lead_work(l, 1)->flags & YC_WORKF_HALT) && !a->nqueue);
    yc_ev_turn_ended(a, "cancelled", NULL);
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":1}]}") == YC_LEADNO_OK);

    /* the main conversation does: held up, to be judged; returned to it, the task goes first and what is said now after it */
    place(has, false);
    yc_thread *b = item_waits(l, k, &takes, 2);
    bool no = false;
    snprintf(args, sizeof args, "{\"thread_id\":%lld}", (long long)b->id);
    CHECK(tells(tool(k, "stop_thread", args, &no), "was not at work", "is being stopped") && !no);
    yc_leads_run();
    CHECK(b->queue_held && !b->cap_wait && b->nqueue == 1 && yc_lead_work(l, 2)->state == YC_WORK_STUCK && !strcmp(yc_lead_work(l, 2)->report, YC_T("core-work-stopped")) && !k->nqueue);
    place(has, true);
    yc_lead_due(l);
    CHECK(stays_idle(b) && b->nqueue == 1);
    says(k, IT_USER, "go on with it");
    CHECK(tool_says(k, "set_work", "{\"judge\":[{\"id\":2,\"verdict\":\"return\",\"wrong\":\"Go on, in blue.\"}]}", false, "#2 ", NULL));
    CHECK(begins_with_task(b) && b->nqueue == 1 && strstr(b->queue[0].text, "Go on, in blue.") && yc_lead_work(l, 2)->state == YC_WORK_DOING);
    yc_ev_turn_ended(b, "cancelled", NULL);
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":2}]}") == YC_LEADNO_OK);

    /* dropped, by either: nothing of it begins */
    for (int i = 0; i < 2; i++) {
        place(has, false);
        yc_thread *c = item_waits(l, k, &takes, 3 + i);
        says(k, IT_USER, "Drop Delta.");
        k->turn_from = YC_FROM_OWNER;
        if (i) CHECK(tool_says(k, "set_work", "{\"drop\":[{\"id\":4,\"why\":\"no\"}]}", false, "#4 dropped", NULL));
        else CHECK(WORK(YC_WORKCMD_SET, 0, "{\"drop\":[{\"id\":3}]}") == YC_LEADNO_OK);
        CHECK(c->queue_held && !c->cap_wait && !yc_lead_work(l, 3 + i));
        place(has, true);
        CHECK(stays_idle(c));
    }

    /* as many as the person says are done at once: whatever they do themselves, the places of all projects' agents raised with it, and not lowered. In a project of no git
     * one after another all the same; so these are of the same project and are told to begin by hand here */
    CHECK(yc_agents_most() == 1 && lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"together\":4}") == YC_LEADNO_OK && l->together == 4 && yc_agents_most() == 4);
    CHECK(lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"together\":2}") == YC_LEADNO_OK && yc_agents_most() == 4 && lead_cmd(CMD_LEAD, lp, YC_LEADCMD_SET, 0, 0, "{\"together\":4}") == YC_LEADNO_OK);
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"title\":\"E1\",\"said\":\"1\"},{\"title\":\"E2\",\"said\":\"2\"},{\"title\":\"E3\",\"said\":\"3\"},{\"title\":\"E4\",\"said\":\"4\"},{\"title\":\"E5\",\"said\":\"5\"}]}") == YC_LEADNO_OK);
    k->status = TH_RUNNING;
    yc_thread *own = a_thread(lp, "the person's own"), *e[5];
    own->status = TH_RUNNING;
    for (int i = 0; i < 5; i++) {
        yc_work *w = l->works[l->nworks - 5 + i];
        e[i] = a_thread(lp, w->title);
        e[i]->driver = &takes;
        e[i]->driven = e[i]->origin = k->id;
        e[i]->report_quiet = true;
        w->state = YC_WORK_DOING;
        w->thread = e[i]->id;
        w->plain = w->changed = true;
    }
    yc_lead_due(l);
    yc_leads_run();
    for (int i = 0; i < 4; i++) CHECK(at_work(e[i]) && !e[i]->cap_wait);
    CHECK(!at_work(e[4]) && e[4]->cap_wait);
    yc_leads_run();
    CHECK(list_says("\"whom\":4,\"why\":29"));   /* and that is said */
    yc_settings_set("agents.startedAtOnce", "5", 0);   /* (more places in the settings: it goes on at once) */
    turn_of = e[4];
    CHECK(loop_until(its_turn) && !e[4]->cap_wait && !e[4]->nqueue);
    yc_leads_run();
    CHECK(!list_has("\"why\":29"));

    yb_replace(&given, NULL);
    yb_replace(&row.queue, NULL);
    yc_settings_set("agents.startedAtOnce", NULL, 0);
    yc_mcp_stop();
    yc_leads_close();
    yc_leads_free();
    yc_queues_close();
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* whose list a conversation is in (projsum.c): where it was started, once; found where it works when that is gone */
static int64_t told_home(const yc_thread *t) {   /* what EV_THREAD says of it, 0 nothing: its own project's, or none */
    int64_t home = -1;
    yc_emit_thread((yc_thread *)t);
    for (yc_msg *m = yc_queue_take_all(yc_core_out), *n; m; m = n) {
        n = m->next;
        if (m->kind == EV_THREAD && m->thread == t->id && m->blob) {
            const char *at = m->blob;
            int i = 0;
            for (; i < 4 && (at = strchr(at, 0x1f)); i++) at++;
            home = at && i == 4 ? atoll(at) : -1;
        }
        yc_msg_free(m);
    }
    return home;
}
static void test_homes(const char *dir) {
    char path[1100], at[4][1200];
    snprintf(path, sizeof path, "%s/homes.db", dir);
    stage(dir);
    start_over();
    CHECK(yc_store_open(path));
    yc_project *p[4];   /* a group, two of its projects, another one */
    static const char *const NAMES[] = { "shop", "web", "api", "docs" };
    for (int i = 0; i < 4; i++) {
        snprintf(at[i], sizeof at[i], "%s/homes-%s", dir, NAMES[i]);
        CHECK(yb_fs_mkdirs(at[i], YB_FS_SHARED, NULL));
        p[i] = yc_add_project_named(at[i], NAMES[i]);
        CHECK(p[i] != NULL);
        if (!p[i]) return;
    }
    p[0]->group = true;
    yc_leads_init(&CORE.loop);
    const int64_t shop = p[0]->id, web = p[1]->id, api = p[2]->id, docs = p[3]->id;
    yc_thread *main_one = a_thread(shop, "main"), *own = a_thread(web, "own"), *sent = a_thread(web, "sent"), *near_by = a_thread(web, "helper"), *far = a_thread(docs, "far"), *handed = a_thread(api, "handed over");
    sent->driven = sent->origin = main_one->id;
    near_by->driven = near_by->origin = own->id;
    far->driven = far->origin = own->id;
    CHECK(yc_thread_home(main_one) == shop && yc_thread_home(own) == web);
    CHECK(yc_thread_home(sent) == shop && told_home(sent) == shop);
    CHECK(!yc_thread_home(near_by) && told_home(near_by) == 0);   /* (its driver's row counts it) */
    CHECK(yc_thread_home(far) == web);
    sent->driven = 0; sent->taken = true;   /* taken over: still the group's */
    CHECK(yc_thread_home(sent) == shop);
    sent->driven = main_one->id; sent->taken = false;
    handed->driven = main_one->id;   /* the person's own, given to the list: it stays in theirs */
    CHECK(yc_thread_home(handed) == api && told_home(handed) == -1);

    /* its item: listed while that is not over, then with the list's own ones */
    lp = shop;
    p[0]->group = false;   /* (its members are not in this store: the item is made as a plain project's) */
    CHECK(WORK(YC_WORKCMD_SET, 0, "{\"add\":[{\"title\":\"The cart\"}]}") == YC_LEADNO_OK);
    p[0]->group = true;
    const int64_t item = heard.item;
    sent->work = item;
    CHECK(yc_lead_undone(item) == shop && yc_thread_home(sent) == shop);
    yc_lead *l = yc_lead_of(shop);
    CHECK(l && l->nworks == 1);
    if (!l || !l->nworks) return;
    l->works[0]->state = YC_WORK_DROPPED;
    l->works[0]->changed = true;
    yc_lead_save(l);
    CHECK(!yc_lead_undone(item));
    CHECK(!yc_thread_home(sent));
    sent->pending = 1;   /* it asks something: seen, whatever its item is */
    CHECK(yc_thread_home(sent) == shop);
    sent->pending = 0;

    /* whoever sent it is gone */
    far->origin = far->driven = 999;
    CHECK(yc_thread_home(far) == docs);
    sent->work = 0;
    sent->origin = sent->driven = 999;
    CHECK(yc_thread_home(sent) == web);
    yc_leads_close();
    yc_leads_free();   /* (the next one's projects have these numbers again) */
    uv_run(&CORE.loop, UV_RUN_NOWAIT);
    yc_store_close();
}

/* the background tasks (test_tasks.c) */
void test_tasks(const char *dir, int *checks, int *failed);
static void with_tasks(const char *dir) {
    stage(dir);
    start_over();
    test_tasks(dir, &checks, &failed);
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
    snprintf(tpl, sizeof tpl, "%s/gitconfig", dir);
    uv_os_setenv("GIT_CONFIG_GLOBAL", tpl);   /* (nor their git's settings) */
    uv_os_unsetenv("GIT_CONFIG_PARAMETERS");   /* (run by one that does an item it has what keeps that one from pushing, which is looked for here: keeper.c) */
    yc_yahost_install();
    const char *only = getenv("YCODE_CORE_ONLY");   /* the names of those to be run, all without it */
    static const struct { const char *name; void (*run)(const char *dir); } EACH[] = {
        { "output", test_tool_output }, { "spaces", test_spaces }, { "picture", test_picture }, { "lanes", test_lanes }, { "unload", test_unload }, { "leads", test_leads }, { "keeper", test_keeper },
        { "handover", test_handover }, { "reminder", test_reminder }, { "uncommitted", test_uncommitted }, { "landing", test_landing }, { "newsubs", test_landing_new_subs }, { "waits", test_waits }, { "silent", test_silent }, { "going", test_going }, { "knows", test_knows }, { "stopped", test_stopped }, { "words", test_search_words }, { "whose", test_whose }, { "homes", test_homes }, { "room", test_room }, { "places", test_places }, { "tasks", with_tasks },
    };
    for (size_t i = 0; i < sizeof EACH / sizeof *EACH; i++)   /* (the lanes always: the loop of the others is made there) */
        if (!only || strstr(only, EACH[i].name) || EACH[i].run == test_lanes) EACH[i].run(dir);
    start_over();
    free(answered);
    yb_fs_rmtree(dir, 24, NULL);   /* (a submodule's repository, kept in its project's) */
    printf("core unit: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
