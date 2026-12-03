#include "proto/link.h"
#include "os/wake.h"
#include "ui/model.h"
#include "ui/res.h"
#include "ui/test/selftest.h"
#include "ui/term/term.h"
#include "ui/ui_internal.h"
#include "ui/view.h"
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The core's events, applied to the read model at the start of a frame, within a budget: a burst
 * (a terminal printing a large file, an agent streaming fast) is spread over frames instead of
 * holding one for seconds. What is left waits here, in order, ahead of what comes next. */
#define DRAIN_SECONDS 0.004
#define DRAIN_BYTES (8u << 20)

static yc_msg *pending, *pending_tail;
static size_t drained_most;   /* the most events one frame applied, for the self test */

size_t ui_drain_most(void) { return drained_most; }

static double slowest_frame;   /* the longest frame build since ui_frame_slowest last reset it */

double ui_frame_slowest(bool reset) {
    double s = slowest_frame;
    if (reset) slowest_frame = 0;
    return s;
}

static void drain(cui_ctx *ui) {
    yc_msg *fresh = yc_core_take_events();
    if (fresh) {
        if (pending_tail) pending_tail->next = fresh; else pending = fresh;
        while (fresh->next) fresh = fresh->next;
        pending_tail = fresh;
    }
    double t0 = yc_now();
    size_t bytes = 0, n = 0;
    while (pending) {
        yc_msg *m = pending;
        pending = m->next;
        if (!pending) pending_tail = NULL;
        bytes += yc_msg_bytes(m);
        model_apply(m);
        yc_msg_free(m);
        n++;
        if (pending && (bytes >= DRAIN_BYTES || yc_now() - t0 >= DRAIN_SECONDS)) break;
    }
    if (n > drained_most) drained_most = n;
    if (pending) cui_request_wakeup(ui, 0);   /* the rest next frame, at once */
#if !defined(__APPLE__) && !defined(_WIN32) && !defined(YCODE_X11_WAKE)
    /* no cross-thread wake on this backend: poll while an agent works */
    for (int i = 0; i < M.nthreads; i++)
        if (M.threads[i]->status == TH_RUNNING || M.threads[i]->status == TH_STARTING) { cui_request_wakeup(ui, 0.05f); break; }
    cui_request_wakeup(ui, 0.5f);
#endif
}

/* Making the window takes a few hundred ms (AppKit), while the core has the projects, the threads and
 * the session ready in a few (EV_HELLO comes after them). They are applied first, at most PREFETCH_WAIT
 * spent waiting for them, and what the restored window shows first is asked for (ui_session_prefetch):
 * its answers come while the window is made, and the first frame draws them (research/bench/restore). */
#define PREFETCH_WAIT 0.03

static void prefetch(void) {
    double until = yc_now() + PREFETCH_WAIT;
    for (;;) {
        for (yc_msg *m = yc_core_take_events(), *n; m; m = n) {
            n = m->next;
            model_apply(m);
            yc_msg_free(m);
        }
        if (ui_res_epoch() || yc_now() >= until) break;
        uv_sleep(1);
    }
    if (ui_res_epoch()) ui_session_prefetch();
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--core")) return yc_core_serve();   /* the core as a process of its own, no window */
    double started = yc_now();   /* YCODE_BENCH=start: to the first frame built */
    /* from the tray (ui/tray/tray.c): a thread to show, or the settings */
    int64_t open_thread = argc > 1 && !strncmp(argv[1], "--open-thread=", 14) ? atoll(argv[1] + 14) : 0;
    bool open_settings = argc > 1 && !strcmp(argv[1], "--open-settings");
    /* the link (research/ycode-core拆分设计.html 3, 5): a core of its own process, which keeps working with the window
     * closed; in process for the self tests and benchmarks (they count on a core of their own each run); YCODE_LINK
     * (socket, inproc) decides otherwise */
    const char *link = getenv("YCODE_LINK");
    bool test = selftest_enabled() || getenv("YCODE_BENCH");
    if (link ? !strcmp(link, "socket") : !test) yc_link_use(&YC_LINK_SOCKET);
    yc_core_start(yc_wake_ui);
    ui_res_hooks(yc_core_send);
    model_res_kinds();
    ui_res_hello();
    prefetch();
    double t_core = yc_now();
    int win_w = 1360, win_h = 860;   /* YCODE_WINDOW=WxH: tests/pixel uses Winc's 1280x820 */
    if (getenv("YCODE_WINDOW")) sscanf(getenv("YCODE_WINDOW"), "%dx%d", &win_w, &win_h);
    cui_app *app = cui_app_create(&(cui_app_desc){ .title = "ycode", .width = win_w, .height = win_h, .min_width = 720, .min_height = 480,
                                                   .follow_system_theme = !selftest_enabled(), .accent = CUI_ACCENT_NEUTRAL,
                                                   .custom_titlebar = true, .titlebar_height = 2 * UI_MARGIN + UI_TOP_BAR,
                                                   .titlebar_buttons_left = UI_TRAFFIC_LEFT,
                                                   .theme = getenv("YCODE_DARK") ? CUI_THEME_DARK : CUI_THEME_LIGHT,
                                                   .app_id = "dev.ycode.app",
                                                   /* the platform's GPU renderer (Metal on macOS); CUI_RENDERER=opengl|software overrides */
                                                   .renderer = getenv("CUI_RENDERER") ? CUI_RENDERER_AUTO : CUI_RENDERER_GPU,
                                                   /* self tests run without a window on screen (YCODE_SELFTEST_SHOW=1 shows it) */
                                                   .hidden = selftest_enabled() && !getenv("YCODE_SELFTEST_SHOW") });
    yc_core_settle();   /* a core started for this window came up while it was made, or the core runs in process */
    if (!app) { yc_core_stop(); return 1; }
    bool timing = getenv("YCODE_BENCH") && !strcmp(getenv("YCODE_BENCH"), "start");   /* where the start goes */
    bool restore = getenv("YCODE_BENCH") && !strcmp(getenv("YCODE_BENCH"), "restore");   /* a restart's things, as they come */
    double t_app = yc_now();
    ui_look_install(cui_app_ui(app));
    double t_look = yc_now();
    ui_fonts_install(cui_app_ui(app));
    double t_fonts = yc_now();
    term_install(cui_app_ui(app));
    yc_wake_init(cui_app_native_window(app));
    double t_ready = yc_now();
    if (timing) fprintf(stderr, "bench: start-core %.0f ms\nbench: start-window %.0f ms\nbench: start-look %.0f ms\nbench: start-fonts %.0f ms\nbench: start-terminal %.0f ms\n",
                        (t_core - started) * 1000, (t_app - t_core) * 1000, (t_look - t_app) * 1000, (t_fonts - t_look) * 1000, (t_ready - t_fonts) * 1000);
    bool first = true;
    while (cui_app_frame(app)) {
        double frame_t0 = yc_now();
        if (first && timing) fprintf(stderr, "bench: start-wait %.0f ms\n", (frame_t0 - t_ready) * 1000);   /* the first frame's events */
        cui_ctx *ui = cui_app_ui(app);
        ui_editor_frame_begin();   /* the keys of this frame went to last frame's editors already */
        term_frame_begin();        /* last frame painted: the terminals closed while building it go */
        model_frame();
        ui_settings_frame(ui);
        ui_fonts_frame(ui);
        ui_pictures_frame();   /* the pictures drawn this frame are counted from here */
        ui_diagrams_frame();
        drain(ui);
        ui_res_frame_begin();
        ui_res_use(ui_rkey(RK_AGENTS, 0), YC_PRIO_BACKGROUND);   /* the catalog: the whole window uses it */
        ui_themes_frame(ui);   /* S6: the user's themes, the ones chosen applied */
        if (!restore) selftest_frame(ui, app);   /* the restart is measured alone, the steps would change the window */
        if (open_settings) { ui_settings_open(-1); open_settings = false; }
        if (open_thread && model_thread(open_thread)) { ui_select_thread(open_thread); open_thread = 0; }
        else if (open_thread && yc_now() - started > 10) open_thread = 0;   /* (not there: deleted meanwhile) */
        view_frame(ui);
        if (restore && ui_bench_restore(ui, started)) cui_app_quit(app);
        double res_due = ui_res_frame_end(cui_time(ui));   /* subscribe, let go; the clock kit_skeleton reads */
        if (res_due >= 0) cui_request_wakeup(ui, (float)res_due + 0.01f);
        ui_session_frame(ui);
        selftest_after(ui, app);
        if (M.quit_all) cui_app_quit(app);   /* "Quit completely": the core told after the loop */
        ui_bench_frame_done(yc_now() - frame_t0);
        if (yc_now() - frame_t0 > slowest_frame) slowest_frame = yc_now() - frame_t0;
        if (first && timing) fprintf(stderr, "bench: start-frame %.0f ms\nbench: start %.0f ms\n", (yc_now() - frame_t0) * 1000, (yc_now() - started) * 1000);
        first = false;
    }
    for (yc_msg *m = pending, *n; m; m = n) { n = m->next; yc_msg_free(m); }   /* left over at quit */
    pending = pending_tail = NULL;
    ui_session_flush();
    ui_editor_flush_backups();   /* sent before the core stops */
    if (M.quit_all && yc_link_state() != YC_LINK_LOCAL) yc_core_send(yc_msg_new(CMD_QUIT));   /* its agents and shells end with it */
    cui_app_destroy(app);
    ui_fonts_release();
    yc_core_stop();
    return 0;
}
