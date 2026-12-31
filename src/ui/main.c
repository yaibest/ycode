#include "os/fs.h"
#include "proto/link.h"
#include "ui/desk/desk.h"
#include "ui/desk/rtools.h"
#include "os/daemon.h"
#include "os/selfupdate.h"
#include "os/wake.h"
#include "ui/model.h"
#include "ui/env.h"
#include "client/res.h"
#include "ui/test/selftest.h"
#include "ui/term/term.h"
#include "ui/tray/tray.h"
#include "ui/ui_internal.h"
#include "ui/view.h"
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <ykit/tray.h>
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#ifndef _WIN32
#include <signal.h>
#endif
#include <string.h>

/* The core's events, applied to the read model at the start of a frame, within a budget: a burst
 * (a terminal printing a large file, an agent streaming fast) is spread over frames instead of
 * holding one for seconds. What is left waits here, in order, ahead of what comes next. */
#define DRAIN_SECONDS 0.004
#define DRAIN_BYTES (8u << 20)

static const char *res_too_many_text(void) { return TR(res_too_many); }   /* client/res.c's words in this language */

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
    double t0 = yb_now();
    size_t bytes = 0, n = 0;
    while (pending) {
        yc_msg *m = pending;
        pending = m->next;
        if (!pending) pending_tail = NULL;
        bytes += yc_msg_bytes(m);
        model_apply(m);
        yc_msg_free(m);
        n++;
        if (pending && (bytes >= DRAIN_BYTES || yb_now() - t0 >= DRAIN_SECONDS)) break;
    }
    if (n > drained_most) drained_most = n;
    if (pending) cui_request_wakeup(ui, 0);   /* the rest next frame, at once */
}

/* Making the window takes a few hundred ms (AppKit), while the core has the projects, the threads and
 * the session ready in a few (EV_HELLO comes after them). They are applied first, at most PREFETCH_WAIT
 * spent waiting for them, and what the restored window shows first is asked for (ui_session_prefetch):
 * its answers come while the window is made, and the first frame draws them (research/bench/restore). */
#define PREFETCH_WAIT 0.03

static void prefetch(void) {
    double until = yb_now() + PREFETCH_WAIT;
    for (;;) {
        for (yc_msg *m = yc_core_take_events(), *n; m; m = n) {
            n = m->next;
            model_apply(m);
            yc_msg_free(m);
        }
        if (ui_res_epoch() || yb_now() >= until) break;
        uv_sleep(1);
    }
    if (ui_res_epoch()) ui_session_prefetch();
}

static void set_env(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

/* Single instance (plan 11 step 4): the window holds <data>/run/window.lock for as long as it runs. A second launch
 * finds it held: it says hello to the core as "raise" (not greeted, not a window), asks it to bring the window to the
 * front with what it was started for (CMD_RAISE, EV_RAISE to that window), says goodbye and ends. Only with a core of
 * its own process; not for the self tests (two windows on one core: tests/run.sh), unless YCODE_SINGLE_INSTANCE. */
static bool another_window(const char *arg) {
    char *dir = yb_data_dir(), *run = yb_printf("%s/run", dir), *lock = yb_printf("%s/window.lock", run);
    yb_fs_mkdirs(run, YB_FS_SHARED, NULL);
    bool mine = yb_lock_take(lock);
    free(dir); free(run); free(lock);
    if (mine) return false;
    yc_core_start(NULL);
    if (yc_link_state() != YC_LINK_LOCAL) {
        yc_msg *h = yc_msg_new(CMD_HELLO);
        h->i1 = YC_PROTO_VERSION;
        h->i2 = (int)yb_self_pid();
        h->s2 = yb_strdup("raise");
        yc_core_send(h);
        yc_msg *r = yc_msg_new(CMD_RAISE);
        r->s1 = arg ? yb_strdup(arg) : NULL;
        yc_core_send(r);
        yc_core_send(yc_msg_new(CMD_BYE));
        fprintf(stderr, "ycode: a window is open for this data folder: brought to the front\n");
    }
    yc_core_stop();   /* (the link writes what was sent before it closes) */
    return true;
}

static bool desk_key_hook(void *u, int code, bool down, int mods) { (void)u; return ui_desk_key(code, down, mods); }

/* What the frames keep between them: what the window was started for (or a second launch asked), and the start's times. */
static struct {
    double started, ready;       /* the program began; the first frame can be built */
    bool first, timing;          /* the first frame is not built yet; YCODE_BENCH=start: where the start goes */
    bool restore;                /* YCODE_BENCH=restore: a restart's things, as they come */
    int64_t open_thread, open_list;
    bool open_settings;
} F;

/* One frame. Its own function, not the loop's body: while the window's edge is dragged the system holds the loop, and CUI
 * calls this itself (cui_app_set_live_frame), so the content follows the new size. */
static void frame(cui_ctx *ui, void *user) {
    cui_app *app = user;
    double frame_t0 = yb_now();
    if (F.first && F.timing) fprintf(stderr, "bench: start-wait %.0f ms\n", (frame_t0 - F.ready) * 1000);   /* the first frame's events */
    kit_editor_frame_begin();   /* the keys of this frame went to last frame's editors already */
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
    kit_tr_cui_strings(ui);   /* CUI's own words (calendars, a diff's folded rows) in the interface language (YKit's); rebuilt on a change */
    ui_syntaxes_frame();   /* Y4: the user's language files, a new set swapped in */
    ui_record_frame_begin(ui);
    if (!F.restore) selftest_frame(ui, app);   /* the restart is measured alone, the steps would change the window */
    if (F.open_settings) { ui_settings_open(-1); F.open_settings = false; }
    if (M.raise) {   /* a second launch: this window to the front, what it was started for done here */
        M.raise = false;
        if (!ui_kept_back("the window to the front (a second launch)")) cui_app_activate(app);
        const char *ra = M.raise_args;
        if (ra && !strncmp(ra, "--open-thread=", 14)) { F.open_thread = atoll(ra + 14); F.started = yb_now(); }
        if (ra && !strncmp(ra, "--open-list=", 12)) { F.open_list = atoll(ra + 12); F.started = yb_now(); }
        if (ra && !strcmp(ra, "--open-settings")) F.open_settings = true;
        if (ra && !strncmp(ra, "--env=", 6)) ui_env_want(ra + 6);
        if (ra && !strncmp(ra, "ycode://env/", 12)) ui_env_want(ra + 12);
        selftest_raised(ra);
    }
    if (M.front) { M.front = false; if (!ui_kept_back("the window to the front")) cui_app_activate(app); }   /* (a notification clicked: ui_go_to_thread) */
    if (F.open_thread && model_thread(F.open_thread)) { ui_select_thread(F.open_thread); F.open_thread = 0; }
    else if (F.open_thread && yb_now() - F.started > 10) F.open_thread = 0;   /* (not there: deleted meanwhile) */
    const ui_lead *list = F.open_list ? ui_lead_of(F.open_list) : NULL;
    if (list && (!list->keeper || model_thread(list->keeper))) { ui_lead_open(F.open_list); F.open_list = 0; }
    else if (F.open_list && yb_now() - F.started > 10) F.open_list = 0;
    ui_env_frame_begin();   /* an environment switch asked last frame: here, the frame before it painted (env.h) */
    ui_env_focus(cui_window_focused(ui));
    ui_waker_frame(cui_window_focused(ui), cui_window_visible(ui));
    ui_rtools_frame_begin();
    ui_desk_frame_begin();   /* (the environment changed: its desk sessions end; RK_DESK read) */
    view_frame(ui);
    ui_desk_frame_end(ui);   /* (desk sessions closed after the frame that drew them, the clipboard, the keys' grab) */
    if (ui_env_switch_due()) cui_request_wakeup(ui, 0);   /* (one asked while building: the next frame does it) */
    if (F.restore && ui_bench_restore(ui, F.started)) cui_app_quit(app);
    double res_due = ui_res_frame_end(cui_time(ui));   /* subscribe, let go; the clock kit_skeleton reads */
    if (res_due >= 0) cui_request_wakeup(ui, (float)res_due + 0.01f);
    ui_session_frame(ui);
    selftest_after(ui, app);
    ui_record_frame(ui, app);
    if (M.quit_all || M.core_bye) cui_app_quit(app);   /* "Quit completely": the core told after the loop; EV_BYE: it is ending */
    ui_bench_frame_done(yb_now() - frame_t0);
    if (yb_now() - frame_t0 > slowest_frame) slowest_frame = yb_now() - frame_t0;
    if (F.first && F.timing) fprintf(stderr, "bench: start-frame %.0f ms\nbench: start %.0f ms\n", (yb_now() - frame_t0) * 1000, (yb_now() - F.started) * 1000);
    F.first = false;
}

/* any thread (yb_wake_by) */
static void wake_app(void *app) { cui_app_wake(app); }

int main(int argc, char **argv) {
    /* the resident process (plan 11): the core and, where there is a tray, the tray with it on this thread */
    if (argc > 1 && !strcmp(argv[1], "--core")) return ui_tray_wanted() ? ui_tray_resident() : yc_core_serve();
    /* a copy of this program the core started as it ended (os/selfupdate.h): the new app put in place, nothing else */
    if (argc > 1 && !strcmp(argv[1], "--apply-update")) return yb_selfupdate_apply();
    if (yc_sshpty_wanted()) return yc_sshpty_main();   /* plan 22: a server's terminal */
    /* batch 9: ssh asking through SSH_ASKPASS (its question the only argument): the window that runs it asks the person */
    if (getenv("YCODE_ASKPASS") && *getenv("YCODE_ASKPASS") && (argc < 2 || strncmp(argv[1], "--", 2))) {
        return yc_askpass_main(getenv("YCODE_ASKPASS"), argc > 1 ? argv[1] : "");
    }
    /* batch 9: an SSH client's way to this machine's core (docs/design/remote/remote.md "SSH"): bytes both ways */
    if (argc > 1 && !strcmp(argv[1], "--bridge")) return yc_bridge_main();
    if (argc > 1 && !strcmp(argv[1], "remote")) return yc_remote_cli(argc, argv);   /* this machine as a remote host */
#ifdef YCODE_NPF
    if (argc > 1 && !strcmp(argv[1], "--remote-host")) return yc_remote_host_main();   /* its helper (the core starts it) */
#endif
#ifdef YC_HAVE_TOOLS
    if (argc > 1 && !strcmp(argv[1], "--tools-host")) return yc_tools_host_main();   /* a remote client's files and ports (the core starts it) */
#endif
#ifdef YC_HAVE_DESK
    if (argc > 1 && !strcmp(argv[1], "--desk-agent")) return yc_desk_agent_main();   /* plan 19: the remote desktop's host (the core starts it) */
    if (argc > 1 && !strcmp(argv[1], "--user-host")) return yc_desk_user_host_main(argc, argv);   /* the files' process beside it (the agent, the service's session process start it) */
    if (argc > 1 && (!strcmp(argv[1], "--service") || !strcmp(argv[1], "--agent") || !strncmp(argv[1], "--desk-service-", 15))) {
        int rc = yc_desk_service_main(argc, argv);   /* plan 19 D6: Windows' service mode */
        if (rc >= 0) return rc;
    }
#endif
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);   /* an ssh or a core gone mid-write (a file on its way to a remote environment): an error from the write, not the end of the window */
#endif
    F.started = yb_now();   /* YCODE_BENCH=start: to the first frame built */
    F.first = true;
    /* from the tray (ui/tray/tray.c), or a second launch's (EV_RAISE): a thread to show, or the settings */
    const char *arg = argc > 1 ? argv[1] : NULL;
    F.open_thread = arg && !strncmp(arg, "--open-thread=", 14) ? atoll(arg + 14) : 0;
    F.open_list = arg && !strncmp(arg, "--open-list=", 12) ? atoll(arg + 12) : 0;   /* a project's list of work (plan 30) */
    F.open_settings = arg && !strcmp(arg, "--open-settings");
    /* batch 9: an environment to show (`--env=<id>`, `ycode://env/<id>`): switched to once this computer's core lists it */
    if (arg && !strncmp(arg, "--env=", 6)) ui_env_want(arg + 6);
    else if (arg && !strncmp(arg, "ycode://env/", 12)) ui_env_want(arg + 12);
    /* the link (research/ycode-core拆分设计.html 3, 5): a core of its own process, which keeps working with the window
     * closed (the resident process with its tray); in process for the self tests and benchmarks (they count on a core
     * of their own each run). Where there is no tray (Linux until its StatusNotifierItem, plan 11 step 8) the core is a
     * process of its own too, so that a second launch finds this window (another_window) instead of opening a second
     * one on a second core; it ends with the window (CMD_QUIT at the end). YCODE_LINK (socket, inproc) decides otherwise */
    const char *link = getenv("YCODE_LINK");
    bool test = selftest_enabled() || getenv("YCODE_BENCH");
    bool sock = link ? !strcmp(link, "socket") : !test;
    /* a self test's core gets no menu bar item (the person's menu bar is not the tests'), but the tray test's */
    if (test && !getenv("YCODE_TRAY_TEST")) set_env("YCODE_NO_TRAY", "1");
    if (sock) yc_link_use(&YC_LINK_SOCKET);
    if (sock && (!test || getenv("YCODE_SINGLE_INSTANCE")) && another_window(arg)) return 0;
    ui_waker_start();
    yc_core_start(ui_waker);
    ui_res_hooks(yc_core_send);
    ui_res_text_hook(yc_tr_core_rot, res_too_many_text);
    ui_res_home_hook(yc_home_send, yc_link_remote_on);
    model_res_kinds();
    extern int ui_res_hello_pid;
    ui_res_hello_pid = (int)yb_self_pid();
    ui_res_hello();
    prefetch();
    double t_core = yb_now();
    int win_w = 1360, win_h = 860;   /* YCODE_WINDOW=WxH (the self tests' small windows) */
    if (getenv("YCODE_WINDOW")) sscanf(getenv("YCODE_WINDOW"), "%dx%d", &win_w, &win_h);
    cui_app *app = cui_app_create(&(cui_app_desc){ .title = "YCode", .width = win_w, .height = win_h, .min_width = 720, .min_height = 480,
                                                   .follow_system_theme = !selftest_enabled(), .accent = CUI_ACCENT_NEUTRAL,
                                                   .custom_titlebar = true,
#ifndef __APPLE__
                                                   .titlebar_height = KIT_WIN_TITLEBAR,
#else
                                                   .titlebar_height = 2 * KIT_MARGIN + KIT_TOP_BAR,
#endif
                                                   .titlebar_buttons_left = KIT_TRAFFIC_LEFT,
                                                   .theme = getenv("YCODE_DARK") ? CUI_THEME_DARK : CUI_THEME_LIGHT,
                                                   .app_id = "dev.ycode.app",
                                                   /* the platform's GPU renderer (Metal on macOS); CUI_RENDERER=opengl|software overrides */
                                                   .renderer = getenv("CUI_RENDERER") ? CUI_RENDERER_AUTO : CUI_RENDERER_GPU,
                                                   .hidden = ui_off_screen(),   /* self tests run without a window on the screen */
                                                   .fixed_dt = ui_record_dt() });   /* YCODE_RECORD: a fixed step a frame */
    yc_core_settle();   /* a core started for this window came up while it was made, or the core runs in process */
    if (!app) { yc_core_stop(); ui_waker_stop(); return 1; }
    F.timing = getenv("YCODE_BENCH") && !strcmp(getenv("YCODE_BENCH"), "start");   /* where the start goes */
    F.restore = getenv("YCODE_BENCH") && !strcmp(getenv("YCODE_BENCH"), "restore");   /* a restart's things, as they come */
    double t_app = yb_now();
    ui_editor_host_install();   /* (YKit's editor: ycode's words, keys, data and pieces) */
    ui_kit_host_install();   /* (ykit's words, marks, shortcuts and ycode's themes before the look: kit_look_install) */
    kit_look_install(cui_app_ui(app));
    double t_look = yb_now();
    ui_fonts_install(cui_app_ui(app));
    double t_fonts = yb_now();
    term_install(cui_app_ui(app));
    yb_wake_init(cui_app_native_window(app));
    yb_wake_by(wake_app, app);
    cui_app_set_live_frame(app, frame, app);
    ui_rtools_init();   /* the files and the ports of a remote environment (libyremote's yr_tools) */
    ui_desk_init(app);   /* plan 19: the remote desktop's page (libyremote's yr_desk) */
    cui_app_set_key_hook(app, desk_key_hook, NULL);   /* (the remote picture with the keys takes them first) */
    F.ready = yb_now();
    if (F.timing) fprintf(stderr, "bench: start-core %.0f ms\nbench: start-window %.0f ms\nbench: start-look %.0f ms\nbench: start-fonts %.0f ms\nbench: start-terminal %.0f ms\n",
                        (t_core - F.started) * 1000, (t_app - t_core) * 1000, (t_look - t_app) * 1000, (t_fonts - t_look) * 1000, (F.ready - t_fonts) * 1000);
    for (;;) {
        if (!cui_app_frame(app)) {
            /* ⌘Q (the application asked to quit, not its window closed) is a complete quit with a core of its own
             * process: the background too (plan 11 step 5), asked first while agents work. Closing the window only
             * closes it: the core and its tray stay */
            if (cui_app_quit_asked(app) && yc_link_state() != YC_LINK_LOCAL && !M.quit_all && !M.core_bye) {
                ui_quit_all();
                if (!M.quit_all) { cui_app_keep_running(app); continue; }   /* the dialog asks */
            }
            break;
        }
        frame(cui_app_ui(app), app);
    }
    ui_record_end();
    for (yc_msg *m = pending, *n; m; m = n) { n = m->next; yc_msg_free(m); }   /* left over at quit */
    pending = pending_tail = NULL;
    ui_session_flush();
    kit_editor_flush_backups();   /* sent before the core stops */
    ui_rtools_down();
    /* its agents and shells end with it; else a goodbye: closed, not crashed. No tray (Linux): nothing would show the
     * core working on, so it ends with the window as an in-process one did */
    if (yc_link_state() != YC_LINK_LOCAL && !M.core_bye)
        yc_core_send(yc_msg_new(M.quit_all || !kit_tray_available() ? CMD_QUIT : CMD_BYE));
    ui_desk_quit();
    yb_wake_by(NULL, NULL);   /* (the core and the workers go on for a moment) */
    cui_app_destroy(app);
    ui_fonts_release();
    yc_core_stop();
    ui_rtools_quit();   /* (no link calls it any more) */
    ui_waker_stop();
    return 0;
}
