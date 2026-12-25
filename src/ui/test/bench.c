/* The performance budgets (design 15), measured in the app itself and driven like
 * the self tests: tests/bench.sh runs a Release build with YCODE_BENCH=<what>.
 *
 * A frame's cost is the UI thread's work between cui_app_frame returning and the
 * next call (the model, the events, building every component); drawing on the GPU
 * and presenting are CUI's and not counted. Each measure prints one line,
 * "bench: <name> <value> <unit>", that bench.sh compares with its budget.
 *
 *   scroll   the editor scrolled 40 lines a frame through the open file
 *   type     a character typed a frame in the middle of the open file (undone after)
 *   thread   the thread with the most items in the database (bench.sh chat: 10,000 items; research/bench/
 *            thread/run.sh): from its tab opening to every entry in and a frame built (and the slowest
 *            frame meanwhile), then scrolled 400 points a frame, then the memory
 *   memory   what the process holds, the open file loaded and the window idle
 *   open     a large file from its tab opening to its first lines on screen
 *   maxterm  A's terminal maximized and restored 8 times (its 160 ms each way): every frame meanwhile
 *   maxpanel C's panel (a file open in it) maximized and restored 8 times: every frame meanwhile
 *   restore  a restart: from the process' start, when each thing the restored window shows was asked for
 *            (its key first used) and when it was in, and the frames by then (ui_bench_restore; the self
 *            test's steps do not run)
 *   tree       (T6) the files view with YCODE_BENCH_DIRS folders "big/dN" expanded: frames, and the keys in use
 *   mention    the composer's @ list open, its query changed every frame (each frame ranks the folder's index again)
 *   quickopen  ⌘P open, its query changed every frame
 *   difftab    the diff tab of YCODE_SELFTEST_FILE (both sides large): frames
 *   gitlist    the Git view with the folder's changes (many untracked files): frames
 *   threads    the thread list searched for what every thread's title has: frames
 *   threadlist the thread page's list as it is, every project's (batch 23: with spaces made, their sections and the activity): frames
 *   mdpreview  the open Markdown file in preview, scrolled: frames
 *   mdlive     the open Markdown file edited in its preview: a letter typed in the middle each frame
 *   checkpoint a message sent: from it to the agent's turn running (its "before" checkpoint in between)
 *   wtcreate   a thread with a worktree: from it asked for to its worktree ready
 *   busy       YCODE_BENCH_AGENTS (0..8) new threads whose mock agents stream (a chunk every 30 ms each), and meanwhile
 *              the files view's src folder opened and closed every 12 frames: each frame's build, the time between
 *              frames (what is seen), the events a frame applied
 *   unfocused  (SC18) YCODE_BENCH_AGENTS agents streaming, nothing done to the window: its frames a second and this
 *              process's CPU over UNF_SECONDS, seen beside the window with the focus. YCODE_BENCH_FOCUS=1: as if it had the focus;
 *              YCODE_BENCH_UNSEEN=1: as if covered or minimized;
 *              YCODE_BENCH_SHOW=1: one of them in view
 *   contention (V3) data asked for afresh (its copy dropped, and RES_FRESH: the core computes it, not its kept one): git status, the working tree's
 *              changes, two folders, the file index, the branches, pages of the longest thread; first with nothing else
 *              going on, then while the selected thread's agent runs turn after turn (its checkpoints, its counts) and a
 *              file is written every 250 ms. Each probe's p50, p95 and longest, then the core's lanes (RK_STATS)
 * The start (process start to the first frame built) is measured in main.c. */
#include "base/util.h"
#include "client/res.h"
#include "proto/link.h"
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#else
#include <process.h>
#define getpid _getpid
#endif
#include <uv.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

#define BENCH_FRAMES 300

static double opening_started;

static struct {
    double times[BENCH_FRAMES];
    int n;
    bool recording;
    int phase, step;
    double t0;
    bool opening;             /* thread: the frames while it opens */
    double open_max, open_first;
    int open_frames;
} B;

void ui_bench_frame_done(double seconds) {
    if (B.recording && B.n < BENCH_FRAMES) B.times[B.n++] = seconds;
    if (B.opening) {
        if (seconds > B.open_max) B.open_max = seconds;
        B.open_frames++;
    }
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void report_p95(const char *name) {
    if (!B.n) { fprintf(stderr, "bench: %s none ms\n", name); return; }
    yb_qsort(B.times, (size_t)B.n, sizeof B.times[0], cmp_double);
    double p95 = B.times[(int)(B.n * 0.95) < B.n ? (int)(B.n * 0.95) : B.n - 1];
    fprintf(stderr, "bench: %s %.2f ms (p50 %.2f, max %.2f, %d frames)\n", name, p95 * 1000, B.times[B.n / 2] * 1000, B.times[B.n - 1] * 1000, B.n);
}

extern double kit_editor_blocks_max;

static double resident_mb(void) {
#ifdef __APPLE__
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) == KERN_SUCCESS) return (double)info.phys_footprint / (1024.0 * 1024.0);
#else
    FILE *f = fopen("/proc/self/statm", "r");
    long pages = 0, rss = 0;
    if (f) {
        if (fscanf(f, "%ld %ld", &pages, &rss) != 2) rss = 0;
        fclose(f);
        return (double)rss * 4096 / (1024.0 * 1024.0);
    }
#endif
    return -1;
}

/* ---- contention (V3) ---- */

#define CT_QUIET 4    /* rounds of every probe with nothing else going on */
#define CT_ROUNDS 12  /* then under load */
#define CT_GAP 0.2    /* seconds between one probe's answer and the next probe */
#define CT_LIMIT 30.0 /* a probe not answered by then counts as this long */

enum { P_STATUS, P_CHANGES, P_DIR, P_SUBDIR, P_INDEX, P_BRANCHES, P_PAGE, P_N };
static const char *const CT_NAMES[P_N] = { "gitstatus", "changes", "dir", "subdir", "fileindex", "branches", "page" };

static struct {
    double took[2][P_N][CT_ROUNDS];   /* [quiet, load][probe][round] */
    int n[2][P_N];
    int probe, round;
    bool load, asking;
    double asked, next_at, last_write;
    int writes, turns;
    yc_rkey key;
    char sub[64];
} CT;

static yc_rkey ct_key(int probe, int64_t root, const ui_thread *lt, int round) {
    switch (probe) {
    case P_STATUS: return ui_rkey(RK_GITSTATUS, root);
    case P_CHANGES: return (yc_rkey){ RK_CHANGES, root, 0, NULL };
    case P_DIR: return (yc_rkey){ RK_DIR, root, 0, "" };
    case P_SUBDIR: yb_snprintf(CT.sub, sizeof CT.sub, "m%d", round * 37 % 500); return (yc_rkey){ RK_DIR, root, 0, CT.sub };   /* (bench.sh's big repository) */
    case P_INDEX: return ui_rkey(RK_FILEINDEX, root);
    case P_BRANCHES: return ui_rkey(RK_BRANCHES, root);
    default: {
        int pages = lt && lt->item_count > 0 ? (lt->item_count - 1) / YC_PAGE_ITEMS + 1 : 1;
        return (yc_rkey){ RK_PAGE, lt ? lt->id : 0, (round * 7 + 3) % pages, NULL };
    }
    }
}

static int cmp_ms(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

static void ct_report(void) {
    for (int l = 0; l < 2; l++)
        for (int p = 0; p < P_N; p++) {
            int n = CT.n[l][p];
            if (!n) continue;
            double *v = CT.took[l][p];
            yb_qsort(v, (size_t)n, sizeof v[0], cmp_ms);
            fprintf(stderr, "bench: contention-%s-%s %.0f ms p95 (p50 %.0f, max %.0f, %d asks)\n", l ? "load" : "quiet", CT_NAMES[p],
                    v[(int)(n * 0.95) < n ? (int)(n * 0.95) : n - 1] * 1000, v[n / 2] * 1000, v[n - 1] * 1000, n);
        }
    ui_res_stats rs;
    ui_res_get_stats(&rs);
    fprintf(stderr, "bench: contention-ui-first %.0f ms p95 (p50 %.0f, max %.0f, %u answers; placeholders meanwhile)\n", yb_hist_ms(&rs.first, 0.95),
            yb_hist_ms(&rs.first, 0.5), rs.first.max * 1000, rs.first.count);
    fprintf(stderr, "bench: contention-ui-refresh %.0f ms p95 (p50 %.0f, max %.0f, %u answers; the old copy shown)\n", yb_hist_ms(&rs.refresh, 0.95),
            yb_hist_ms(&rs.refresh, 0.5), rs.refresh.max * 1000, rs.refresh.count);
    fprintf(stderr, "bench: contention-load %d turns, %d files written\n", CT.turns, CT.writes);
}

/* the load: the agent's next turn as soon as one ends (its requests allowed), and a file written every 250 ms */
static void ct_load(ui_thread *t, double now) {
    if (t->ask_seq && t->ask_options) {
        static int answered;
        if (answered != t->ask_seq) {
            answered = t->ask_seq;
            yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = t->id; m->seq = t->ask_seq; m->s1 = selftest_pick_allow(t->ask_options); yc_core_send(m);
        }
    } else if (!ui_thread_busy(t)) {
        ui_cmd(CMD_PROMPT, 0, t->id, "bench contention: tools", NULL, 0, 0);
        CT.turns++;
    }
    const char *proj = getenv("YCODE_SELFTEST");
    if (proj && now - CT.last_write >= 0.25) {   /* (the bench's own project: a test may write it, R1 is the views') */
        CT.last_write = now;
        char path[1024];
        yb_snprintf(path, sizeof path, "%s/bench-load-%d.txt", proj, CT.writes % 20);
        FILE *f = fopen(path, "w");
        if (f) { fprintf(f, "write %d\n", CT.writes); fclose(f); }
        CT.writes++;
    }
}

/* one frame: the probe asked for its data, waited for, then the next one; false until all are done */
static bool ct_step(cui_ctx *ui, double now) {
    ui_thread *t = model_thread(M.selected), *lt = NULL;
    if (!t) return false;
    for (int i = 0; i < M.nthreads; i++) if (!lt || M.threads[i]->item_count > lt->item_count) lt = M.threads[i];
    int64_t root = t->root;
    if (CT.load) ct_load(t, now);
    cui_request_wakeup(ui, 0.02f);
    if (CT.asking) {
        const ui_res *r = ui_res_use(CT.key, YC_PRIO_VISIBLE);
        bool in = r->state == RS_READY || r->state == RS_ERROR;
        if (!in && now - CT.asked < CT_LIMIT) return false;
        int l = CT.load;
        if (CT.n[l][CT.probe] < CT_ROUNDS) CT.took[l][CT.probe][CT.n[l][CT.probe]++] = in ? now - CT.asked : CT_LIMIT;
        CT.asking = false;
        ui_res_let_go(CT.key);
        CT.next_at = now + CT_GAP;
        if (++CT.probe == P_N) {
            CT.probe = 0;
            CT.round++;
            if (!CT.load && CT.round >= CT_QUIET) { CT.load = true; CT.round = 0; CT.next_at = now + 2.0; }   /* the load going first */
            else if (CT.load && CT.round >= CT_ROUNDS) return true;
        }
        return false;
    }
    if (now < CT.next_at) return false;
    CT.key = ct_key(CT.probe, root, lt, CT.round);
    ui_res_forget(CT.key);   /* no copy: the core computes it (as when one comes back to a view after the cache let it go) */
    ui_res_use(CT.key, YC_PRIO_VISIBLE);
    ui_res_refresh(CT.key);   /* computed afresh: not answered from what the core keeps (V6), the computing is what is measured */
    CT.asked = now;
    CT.asking = true;
    return false;
}

/* ---- busy: frames while agents stream ---- */

static bool busy_step(cui_ctx *ui, double now) {
    static int phase, want, made, frames;
    static double t0, last, gaps[BENCH_FRAMES];
    static int ngaps;
    static int64_t ids[8];
    ui_thread *t = model_thread(M.selected);
    if (!t) return false;
    cui_request_wakeup(ui, 0);   /* frames as fast as they come: the build is what is measured, not an idle window */
    for (int i = 0; i < M.nthreads; i++) {   /* the agents' requests allowed (the mock asks before it writes) */
        ui_thread *w = M.threads[i];
        static int answered[64];
        if (w->ask_seq && w->ask_options && answered[i % 64] != w->ask_seq) {
            answered[i % 64] = w->ask_seq;
            yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->ask_seq; m->s1 = selftest_pick_allow(w->ask_options); yc_core_send(m);
        }
    }
    if (phase == 0) {
        want = getenv("YCODE_BENCH_AGENTS") ? atoi(getenv("YCODE_BENCH_AGENTS")) : 0;
        if (want > 8) want = 8;
        M.sidebar_view = VIEW_FILES; M.sidebar_shown = true;
        for (int i = 0; i < want; i++) ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "bench busy: stream", 0, 0);
        t0 = now; phase = 1; return false;
    }
    if (phase == 1) {   /* the agents streaming: their threads running */
        int running = 0;
        for (int i = 0; i < M.nthreads; i++) running += M.threads[i]->status == TH_RUNNING;
        if (running < want && now - t0 < 20) return false;
        made = running;
        (void)ids;
        t0 = now; phase = 2; return false;
    }
    if (phase == 2) { if (now - t0 < 2.0) return false; B.recording = true; phase = 3; last = 0; }   /* their text flowing */
    if (last > 0 && ngaps < BENCH_FRAMES) gaps[ngaps++] = now - last;
    last = now;
    if (frames++ % 12 == 0) ui_files_test_toggle(t->root, "src");
    if (B.n < BENCH_FRAMES) return false;
    B.recording = false;
    report_p95("busy");
    yb_qsort(gaps, (size_t)ngaps, sizeof gaps[0], cmp_double);
    if (ngaps) fprintf(stderr, "bench: busy-gap %.1f ms p95 (p50 %.1f, max %.1f; %d agents streaming)\n", gaps[(int)(ngaps * 0.95)] * 1000,
                       gaps[ngaps / 2] * 1000, gaps[ngaps - 1] * 1000, made);
    fprintf(stderr, "bench: busy-drained %zu events at most in a frame\n", ui_drain_most());
    return true;
}

/* ---- unfocused (SC18): what a window left alone costs while agents work ---- */

#define UNF_SECONDS 8.0
static bool quiet;
bool ui_bench_quiet(void) { return quiet; }   /* the self test asks for no frames of its own */

static double cpu_seconds(void) {
    uv_rusage_t u;
    if (uv_getrusage(&u)) return 0;
    return (double)(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + (double)(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
}

static bool unfocused_step(cui_ctx *ui, double now) {
    static int phase, want, frames;
    static double t0, cpu0;
    ui_thread *t = model_thread(M.selected);
    if (!t) return false;
    if (cui_window_focused(ui) != (getenv("YCODE_BENCH_FOCUS") && atoi(getenv("YCODE_BENCH_FOCUS")))) cui_input_focus(ui, !cui_window_focused(ui));   /* (a hidden window starts as if it had it) */
    cui_input_visible(ui, !getenv("YCODE_BENCH_UNSEEN"));
    if (phase == 0) {
        want = getenv("YCODE_BENCH_AGENTS") ? atoi(getenv("YCODE_BENCH_AGENTS")) : 4;
        for (int i = 0; i < want; i++) ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "bench unfocused: stream long", 0, 0);
        t0 = now; phase = 1; return false;
    }
    for (int i = 0; i < M.nthreads; i++) {   /* their requests allowed */
        ui_thread *w = M.threads[i];
        static int answered[64];
        if (w->ask_seq && w->ask_options && answered[i % 64] != w->ask_seq) {
            answered[i % 64] = w->ask_seq;
            yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->ask_seq; m->s1 = selftest_pick_allow(w->ask_options); yc_core_send(m);
        }
    }
    int running = 0, asking = 0;
    for (int i = 0; i < M.nthreads; i++) { running += M.threads[i]->status == TH_RUNNING; asking += M.threads[i]->ask_seq != 0; }
    if (phase == 1) {
        if ((running < want || asking) && now - t0 < 20) return false;
        if (getenv("YCODE_BENCH_SHOW")) for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->status == TH_RUNNING) { ui_select_thread(M.threads[i]->id); break; }   /* its text on screen as it streams */
        t0 = now; phase = 2; return false;
    }
    if (phase == 2) { if (now - t0 < 3.0) return false; quiet = true; t0 = now; cpu0 = cpu_seconds(); frames = 0; phase = 3; return false; }
    frames++;
    if (now - t0 < UNF_SECONDS) { cui_request_wakeup(ui, (float)(UNF_SECONDS - (now - t0)) + 0.01f); return false; }
    quiet = false;
    fprintf(stderr, "bench: unfocused %.1f frames/s (%d frames in %.1f s; CPU %.1f%% of a core; %d agents streaming at its end)\n", frames / (now - t0), frames,
            now - t0, (cpu_seconds() - cpu0) * 100 / (now - t0), running);
    return true;
}

/* one step of the bench in YCODE_BENCH; true once it has reported */
/* plan 26: the folders (a line each) on the list and in one project group, its draft in front: true once it is */
static bool group_of_many(cui_ctx *ui, const char *folders) {
    static int sent;   /* 1 the projects asked for, 2 the group */
    int want = 0, n = 0;
    int64_t ids[YC_GROUP_MEMBERS];
    ui_project *g = NULL;
    for (const char *p = folders; *p; want++) {
        size_t len = strcspn(p, "\n");
        char *path = yb_strndup(p, len);
        for (int i = 0; i < M.nprojects && n < YC_GROUP_MEMBERS; i++) if (M.projects[i].path && yb_path_same(M.projects[i].path, path)) ids[n++] = M.projects[i].id;
        if (!sent) { yc_msg *m = yc_msg_new(CMD_ADD_PROJECT); m->s1 = path; yc_core_send(m); } else free(path);
        p += len + (p[len] != 0);
    }
    for (int i = 0; i < M.nprojects; i++) if (M.projects[i].group) g = &M.projects[i];
    if (!sent) sent = 1;
    if (g && M.current_project != g->id) ui_new_thread(g->id, false);
    else if (g && g->nmembers == want) return true;
    else if (sent == 1 && n == want) { sent = 2; ui_group_send(YC_GROUP_NEW, 0, "All", ids, n, 0); }
    cui_request_wakeup(ui, 0.1f);
    return false;
}

bool ui_bench_step(cui_ctx *ui) {
    const char *what = getenv("YCODE_BENCH");
    if (!what) return true;
    double now = yb_now();
    if (!strcmp(what, "scroll")) {
        if (B.phase == 0) { B.recording = true; B.phase = 1; }
        kit_editor_test_scroll(B.step++ * 40 % (kit_editor_lines() > 50 ? kit_editor_lines() - 50 : 1));
        if (B.n < BENCH_FRAMES) return false;
        report_p95("scroll");
    } else if (!strcmp(what, "type") || !strcmp(what, "typefind")) {   /* typefind: with the find bar open on a common word (U12) */
        if (B.phase == 0) {
            kit_editor_test_caret(kit_editor_lines() / 2, 0);
            if (!strcmp(what, "typefind")) kit_editor_test_find_open("sqlite3");
            B.phase = 1; return false;
        }
        if (B.phase == 1) { B.recording = true; B.phase = 2; }
        kit_editor_test_type(ui, "x");
        if (B.n < BENCH_FRAMES) return false;
        report_p95(what);
        { extern long ed_find_runs; fprintf(stderr, "bench: %s-searches %ld\n", what, ed_find_runs); }
        fprintf(stderr, "bench: type-blocks %.2f ms (the longest scan for folding blocks)\n", kit_editor_blocks_max * 1000);
        for (int i = 0; i < BENCH_FRAMES + 2; i++) kit_editor_test_undo_one();   /* the file as it was: nothing is saved */
    } else if (!strcmp(what, "thread")) {
        static ui_thread *t;
        if (B.phase == 0) {   /* the longest thread, opened */
            for (int i = 0; i < M.nthreads; i++) if (!t || M.threads[i]->item_count > t->item_count) t = M.threads[i];
            if (!t || t->item_count <= 0) return false;
            B.opening = true;
            B.t0 = now;
            ui_tab_open_thread(t->id);
            B.phase = 1;
            return false;
        }
        if (B.phase == 1) {   /* every item in, and one frame built with them */
            const ui_res *r = ui_res_peek(ui_rkey(RK_ITEMS, t->id));
            if (!r || r->state != RS_READY || t->nitems < t->item_count) return false;
            B.open_first = now;
            B.phase = 2;
            return false;
        }
        if (B.phase == 2) {
            B.opening = false;
            fprintf(stderr, "bench: thread-open %.0f ms (%d items, the items in after %.0f ms, %d frames, slowest %.1f ms)\n", (now - B.t0) * 1000,
                    t->nitems, (B.open_first - B.t0) * 1000, B.open_frames, B.open_max * 1000);
            B.phase = 3;
            B.t0 = now;
            return false;
        }
        if (B.phase == 3) {
            static bool opened;
            if (getenv("YCODE_BENCH_TOOLS") && !opened) { ui_chat_test_open_tools(true); ui_chat_test_toggle_group(t->id); opened = true; }   /* SC22: every tool call's detail opened */
            if (now - B.t0 < 1.0) return false;
            B.recording = true; B.phase = 4;
        }
        if (B.phase == 4) {
            ui_chat_test_scroll((float)(B.step++ % 200) * (getenv("YCODE_BENCH_STEP") ? (float)atof(getenv("YCODE_BENCH_STEP")) : 400));
            if (B.n < BENCH_FRAMES) return false;
            report_p95("thread-scroll");
            if (getenv("YCODE_BENCH_TOOLS")) {
                int cmds, diffs, asks;
                ui_tool_test_counts(&cmds, &diffs, &asks);
                fprintf(stderr, "bench: tools-drawn %d commands, %d diffs, %ld details parsed\n", cmds, diffs, ui_tool_test_parses());
            }
            B.recording = false;
            B.phase = 5;
            B.t0 = now;
            return false;
        }
        if (now - B.t0 < 2.0) return false;
        fprintf(stderr, "bench: thread-memory %.1f MB\n", resident_mb());
    } else if (!strcmp(what, "maxterm") || !strcmp(what, "maxpanel")) {
        bool term = !strcmp(what, "maxterm");
        static unsigned long resizes0;
        /* YCODE_BENCH_TERM: the terminal shown (in C: the panel's), a long scrollback printed in it first (40,000 lines) */
        bool with_term = term || getenv("YCODE_BENCH_TERM");
        if (B.phase == 0) {
            if (!term) {
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                M.panel_open = true; M.panel_view = false;
                for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE) { ui_tab_activate(i); break; }
            }
            if (with_term) ui_term_show(true);
            B.t0 = now; B.phase = 1; return false;
        }
        if (B.phase == 1) {
            if (now - B.t0 < 2.0) return false;
            if (with_term && B.step == 0) {
                const char *cmd = "seq 1 40000 | sed 's/$/ of a line long enough to wrap when the terminal is narrow, and it is/'\r";
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = ui_term_root(); m->s1 = yb_strdup(cmd); m->i1 = (int)strlen(cmd); yc_core_send(m);
                B.step = 1; B.t0 = now; return false;
            }
            if (with_term && now - B.t0 < 4.0) return false;
            B.recording = true; B.t0 = now; B.phase = 2; B.step = 0;
            resizes0 = ui_term_test_resizes();
        }
        static double gaps[600], last_frame;   /* the time between frames while moving: what is seen (drawing included) */
        static int ngaps;
        static double moved_at;
        if (B.phase == 2 && last_frame > 0 && now - moved_at < 0.2 && ngaps < 600) gaps[ngaps++] = now - last_frame;
        last_frame = now;
        if (B.phase == 2) {   /* a toggle every 0.4 s: the 160 ms move and a rest */
            if (B.step < 16 && now - B.t0 >= 0.4) {
                B.t0 = now;
                bool on = (B.step++ % 2) == 0;
                if (term) ui_term_test_maximize(on); else M.panel_max = on;
                moved_at = now;
            }
            if (B.step < 16 || now - B.t0 < 0.4) return false;
            B.recording = false;
            report_p95(what);
            yb_qsort(gaps, (size_t)ngaps, sizeof gaps[0], cmp_double);
            if (ngaps) fprintf(stderr, "bench: %s-gap %.1f ms (p50 %.1f, max %.1f, %d frames in 16 moves, %lu terminal resizes)\n", what,
                               gaps[(int)(ngaps * 0.95)] * 1000, gaps[ngaps / 2] * 1000, gaps[ngaps - 1] * 1000, ngaps, ui_term_test_resizes() - resizes0);
        }
    } else if (!strcmp(what, "tree") || !strcmp(what, "mention") || !strcmp(what, "quickopen") || !strcmp(what, "difftab") ||
               !strcmp(what, "gitlist") || !strcmp(what, "threads") || !strcmp(what, "threadlist") || !strcmp(what, "mdpreview") || !strcmp(what, "mdlive")) {
        /* T6: a view set up, 3 s for its data, then BENCH_FRAMES frames recorded (the action of each frame first) */
        ui_thread *t = getenv("YCODE_BENCH_MEMBERS") && M.current_project ? model_draft(M.current_project, false) : NULL;   /* (a group's draft) */
        if (!t) t = model_thread(M.selected);
        if (B.phase == 0) {
            if (!t) return false;
            if (!strcmp(what, "tree")) {
                M.sidebar_view = VIEW_FILES; M.sidebar_shown = true;
                ui_files_expand(t->root, "big");
                int dirs = getenv("YCODE_BENCH_DIRS") ? atoi(getenv("YCODE_BENCH_DIRS")) : 300;
                for (int i = 0; i < dirs; i++) { char p[32]; yb_snprintf(p, sizeof p, "big/d%d", i); ui_files_expand(t->root, p); }
            } else if (!strcmp(what, "mention")) {
                if (!getenv("YCODE_BENCH_MEMBERS")) ui_tab_open_thread(t->id);
                else if (!group_of_many(ui, getenv("YCODE_BENCH_MEMBERS"))) return false;
            } else if (!strcmp(what, "quickopen")) {
                ui_picker_open(ui);
            } else if (!strcmp(what, "difftab")) {
                M.sidebar_view = VIEW_GIT; M.sidebar_shown = true;
                ui_load_root_changes(t->root);
                B.opening = true; B.open_max = 0; B.open_frames = 0;   /* its texts come (and are colored) from here */
            } else if (!strcmp(what, "gitlist")) {
                M.sidebar_view = VIEW_GIT; M.sidebar_shown = true;
                ui_load_root_changes(t->root);
            } else if (!strcmp(what, "threads")) {
                M.sidebar_shown = true; M.threads_open = true;
                ui_thread_list_test_search(getenv("YCODE_BENCH_QUERY") ? getenv("YCODE_BENCH_QUERY") : "Synthetic");   /* inflate.py's titles */
            } else if (!strcmp(what, "threadlist")) {
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                M.sidebar_shown = true;
            } else if (!strcmp(what, "mdpreview") || !strcmp(what, "mdlive")) {
                ui_tab *tab = ui_tab_active();
                if (tab && tab->kind == TAB_FILE) tab->mode = FILE_MODE_PREVIEW;
            }
            B.t0 = now; B.phase = 1; return false;
        }
        if (B.phase == 1) {
            if (!strcmp(what, "difftab") && M.ndiff && now - B.t0 > 1.5 && B.step == 0) {   /* the big file's diff tab */
                for (int i = 0; i < M.ndiff; i++)
                    if (getenv("YCODE_SELFTEST_FILE") && !strcmp(M.diff_files[i].path, getenv("YCODE_SELFTEST_FILE"))) ui_git_open_file(i);
                B.step = 1;
            }
            if (now - B.t0 < 3.0) return false;
            if (B.opening) {
                B.opening = false;
                fprintf(stderr, "bench: difftab-open %.2f ms (the slowest frame of %d from the Git view opened; colored on a thread %ld times)\n",
                        B.open_max * 1000, B.open_frames, ui_diff_lex_runs());
            }
            B.recording = true; B.phase = 2; B.step = 0;
        }
        char q[32];   /* the queries: a new one each frame, as typing makes them */
        if (!strcmp(what, "mention") && t) yb_snprintf(ui_draft(t), UI_DRAFT_CAP, "@f%d", B.step % 97);
        if (!strcmp(what, "quickopen")) { yb_snprintf(q, sizeof q, "f%d", B.step % 97); ui_picker_test_query(q); }
        if (!strcmp(what, "mdpreview")) ui_markdown_test_jump((float)(B.step % 200) * 300);
        if (!strcmp(what, "mdlive")) {   /* plan 24: a letter each frame in the middle of the text, in its preview */
            ui_tab *tab = ui_tab_active();
            kit_editor_doc_info d;
            if (B.step == 0 && kit_editor_doc_open(ui, tab->root, tab->path) == 1 && kit_editor_doc(&d)) ui_mdlive_test_start(d.len / 2);
            if (B.step > 5) ui_mdlive_test_type(ui, B.step % 9 ? "x" : " ");
        }
        B.step++;
        if (B.n < BENCH_FRAMES) return false;
        report_p95(what);
        ui_res_stats rs;
        ui_res_get_stats(&rs);
        fprintf(stderr, "bench: %s-keys %d keys (peak %d)\n", what, rs.keys, rs.keys_peak);
        if (!strcmp(what, "mdlive")) { ui_mdlive_state ls; ui_mdlive_test(&ls); fprintf(stderr, "bench: mdlive-typed %zu bytes in the text, the caret at %zu (in view: %d)\n", ls.len, ls.caret, ls.seen); }
        fprintf(stderr, "bench: %s-decode %.2f ms (the longest a resource took to decode)\n", what, rs.decode_max * 1000);
        if (t && !strcmp(what, "mention")) ui_draft(t)[0] = 0;
        if (!strcmp(what, "difftab") && M.diff_selected >= 0 && M.diff_selected < M.ndiff) {   /* U11: the colors came */
            const ui_diff_text *x = model_diff_text(&M.diff_files[M.diff_selected], YC_PRIO_VISIBLE);
            fprintf(stderr, "bench: difftab-spans %d spans (new side; old %d, %s, runs %ld)\n", x ? x->nspans[1] : -1, x ? x->nspans[0] : -1, M.diff_files[M.diff_selected].path, ui_diff_lex_runs());
        }
    } else if (!strcmp(what, "checkpoint") || !strcmp(what, "wtcreate")) {
        /* a message: to its turn running (checkpoint); a worktree thread: to its worktree ready (wtcreate) */
        static int64_t before;
        ui_thread *t = model_thread(M.selected);
        if (B.phase == 0) {
            if (!t || ui_thread_busy(t)) return false;
            B.t0 = now;
            if (!strcmp(what, "checkpoint")) ui_cmd(CMD_PROMPT, 0, t->id, "bench: a message", NULL, 0, 0);
            else { before = t->id; M.select_next_new = t->project; ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "bench: a worktree", 1, 0); }
            B.phase = 1;
            return false;
        }
        if (!strcmp(what, "checkpoint")) {
            if (!t || t->status != TH_RUNNING) { if (now - B.t0 < 60) return false; }
        } else {
            if (!t || t->id == before || t->wt_state != YC_WT_READY) { if (now - B.t0 < 120) return false; }
        }
        fprintf(stderr, "bench: %s %.0f ms\n", what, (now - B.t0) * 1000);
    } else if (!strcmp(what, "busy")) {
        if (!busy_step(ui, now)) return false;
    } else if (!strcmp(what, "unfocused")) {
        if (!unfocused_step(ui, now)) return false;
    } else if (!strcmp(what, "contention")) {
        if (B.phase == 0) {
            if (!ct_step(ui, now)) return false;
            ct_report();
            B.phase = 1;
            B.t0 = now;
        }
        {   /* the core's lanes, as RK_STATS has them now */
            static bool asked;
            yc_rkey k = { RK_STATS, 0, 0, NULL };
            if (!asked) { ui_res_forget(k); asked = true; }
            const ui_res *r = ui_res_use(k, YC_PRIO_VISIBLE);
            if (r->state != RS_READY && now - B.t0 < 10) { cui_request_wakeup(ui, 0.02f); return false; }
            for (const char *p = r->blob; p && *p;) {
                const char *nl = strchr(p, '\n');
                int len = nl ? (int)(nl - p) : (int)strlen(p);
                fprintf(stderr, "bench: contention-core %.*s\n", len, p);
                p = nl ? nl + 1 : NULL;
            }
        }
    } else if (!strcmp(what, "memory")) {
        if (B.phase == 0) { B.t0 = now; B.phase = 1; }
        if (now - B.t0 < 2.0) return false;   /* idle a moment first */
        fprintf(stderr, "bench: memory %.1f MB\n", resident_mb());
        if (getenv("YCODE_BENCH_HOLD")) { fprintf(stderr, "bench: holding pid %d\n", (int)getpid()); uv_sleep((unsigned)atoi(getenv("YCODE_BENCH_HOLD")) * 1000); }   /* K10: looked at from outside (footprint) */
    } else if (!strcmp(what, "open")) {   /* from the tab opening (selftest.c) to the editor having its lines */
        if (!kit_editor_shows()) return false;
        fprintf(stderr, "bench: open %.0f ms\n", (now - opening_started) * 1000);
    }
    B.recording = false;
    return true;
}

/* when the self test opened the file's tab */
void ui_bench_file_opened(double at) { if (!opening_started) opening_started = at; }

/* ---- restore: a restart, the window as the session left it ---- */

typedef struct { const char *name; double asked, ready; int frame; } restore_mark;

static restore_mark RM[] = { { "hello" }, { "session" }, { "agents" }, { "tree" }, { "file" }, { "chat-index" }, { "chat-text" }, { "git" } };
enum { R_HELLO, R_SESSION, R_AGENTS, R_TREE, R_FILE, R_INDEX, R_TEXT, R_GIT, R_N };

/* a key's copy: asked (it is known to the registry) and in (ready, with data or not) */
static void mark_res(restore_mark *m, const ui_res *r, double now, int frame) {
    if (!r) return;
    if (!m->asked) m->asked = now;
    if (!m->ready && (r->state == RS_READY || r->state == RS_ERROR)) { m->ready = now; m->frame = frame; }
}

static void mark_at(restore_mark *m, bool there, double now, int frame) {
    if (there && !m->ready) { if (!m->asked) m->asked = now; m->ready = now; m->frame = frame; }
}

bool ui_bench_restore(cui_ctx *ui, double started) {
    static int frame;
    static double first;
    double now = yb_now();
    frame++;
    if (!first) first = now;
    mark_at(&RM[R_HELLO], ui_res_epoch() != 0, now, frame);
    mark_at(&RM[R_SESSION], M.ntabs > 0, now, frame);
    mark_res(&RM[R_AGENTS], ui_res_peek(ui_rkey(RK_AGENTS, 0)), now, frame);
    int64_t b = model_current_root();
    if (b) {
        mark_res(&RM[R_TREE], ui_res_peek((yc_rkey){ RK_DIR, b, 0, "" }), now, frame);
        mark_res(&RM[R_GIT], ui_res_peek(ui_rkey(RK_GITSTATUS, b)), now, frame);
    }
    ui_tab *tab = ui_tab_active();
    if (tab && tab->kind == TAB_FILE && tab->root) mark_res(&RM[R_FILE], ui_res_peek((yc_rkey){ RK_FILE, tab->root, 0, tab->path }), now, frame);
    ui_thread *t = model_thread(M.selected);
    if (t && t->id > 0) {
        mark_res(&RM[R_INDEX], ui_res_peek(ui_rkey(RK_ITEMS, t->id)), now, frame);
        mark_at(&RM[R_TEXT], t->nitems > 0 && t->items[t->nitems - 1].loaded, now, frame);
    }
    bool all = true;
    for (int i = 0; i < R_N; i++) all &= RM[i].ready > 0 || (i == R_FILE && !(tab && tab->kind == TAB_FILE));
    if (!all && now - first < 8) { cui_request_wakeup(ui, 0); return false; }
    fprintf(stderr, "bench: restore-first-frame %.0f ms\n", (first - started) * 1000);
    double late = 0;   /* the last of them after the first frame: the window showed placeholders that long */
    for (int i = 0; i < R_N; i++) if (RM[i].ready - first > late) late = RM[i].ready - first;
    fprintf(stderr, "bench: restore-late %.0f ms\n", late * 1000);
    for (int i = 0; i < R_N; i++) {
        const restore_mark *m = &RM[i];
        if (!m->ready) { fprintf(stderr, "bench: restore-%s none\n", m->name); continue; }
        fprintf(stderr, "bench: restore-%s %.0f ms (asked at %.0f ms, %.0f ms after; frame %d)\n", m->name, (m->ready - started) * 1000,
                (m->asked - started) * 1000, (m->ready - m->asked) * 1000, m->frame);
    }
    return true;
}
