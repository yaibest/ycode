#include "os/fs.h"
#include "ui/test/selftest.h"
#include "proto/link.h"
#include "ui/model.h"
#include "ui/term/term.h"
#include "ui/res.h"
#include "ui/env.h"
#include "ui/link_npf.h"
#include "ui/link_ssh.h"
#include "os/proc.h"
#include "media/image.h"
#include "ui/ui_internal.h"
#include "ui/kit/tilefx.h"
#include "ui/views/msgcard_data.h"
#include "os/notify.h"
#include "os/perms.h"
#include "os/daemon.h"
#include "os/menubar.h"
#include "proto/link.h"
#include <cui/cui_render.h>
#include <uv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

/* T1: the views' "what was drawn last" values, cleared as a scenario starts: an assertion reads what its own
 * scenario made, not what the one before it left */
static void ui_test_reset(void) {
    ui_git_test_reset();
    ui_files_test_reset();
    ui_chat_test_reset();
}

/* the self test consumes its one-shot options by clearing them; one cleared is a scenario ended, the next one starts clean */
static void clear_env(const char *name) {
    if (!strncmp(name, "YCODE_SELFTEST_", 15)) ui_test_reset();
#ifdef _WIN32
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
}

static void set_env(const char *name, const char *val) {
#ifdef _WIN32
    _putenv_s(name, val);
#else
    setenv(name, val, 1);
#endif
}

static struct { int step; double t0, step_t; bool shot_pending, git_shown; int prev_view, prev_tab; char shot_name[64]; int frames, items; } S = { -1 };   /* git_shown: back to the thread after 04-changes */

bool selftest_enabled(void) { const char *p = getenv("YCODE_SELFTEST"); return p && *p; }

static struct { int n; bool settings; } raised;   /* EV_RAISE seen (the self test SINGLE) */
void selftest_raised(const char *args) { raised.n++; if (args && !strcmp(args, "--open-settings")) raised.settings = true; }

#include <yyjson.h>
/* the agent's own id for its "allow once" option (else the first option) */
/* the thread's model option has value in effect, from a list of two (a profile's own: PROFILES) */
static bool profile_model_is(const ui_thread *w, const char *value) {
    for (int c = 0; w && c < w->nconfigs; c++)
        if (w->configs[c].category && !strcmp(w->configs[c].category, "model"))
            return w->configs[c].current && !strcmp(w->configs[c].current, value) && w->configs[c].nchoices == 2;
    return false;
}

static char *pick_allow(const char *options_json) {
    char *pick = NULL;
    yyjson_doc *d = options_json ? yyjson_read(options_json, strlen(options_json), 0) : NULL;
    yyjson_val *a = yyjson_doc_get_root(d);
    size_t i, n; yyjson_val *o;
    yyjson_arr_foreach(a, i, n, o) {
        const char *id = yyjson_get_str(yyjson_obj_get(o, "optionId")), *k = yyjson_get_str(yyjson_obj_get(o, "kind"));
        if (!pick && id) pick = yc_strdup(id);
        if (id && k && !strcmp(k, "allow_once")) { free(pick); pick = yc_strdup(id); break; }
    }
    yyjson_doc_free(d);
    return pick ? pick : yc_strdup("allow");
}

char *selftest_pick_allow(const char *options_json) { return pick_allow(options_json); }

static void next(int step) { S.step = step; S.step_t = yc_now(); }

/* a thread's permission requests allowed (the mock asks before it writes) */
static void allow_all(ui_thread *w) {
    for (int i = 0; w && i < w->nitems; i++)
        if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
            yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
            yc_core_send(m);
            w->items[i].resolved = 1;
        }
}

/* G20: the agent its next message goes to (chosen), else its own */
static bool agent_will_be(const ui_thread *w, const char *id) {
    const char *a = w->agent_next ? w->agent_next : w->agent;
    return a && !strcmp(a, id);
}

/* bot step 3 (BOTTG): mock_telegram.py's sends to a chat, as a reply to that message (mid 0: any) */
static int tg_sent_count(const char *sent, long long chat, long long mid) {
    int n = 0;
    char c[48], r[64];
    yc_snprintf(c, sizeof c, "\"chat_id\": %lld,", chat);
    yc_snprintf(r, sizeof r, "\"message_id\": %lld,", mid);
    for (const char *p = sent; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[8192];
        yc_snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line - 1 ? len : sizeof line - 1), p);
        if (strstr(line, "\"sendMessage\"") && strstr(line, c) && (!mid || strstr(line, r))) n++;
        p += len + (nl ? 1 : 0);
    }
    return n;
}

static bool has_text(const ui_thread *w) {
    for (int i = 0; w && i < w->nitems; i++) if (w->items[i].kind == IT_TEXT) return true;
    return false;
}

/* a reply of the thread's says s (PIAGENT) */
static bool pi_said(const ui_thread *w, const char *s) {
    for (int i = 0; w && i < w->nitems; i++)
        if (w->items[i].kind == IT_TEXT && w->items[i].text.p && strstr(w->items[i].text.p, s)) return true;
    return false;
}

/* T1: a wait that gives up fails the run. STILL_WAITING(not_yet, since, seconds) is true while the thing
 * waited for has not happened and the time is not up; when it is up it says what it gave up on, once for
 * each place, and finish() reports the run as failed. A step then carries on, so the rest still prints. */
#define STILL_WAITING(not_yet, since, secs) ((not_yet) && still_waiting_((since), (secs), __LINE__, #not_yet))
static int gave_up;   /* how many waits timed out: any one fails the run */
/* a thread's option of a category, with choices; NULL none (the composer's config_of) */
static const ui_config *ui_test_config(const ui_thread *t, const char *category) {
    for (int c = 0; t && c < t->nconfigs; c++)
        if (t->configs[c].category && !strcmp(t->configs[c].category, category) && t->configs[c].nchoices) return &t->configs[c];
    return NULL;
}
/* a real agent's thread options (by hand, the person's quota): YCODE_TEST_MODEL, else none (the agent's own); the thinking
 * YCODE_TEST_EFFORT, else "low" (CLAUDE.md: the cheapest model, the lowest thinking) */
static char *real_options(void) {
    const char *model = getenv("YCODE_TEST_MODEL"), *effort = getenv("YCODE_TEST_EFFORT"), *agent = getenv("YCODE_AGENT");
    bool omp = agent && strstr(agent, "omp");   /* ACP: the agent's own option id; omp's lowest is "off" (omp --help) */
    const char *id = omp ? "thinking" : "thought_level";
    if (!effort) effort = omp ? "off" : "low";
    if (model) return yc_printf("{\"model\":\"%s\",\"%s\":\"%s\"}", model, id, effort);
    return yc_printf("{\"%s\":\"%s\"}", id, effort);
}
/* batch 12's scenarios: a project that is not a bot's home (a thread made in a bot's home runs as the bot, J7), from t's when it
 * is one */
static int64_t plain_project(const ui_thread *t) {
    for (int i = 0; t && i < M.nprojects; i++) if (M.projects[i].id == t->project && !M.projects[i].bot) return t->project;
    for (int i = 0; i < M.nprojects; i++) if (!M.projects[i].bot) return M.projects[i].id;
    return t ? t->project : 0;
}

static bool still_waiting_(double since, double secs, int line, const char *what) {
    if (yc_now() - since < secs) return true;
    static int told[32];   /* the lines already reported: a wait in a step that runs again says it once */
    static int ntold;
    for (int i = 0; i < ntold; i++) if (told[i] == line) return false;
    if (ntold < 32) told[ntold++] = line;
    fprintf(stderr, "selftest: gave up waiting for %s (selftest.c:%d, %.0f s)\n", what, line, secs);
    gave_up++;
    return false;
}

/* The shot is taken after the next frame is built: change nothing that should be in it (closing a
 * menu, starting a run) in the same step, only in the one after. */
/* a thread's folder (its root), for the calls that name a folder by its root */
static int64_t troot(int64_t thread) { ui_thread *x = model_thread(thread); return x ? x->root : 0; }

static struct { char id[64], title[160]; bool ask; } notes[16];   /* NOTIFY: what was posted */
static int nnotes;
static void note_sink(const char *id, const char *title, const char *body, bool ask) {
    (void)body;
    if (nnotes == 16) return;
    yc_snprintf(notes[nnotes].id, sizeof notes[0].id, "%s", id);
    yc_snprintf(notes[nnotes].title, sizeof notes[0].title, "%s", title);
    notes[nnotes++].ask = ask;
}

static bool test_rm_tree(const char *path, int depth) {   /* a folder the test made, removed (no shell: Windows' is cmd) */
    uv_fs_t req;
    bool ok = true;
    if (depth < 32 && uv_fs_scandir(NULL, &req, path, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
            char *p = yc_printf("%s/%s", path, e.name);
            uv_fs_t r;
            if (e.type == UV_DIRENT_DIR) ok = test_rm_tree(p, depth + 1) && ok;
            else { uv_fs_chmod(NULL, &r, p, 0666, NULL); uv_fs_req_cleanup(&r); ok = uv_fs_unlink(NULL, &r, p, NULL) == 0 && ok; uv_fs_req_cleanup(&r); }
            free(p);
        }
    }
    uv_fs_req_cleanup(&req);
    uv_fs_t r;
    int rc = uv_fs_rmdir(NULL, &r, path, NULL);
    if (rc < 0 && !depth) fprintf(stderr, "selftest: rmdir %s: %s\n", path, uv_strerror(rc));   /* (busy: a program's current folder) */
    ok = rc == 0 && ok;
    uv_fs_req_cleanup(&r);
    return ok;
}
/* a file the test writes into a folder (no shell: system() is cmd on Windows, which knows no printf, mkdir -p, rm -rf) */
static bool test_put(const char *dir, const char *name, const char *text) {
    char *p = yc_printf("%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    bool ok = f && fputs(text, f) >= 0;
    if (f) ok = fclose(f) == 0 && ok;
    free(p);
    return ok;
}

/* an info note of the core's (its text "\x01<id>...") among the thread's items loaded */
static bool has_info_note(const ui_thread *w, const char *id) {
    for (int i = 0; w && i < w->nitems; i++)
        if (w->items[i].kind == IT_INFO && w->items[i].text.len > strlen(id) && w->items[i].text.p[0] == '\x01' && !memcmp(w->items[i].text.p + 1, id, strlen(id))) return true;
    return false;
}

static void shot(const char *name) { S.shot_pending = true; yc_snprintf(S.shot_name, sizeof S.shot_name, "%s", name); }
void selftest_shot(const char *name) { shot(name); }

static void finish(int code) {
    ui_font_stats fs;
    ui_fonts_stats(&fs);
    fprintf(stderr, "selftest: fonts loaded=%d found=%d missed=%d lookup_ms=%.1f slowest_frame_ms=%.1f\n", fs.loaded, fs.found, fs.missed,
            fs.seconds * 1000, fs.slowest * 1000);
    yc_queue_stats ev, cmd;   /* how far the core ran ahead of the UI, and the UI of the core */
    yc_core_queue_stats(&ev, &cmd);
    ui_res_stats rs;
    ui_res_get_stats(&rs);
    fprintf(stderr, "selftest: queues events=%zu peak=%zu peak_kb=%zu commands=%zu peak=%zu drained_most=%zu res_keys_peak=%d\n", ev.total, ev.peak_count,
            ev.peak_bytes / 1024, cmd.total, cmd.peak_count, ui_drain_most(), rs.keys_peak);
    if (gave_up) code = 1;   /* STILL_WAITING: a wait that timed out */
    fprintf(stderr, "selftest: %s\n", code ? "FAILED" : "passed");
    cui_app_quit(NULL);
}

/* Winc's snapshot "tabs" (crates/winc-app/src/app/snapshot/shots.rs, snapshot_tabs):
 * six files open, the second active, the files view with src's folders open.
 * Returns true once the shot is asked for. */
static bool pixel_scene(cui_ctx *ui, ui_thread *t, const char *scene) {
    (void)ui;
    if (strcmp(scene, "tabs")) { fprintf(stderr, "selftest: unknown pixel scene %s\n", scene); finish(1); return false; }
    static const char *files[] = { ".gitignore", "AGENTS.md", "00d8067972d4c1e0a6b3f2e987157b5e-a", "patch.js", "src/editor/mod.rs", "src/render/mod.rs" };
    if (S.frames == 0) {
        while (M.ntabs) ui_tab_close(0);
        for (int i = 0; i < 6; i++) ui_tab_open_file(t->root, files[i], false);
        ui_tab_activate(1);
        M.sidebar_view = VIEW_FILES;
        M.sidebar_shown = true;
        S.frames = 1;
        S.step_t = yc_now();
        return false;
    }
    if (S.frames == 1 && yc_now() - S.step_t > 0.8) {
        ui_files_expand(t->root, "src");
        ui_files_expand(t->root, "src/editor");
        ui_files_expand(t->root, "src/render");
        S.frames = 2;
        S.step_t = yc_now();
        return false;
    }
    if (S.frames == 2 && yc_now() - S.step_t > 2.0) {
        char name[80];
        yc_snprintf(name, sizeof name, "pixel-%s", scene);
        shot(name);
        S.frames = 0;
        return true;
    }
    return false;
}

static bool fileops;   /* the new file test goes on to rename and trash it */

/* two folder paths, a slash at the end of either not counting (the core trims it) */
static bool same_folder(const char *a, const char *b) { return yc_path_same(a, b); }   /* (YCODE_SELFTEST may be "C:\\…": the core's is "C:/…") */

/* batch 14 D2: the project tiles' states side by side, over the window (TILES): idle, not seen, running, to review,
 * an error, two waiting, one in front; 12-11: two showing several at once (running, two waiting, to review; running, an
 * error, not seen) */
#define GALLERY 9
static struct { bool on; int changed; } gallery;
typedef struct { kit_tile t[GALLERY]; cui_color bg, border; } gallery_paint;
static void paint_gallery(cui_ctx *ui, cui_rect r, void *user) {
    (void)r;
    const gallery_paint *g = user;
    cui_rect panel = { 24, 96, GALLERY * 64 + 32, 96 };
    cui_draw_rect_border(ui, panel, CUI_CORNERS(12), g->bg, g->border, 1);
    for (int i = 0; i < GALLERY; i++) kit_tile_paint(ui, &g->t[i], (cui_rect){ panel.x + 28 + i * 64, panel.y + 28, 40, 40 });
}
static void gallery_frame(cui_ctx *ui) {
    #define G_(st) TILE_BIT(st)
    static const unsigned parts[GALLERY] = { 0, G_(TILE_REVIEW), G_(TILE_RUNNING), G_(TILE_REVIEW), G_(TILE_WAITING), G_(TILE_ERROR), 0,
                                             G_(TILE_RUNNING) | G_(TILE_WAITING) | G_(TILE_REVIEW), G_(TILE_RUNNING) | G_(TILE_ERROR) | G_(TILE_REVIEW) };
    /* (CHANGED: the single ones moved on to the next state, each playing once; the last two lose their run, playing nothing) */
    static const unsigned moved[GALLERY] = { G_(TILE_RUNNING), G_(TILE_RUNNING), G_(TILE_REVIEW), G_(TILE_WAITING), G_(TILE_ERROR), 0, G_(TILE_REVIEW),
                                             G_(TILE_WAITING) | G_(TILE_REVIEW), G_(TILE_ERROR) | G_(TILE_REVIEW) };
    #undef G_
    static const char *names[GALLERY] = { "YC", "LN", "WE", "NO", "IN", "DO", "CU", "MX", "AB" };
    gallery_paint g;
    memset(&g, 0, sizeof g);
    g.bg = ui_c(ui_pal()->popup_bg);
    g.border = ui_c(ui_pal()->popup_border);
    for (int i = 0; i < GALLERY; i++) {
        kit_tile *t = &g.t[i];
        t->key = -100 - i;
        t->parts = gallery.changed > i ? moved[i] : parts[i];
        t->count = 2;
        t->color = i;
        t->look = ui_pref(PREF_DOCK_TILES);
        t->active = i == GALLERY - 1;
        t->under = g.bg;
        yc_snprintf(t->initials, sizeof t->initials, "%s", names[i]);
        kit_tile_prepare(ui, t);
    }
    cui_paint_overlay(ui, paint_gallery, &g, sizeof g);
}

/* the window smaller than asked for: the screen holds it to its own size (Windows' WM_GETMINMAXINFO; 102windev's screen is
 * 1024x768, a 1400 wide window there is 1028). A check made for that size says so (selftest: window clamped) and is not
 * judged; w, h the size asked for (0: either). A window's frame and title take a little of it: a margin */
static bool window_clamped(cui_ctx *ui, int w, int h) {
    cui_vec2 vp = cui_viewport_size(ui);
    return (w > 0 && vp.x < w - 40) || (h > 0 && vp.y < h - 60);
}
static bool asked_window_clamped(cui_ctx *ui) {   /* the size YCODE_WINDOW asked for */
    int w = 0, h = 0;
    const char *e = getenv("YCODE_WINDOW");
    return e && sscanf(e, "%dx%d", &w, &h) == 2 && window_clamped(ui, w, h);
}

static int bench_cmp(const void *x, const void *y) { int a = *(const int *)x, b = *(const int *)y; return a < b ? -1 : a > b; }   /* (NPFBENCH) */

void selftest_frame(cui_ctx *ui, cui_app *app) {
    if (!selftest_enabled()) return;
    if (ui_scene_enabled()) { ui_scene_frame(ui, app); return; }   /* the website's scenes instead of the steps */
    cui_request_wakeup(ui, 0.1f);
    if (gallery.on) gallery_frame(ui);
    if (getenv("YCODE_SELFTEST_STARTFRAMES")) {   /* a shot of each of the first frames: what shows while the data comes */
        static int n;   /* from the third: the first frames have no drawable to read back yet */
        if (n < 14) { if (n >= 2) { char name[32]; yc_snprintf(name, sizeof name, "start-f%02d", n); shot(name); } n++; cui_request_wakeup(ui, 0); }
    }
    if (getenv("YCODE_SELFTEST_ENVTIMEOUT")) {   /* a login shell that never answers: given up on, the agents listed anyway */
        static double first;
        static bool told;
        if (!first) first = yc_now();
        if (!told && M.nagents > 0) {
            told = true;
            fprintf(stderr, "selftest: envtimeout agents_ms=%.0f\n", (yc_now() - first) * 1000);
        }
    }
    if (getenv("YCODE_SELFTEST_HISTORY")) {   /* threads and the open file show without waiting for the login shell (slow here); git's marks follow */
        static double first, file_at, marks_at;
        static bool told, told_file, told_marks;
        double now = yc_now();
        if (!first) first = now;
        if (!told && M.nthreads > 0) {
            told = true;
            fprintf(stderr, "selftest: history ms=%.0f fast=%d\n", (now - first) * 1000, now - first < 0.5);
            ui_tab_open_file(M.threads[0]->root, "README.md", false);   /* a file asked for at once, the shell still starting */
            M.sidebar_view = VIEW_GIT;   /* and the Git view, which waits for git: placeholder rows meanwhile (shot git-loading) */
            M.sidebar_shown = true;
        }
        static bool shot_taken;
        if (told && !shot_taken && now - first > 0.6) { shot_taken = true; shot("git-loading"); }
        if (!told_file && M.files.path && !strcmp(M.files.path, "README.md") && model_file(M.files.root, M.files.path, YC_PRIO_VISIBLE).ver) {
            told_file = true;
            file_at = now;
            fprintf(stderr, "selftest: history file_ms=%.0f file_fast=%d\n", (now - first) * 1000, now - first < 0.5);
        }
        int nmarks = model_marks(M.files.root, M.files.path, YC_PRIO_VISIBLE)->n;
        if (told_file && !told_marks && (nmarks > 0 || now - first > 8)) {
            told_marks = true;
            marks_at = now;
            fprintf(stderr, "selftest: history marks=%d after_file=%d\n", nmarks > 0, marks_at > file_at);
        }
    }
    const char *proj = getenv("YCODE_SELFTEST");
    if (S.step < 0) {
        /* the Chinese fallback: two characters about two ems wide when a font draws them */
        cui_text_metrics w = cui_measure_text(ui, CUI_FONT_BODY, 14, "\xe4\xb8\xad\xe6\x96\x87", 6);
        cui_text_metrics wm = cui_measure_text(ui, CUI_FONT_MONO, 14, "\xe4\xb8\xad\xe6\x96\x87", 6);
        fprintf(stderr, "selftest: chinese font=%s medium=%s width=%.0f mono_width=%.0f\n", *ui_fonts_chinese(0) ? ui_fonts_chinese(0) : "-",
                *ui_fonts_chinese(1) ? ui_fonts_chinese(1) : "-", w.width, wm.width);
        S.t0 = yc_now(); next(0);
    }
    if (getenv("YCODE_SELFTEST_SNAPONLY")) {   /* a copied data folder as it restores: a shot after 3 s, nothing done to it */
        static bool laid;
        if (!laid && getenv("YCODE_SELFTEST_SNAPONLY")[0] == 'C') { ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD); laid = true; }   /* "C": the thread page */
        if (yc_now() - S.t0 > 3.0 && S.step < 99) { shot("snap"); next(99); }
        if (S.step < 99) return;
    }
    if (getenv("YCODE_SELFTEST_UPDATE")) {   /* the in-app update against a local server (tests/run.sh, docs/releasing.md):
                                               * found and asked about, downloaded and checked, put in place when the window ends */
        static int phase;
        static double at;
        char st[16], ver[72];
        ui_update_test_state(st, sizeof st, ver, sizeof ver);
        if (!at) at = yc_now();
        if (phase == 0 && !strcmp(st, "available") && ui_update_test_dialog()) { phase = 1; at = yc_now(); }
        else if (phase == 1 && yc_now() - at > 1.0) {
            shot("update-available");
            fprintf(stderr, "selftest: update available=%s\n", ver);
            ui_cmd(CMD_UPDATE, 0, 0, NULL, NULL, YC_UPDATE_DOWNLOAD, 0);   /* as its Download button does */
            phase = 2;
        } else if (phase == 2 && !strcmp(st, "ready") && ui_update_test_dialog()) { phase = 3; at = yc_now(); }
        else if (phase == 3 && yc_now() - at > 1.0) {
            shot("update-ready");
            fprintf(stderr, "selftest: update ready=%s\n", ver);
            ui_settings_open(SET_PAGE_ABOUT);   /* its section of the About page: "restart to update" */
            phase = 31;
            at = yc_now();
        } else if (phase == 31 && yc_now() - at > 1.2) {
            shot("update-about");
            phase = 32;
            at = yc_now();
        } else if (phase == 32 && !S.shot_pending && yc_now() - at > 0.3) {
            ui_settings_open(SET_PAGE_GENERAL);   /* the three settings, at the General page's end */
            ui_settings_test_scroll(100000);
            phase = 33;
            at = yc_now();
        } else if (phase == 33 && yc_now() - at > 1.2) {
            shot("update-settings");
            phase = 4;
            next(51);   /* passed: the window ends, the core puts the update in place as it ends (not started again: no APPLY) */
        } else if (phase < 4 && yc_now() - S.t0 > 120) { fprintf(stderr, "selftest: update timeout in phase %d (%s)\n", phase, st); shot("update-timeout"); phase = 4; next(99); }
        else if (phase < 4 && !strcmp(st, "failed")) { fprintf(stderr, "selftest: update failed\n"); shot("update-failed"); phase = 4; next(99); }
        if (phase < 4) return;
    }
    if (getenv("YCODE_SELFTEST_REMOTEBENCH") && S.step >= 1) {
        /* batch 9 (transport.md "指标"): a remote environment through tools/remote-shaper.py (YCODE_SSH: its fake ssh): the time
         * from switching to its first data, and from a Ctrl-C during a big terminal output to the prompt answering again */
        static int ph;
        static double at, sw_at, first_ms = -1, cc_at;
        if (!at) at = yc_now();
        int64_t root = M.nprojects ? M.projects[0].root : 0;
        if (ph == 0 && M.nprojects && yc_now() - at > 1.0) { ui_env_add("bench", getenv("YCODE_SELFTEST_REMOTEBENCH"), true); sw_at = yc_now(); ph = 1; }
        else if (ph == 1 && M.env[0] && M.core.remote && M.nprojects) { first_ms = (yc_now() - sw_at) * 1000; M.term_open = true; ph = 2; at = yc_now(); }
        else if (ph == 2 && root && term_fed(root, ui_term_active_slot(root)) > 0 && yc_now() - at > 3) {
            const char *cmd = "yes 0123456789abcdefghijklmnopqrstuvwxyz | head -c 200000000\r";
            yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = root; m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd); yc_core_send(m);
            ph = 3; at = yc_now();
        } else if (ph == 3 && yc_now() - at > 4) {   /* flooding: Ctrl-C, then a marker */
            const char *cmd = "\x03" "echo bench-done-$((40+2))\r";
            yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = root; m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd); yc_core_send(m);
            cc_at = yc_now();
            ph = 4;
        } else if (ph == 4) {
            int col, row;
            bool done = term_test_find(root, ui_term_active_slot(root), "bench-done-42", &col, &row);
            if (done || yc_now() - cc_at > 60) {
                fprintf(stderr, "selftest: remotebench first_ms=%.0f ctrlc_ms=%.0f done=%d\n", first_ms, (yc_now() - cc_at) * 1000, done);
                M.term_open = false;
                ui_env_switch(NULL);
                ph = 999;
                next(done ? 51 : 99);
            }
        } else if (ph < 4 && yc_now() - at > 60) { fprintf(stderr, "selftest: remotebench timeout in %d\n", ph); ph = 999; next(99); }
        if (ph != 999) return;
    }
    if (getenv("YCODE_SELFTEST_ENVGO") && S.step >= 1) {   /* batch 9: an environment known already, switched to: up? */
        static int ph;
        static double at;
        if (!at) at = yc_now();
        if (ph == 0 && M.nenvs && yc_now() - at > 1.0) {
            const char *want = getenv("YCODE_SELFTEST_ENVGO");
            bool sw = ui_env_switch(*want ? want : M.envs[0].id);
            fprintf(stderr, "selftest: envgo switch=%d route=%s platforms=%d\n", sw, M.envs[0].route, M.nplatforms);
            ph = 1; at = yc_now();
        } else if (ph == 1) {
            char st[64];
            bool failed = false;
            ui_env_status(st, sizeof st, &failed);
            if (!((yc_link_state() == YC_LINK_UP && M.core.remote && M.nprojects) || (failed && !strcmp(st, "revoked") && yc_now() - at > 1.0) || yc_now() - at > 45)) return;
            bool up = yc_link_state() == YC_LINK_UP && M.core.remote;
            fprintf(stderr, "selftest: envgo up=%d seconds=%.1f projects=%d status=%s\n", up, yc_now() - at, M.nprojects, st);
            if (getenv("YCODE_SELFTEST_ENVGO_REVOKED")) { ui_env_switch(NULL); ph = 999; next(failed && !strcmp(st, "revoked") && !M.nprojects ? 51 : 99); return; }
            if (up && getenv("YCODE_SELFTEST_ENVGO_DROP")) {   /* tools/orb-e2e.sh breaks the connection once this file is there */
                yc_fs_write_atomic(getenv("YCODE_SELFTEST_ENVGO_DROP"), "up\n", 3, YC_FS_FILE_PRIVATE, NULL);
                ph = 2; at = yc_now();
                return;
            }
            ui_env_switch(NULL);
            ph = 999;
            next(up ? 51 : 99);
        } else if (ph == 2 || ph == 3) {   /* down, then up again on its own (the link's reconnecting) */
            static bool dropped;
            bool upnow = yc_link_state() == YC_LINK_UP && M.core.remote && M.nprojects;
            if (yc_link_state() != YC_LINK_UP) dropped = true;   /* (the link itself: not a frame's missing project list) */
            if (!(dropped && upnow) && yc_now() - at < 150) return;
            fprintf(stderr, "selftest: envgo drop dropped=%d back=%d seconds=%.1f\n", dropped, dropped && upnow, yc_now() - at);
            ui_env_switch(NULL);
            ph = 999;
            next(dropped && upnow ? 51 : 99);
        }
        if (ph != 999) return;
    }
    if (getenv("YCODE_SELFTEST_ENVMANAGE") && S.step >= 1) {
        /* "Devices & remote" › "Connections" (views/envview.c): 40 environments (SSH, a direct one with its key, one on a
         * platform not kept), the page in a small window (shot envs-page; the direct key never in its text), one
         * renamed (its field, shot envs-rename), one removed (its question, shot envs-remove), both kept by the core */
        static int ph;
        static double at;
        static char first[24], gone[24];
        static const char *key = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
        if (!at) at = yc_now();
        if (ph == 0) {
            char name[32], target[64];
            int many = atoi(getenv("YCODE_SELFTEST_ENVMANAGE")) > 1 ? atoi(getenv("YCODE_SELFTEST_ENVMANAGE")) : 38;   /* ("1": 38 SSH ones; "3": a short list, its end in view) */
            for (int i = 0; i < many; i++) { yc_snprintf(name, sizeof name, "box %02d", i); yc_snprintf(target, sizeof target, "me@box%02d.example.com", i); ui_env_add(name, target, false); }
            char direct[160];
            yc_snprintf(direct, sizeof direct, "direct:192.168.1.20:47391:%s", key);
            ui_env_add("lan box", direct, false);
            ui_env_add("on a platform", "npf:0123456789abcdef:507755088465", false);
            size_t pn = 0;   /* a platform kept (YCODE_SELFTEST_PLATFORM, its config): forgotten at the end */
            char *config = getenv("YCODE_SELFTEST_PLATFORM") ? yc_fs_read(getenv("YCODE_SELFTEST_PLATFORM"), 1 << 16, &pn) : NULL;
            if (config) { ui_env_add_platform(config); free(config); }
            ph = 1; at = yc_now();
        } else if (ph == 1 && (M.nenvs >= (atoi(getenv("YCODE_SELFTEST_ENVMANAGE")) > 1 ? atoi(getenv("YCODE_SELFTEST_ENVMANAGE")) : 38) + 2 || yc_now() - at > 10)) {
            char kind[160], addr[300];
            int leaked = 0;
            for (int i = 0; i < M.nenvs; i++) {
                ui_env_route_text(&M.envs[i], kind, sizeof kind, addr, sizeof addr);
                if (strstr(addr, key) || strstr(kind, key)) leaked = 1;
                if (!strcmp(M.envs[i].name, "lan box")) fprintf(stderr, "selftest: envmanage direct kind=%s addr=%s\n", kind, addr);
            }
            fprintf(stderr, "selftest: envmanage listed=%d leaked=%d\n", M.nenvs, leaked);
            yc_snprintf(first, sizeof first, "%s", M.nenvs ? M.envs[0].id : "");
            yc_snprintf(gone, sizeof gone, "%s", M.nenvs > 1 ? M.envs[1].id : "");
            ui_settings_open(SET_PAGE_ENVS);
            ph = 2; at = yc_now();
        } else if (ph == 2 && yc_now() - at > 1.0) { shot("envs-page"); ph = 3; }
        else if (ph == 3 && !S.shot_pending) { ui_envs_test(first, "renamed box", NULL); ph = 4; at = yc_now(); }
        else if (ph == 4 && yc_now() - at > 0.6) { shot("envs-rename"); ph = 5; }
        else if (ph == 5 && !S.shot_pending) { ui_env_rename(first, "renamed box"); ui_envs_test("", NULL, NULL); ui_envs_test(NULL, NULL, gone); ph = 6; at = yc_now(); }
        else if (ph == 6 && yc_now() - at > 0.6) { shot("envs-remove"); ph = 7; }
        else if (ph == 7 && !S.shot_pending) { ui_env_remove(gone); ph = 8; at = yc_now(); }
        else if (ph == 8 && (!ui_env_find(gone) || yc_now() - at > 10)) {
            const struct ui_env *f = ui_env_find(first);
            int renamed = f && !strcmp(f->name, "renamed box"), removed = !ui_env_find(gone);
            fprintf(stderr, "selftest: envmanage renamed=%d removed=%d left=%d\n", renamed, removed, M.nenvs);
            shot("envs-page-after");
            ph = 9;
        } else if (ph == 9 && !S.shot_pending) {
            const struct ui_env *f = ui_env_find(first);
            static bool ok;
            ok = f && !strcmp(f->name, "renamed box") && !ui_env_find(gone);
            if (!getenv("YCODE_SELFTEST_PLATFORM")) { ph = 999; next(ok ? 51 : 99); }
            else ph = 10;
            if (!ok) { ph = 999; next(99); }
        } else if (ph == 10 && M.nplatforms) {   /* an environment on it: the forget refused; that one removed: forgotten */
            static char pid[17], route[64];
            yc_snprintf(pid, sizeof pid, "%s", M.platforms[0].id);
            yc_snprintf(route, sizeof route, "npf:%s:1", pid);
            ui_env_add("on the kept one", route, false);
            ph = 11; at = yc_now();
        } else if (ph == 11 && M.nplatforms && ui_env_platform_users(M.platforms[0].id) == 1) {
            shot("envs-platform");
            ph = 12;
        } else if (ph == 12 && !S.shot_pending) { ui_env_platform_forget(M.platforms[0].id); ph = 13; at = yc_now(); }
        else if (ph == 13 && yc_now() - at > 1.5) {
            int refused = M.nplatforms == 1;
            fprintf(stderr, "selftest: envmanage platform refused=%d toast=%s\n", refused, M.toast_text ? M.toast_text : "-");
            for (int i = 0; i < M.nenvs; i++) if (!strncmp(M.envs[i].route, "npf:", 4) && ui_env_platform_users(M.platforms[0].id) && strstr(M.envs[i].route, M.platforms[0].id)) { ui_env_remove(M.envs[i].id); break; }
            ph = refused ? 14 : 99; at = yc_now();
            if (ph == 99) { ph = 999; next(99); }
        } else if (ph == 14 && M.nplatforms && !ui_env_platform_users(M.platforms[0].id)) { ui_env_platform_forget(M.platforms[0].id); ph = 15; at = yc_now(); }
        else if (ph == 15 && (!M.nplatforms || yc_now() - at > 10)) {
            fprintf(stderr, "selftest: envmanage platform forgot=%d\n", M.nplatforms == 0);
            int ok = M.nplatforms == 0;
            ph = 999; next(ok ? 51 : 99);
        }
        if (ph != 999) return;
    }
    if (getenv("YCODE_SELFTEST_REMOTEPAGE") && S.step >= 1) {   /* batch 9: the settings page "Devices & remote", a shot */
        static int ph;
        static double at;
        if (!at) at = yc_now();
        if (ph == 0 && yc_now() - at > 1.0) { ui_settings_open(SET_PAGE_REMOTE); ph = 1; at = yc_now(); }
        else if (ph == 1 && yc_now() - at > 1.5) { shot("remote-page"); ph = 2; }
        else if (ph == 2 && !S.shot_pending && getenv("YCODE_SELFTEST_LINK")) {   /* the browser login: tests/run.sh allows it by the API */
            yc_msg *m = yc_msg_new(CMD_REMOTE); m->i1 = YC_REMOTE_LINK; yc_home_send(m);
            ph = 41; at = yc_now();
        } else if (ph == 41 && M.remote_link_code) { shot("remote-page-link"); ph = 42; at = yc_now(); }
        else if ((ph == 41 || ph == 42) && !S.shot_pending && (M.remote_link_over || yc_now() - at > 90)) { ph = 43; at = yc_now(); }
        else if (ph == 43 && yc_now() - at > 4) {   /* (the helper logs in within a second or two; RK_REMOTE every 2 s) */
            fprintf(stderr, "selftest: link over=%d\n", M.remote_link_over);
            shot("remote-page-linked"); ph = 44;
        } else if (ph == 44 && !S.shot_pending) { int ok = M.remote_link_over == 1; ph = 999; next(ok ? 51 : 99); }
        else if (ph == 2 && !S.shot_pending && getenv("YCODE_SELFTEST_CLAIM")) {   /* a claim code from the platform's page, as the field sends it */
            yc_msg *m = yc_msg_new(CMD_REMOTE); m->i1 = YC_REMOTE_CLAIM; m->s1 = yc_strdup(getenv("YCODE_SELFTEST_CLAIM")); yc_home_send(m);
            ph = 31; at = yc_now();
        } else if (ph == 31 && yc_now() - at > 6) { shot("remote-page-claimed"); ph = 32; }
        else if (ph == 32 && !S.shot_pending) { ph = 999; next(51); }
        else if (ph == 2 && !S.shot_pending && getenv("YCODE_SELFTEST_PLATFIELD")) {   /* a platform by its address (views/platfield.c) */
            ui_platform_test_lookup("remote-platform-link", getenv("YCODE_SELFTEST_PLATFIELD"));
            ph = 61; at = yc_now();
        } else if (ph == 61 && (M.platfetch_seq || yc_now() - at > 25)) { ph = 62; at = yc_now(); }
        else if (ph == 62 && yc_now() - at > 0.5) {   /* (its answer drawn) */
            bool changed = M.platfetch_info && strstr(M.platfetch_info, "\"changed\":true");
            fprintf(stderr, "selftest: platfield config=%d changed=%d error=%s info=%s\n", M.platfetch_config != NULL, changed,
                    M.platfetch_error ? M.platfetch_error : "-", M.platfetch_info ? M.platfetch_info : "-");
            shot("remote-page-platform");
            ph = 63;
        } else if (ph == 63 && !S.shot_pending) { ph = 999; next(M.platfetch_config ? 51 : 99); }
        else if (ph == 2 && !S.shot_pending && !strcmp(getenv("YCODE_SELFTEST_REMOTEPAGE"), "share")) {   /* a share code asked from the page */
            yc_msg *m = yc_msg_new(CMD_REMOTE); m->i1 = YC_REMOTE_SHARE; yc_home_send(m);
            ph = 21; at = yc_now();
        } else if (ph == 21 && (M.remote_share || M.remote_share_error || yc_now() - at > 25)) {
            fprintf(stderr, "selftest: remote share link=%s error=%s\n", M.remote_share ? M.remote_share : "-", M.remote_share_error ? M.remote_share_error : "-");
            shot("remote-page-share");
            ph = M.remote_share ? 22 : 23;
        } else if ((ph == 22 || ph == 23) && !S.shot_pending) { int ok = ph == 22; ph = 999; next(ok ? 51 : 99); }
        else if (ph == 2 && !S.shot_pending) { ph = 999; next(51); }
        if (ph != 999) return;
    }
    if (getenv("YCODE_SELFTEST_NPFBENCH") && S.step >= 1) {
        /* the remote's throughput and its latency under load, through a platform (manual: docs/testing.md "libnpf 的基准"):
         * paired by the link YCODE_SELFTEST_NPFBENCH (its config YCODE_SELFTEST_PLATFORM), then idle 6 s, a download (the
         * host's YCODE_NPFBENCH_FILE, default bench.bin, in its first project: CMD_FETCH_FILE), an upload (a local file
         * of YCODE_NPFBENCH_UP_MB, default 16, as dropped on the remote composer). The response time and the network
         * round trip sampled every 200 ms (YCODE_LINK_PING_MS=200 makes the link ping that often) */
        static int ph;
        static double at, t0;
        static int samples_app[4096], samples_net[4096], na, nn;
        static long fetched0;
        static char upf[1024];
        #define BENCH_SAMPLE() do { static double last; ui_env_q q; if (yc_now() - last >= 0.2 && ui_env_quality(&q)) { last = yc_now(); \
            if (q.app_ms >= 0 && na < 4096) samples_app[na++] = q.app_ms; if (q.net_ms >= 0 && nn < 4096) samples_net[nn++] = q.net_ms; } } while (0)
        if (!at) at = yc_now();
        if (ph == 0) {
            size_t n = 0;
            char *config = getenv("YCODE_SELFTEST_PLATFORM") ? yc_fs_read(getenv("YCODE_SELFTEST_PLATFORM"), 1 << 16, &n) : NULL;
            if (config) ui_env_add_platform(config);
            free(config);
            ph = 1; at = yc_now();
        } else if (ph == 1) {
            int r = ui_env_pair_link(getenv("YCODE_SELFTEST_NPFBENCH"), "bench");
            if (r == 1) { ph = 2; at = yc_now(); }
            else if (r < 0 || yc_now() - at > 10) { fprintf(stderr, "selftest: npfbench pairing link not taken (%d)\n", r); next(99); ph = 999; return; }
        } else if (ph == 2) {
            if (!(M.env[0] && yc_link_state() == YC_LINK_UP && M.nprojects)) {
                if (yc_now() - at > 60) { fprintf(stderr, "selftest: npfbench not up in 60 s\n"); next(99); ph = 999; }
                return;
            }
            ph = 3; at = t0 = yc_now(); na = nn = 0;
        } else if (ph == 3 || ph == 5 || ph == 7) {   /* a phase's samples, then its line */
            BENCH_SAMPLE();
            bool done = false;
            long bytes = 0;
            if (ph == 3) done = yc_now() - at >= (getenv("YCODE_NPFBENCH_IDLE") ? atof(getenv("YCODE_NPFBENCH_IDLE")) : 6);   /* (20: past the platform's free first 15 s) */
            else if (ph == 5) {
                const char *last = NULL;
                done = ui_open_fetched_count(&last) > fetched0;
                if (done && last) { uv_fs_t rq; if (uv_fs_stat(NULL, &rq, last, NULL) == 0) bytes = (long)rq.statbuf.st_size; uv_fs_req_cleanup(&rq); }
            } else {
                ui_thread *d = model_draft(M.projects[0].id, true);
                for (int i = 0; d && i < d->nattach; i++) if (strstr(d->attach[i], "/attachments/") && strstr(d->attach[i], "/npfbench-up.bin")) done = true;
                if (done) { uv_fs_t rq; if (uv_fs_stat(NULL, &rq, upf, NULL) == 0) bytes = (long)rq.statbuf.st_size; uv_fs_req_cleanup(&rq); }
            }
            bool late = yc_now() - at > 180;
            if (!done && !late) return;
            yc_qsort(samples_app, (size_t)na, sizeof *samples_app, bench_cmp);
            yc_qsort(samples_net, (size_t)nn, sizeof *samples_net, bench_cmp);
            #define PCT(a, n, p) ((n) ? (a)[(int)((n - 1) * (p))] : -1)
            ui_env_q q;
            ui_env_quality(&q);
            double secs = yc_now() - at;
            const char *name = ph == 3 ? "idle" : ph == 5 ? "download" : "upload";
            fprintf(stderr, "selftest: npfbench %s path=%d bytes=%ld seconds=%.2f mbps=%.2f app_p50=%d app_p95=%d app_max=%d net_p50=%d net_p95=%d net_max=%d%s\n",
                    name, q.path, bytes, secs, bytes ? bytes * 8 / secs / 1e6 : 0.0, PCT(samples_app, na, 0.5), PCT(samples_app, na, 0.95),
                    na ? samples_app[na - 1] : -1, PCT(samples_net, nn, 0.5), PCT(samples_net, nn, 0.95), nn ? samples_net[nn - 1] : -1, late ? " (timed out)" : "");
            na = nn = 0;
            if (ph == 3) {   /* the download asked for */
                const char *f = getenv("YCODE_NPFBENCH_FILE") ? getenv("YCODE_NPFBENCH_FILE") : "bench.bin";
                fetched0 = ui_open_fetched_count(NULL);
                yc_msg *m = yc_msg_new(CMD_FETCH_FILE);
                m->thread = M.projects[0].root; m->seq = 900; m->s1 = yc_strdup(f);
                yc_core_send(m);
                ph = 5; at = yc_now();
            } else if (ph == 5) {   /* the upload: a local file of random bytes, dropped */
                const char *dd = getenv("YCODE_DATA_DIR");
                int mb = getenv("YCODE_NPFBENCH_UP_MB") ? atoi(getenv("YCODE_NPFBENCH_UP_MB")) : 16;
                size_t bn = (size_t)(mb > 0 && mb <= 60 ? mb : 16) << 20;
                yc_snprintf(upf, sizeof upf, "%s/npfbench-up.bin", dd ? dd : "/tmp");
                char *body = malloc(bn);
                if (!body) abort();
                uint64_t x = 88172645463325252ull;
                for (size_t k = 0; k < bn; k++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; body[k] = (char)(x >> 24); }   /* (incompressible) */
                yc_fs_write_atomic(upf, body, bn, 0644, NULL);
                free(body);
                ui_composer_test_upload(model_draft(M.projects[0].id, true), upf);
                ph = 7; at = yc_now();
            } else { ph = 999; next(51); }
            #undef PCT
        }
        if (ph != 999) return;
    }
    if (getenv("YCODE_SELFTEST_ENVSWITCH") && S.step >= 1) {
        /* batch 9 (docs/design/remote/remote.md "单窗口，窗口内切换环境"): a remote environment by SSH (YCODE_SSH: a fake ssh
         * running `ycode --bridge` on a data folder of its own, a project there), switched to and back: each one's tabs
         * restored, this computer's link not reconnected, this computer's settings the same in both */
        static int phase;
        static double at;
        static int64_t local_root;
        static unsigned long reconnects0;
        static int size0, local_tab, remote_tab, settings_kept = 1, remote_term = -1, saw_cached, remote_upload, backups0;
        if (M.env_cached && M.env[0]) saw_cached = 1;   /* (the display cache drawn before the core's greeting) */
        static char local_path[1024], remote_env[24];
        ui_res_stats rs;
        ui_res_get_stats(&rs);
        if (!at) at = yc_now();
        static int asked;
        if (M.askpass_seq && M.askpass_text) {   /* the fake ssh asks for a password through SSH_ASKPASS: the dialog's answer */
            static double ask_seen;
            if (!ask_seen) ask_seen = yc_now();
            static bool shot_taken;
            if (yc_now() - ask_seen > 0.6 && !asked && !shot_taken) { shot("envswitch-askpass"); shot_taken = true; }
            else if (yc_now() - ask_seen > 0.6 && !S.shot_pending) {
                asked++;
                fprintf(stderr, "selftest: envswitch askpass asked=%s\n", M.askpass_text);
                yc_link_ssh_answer(M.askpass_seq, "secret");
                M.askpass_seq = 0;
                ask_seen = 0;
            }
        }
        const ui_project *p0 = M.nprojects ? &M.projects[0] : NULL;
        if (phase == 0 && p0 && yc_now() - at > 1.0) {
            local_root = p0->root;
            yc_snprintf(local_path, sizeof local_path, "%s", p0->path ? p0->path : "");
            ui_tab_open_file(local_root, "README.md", false);
            size0 = ui_pref(PREF_CODE_SIZE);
            reconnects0 = rs.reconnects;
            phase = 1; at = yc_now();
        } else if (phase == 1 && yc_now() - at > 1.2) {   /* (its state saved meanwhile) */
            ui_env_connect_test(1, true);   /* the connect dialog, direct */
            phase = 11; at = yc_now();
        } else if (phase == 11 && yc_now() - at > 0.6) {
            shot("envswitch-connect");
            phase = 12;
        } else if (phase == 12 && !S.shot_pending) {
            ui_env_connect_test(0, false);
            const char *target = getenv("YCODE_SELFTEST_ENVSWITCH");
            if (!strncmp(target, "ycode://pair/", 13)) {   /* on a platform: its config first (YCODE_SELFTEST_PLATFORM, a file), then the link */
                size_t n = 0;
                char *config = getenv("YCODE_SELFTEST_PLATFORM") ? yc_fs_read(getenv("YCODE_SELFTEST_PLATFORM"), 1 << 16, &n) : NULL;
                if (config) ui_env_add_platform(config);
                free(config);
                phase = 13; at = yc_now();
            } else {
                ui_env_add("fake remote", target, true);
                phase = 2; at = yc_now();
            }
        } else if (phase == 13) {
            int r = ui_env_pair_link(getenv("YCODE_SELFTEST_ENVSWITCH"), "fake remote");
            if (r == 1) { phase = 2; at = yc_now(); }
            else if (r < 0 || yc_now() - at > 10) { fprintf(stderr, "selftest: envswitch pairing link not taken (%d)\n", r); phase = 999; next(99); return; }
        } else if (phase == 2 && M.env[0] && yc_link_state() == YC_LINK_UP && M.core.remote && M.nprojects && yc_now() - at > 0.5) {
            bool other = M.projects[0].path && strcmp(M.projects[0].path, local_path);
            fprintf(stderr, "selftest: envswitch remote up=1 other_project=%d tabs=%d home=%s machine=%s\n", other, M.ntabs, M.core.home ? M.core.home : "-", M.core.machine);
            if (!other || M.ntabs) { shot("envswitch-fail"); next(99); return; }
            yc_snprintf(remote_env, sizeof remote_env, "%s", M.env);
            ui_add_project();   /* on a remote one: that machine's folders (RK_BROWSE), not this computer's picker */
            const char *slash = strrchr(M.projects[0].path, '/');
            char parent[1024];
            yc_snprintf(parent, sizeof parent, "%.*s", slash ? (int)(slash - M.projects[0].path) : 0, M.projects[0].path);
            ui_env_browse_test(parent, true);
            phase = 21; at = yc_now();
        } else if (phase == 21) {
            const ui_res *br = ui_res_peek((yc_rkey){ RK_BROWSE, 0, 0, NULL });
            (void)br;
            if (yc_now() - at < 1.2) return;
            shot("envswitch-browse");
            phase = 22;
        } else if (phase == 22 && !S.shot_pending) {
            ui_env_browse_test(NULL, false);
            ui_tab_open_file(M.projects[0].root, "REMOTE.md", false);
            phase = 3; at = yc_now();
        } else if (phase == 3 && yc_now() - at > 1.5) {
            char first[256] = "";
            bool drew = ui_editor_test_drew(ui, "REMOTE.md", first, sizeof first);   /* the remote file's text, not this computer's */
            if (!drew && yc_now() - at < 15) return;   /* (over a real relay a round trip or two more: tools/orb-e2e.sh, a host abroad) */
            fprintf(stderr, "selftest: envswitch remote_file drew=%d first=%s seconds=%.1f\n", drew, first, yc_now() - at);
            shot("envswitch-remote");
            if (strncmp(first, "remote", 6)) { next(99); phase = 999; return; }
            phase = 311; at = yc_now();
        } else if (phase == 311 && !S.shot_pending) {   /* the status bar's environment: its path and round trip, the hover card */
            cui_rect er = ui_chrome_test_env_rect();
            cui_input_mouse_move(ui, er.x + er.w / 2, er.y + er.h / 2);
            phase = 312; at = yc_now();
        } else if (phase == 312 && (ui_chrome_test_env_card() || yc_now() - at > 3) && yc_now() - at > 0.8) {
            ui_env_q q;
            bool have = ui_env_quality(&q);
            fprintf(stderr, "selftest: envswitch status path=%d net=%d app=%d card=%d\n", have ? q.path : -1, q.net_ms, q.app_ms, ui_chrome_test_env_card());
            shot("envswitch-card");
            phase = 313;
        } else if (phase == 313 && !S.shot_pending) {
            cui_input_mouse_move(ui, 2, 2);
            phase = 32; at = yc_now();
        } else if (phase == 32 && !S.shot_pending) {   /* a terminal there: 2 MB through it (its own channel, its credit) */
            M.term_open = true;
            M.diff_open = false;
            int64_t root = M.projects[0].root;
            uint64_t fed = term_fed(root, ui_term_active_slot(root));
            static uint64_t seen32;
            static double quiet32;
            if (fed != seen32 || !quiet32) { seen32 = fed; quiet32 = yc_now(); }
            if ((fed > 0 && yc_now() - quiet32 > 0.6 && yc_now() - at > 2) || yc_now() - at > 15) {
                const char *cmd = "yes 0123456789abcdef | head -c 2000000; echo remote-done-$((40+2))\r";
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = root; m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd); yc_core_send(m);
                phase = 33; at = yc_now();
            }
        } else if (phase == 33) {
            int64_t root = M.projects[0].root;
            int slot = ui_term_active_slot(root), col, row;
            uint64_t fed = term_fed(root, slot);
            bool done = term_test_find(root, slot, "remote-done-42", &col, &row);
            if (done || yc_now() - at > 40) {
                fprintf(stderr, "selftest: envswitch remote_term done=%d fed=%llu seconds=%.1f\n", done, (unsigned long long)fed, yc_now() - at);
                remote_term = done && fed >= 2000000;
                phase = 34; at = yc_now();
            }
        } else if (phase == 34) {   /* a file of this computer's dropped on the remote composer: its bytes there, by its name */
            static char up[1024];
            static bool sent;
            ui_thread *d = model_draft(M.projects[0].id, true);
            if (!sent) {
                const char *dd = getenv("YCODE_DATA_DIR");
                yc_snprintf(up, sizeof up, "%s/upload-test.txt", dd ? dd : "/tmp");
                yc_fs_write_atomic(up, "uploaded-42\n", 12, 0644, NULL);
                ui_composer_test_upload(d, up);
                sent = true;
            }
            const char *there = NULL;
            for (int i = 0; d && i < d->nattach; i++) if (strstr(d->attach[i], "/attachments/") && strstr(d->attach[i], "/upload-test.txt")) there = d->attach[i];
            if (there || yc_now() - at > 10) {
                size_t n = 0;
                char *got = there ? yc_fs_read(there, 64, &n) : NULL;
                remote_upload = got && n == 12 && !memcmp(got, "uploaded-42", 11) && strcmp(there, up);
                fprintf(stderr, "selftest: envswitch upload=%d at=%s\n", remote_upload, there ? there : "-");
                free(got);
                yc_msg *m = yc_msg_new(CMD_FETCH_FILE);   /* "open with the system app": the remote file's bytes here first */
                m->thread = M.projects[0].root; m->seq = 1; m->s1 = yc_strdup("REMOTE.md");
                yc_core_send(m);
                phase = 35; at = yc_now();
            }
        } else if (phase == 35) {
            const char *last = NULL;
            if (ui_open_fetched_count(&last) > 0 || yc_now() - at > 10) {
                size_t n = 0;
                char *got = last && *last ? yc_fs_read(last, 4096, &n) : NULL;
                const char *dd = getenv("YCODE_DATA_DIR");
                remote_upload &= got && !strncmp(got, "remote", 6) && dd && !strncmp(last, dd, strlen(dd));   /* this computer's data folder */
                fprintf(stderr, "selftest: envswitch fetched=%d at=%s\n", got && !strncmp(got, "remote", 6), last ? last : "-");
                int p1 = ui_login_callback_port("https://auth.example/authorize?client_id=x&redirect_uri=http%3A%2F%2Flocalhost%3A1455%2Fauth%2Fcallback&state=1");
                int p2 = ui_login_callback_port("https://a.example/o?redirect_uri=http://127.0.0.1:33418/cb"), p3 = ui_login_callback_port("https://a.example/o?redirect_uri=https%3A%2F%2Fexample.com%2Fcb");
                fprintf(stderr, "selftest: envswitch callback ports %d %d %d\n", p1, p2, p3);
                remote_upload &= p1 == 1455 && p2 == 33418 && p3 == 0;
                ui_env_backup_copy(M.projects[0].root, "NOTES-unsaved.md", "edited-77\n", 5);   /* kept here too; sent back when it is reached again */
                backups0 = ui_env_backups_resent();
                free(got);
                phase = 36; at = yc_now();
            }
        } else if (phase == 36 && !S.shot_pending) {   /* a file over 1 MB on the remote one: its bytes from that core (RK_FILEBODY) */
            char *big = yc_printf("%s/BIG.txt", M.projects[0].path);
            size_t bn = 1500000;
            char *body = malloc(bn);
            if (!body) abort();
            memcpy(body, "big-remote-first-line\n", 22);
            for (size_t k = 22; k < bn; k++) body[k] = k % 64 == 63 ? '\n' : 'a' + (char)(k % 26);
            yc_fs_write_atomic(big, body, bn, 0644, NULL);
            free(body); free(big);
            ui_tab_open_file(M.projects[0].root, "BIG.txt", false);
            phase = 37; at = yc_now();
        } else if (phase == 37) {
            char first[256] = "";
            bool drew = ui_editor_test_drew(ui, "BIG.txt", first, sizeof first);
            if ((drew && !strncmp(first, "big-remote", 10)) || yc_now() - at > 10) {
                extern long large_remote_opened;
                fprintf(stderr, "selftest: envswitch large drew=%d first=%s opened=%ld\n", drew, first, large_remote_opened);
                remote_upload &= drew && !strncmp(first, "big-remote", 10) && large_remote_opened > 0;
                ui_tab_open_file(M.projects[0].root, "REMOTE.md", false);   /* (the tab the switches back check) */
                const struct ui_env *ev = ui_env_now();
                phase = ev && strncmp(ev->route, "ssh:", 4) ? 38 : 31;   /* libnpf's: a large command as an upload on the bulk channel */
                at = yc_now();
            }
        } else if (phase == 38) {
#ifdef YCODE_NPF
            static char up2[1024];
            static unsigned long ups0;
            ui_thread *d = model_draft(M.projects[0].id, true);
            if (!up2[0]) {
                const char *dd = getenv("YCODE_DATA_DIR");
                yc_snprintf(up2, sizeof up2, "%s/upload-big.txt", dd ? dd : "/tmp");
                size_t bn = 200000;
                char *body = malloc(bn);
                if (!body) abort();
                for (size_t k = 0; k < bn; k++) body[k] = k % 80 == 79 ? '\n' : 'A' + (char)(k % 26);
                yc_fs_write_atomic(up2, body, bn, 0644, NULL);
                free(body);
                ups0 = yc_link_npf_uploads();
                ui_composer_test_upload(d, up2);
            }
            const char *there = NULL;
            for (int i = 0; d && i < d->nattach; i++) if (strstr(d->attach[i], "/upload-big.txt")) there = d->attach[i];
            if (there || yc_now() - at > 15) {
                fprintf(stderr, "selftest: envswitch npf_upload=%d uploads=%lu\n", there && yc_link_npf_uploads() > ups0, yc_link_npf_uploads() - ups0);
                const char *late = getenv("YCODE_UPLOAD_LATE");
                if (late && strstr(late, "drop")) {   /* a second one never sent: the core gives up on its command, says so */
                    ui_composer_test_upload(d, up2);
                    yc_replace(&M.toast_text, NULL);
                    phase = 39; at = yc_now();
                } else phase = 31;
            }
        } else if (phase == 39) {
            if ((!M.toast_text || !*M.toast_text) && yc_now() - at < 40) return;
            fprintf(stderr, "selftest: envswitch upload_timeout toast=%s seconds=%.0f\n", M.toast_text ? M.toast_text : "-", yc_now() - at);
            phase = 31;
#else
            phase = 31;
#endif
        } else if (phase == 31 && !S.shot_pending) {
            M.term_open = false;
            ui_env_switch(NULL);
            phase = 4; at = yc_now();
        } else if (phase == 4 && !M.env[0] && M.nprojects && M.ntabs && yc_now() - at > 0.5) {
            ui_tab *tb = ui_tab_active();
            local_tab = tb && tb->path && !strcmp(tb->path, "README.md") && M.projects[0].path && !strcmp(M.projects[0].path, local_path);
            settings_kept &= ui_pref(PREF_CODE_SIZE) == size0;
            fprintf(stderr, "selftest: envswitch back home tab=%d\n", local_tab);
            shot("envswitch-home");
            ui_pref_set(PREF_CODE_SIZE, size0 + 1);   /* this computer's: the same in the remote one */
            phase = 5; at = yc_now();
        } else if (phase == 5 && yc_now() - at > 1.0) {
            ui_env_switch(remote_env);
            phase = 6; at = yc_now();
        } else if (phase == 6 && M.env[0] && yc_link_state() == YC_LINK_UP && M.nprojects && M.ntabs && yc_now() - at > 0.5) {
            remote_tab = 0;   /* its tabs restored: REMOTE.md among them (in front or not: a run before may have left its thread there) */
            for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].path && !strcmp(M.tabs[i].path, "REMOTE.md")) remote_tab = 1;
            if (ui_env_backups_resent() <= backups0 && yc_now() - at < 6) return;   /* (its copies asked once it is up) */
            remote_upload &= ui_env_backups_resent() > backups0;
            settings_kept &= ui_pref(PREF_CODE_SIZE) == size0 + 1;
            ui_res_get_stats(&rs);
            fprintf(stderr, "selftest: envswitch local_tab=%d remote_tab=%d home_kept=%d settings_kept=%d switches=%lu askpass=%d remote_term=%d cached=%d upload=%d\n", local_tab, remote_tab,
                    yc_link_remote_on() && rs.reconnects == reconnects0, settings_kept, ui_env_switches(), asked, remote_term, saw_cached, remote_upload);
            ui_pref_set(PREF_CODE_SIZE, size0);
            /* a conversation there on screen (its text selectable: CUI paints it at the frame's end), then "This
             * computer" from the status bar's menu, mid-frame as a click is: the switch waits for the next frame's
             * start (it freed that text while the frame still held it: a crash, 2026-12-15) */
            yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
            m->project = M.projects[0].id;
            m->s1 = yc_strdup(getenv("YCODE_AGENT") ? getenv("YCODE_AGENT") : "mock");
            m->s2 = yc_strdup("hello from the window");   /* (mock_acp: a write asked for, then its answer streamed in pieces) */
            yc_core_send(m);
            phase = 61; at = yc_now();
        } else if (phase == 61) {   /* its request allowed, its answer streamed (EV_APPEND to the item: the text the switch frees) */
            ui_thread *th = NULL;
            for (int i = 0; i < M.nthreads; i++)   /* (the newest: a host kept from runs before has others) */
                if (M.threads[i]->project == M.projects[0].id && (!th || M.threads[i]->id > th->id)) th = M.threads[i];
            static int answered;
            if (th) ui_select_thread(th->id);
            if (th) for (int i = 0; i < th->nitems; i++)
                if (th->items[i].kind == IT_PERMISSION && !th->items[i].resolved && answered != th->items[i].seq) {
                    yc_msg *pm = yc_msg_new(CMD_PERMISSION); pm->thread = th->id; pm->seq = th->items[i].seq; pm->s1 = pick_allow(th->items[i].input); yc_core_send(pm);
                    answered = th->items[i].seq;
                    th->items[i].resolved = 1;
                }
            bool done = th && answered && !ui_thread_busy(th);
            if (!done && yc_now() - at < 20) return;
            fprintf(stderr, "selftest: envswitch remote thread=%d answered=%d\n", th != NULL, done);
            phase = 62; at = yc_now();
        } else if (phase == 62 && yc_now() - at > 1.5) {
            shot("envswitch-remote-thread");
            phase = 63;
        } else if (phase == 63 && !S.shot_pending) {
            ui_env_test_menu_home();
            phase = 7; at = yc_now();
        } else if (phase == 7 && !M.env[0] && yc_now() - at > 1.0) {   /* the status bar's chooser: its menu open, a shot */
            cui_popover_open(ui, "env-menu");
            phase = 8; at = yc_now();
        } else if (phase == 8 && yc_now() - at > 0.5) {
            bool open = cui_popover_is_open(ui, "env-menu");
            fprintf(stderr, "selftest: envswitch menu open=%d\n", open);
            shot("envswitch-menu");
            phase = 9; at = yc_now();
        } else if (phase == 9 && !S.shot_pending) {
            cui_popover_close(ui, "env-menu");
            phase = 999;   /* (done: the steps below take over only now) */
            next(local_tab && remote_tab && settings_kept && remote_term ? 51 : 99);
        } else if (phase != 7 && phase < 8 && phase != 999 && yc_now() - at > 30) {
            char st[256]; bool failed = false;
            ui_env_status(st, sizeof st, &failed);
            fprintf(stderr, "selftest: envswitch timeout in phase %d (link %d, %s%s)\n", phase, yc_link_state(), st, failed ? ", failed" : "");
            shot("envswitch-timeout");
            phase = 999;
            next(99);
        }
        if (phase != 999) return;
    }
    /* the whole run's limit: tests/run.sh sets a short one (YCODE_SELFTEST_TIMEOUT), a real agent's turns take minutes */
    double limit = getenv("YCODE_SELFTEST_TIMEOUT") ? atof(getenv("YCODE_SELFTEST_TIMEOUT")) : 600;
    if (S.step < 99 && yc_now() - S.t0 > limit) { fprintf(stderr, "selftest: timeout at step %d\n", S.step); shot("timeout"); next(99); return; }
    ui_thread *t = model_thread(M.selected);
    /* the steps read the selected thread's items, also while no conversation is on screen */
    if (t && t->id > 0) ui_res_use(ui_rkey(RK_ITEMS, t->id), YC_PRIO_VISIBLE);
    if (S.step == 3 || S.step == 4) {   /* answer permission requests while the turn runs */
        if (t) for (int i = 0; i < t->nitems; i++)
            if (t->items[i].kind == IT_PERMISSION && !t->items[i].resolved) {
                static double seen;   /* the card fades in over 220 ms: the shot once it is in */
                if (!S.frames++) seen = yc_now();
                if (yc_now() - seen < 0.3) { S.frames = 1; goto answered; }
                if (S.frames == 2) { shot("02-permission"); goto answered; }
                if (S.frames < 6) goto answered;
                yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = t->id; m->seq = t->items[i].seq; m->s1 = pick_allow(t->items[i].input);
                yc_core_send(m);
                t->items[i].resolved = 1;
                S.frames = 0;
            }
    }
    answered:
    switch (S.step) {
    case 0:   /* agents scanned */
        if (M.nagents) {
            yc_msg *m = yc_msg_new(CMD_ADD_PROJECT); m->s1 = yc_strdup(proj); yc_core_send(m);
            next(1);
        }
        break;
    case 1:
        if (getenv("YCODE_SELFTEST_REUSE") && (M.nthreads || yc_now() - S.step_t < 3)) {   /* continue the newest existing thread */
            if (M.nthreads && yc_now() - S.step_t > 1) { ui_select_thread(M.threads[0]->id); next(2); }
            break;   /* none after 3 s (a fresh data folder, the benchmarks'): a new one, below */
        }
        {   /* the agent asked for must be in the catalog: the core would quietly start the default one, a real model */
            const char *want = getenv("YCODE_AGENT") ? getenv("YCODE_AGENT") : "omp";
            bool known = false;
            for (int i = 0; i < M.nagents; i++) if (M.agents[i].id && !strcmp(M.agents[i].id, want)) known = true;
            if (!known && M.nagents) { fprintf(stderr, "selftest: unknown agent %s (is it in the data dir's agents.json?)\n", want); finish(1); break; }
            if (!M.nagents) break;   /* the catalog has not arrived yet */
        }
        for (int i = 0; i < M.nprojects; i++)
            if (same_folder(M.projects[i].path, proj)) {
                M.select_next_new = M.projects[i].id;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD); m->project = M.projects[i].id; m->i1 = getenv("YCODE_SELFTEST_WORKTREE") != NULL; m->s1 = yc_strdup(getenv("YCODE_AGENT") ? getenv("YCODE_AGENT") : "omp");
                yc_core_send(m);
                next(2);
            }
        break;
    case 2:
        /* a new thread was asked for: wait for it. Until it comes, the selected thread is the one the
         * saved session restored, and the prompt went there (the run then waited 600 s for the new one). */
        if (M.select_next_new) break;
        if (t && getenv("YCODE_SELFTEST_PIXEL")) { next(50); break; }
        if (t && getenv("YCODE_SELFTEST_MENTION")) {   /* type an @ mention and show the matches */
            /* a floating list over the conversation; Return takes the first match into the draft (not sent) */
            if (!S.frames) yc_snprintf(ui_draft(t), UI_DRAFT_CAP, "Look at @%s", getenv("YCODE_SELFTEST_MENTION"));
            if (yc_now() - S.step_t > 2.5 && !S.frames) { shot("01-mention"); S.frames = 1; }
            else if (yc_now() - S.step_t > 2.8 && S.frames == 1) { ui_composer_test_send(t); S.frames = 2; }
            if (yc_now() - S.step_t > 3.2 && S.frames == 2) {
                size_t n = strlen(ui_draft(t));
                bool picked = !strncmp(ui_draft(t), "Look at @", 9) && n > 10 && ui_draft(t)[n - 1] == ' ' && strcmp(ui_draft(t) + 9, getenv("YCODE_SELFTEST_MENTION"));
                fprintf(stderr, "selftest: mention picked=%d [%s]\n", picked, ui_draft(t));
                yc_snprintf(ui_draft(t), UI_DRAFT_CAP, "@");   /* a bare @: the roles and agents, then the files */
                S.frames = 3;
            }
            else if (yc_now() - S.step_t > 3.6 && S.frames == 3) {
                shot("02-mention-bare");
                fprintf(stderr, "selftest: mention bare who=%d\n", ui_composer_test_mention_who());
                t->want_focus = true;
                S.frames = 7;
            }
            else if (yc_now() - S.step_t > 3.8 && S.frames == 7) {   /* a real Return on the list: the first row taken, nothing sent */
                S.items = t->nitems;
                cui_input_key(ui, CUI_KEY_ENTER, true, 0);
                cui_input_key(ui, CUI_KEY_ENTER, false, 0);
                S.frames = 8;
            }
            else if (yc_now() - S.step_t > 4.2 && S.frames == 8) {
                size_t n = strlen(ui_draft(t));
                fprintf(stderr, "selftest: mention return-takes=%d items=%d->%d [%s]\n", n > 2 && ui_draft(t)[0] == '@' && ui_draft(t)[n - 1] == ' ' && t->nitems == S.items, S.items, t->nitems, ui_draft(t));
                yc_snprintf(ui_draft(t), UI_DRAFT_CAP, "@");
                S.frames = 9;
            }
            else if (yc_now() - S.step_t > 4.6 && S.frames == 9) {   /* a click on the second row: taken, nothing sent */
                cui_rect r = ui_composer_test_who_rect();
                cui_input_mouse_move(ui, r.x + r.w / 3, r.y + r.h / 2);
                S.frames = 12;
            }
            else if (yc_now() - S.step_t > 4.7 && S.frames == 12) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); S.frames = 10; }
            else if (yc_now() - S.step_t > 4.8 && S.frames == 10) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); S.frames = 11; }
            else if (yc_now() - S.step_t > 5.0 && S.frames == 11) {
                size_t n = strlen(ui_draft(t));
                fprintf(stderr, "selftest: mention click-takes=%d items=%d->%d [%s]\n", n > 2 && ui_draft(t)[0] == '@' && ui_draft(t)[n - 1] == ' ' && t->nitems == S.items, S.items, t->nitems, ui_draft(t));
                cui_input_mouse_move(ui, 2, 2);
                S.frames = 6;
            }
            else if (yc_now() - S.step_t > 5.2 && S.frames == 6) {
                /* then an agent's name typed (its row up in the list) and the message after it: the list closes,
                 * Return sends, not the stale row cutting the draft back to "@Name " */
                const ui_agent *a = model_agent(t->agent);
                yc_snprintf(ui_draft(t), UI_DRAFT_CAP, "@%.*s", a && a->name ? (int)strcspn(a->name, " ") : 1, a && a->name ? a->name : "x");   /* (its first word: the query ends at a space) */
                S.frames = 5;
            }
            else if (yc_now() - S.step_t > 5.6 && S.frames == 5) {
                shot("03-mention-agent");
                size_t n = strlen(ui_draft(t));
                yc_snprintf(ui_draft(t) + n, UI_DRAFT_CAP - n, " please have a look");
                S.frames = 4;
            }
            else if (yc_now() - S.step_t > 5.9 && S.frames == 4) {
                char before[256];
                yc_snprintf(before, sizeof before, "%s", ui_draft(t));
                bool took = ui_composer_test_mention_accept(t);
                fprintf(stderr, "selftest: mention stale-who sends=%d [%s]\n", !took && !strcmp(before, ui_draft(t)), ui_draft(t));
                yc_snprintf(ui_draft(t), UI_DRAFT_CAP, "@Mock Claude writes it, @mock codex reviews it");   /* two named: both marked */
                S.frames = 13;
            }
            else if (yc_now() - S.step_t > 6.4 && S.frames == 13) {
                shot("04-mention-marked");
                S.frames = 14;
            }
            else if (yc_now() - S.step_t > 6.8 && S.frames == 14) {
                clear_env("YCODE_SELFTEST_MENTION"); ui_draft(t)[0] = 0; S.frames = 0; S.step_t = yc_now();
            }
            break;
        }
        if (t && getenv("YCODE_SELFTEST_REVERT") && t->turns > 0) {   /* revert first, then ask */
            yc_msg *m = yc_msg_new(CMD_REVERT); m->thread = t->id; m->i1 = atoi(getenv("YCODE_SELFTEST_REVERT")); yc_core_send(m);
            clear_env("YCODE_SELFTEST_REVERT");
            next(10);
            break;
        }
        if (t) {
            shot("01-empty-thread");
            const char *prompt = getenv("YCODE_PROMPT") ? getenv("YCODE_PROMPT")
                : "Create a file named haiku.md containing a three line haiku about the C language, then reply with a two sentence summary using **bold** and a short bullet list.";
            yc_snprintf(ui_draft(t), UI_DRAFT_CAP, "%s", prompt);
            yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = t->id; m->s1 = yc_strdup(prompt); yc_core_send(m);
            ui_draft(t)[0] = 0;
            next(3);
        }
        break;
    case 3:   /* running; answer a permission request when one shows up */
        if (t && getenv("YCODE_SELFTEST_CANCEL") && t->status == TH_RUNNING && yc_now() - S.step_t > atof(getenv("YCODE_SELFTEST_CANCEL"))) {
            shot("02-before-cancel");
            yc_msg *m = yc_msg_new(CMD_CANCEL); m->thread = t->id; yc_core_send(m);
            clear_env("YCODE_SELFTEST_CANCEL");
        }

        if (t && getenv("YCODE_SELFTEST_AGENTMARK")) {   /* the files view while the agent writes: its file marked */
            M.sidebar_view = VIEW_FILES;
            M.sidebar_shown = true;
            static bool seen;
            if (!seen && model_agent_changed(model_agent_changes(t, YC_PRIO_VISIBLE), "mock-output.txt")) { seen = true; shot("06-agent-mark"); }
            if (seen || yc_now() - S.step_t > 15) {
                fprintf(stderr, "selftest: agent mark=%d untouched_marked=%d\n", seen, model_agent_changed(model_agent_changes(t, YC_PRIO_VISIBLE), "README.md"));
                clear_env("YCODE_SELFTEST_AGENTMARK");
            }
        }
        if (t && t->status == TH_RUNNING && yc_now() - S.step_t > 4) { shot("02-running"); next(4); }
        if (t && (t->status == TH_IDLE || t->status == TH_ERROR) && yc_now() - S.step_t > 2 && t->nitems > 1) next(4);
        break;
    case 4:
        if (t && (t->status == TH_IDLE || t->status == TH_ERROR)) {
            shot("03-done");   /* taken as this frame ends: the Git view opens next frame */
            S.prev_view = M.sidebar_view;
            S.prev_tab = M.active_tab;
            next(5);
        }
        break;
    case 5:
        if (!S.git_shown && t) {
            ui_show_changes(t, 0);   /* the Git view, and the first file's diff in its tab */
            ui_tab_open_diff(t->id, t->root);
            S.git_shown = true;
            S.step_t = yc_now();
            break;
        }
        if (!M.diff_loading && yc_now() - S.step_t > 1.5) {
            shot("04-changes");
            fprintf(stderr, "selftest: git view files=%d diff_tab=%d\n", M.ndiff, ui_tab_active() && ui_tab_active()->kind == TAB_DIFF);
            if (getenv("YCODE_SELFTEST_COMMIT") && M.ndiff) {
                yc_snprintf(M.commit_msg, sizeof M.commit_msg, "selftest commit");
                M.git_busy = true;
                yc_msg *m = yc_msg_new(CMD_GIT_COMMIT); m->thread = t->root; m->s1 = yc_strdup("selftest commit"); yc_core_send(m);
                next(7);
            } else next(6);
        }
        break;
    case 7:
        if (!M.git_busy && !M.diff_loading && yc_now() - S.step_t > 2) { shot("05-committed"); fprintf(stderr, "selftest: after commit diff_files=%d\n", M.ndiff); next(6); }
        break;
    case 6:
        if (S.shot_pending) break;   /* the Git view's shot first */
        if (t && S.git_shown) {   /* the window as it was before the Git view's shot */
            S.git_shown = false;
            M.sidebar_view = S.prev_view;
            if (S.prev_tab >= 0 && S.prev_tab < M.ntabs) ui_tab_activate(S.prev_tab); else ui_tab_open_thread(t->id);
            break;
        }
        if (getenv("YCODE_SELFTEST_FILE") && !t && yc_now() - S.step_t < 10) break;   /* its thread not loaded yet (under load): waited
                                                                                        * for, not skipped with the rest of the run */
        if (getenv("YCODE_SELFTEST_FILE") && t) { ui_show_files(t->root); M.sidebar_view = VIEW_FILES; next(11); break; }
        if (getenv("YCODE_SELFTEST_STICKY") && t) {   /* a long folder scrolled: its row stays at the top */
            const char *folder = getenv("YCODE_SELFTEST_STICKY");
            /* the view shown first: showing it the first time lists the folder afresh, which would close what was opened before */
            if (!S.frames) { M.sidebar_view = VIEW_FILES; S.frames = 10; S.step_t = yc_now(); break; }
            if (S.frames == 10) { if (yc_now() - S.step_t < 0.5) break; ui_files_expand(t->root, folder); S.frames = 1; S.step_t = yc_now(); break; }
            if (S.frames == 1) { if (yc_now() - S.step_t < 1.5) break; ui_files_test_scroll(ui, getenv("YCODE_SELFTEST_STICKY_Y") ? (float)atof(getenv("YCODE_SELFTEST_STICKY_Y")) : 300); S.frames = 2; S.step_t = yc_now(); break; }
            if (S.frames == 2) { if (yc_now() - S.step_t < 1.0) break; shot("08-sticky"); S.frames = 3; break; }
            if (S.shot_pending) break;
            static float hx, hy;
            if (S.frames == 3) {   /* the pointer on the Outline header, over a tree row cut by it: only the header is hovered */
                const char *top = NULL;
                int n = ui_files_test_sticky(&top);
                fprintf(stderr, "selftest: sticky pinned=%d top=%s\n", n, top ? top : "-");
                if (!ui_files_test_cut_row(ui, &hx, &hy)) break;
                S.frames = 4; S.step_t = yc_now(); break;
            }
            if (S.frames == 4) { if (yc_now() - S.step_t < 0.5) break; cui_input_mouse_move(ui, hx, hy); S.frames = 5; S.step_t = yc_now(); break; }
            if (yc_now() - S.step_t < 0.3) break;
            int rows;
            bool head;
            ui_files_test_hovers(&rows, &head);
            fprintf(stderr, "selftest: tree hover rows=%d head=%d\n", rows, head);
            S.frames = 0;
            clear_env("YCODE_SELFTEST_STICKY");
            break;
        }
        if (getenv("YCODE_SELFTEST_SYMLINK") && t) {   /* symbolic links in the tree: "linkdir" (a folder), "linkfile", "broken" */
            if (!S.frames) { ui_show_files(t->root); M.sidebar_view = VIEW_FILES; S.frames = 1; S.step_t = yc_now(); break; }
            const ui_res *r = ui_res_use((yc_rkey){ RK_DIR, t->root, 0, "" }, YC_PRIO_VISIBLE);
            const ui_dir *d = r ? r->data : NULL;
            int dir = -1, file = -1, broken = -1, first_file = -1;
            for (int i = 0; d && i < d->n; i++) {
                if (first_file < 0 && !d->dirs[i]) first_file = i;
                if (!strcmp(d->names[i], "linkdir")) dir = i;
                if (!strcmp(d->names[i], "linkfile")) file = i;
                if (!strcmp(d->names[i], "broken")) broken = i;
            }
            if (S.frames == 1) {
                if (STILL_WAITING(!d || dir < 0 || file < 0 || broken < 0, S.step_t, 8)) break;
                /* the linked folder sorted among the folders, the others among the files */
                /* (one not listed when it gave up: -1, never read at it) */
                #define SYML(i, of) ((i) >= 0 && d ? (int)d->of[i] : -1)
                fprintf(stderr, "selftest: symlink dir=%d/%d file=%d/%d broken=%d/%d folder_first=%d\n", SYML(dir, dirs), SYML(dir, links), SYML(file, dirs),
                        SYML(file, links), SYML(broken, dirs), SYML(broken, links), first_file < 0 || dir < first_file);
                #undef SYML
                if (!d) { S.frames = 0; clear_env("YCODE_SELFTEST_SYMLINK"); break; }
                ui_files_test_toggle(t->root, "linkdir");
                ui_tab_open_file(t->root, "broken", false);
                S.frames = 2; S.step_t = yc_now(); break;
            }
            const ui_res *in = ui_res_use((yc_rkey){ RK_DIR, t->root, 0, "linkdir" }, YC_PRIO_VISIBLE);
            const ui_dir *id = in ? in->data : NULL;
            const ui_res *bf = ui_res_use((yc_rkey){ RK_FILE, t->root, 0, "broken" }, YC_PRIO_VISIBLE);
            bool err = bf && bf->state == RS_ERROR;
            if (S.frames == 2) {
                if (STILL_WAITING(!id || !id->n || !err, S.step_t, 8)) break;
                fprintf(stderr, "selftest: symlink inside=%s broken_error=%s\n", id->names[0], bf->error ? bf->error : "");
                shot("symlink");
                S.frames = 3; S.step_t = yc_now(); break;
            }
            if (yc_now() - S.step_t < 0.5) break;   /* the shot taken */
            clear_env("YCODE_SELFTEST_SYMLINK");
            S.frames = 0;
            S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_NEWFILE") && t) {   /* a new file from the tree: on disk, and open in a tab */
            if (!S.frames) { M.sidebar_view = VIEW_FILES; ui_files_test_new(t->root, "src", getenv("YCODE_SELFTEST_NEWFILE")); S.frames = 1; S.step_t = yc_now(); break; }
            ui_tab *tab = ui_tab_active();
            char want[256];
            yc_snprintf(want, sizeof want, "src/%s", getenv("YCODE_SELFTEST_NEWFILE"));
            bool opened = tab && tab->kind == TAB_FILE && tab->path && !strcmp(tab->path, want);
            if (STILL_WAITING(!opened, S.step_t, 5)) break;
            char *full = yc_printf("%s/%s", getenv("YCODE_SELFTEST"), want);
            FILE *f = fopen(full, "rb");
            fprintf(stderr, "selftest: newfile exists=%d opened=%d\n", f != NULL, opened);
            if (f) fclose(f);
            free(full);
            /* the same name again: refused, nothing overwritten; then renamed, then trashed */
            ui_files_test_new(t->root, "src", getenv("YCODE_SELFTEST_NEWFILE"));
            ui_files_test_rename(t->root, want, "src/renamed.c");
            S.frames = 0;
            clear_env("YCODE_SELFTEST_NEWFILE");
            fileops = true;
            S.step_t = yc_now();
            break;
        }
        if (fileops && t) {
            ui_tab *tab = ui_tab_active();
            char *full = yc_printf("%s/src/renamed.c", getenv("YCODE_SELFTEST"));
            FILE *f = fopen(full, "rb");
            bool on_disk = f != NULL;
            if (f) fclose(f);
            free(full);
            if (S.frames == 0) {
                bool followed = tab && tab->kind == TAB_FILE && tab->path && !strcmp(tab->path, "src/renamed.c");
                if (STILL_WAITING(!(followed && on_disk), S.step_t, 5)) break;
                fprintf(stderr, "selftest: rename on_disk=%d tab_followed=%d\n", on_disk, followed);
                ui_files_test_trash(t->root, "src/renamed.c");
                S.frames = 1;
                S.step_t = yc_now();
                break;
            }
            bool tab_gone = true;
            for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].path && !strcmp(M.tabs[i].path, "src/renamed.c")) tab_gone = false;
            if (STILL_WAITING((on_disk || !tab_gone), S.step_t, 5)) break;
            char *trashed = yc_printf("%s/renamed.c", getenv("YCODE_TRASH_DIR") ? getenv("YCODE_TRASH_DIR") : "");
            FILE *g = fopen(trashed, "rb");
            fprintf(stderr, "selftest: trash gone=%d in_trash=%d tab_closed=%d\n", !on_disk, g != NULL, tab_gone);
            if (g) fclose(g);
            free(trashed);
            S.frames = 0;
            fileops = false;
            break;
        }
        if (getenv("YCODE_SELFTEST_SEARCH") && t) {   /* the search view: a query, a look, open the first hit */
            if (!S.frames) { M.sidebar_view = VIEW_SEARCH; M.sidebar_shown = true; ui_search_test(ui, getenv("YCODE_SELFTEST_SEARCH")); S.frames = 1; S.step_t = yc_now(); break; }
            if (S.frames == 1) {
                int files;
                bool running;
                int hits = ui_search_test_hits(&files, &running);
                if (STILL_WAITING(running, S.step_t, 10)) break;
                if (yc_now() - S.step_t < 1.5) break;
                fprintf(stderr, "selftest: search hits=%d files=%d\n", hits, files);
                shot("10-search");
                S.frames = 2;
                S.step_t = yc_now();
                break;
            }
            if (S.frames == 2) {
                if (S.shot_pending) break;
                ui_search_test_open();
                S.frames = 3;
                S.step_t = yc_now();
                break;
            }
            if (STILL_WAITING(!ui_editor_selection_is(getenv("YCODE_SELFTEST_SEARCH")), S.step_t, 6.0)) break;
            ui_tab *tab = ui_tab_active();
            fprintf(stderr, "selftest: search opened=%s selected=%d\n", tab && tab->kind == TAB_FILE ? tab->path : "-",
                    ui_editor_selection_is(getenv("YCODE_SELFTEST_SEARCH")));
            S.frames = 0;
            clear_env("YCODE_SELFTEST_SEARCH");
            break;
        }
        if (getenv("YCODE_SELFTEST_PICK") && t) {   /* ⌘P, a query, a look, Enter */
            if (!S.frames) { ui_picker_open(ui); ui_picker_test_query(getenv("YCODE_SELFTEST_PICK")); S.frames = 1; S.step_t = yc_now(); break; }
            if (yc_now() - S.step_t < 2.5) break;
            if (S.frames == 1) { shot("08-picker"); S.frames = 2; S.step_t = yc_now() - 2; break; }
            ui_picker_test_enter();
            ui_tab *tab = ui_tab_active();
            fprintf(stderr, "selftest: picked=%s\n", tab && tab->kind == TAB_FILE ? tab->path : "-");
            S.frames = 0;
            clear_env("YCODE_SELFTEST_PICK");
            break;
        }
        if (getenv("YCODE_SELFTEST_TERM") && !M.term_open) {
            if (getenv("YCODE_SELFTEST_TERM_SHELL")) ui_pref_set_text(PREF_TEXT_TERM_SHELL, getenv("YCODE_SELFTEST_TERM_SHELL"));   /* before it opens */
            if (getenv("YCODE_SELFTEST_TERM_TITLE")) { nnotes = 0; ui_notify_test(note_sink); }
            M.term_open = true; M.diff_open = false; next(8); break;
        }
        if (yc_now() - S.step_t > 0.5) {
            int errors = 0;
            if (t) for (int i = 0; i < t->nitems; i++) if (t->items[i].kind == IT_ERROR) errors++;
            fprintf(stderr, "selftest: thread %lld items=%d errors=%d status=%d diff_files=%d code_colored=%d\n", t ? (long long)t->id : -1LL,
                    t ? t->nitems : 0, errors, t ? t->status : -1, M.ndiff, model_code_colored());
            int file_tabs = 0;
            for (int i = 0; i < M.ntabs; i++) file_tabs += M.tabs[i].kind == TAB_FILE;
            fprintf(stderr, "selftest: tabs=%d file_tabs=%d sidebar_view=%d\n", M.ntabs, file_tabs, M.sidebar_view);
            if (t) for (int i = 0; i < t->nitems; i++)
                fprintf(stderr, "  item %d kind=%d status=%d title=%s text=%.80s\n", t->items[i].seq, t->items[i].kind, t->items[i].status,
                        t->items[i].title ? t->items[i].title : "-", t->items[i].text.p ? t->items[i].text.p : "");
            next(100);
            finish(errors ? 1 : 0);
        }
        break;
    case 8: {
        /* typed once the shell has drawn its prompt and gone quiet for 0.5 s (20 s at most): PowerShell drops what is
         * typed before its prompt, and under the suite's load it starts later than any fixed wait */
        static uint64_t seen;
        static double quiet;
        uint64_t fed8 = term_fed(t->root, ui_term_active_slot(t->root));
        if (fed8 != seen || !quiet) { seen = fed8; quiet = yc_now(); }
        bool ready = yc_now() - S.step_t > 2.5 && fed8 > 0 && yc_now() - quiet > 0.5;
        static double typed_at;   /* the line, then its Return 0.3 s later: PowerShell's line editor lost a Return that came
                                   * in the same read as a long line (the line stayed typed, never run) */
        if (typed_at) {
            if (yc_now() - typed_at < 0.3) break;
            yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = t->root; m->s1 = yc_strdup("\r"); m->i1 = 1; yc_core_send(m);
            typed_at = 0;
            next(9);
            break;
        }
        if (ready || yc_now() - S.step_t > 20) {
            const char *cmd = getenv("YCODE_SELFTEST_TERM_CMD") ? getenv("YCODE_SELFTEST_TERM_CMD")
                : "printf '\\033[1;32mhello\\033[0m from \\033[38;5;208mycode\\033[0m\\n'; ls -la | head -5\r";
            int n = (int)strlen(cmd);
            while (n && (cmd[n - 1] == '\r' || cmd[n - 1] == '\n')) n--;
            yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = t->root; m->s1 = yc_strndup(cmd, (size_t)n); m->i1 = n; yc_core_send(m);
            typed_at = yc_now();
        }
        break;
    }
    case 9:
        if (getenv("YCODE_SELFTEST_TERM_FLOOD")) {   /* a program prints a lot: all of it arrives, the queue and the frames stay small */
            static double flood_t0;
            uint64_t want = strtoull(getenv("YCODE_SELFTEST_TERM_FLOOD"), NULL, 10), fed = term_fed(t->root, ui_term_active_slot(t->root));
            if (!flood_t0) { flood_t0 = yc_now(); ui_frame_slowest(true); }
            if (STILL_WAITING(fed < want, flood_t0, 90)) break;
            if (fed < want) term_test_dump(t->root, ui_term_active_slot(t->root), "flood");
            yc_queue_stats ev;
            yc_core_queue_stats(&ev, NULL);
            fprintf(stderr, "selftest: flood fed=%d bytes=%llu seconds=%.1f slowest_frame_ms=%.1f queue_peak_kb=%zu\n", fed >= want,
                    (unsigned long long)fed, yc_now() - flood_t0,
                    ui_frame_slowest(false) * 1000, ev.peak_bytes / 1024);
            clear_env("YCODE_SELFTEST_TERM_FLOOD");
            clear_env("YCODE_SELFTEST_TERM");
            S.frames = 0;
            next(6);
            break;
        }
        if (getenv("YCODE_SELFTEST_TERM_WHEEL")) {   /* the wheel over a program that handles scrolling: its tty echoes what it got */
            int slot = ui_term_active_slot(t->root);
            if (yc_now() - S.step_t < 1.5) break;
            if (S.frames == 0) {
                float px, py;
                if (term_test_cell_point(t->root, slot, 10, 5, &px, &py)) cui_input_mouse_move(ui, px, py);
                S.frames = 1;
            } else if (S.frames == 2) cui_input_scroll(ui, 0, 2);    /* up two lines */
            else if (S.frames == 5) cui_input_scroll(ui, 0, -1);     /* down one */
            else if (S.frames == 30) {
                int c, r;
                fprintf(stderr, "selftest: term wheel sent=%lu mouse_up=%d mouse_down=%d arrow_up=%d arrow_down=%d\n", term_test_wheel_sent(t->root, slot),
                        term_test_find(t->root, slot, "[<64;", &c, &r), term_test_find(t->root, slot, "[<65;", &c, &r),
                        term_test_find(t->root, slot, "OA", &c, &r) || term_test_find(t->root, slot, "[[A", &c, &r),
                        term_test_find(t->root, slot, "OB", &c, &r) || term_test_find(t->root, slot, "[[B", &c, &r));
                shot("06-terminal-wheel");
                clear_env("YCODE_SELFTEST_TERM_WHEEL");
                clear_env("YCODE_SELFTEST_TERM");
                S.frames = 0;
                next(6);
                break;
            }
            if (S.frames) S.frames++;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERM_PASTE")) {   /* a paste into a prompt that reads a line (a password's: no echo): what it got */
            int slot = ui_term_active_slot(t->root), c, r;
            if (yc_now() - S.step_t < 1.5) break;
            if (S.frames == 0) { term_test_paste(t->root, slot, getenv("YCODE_SELFTEST_TERM_PASTE")); S.frames = 1; S.step_t = yc_now() - 1.2; break; }
            if (S.frames == 1) { yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = t->root; m->i3 = slot; m->s1 = yc_strdup("\r"); m->i1 = 1; yc_core_send(m); S.frames = 2; break; }
            char want[32];
            yc_snprintf(want, sizeof want, "len=%s", getenv("YCODE_SELFTEST_TERM_PASTE_LEN") ? getenv("YCODE_SELFTEST_TERM_PASTE_LEN") : "?");
            bool got = term_test_find(t->root, slot, want, &c, &r);
            if (!got && S.frames++ < 60) break;
            if (!got) term_test_dump(t->root, slot, "paste");
            fprintf(stderr, "selftest: term paste got=%d\n", got);
            clear_env("YCODE_SELFTEST_TERM_PASTE");
            clear_env("YCODE_SELFTEST_TERM");
            S.frames = 0;
            next(6);
            break;
        }
        if (getenv("YCODE_SELFTEST_TERM_CLICK")) {   /* a click and a drag over a program that tracks the mouse: its tty echoes what it got */
            int slot = ui_term_active_slot(t->root), c, r;
            float px, py;
            if (yc_now() - S.step_t < 1.5) break;
            if (S.frames == 0) { if (term_test_cell_point(t->root, slot, 10.5f, 5, &px, &py)) cui_input_mouse_move(ui, px, py); }
            else if (S.frames == 2) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
            else if (S.frames == 4) { if (term_test_cell_point(t->root, slot, 14.5f, 5, &px, &py)) cui_input_mouse_move(ui, px, py); }
            else if (S.frames == 6) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
            else if (S.frames == 30) {
                char *sel = term_test_selected(t->root, slot);
                fprintf(stderr, "selftest: term click sent=%lu press=%d drag=%d release=%d selected=%d\n", term_test_mouse_sent(t->root, slot),
                        term_test_find(t->root, slot, "[<0;11;6M", &c, &r), term_test_find(t->root, slot, "[<32;15;6M", &c, &r),
                        term_test_find(t->root, slot, "[<0;15;6m", &c, &r), sel && *sel);
                free(sel);
                shot("06-terminal-click");
                clear_env("YCODE_SELFTEST_TERM_CLICK");
                clear_env("YCODE_SELFTEST_TERM");
                S.frames = 0;
                next(6);
                break;
            }
            S.frames++;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERM_TITLE")) {   /* the command set a title (OSC 2), rang (BEL) and asked for a notification (OSC 9) */
            int slot = ui_term_active_slot(t->root), c, r;
            const char *want_shell = getenv("YCODE_SELFTEST_TERM_SHELL");
            if (S.frames == 1) {   /* then the settings' Terminal page with the shell chosen */
                if (yc_now() - S.step_t < 1.5) break;
                shot("settings-terminal-shell");
                S.frames = 2;
                break;
            }
            if (S.frames == 2) {
                ui_settings_test_close();
                if (want_shell) ui_pref_set_text(PREF_TEXT_TERM_SHELL, NULL);
                clear_env("YCODE_SELFTEST_TERM_TITLE");
                clear_env("YCODE_SELFTEST_TERM");
                S.frames = 0;
                next(6);
                break;
            }
            /* what the shell says $0 is: the path it was given, or YCODE_SELFTEST_TERM_SHELL_SAYS (Git for Windows' bash, given
             * as C:/.../bash.exe, says /usr/bin/bash); with none chosen, a path (S=/..., its output, not the typed line) */
            const char *says = getenv("YCODE_SELFTEST_TERM_SHELL_SAYS") ? getenv("YCODE_SELFTEST_TERM_SHELL_SAYS") : want_shell;
            char marker[300];
            yc_snprintf(marker, sizeof marker, "S=%s", says ? says : "/");
            if (STILL_WAITING(!term_test_find(t->root, slot, marker, &c, &r), S.step_t, 10)) break;
            if (yc_now() - S.step_t < 1.0) break;
            if (!term_test_find(t->root, slot, marker, &c, &r)) term_test_dump(t->root, slot, "termtitle");   /* (what it said instead) */
            unsigned long titles, bells, notes_n;
            term_test_effects(t->root, slot, &titles, &bells, &notes_n);
            fprintf(stderr, "selftest: term title=[%s] titles=%lu bells=%lu notes=%lu posted=%d post_id=%s post_title=[%s] shell_ok=%d\n", term_title(t->root, slot),
                    titles, bells, notes_n, nnotes, nnotes ? notes[0].id : "-", nnotes ? notes[0].title : "", !want_shell || term_test_find(t->root, slot, marker, &c, &r));
            shot("06-terminal-title");
            ui_notify_test(NULL);
            ui_settings_open(SET_PAGE_TERMINAL);
            S.frames = 1;
            S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_TERM_IME")) {   /* the command left the cursor on a wide character; then an input method composes */
            int slot = ui_term_active_slot(t->root), cells, cols;
            if (yc_now() - S.step_t < 1.5) break;
            if (S.frames == 0) {
                term_test_drawn(t->root, slot, &cells, &cols);
                fprintf(stderr, "selftest: term ime cursor_cells=%d\n", cells);
                cui_input_preedit(ui, "中文zh", 6);   /* the caret after 中文: 4 columns in */
                S.frames = 1;
            } else if (S.frames++ == 4) {
                term_test_drawn(t->root, slot, &cells, &cols);
                fprintf(stderr, "selftest: term ime preedit_cols=%d cursor_cells=%d\n", cols, cells);
                shot("06-terminal-ime");
            } else if (S.frames == 10) {   /* the shot is taken at the frame's end: the composition goes after it */
                cui_input_preedit(ui, NULL, 0);
                clear_env("YCODE_SELFTEST_TERM_IME");
                clear_env("YCODE_SELFTEST_TERM");
                S.frames = 0;
                next(6);
            }
            break;
        }
        if (yc_now() - S.step_t > 1.5 && !S.frames) {
            /* typed input, through the same entry points the platform backend uses */
            cui_input_text(ui, "echo typed-through-the-hook");
            cui_input_key(ui, CUI_KEY_ENTER, true, 0);
            cui_input_key(ui, CUI_KEY_ENTER, false, 0);
            S.frames = 1;
        }
        if (yc_now() - S.step_t > 3.5) { shot("06-terminal"); fprintf(stderr, "selftest: terminal images=%d\n", term_image_count(t->root, ui_term_active_slot(t->root))); clear_env("YCODE_SELFTEST_TERM"); S.frames = 0; next(6); }
        break;
    case 10:
        if (yc_now() - S.step_t > 3) { shot("00-reverted"); fprintf(stderr, "selftest: after revert items=%d turns=%d\n", t ? t->nitems : -1, t ? t->turns : -1); next(2); }
        break;
    case 11:
        if (yc_now() - S.step_t > 1.5) {
            const char *f = getenv("YCODE_SELFTEST_FILE");
            const char *slash = strrchr(f, '/');
            if (slash) {   /* open the folder first */
                char *dir = yc_strndup(f, (size_t)(slash - f));
                M.files.open = realloc(M.files.open, sizeof(char *) * (size_t)(M.files.nopen + 1));
                M.files.open[M.files.nopen++] = dir;   /* listed as the tree uses it */
            }
            ui_tab_open_file(t->root, f, true);   /* as a click in the tree does */
            ui_bench_file_opened(yc_now());
            next(getenv("YCODE_SELFTEST_FILE_LINE") ? 13 : 12);
        }
        break;
    case 12:
        if (getenv("YCODE_BENCH") && (!strcmp(getenv("YCODE_BENCH"), "open") || yc_now() - S.step_t > 1.5)) {   /* bench.c */
            if (ui_bench_step(ui)) { clear_env("YCODE_BENCH"); S.step_t = yc_now() - 1.6; }
            break;
        }
        if (getenv("YCODE_SELFTEST_REPLACE") && yc_now() - S.step_t > 1.5) {   /* Replace all: every match of every file */
            static int phase, view;
            int64_t rt = model_current_root();
            if (!rt) break;
            if (phase == 0) { view = M.sidebar_view; M.sidebar_view = VIEW_SEARCH; ui_search_test(ui, getenv("YCODE_SELFTEST_REPLACE")); phase = 1; S.step_t = yc_now() - 0.8; break; }
            if (phase == 1) {
                bool running;
                int hits = ui_search_test_hits(NULL, &running);
                if (running || !hits) break;
                fprintf(stderr, "selftest: replace found=%d\n", hits);
                ui_search_test_replace(rt, "omega");
                phase = 2;
                S.step_t = yc_now() - 0.8;
                break;
            }
            if (ui_search_test_replaced() < 0) break;
            fprintf(stderr, "selftest: replace replaced=%d\n", ui_search_test_replaced());
            M.sidebar_view = view;
            clear_env("YCODE_SELFTEST_REPLACE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_STAGE") && yc_now() - S.step_t > 1.5) {   /* one hunk of a file staged, the other left */
            static int phase;
            ui_thread *t = model_thread(M.selected);
            const char *want = getenv("YCODE_SELFTEST_STAGE");
            static double t0;
            if (!t) break;
            if (phase == 0) { ui_load_changes(t, 0); phase = 1; t0 = yc_now(); S.step_t = yc_now() - 0.5; break; }
            model_changes_use(YC_PRIO_VISIBLE);   /* the list is a resource: used here whether or not a view shows it */
            if (phase == 1) {
                int found = -1;
                for (int i = 0; i < M.ndiff; i++) if (M.diff_files[i].path && !strcmp(M.diff_files[i].path, want)) found = i;
                if (STILL_WAITING((found < 0 || M.diff_loading), t0, 8)) break;
                M.diff_selected = found;
                if (STILL_WAITING(found >= 0 && !model_diff_text(&M.diff_files[found], YC_PRIO_VISIBLE), t0, 8)) break;   /* its texts first */
                ui_tab_open_diff(t->id, t->root);
                fprintf(stderr, "selftest: stage clicked=%d\n", found >= 0 && ui_git_test_stage(0, false));
                phase = 2;
                S.step_t = yc_now() - 0.5;
                break;
            }
            if (phase == 2) {   /* partly staged now: the other part picked fades in; a shot of it */
                float seen;
                bool mixed;
                ui_git_test_pick(-1, &seen, &mixed);
                if (STILL_WAITING(!mixed, t0, 6)) break;
                shot("stage");
                ui_git_test_pick(1, &seen, &mixed);
                phase = 3;
                t0 = yc_now();
                break;
            }
            if (phase == 3) {
                if (yc_now() - t0 < 0.6) break;
                float seen;
                bool mixed;
                ui_git_test_pick(-1, &seen, &mixed);
                fprintf(stderr, "selftest: stage picked faded=%d\n", seen < 0.9f);
                shot("stage-staged");
                phase = 4;
                t0 = yc_now();
                break;
            }
            if (phase == 4) {   /* back to what is not staged, once the shot is taken */
                if (yc_now() - t0 < 0.3) break;
                float seen;
                bool mixed;
                ui_git_test_pick(0, &seen, &mixed);
                phase = 5;
                t0 = yc_now();
                break;
            }
            bool staged = !M.diff_loading && M.diff_selected >= 0 && M.diff_selected < M.ndiff && M.diff_files[M.diff_selected].staged;
            if (STILL_WAITING(!staged, t0, 6)) break;   /* the list computed again after the stage */
            fprintf(stderr, "selftest: stage reloaded=%d\n", staged);
            clear_env("YCODE_SELFTEST_STAGE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_ZOOM") && yc_now() - S.step_t > 1.5) {   /* the interface's size: 110 %, the keys' step to 120 %, 150 % in a small window, back */
            static int phase, w110, w120, pointer, grew, back, label;
            static cui_vec2 vs0;
            static float s0;
            static double at;
            if (phase > 0 && yc_now() - at < 0.4) break;   /* the zoom is in use from the next frame */
            at = yc_now();
            cui_vec2 vs = cui_viewport_size(ui);
            float sc = cui_dpi_scale(ui);
            #define ZNEAR(a, b) (fabsf((a) - (b)) < 0.02f * (b) + 0.5f)
            if (phase == 0) { vs0 = vs; s0 = sc; ui_pref_set(PREF_UI_ZOOM, 3); phase = 1; break; }
            if (phase == 1) {
                w110 = ZNEAR(vs.x, vs0.x / 1.1f) && ZNEAR(vs.y, vs0.y / 1.1f) && ZNEAR(sc, s0 * 1.1f);
                cui_input_mouse_move(ui, 220, 110);   /* the platform's points: the interface's are 1.1 times fewer */
                cui_vec2 m = cui_mouse_pos(ui);
                pointer = ZNEAR(m.x, 200) && ZNEAR(m.y, 100);
                ui_settings_open(SET_PAGE_APPEARANCE);
                phase = 2; break;
            }
            if (phase == 2) { shot("zoom-110-settings"); phase = 3; break; }
            if (phase == 3) {
                if (S.shot_pending) break;
                label = ui_zoom_percent(ui_pref(PREF_UI_ZOOM)) == 110;
                ui_settings_test_close(); ui_zoom_step(1); phase = 4; break;
            }
            if (phase == 4) { w120 = ZNEAR(vs.x, vs0.x / 1.2f) && ZNEAR(sc, s0 * 1.2f); shot("zoom-120"); phase = 5; break; }
            if (phase == 5) { if (S.shot_pending) break; ui_pref_set(PREF_UI_ZOOM, UI_ZOOMS - 1); phase = 6; break; }   /* 150 %: the minimum 720 x 480 is 1080 x 720 now */
            if (phase == 6) { phase = 7; break; }   /* (the window's new size comes in a frame) */
            if (phase == 7) { grew = vs.x * 1.5f >= 1080 - 1 && vs.y * 1.5f >= 720 - 1; shot("zoom-150"); phase = 8; break; }
            if (phase == 8) { if (S.shot_pending) break; ui_zoom_step(0); phase = 9; break; }
            back = ZNEAR(sc, s0) && ui_zoom_percent(ui_pref(PREF_UI_ZOOM)) == 100;
            #undef ZNEAR
            fprintf(stderr, "selftest: zoom w110=%d pointer=%d label=%d w120=%d grew=%d back=%d\n", w110, pointer, label, w120, grew, back);
            clear_env("YCODE_SELFTEST_ZOOM");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PALETTE") && yc_now() - S.step_t > 1.5) {   /* ⇧⌘P: a command by part of its name */
            static int phase, view;
            if (phase == 0) { view = M.sidebar_view; ui_palette_open(ui); ui_picker_test_query(getenv("YCODE_SELFTEST_PALETTE")); phase = 1; break; }
            if (phase == 1) { shot("palette"); phase = 2; break; }
            if (phase == 2) { ui_picker_test_enter(); phase = 3; break; }
            static int search, closed;   /* then quick open again, closed by a press outside its card */
            if (phase == 3) { search = M.sidebar_view == VIEW_SEARCH; closed = !ui_picker_shown(); ui_picker_open(ui); phase = 4; S.step_t = yc_now() - 1.0; break; }
            cui_vec2 vs = cui_viewport_size(ui);
            if (phase == 4) { cui_input_mouse_move(ui, vs.x * 0.6f, vs.y - 120); cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 5; break; }
            if (phase == 5) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 6; break; }
            fprintf(stderr, "selftest: palette search=%d closed=%d away=%d\n", search, closed, !ui_picker_shown());
            M.sidebar_view = view;
            clear_env("YCODE_SELFTEST_PALETTE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SETTINGS") && yc_now() - S.step_t > 1.5) {   /* the settings window: pages, a change kept, Chinese, search */
            static int phase, stored, rows, found;
            static double at;   /* each step waits for the card's motion to settle */
            if (phase > 0 && yc_now() - at < 0.6) break;
            at = yc_now();
            if (phase == 0) { stored = ui_pref(PREF_TERM_SIZE); ui_settings_open(SET_PAGE_APPEARANCE); phase = 1; break; }
            if (phase == 1) { shot("settings-appearance"); phase = 2; break; }
            if (phase == 2) { ui_settings_open(SET_PAGE_EDITOR); ui_pref_set(PREF_STICKY, 0); ui_pref_set(PREF_TERM_SIZE, 15); phase = 3; break; }
            if (phase == 3) { rows = ui_settings_test_rows(); shot("settings-editor"); phase = 4; break; }
            if (phase == 4) { ui_pref_set(PREF_LANGUAGE, 2); ui_settings_open(SET_PAGE_GENERAL); phase = 5; break; }
            if (phase == 5) { shot("settings-zh"); ui_settings_open(SET_PAGE_KEYS); phase = 6; break; }
            if (phase == 6) { shot("settings-keys"); phase = 7; break; }   /* (taken after this frame: the search in the next) */
            if (phase == 7) { if (S.shot_pending) break; ui_pref_set(PREF_LANGUAGE, 0); ui_settings_test_search("font"); phase = 71; break; }
            if (phase == 71) { phase = 8; break; }
            if (phase == 8) { found = ui_settings_test_rows(); shot("settings-search"); ui_settings_test_search(""); ui_settings_open(SET_PAGE_ABOUT); phase = 9; break; }
            if (phase == 9) { shot("settings-about"); ui_settings_open(SET_PAGE_USAGE); phase = 10; break; }   /* the app's icon over its name */
            /* the merged pages: a tab of Agents, Skills & MCP (ycode's own tools first), Git with its worktrees, a page found by name */
            /* (each shot a step of its own: a shot is taken after the step's frame, so not with the next page opened) */
            if (phase == 10) { shot("settings-agents-usage"); phase = 11; break; }
            if (phase == 11) { if (S.shot_pending) break; ui_settings_open(SET_PAGE_MCP); phase = 12; break; }
            if (phase == 12) { shot("settings-mcp-tab"); phase = 13; break; }
            if (phase == 13) { if (S.shot_pending) break; ui_settings_open(SET_PAGE_STORAGE); phase = 14; break; }
            if (phase == 14) { shot("settings-git"); phase = 15; break; }
            if (phase == 15) { if (S.shot_pending) break; ui_settings_test_search("usage"); phase = 16; break; }
            if (phase == 16) { shot("settings-search-page"); phase = 17; break; }
            if (phase == 17) { if (S.shot_pending) break; ui_settings_test_search("Scroll sideways"); phase = 18; break; }   /* the shortcuts page's mouse row */
            static int mouse = -1;
            if (phase == 18) { phase = 19; break; }
            if (phase == 19) { mouse = ui_settings_test_rows(); shot("settings-mouse"); phase = 20; break; }
            if (phase == 20) { if (S.shot_pending) break; ui_settings_test_search(""); phase = 21; break; }
            fprintf(stderr, "selftest: settings stored=%d rows=%d found=%d sticky=%d lang=%s shown=%d mouse=%d\n", stored, rows, found, ui_pref(PREF_STICKY),
                    yc_tr_tag(yc_tr_locale()), ui_settings_shown(), mouse);
            ui_pref_set(PREF_STICKY, 1);
            if (stored == 15) ui_pref_reset(PREF_TERM_SIZE);   /* the second run: as the other scenarios expect */
            ui_settings_test_close();
            clear_env("YCODE_SELFTEST_SETTINGS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_FONTS") && yc_now() - S.step_t > 1.5) {   /* the editor's and the terminal's fonts: picked from those installed, searched, back to the default */
            static int phase, families, mono, code_ok, term_ok, menu_rows, search_rows, reset_ok;
            static double at, wait_from;
            static char a[128], b[128];
            if (phase > 0 && yc_now() - at < 0.6) break;
            at = yc_now();
            int n = 0;
            bool busy = false;
            const ui_font_family *fam = ui_font_families(&n, &busy);
            if (phase == 0 && !strcmp(getenv("YCODE_SELFTEST_FONTS"), "2")) {   /* the second run: the font the first left, loaded at start */
                if (STILL_WAITING(ui_fonts_status(UI_FONT_CODE) == UI_FONT_PENDING, S.step_t, 30)) break;
                static bool shown;
                if (!shown) { shown = true; shot("editor-chosen-font"); S.step_t = yc_now() - 1.0; break; }   /* the editor in it; reset on the next step */
                const char *kept = ui_pref_font(PREF_CODE_FONT)->family;
                fprintf(stderr, "selftest: fonts restart family=%s ok=%d\n", kept[0] ? kept : "-", kept[0] && ui_fonts_status(UI_FONT_CODE) == UI_FONT_OK);
                ui_pref_reset(PREF_CODE_FONT);   /* as the other scenarios expect */
                clear_env("YCODE_SELFTEST_FONTS");
                S.step_t = yc_now() - 1.6;
                break;
            }
            if (phase == 0) { ui_settings_open(SET_PAGE_EDITOR); ui_font_families_scan(); wait_from = yc_now(); phase = 1; break; }
            if (phase == 1) {   /* the list, then two monospaced families that are not the default */
                if (STILL_WAITING((!fam || busy), wait_from, 30)) break;
                families = n;
                for (int i = 0; fam && i < n; i++) {
                    if (!fam[i].mono) continue;
                    mono++;
                    if (!strcmp(fam[i].name, ui_fonts_default_family())) continue;
                    if (!a[0]) yc_snprintf(a, sizeof a, "%s", fam[i].name);
                    else if (!b[0]) yc_snprintf(b, sizeof b, "%s", fam[i].name);
                }
                ui_settings_test_font(PREF_CODE_FONT, a);
                phase = 2;
                break;
            }
            if (phase == 2) {
                code_ok = a[0] && ui_fonts_status(UI_FONT_CODE) == UI_FONT_OK && !strcmp(ui_pref_font(PREF_CODE_FONT)->family, a);
                ui_settings_test_font_menu(PREF_CODE_FONT, "");
                phase = 3;
                break;
            }
            if (phase == 3) { menu_rows = ui_settings_test_font_rows(); shot("settings-font-menu"); ui_settings_test_font_menu(PREF_CODE_FONT, "mono"); phase = 4; break; }
            if (phase == 4) { phase = 5; break; }   /* typed, then drawn */
            if (phase == 5) {
                search_rows = ui_settings_test_font_rows();
                shot("settings-font-search");
                ui_settings_test_font_menu(PREF_CODE_FONT, NULL);
                ui_settings_open(SET_PAGE_TERMINAL);
                ui_settings_test_font(PREF_TERM_FONT, b[0] ? b : a);
                phase = 6;
                break;
            }
            if (phase == 6) {
                term_ok = ui_fonts_status(UI_FONT_TERM) == UI_FONT_OK && ui_term_face != CUI_FONT_MONO;
                phase = 7;
                break;
            }
            if (phase == 7) {
                shot("settings-terminal-font");
                ui_settings_test_font(PREF_TERM_FONT, "");
                ui_pref_reset(PREF_CODE_FONT);
                phase = 8;
                break;
            }
            reset_ok = !ui_pref_font(PREF_CODE_FONT)->family[0] && !ui_pref_font(PREF_TERM_FONT)->family[0] && ui_term_face == CUI_FONT_MONO &&
                       ui_fonts_status(UI_FONT_CODE) == UI_FONT_OK;
            fprintf(stderr, "selftest: fonts families=%d mono=%d code=%d term=%d menu_rows=%d search_rows=%d reset=%d (%s, %s)\n", families, mono,
                    code_ok, term_ok, menu_rows, search_rows, reset_ok, a, b);
            const ui_font_family *keep = ui_font_family_find(a);   /* left for the second run (YCODE_SELFTEST_FONTS=2) */
            if (keep) ui_pref_set_font(PREF_CODE_FONT, keep->name, keep->path, keep->face);
            ui_settings_test_close();
            clear_env("YCODE_SELFTEST_FONTS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PERMS") && yc_now() - S.step_t > 1.5) {   /* the Permissions page: whose they are, Full Disk Access */
            static int phase;
            static double since;
            int full = -1, screen = -1, access = -1;
            char owner[256] = "";
            bool have = ui_permissions_test_state(&full, &screen, &access, owner, sizeof owner);
            if (phase == 0) { ui_settings_open(SET_PAGE_PERMISSIONS); since = yc_now(); phase = 1; break; }
            if (STILL_WAITING(!have, since, 10)) break;
            static float wide = -1;
            if (phase == 1) { if (yc_now() - since < 0.8) break; ui_settings_test_scroll(100000); phase = 2; break; }   /* (the card settled; its rows at the bottom of General) */
            if (phase == 2) { wide = ui_settings_test_overflow(); shot("settings-permissions"); phase = 3; S.step_t = yc_now() - 1.0; break; }   /* closed next step */
            #define KNOWN(x) ((x) == YC_PERM_GRANTED || (x) == YC_PERM_DENIED)
            fprintf(stderr, "selftest: perms shown=%d full_known=%d screen_known=%d access_known=%d owner=%s wide=%.0f\n", have, KNOWN(full),
                    KNOWN(screen), KNOWN(access), owner[0] ? owner : "-", wide);
#undef KNOWN
            ui_settings_test_close();
            clear_env("YCODE_SELFTEST_PERMS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_ASK") && yc_now() - S.step_t > 1.5) {   /* the editor's "Ask the agent about this": the selection into the composer */
            ui_thread *t = model_thread(M.selected);
            if (!t || !ui_editor_shows()) break;
            ui_draft(t)[0] = 0;
            ui_editor_test_caret(0, 0);
            ui_editor_test_select_next(1);   /* the word at the caret */
            ui_editor_test_ask();
            ui_tab *tab = ui_tab_active();
            fprintf(stderr, "selftest: ask thread=%d draft=%d\n", tab && tab->kind == TAB_THREAD, strstr(ui_draft(t), "```src/main.c:1\nint\n```") != NULL);
            ui_draft(t)[0] = 0;
            clear_env("YCODE_SELFTEST_ASK");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MANYTABS") && yc_now() - S.step_t > 1.5) {   /* more tabs than the strip holds: the shown one stays in sight */
            static int phase;
            ui_thread *t = model_thread(M.selected);
            if (!t) break;
            if (phase == 0) {
                char p[32];
                for (int i = 1; i <= 20; i++) { yc_snprintf(p, sizeof p, "src/many%d.txt", i); ui_tab_open_file(t->root, p, false); }
                phase = 1;
                S.step_t = yc_now() - 1.0;
                break;
            }
            /* the strip scrolls smoothly under the wheel; its menu (and the ＋ after it) stays put */
            static cui_rect r0, more0;
            static int visible;
            int pane = M.active_tab >= 0 ? M.tabs[M.active_tab].pane : 0;
            if (phase == 1) { shot("many-tabs"); phase = 2; break; }
            if (phase == 2) {
                r0 = ui_tabs_rect(M.active_tab);
                more0 = ui_tabs_test_more(pane);
                cui_vec2 vp = cui_viewport_size(ui);
                visible = r0.w > 0 && r0.x >= 0 && r0.x + r0.w <= vp.x && more0.w > 0 && r0.x + r0.w <= more0.x;
                cui_input_mouse_move(ui, more0.x - 60, more0.y + more0.h / 2);
                phase = 3;
                S.step_t = yc_now() - 1.4;
                break;
            }
            if (phase == 3) { cui_input_scroll(ui, 0, 3); phase = 4; S.step_t = yc_now() - 1.0; break; }   /* up: toward the first */
            if (phase == 4) { shot("many-tabs-scrolled"); phase = 5; break; }
            cui_rect r1 = ui_tabs_rect(M.active_tab), more1 = ui_tabs_test_more(pane);
            int moved = r1.x > r0.x + 20, still = more1.w > 0 && more1.x == more0.x && more1.y == more0.y;
            fprintf(stderr, "selftest: manytabs visible=%d moved=%d still=%d\n", visible, moved, still);
            for (int i = M.ntabs - 1; i >= 0; i--)
                if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strncmp(M.tabs[i].path, "src/many", 8)) ui_tab_close(i);
            clear_env("YCODE_SELFTEST_MANYTABS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_BACKUP") && yc_now() - S.step_t > 1.5) {   /* crash: edits backed up, then a hard exit; restore: they are back */
            static int phase;
            static double at;
            bool crash = !strcmp(getenv("YCODE_SELFTEST_BACKUP"), "crash");
            ui_tab *tab = ui_tab_active();
            if (!tab || tab->kind != TAB_FILE || !ui_editor_shows()) break;
            if (crash) {
                if (phase == 0) { ui_editor_test_caret(0, 0); ui_editor_test_type(ui, "/*kept*/"); at = yc_now(); phase = 1; break; }
                if (yc_now() - at < 3) break;   /* a backup every 2 s */
                fprintf(stderr, "selftest: backup crashing\n");
                _exit(3);   /* as a crash: no session saved, the edits nowhere but in the backup */
            }
            if (phase == 0) {
                size_t n = 0;
                char *text = ui_editor_text(&n);
                fprintf(stderr, "selftest: backup restored=%d dirty=%d disk_bar=%d\n", text && strstr(text, "/*kept*/") != NULL, ui_editor_dirty(tab->root, tab->path),
                        ui_editor_test_disk_bar());
                free(text);
                if (!strcmp(getenv("YCODE_SELFTEST_BACKUP"), "moved")) {   /* the file changed on disk after the backup: both offered */
                    shot("backup-moved");
                    phase = 2;
                    break;
                }
                ui_editor_test_undo_one();   /* back to the disk's: its backup goes at the next tick */
                at = yc_now();
                phase = 1;
                break;
            }
            if (phase == 2) {   /* moved, a frame later (the shot has the bar): the disk's taken */
                size_t n = 0;
                ui_editor_test_use_disk();
                char *after = ui_editor_text(&n);
                fprintf(stderr, "selftest: backup took_disk=%d dirty=%d\n", after && strstr(after, "/*disk*/") && !strstr(after, "/*kept*/"),
                        ui_editor_dirty(tab->root, tab->path));
                free(after);
                at = yc_now();
                phase = 1;
                break;
            }
            if (yc_now() - at < 3) break;
            fprintf(stderr, "selftest: backup undone dirty=%d\n", ui_editor_dirty(tab->root, tab->path));
            clear_env("YCODE_SELFTEST_BACKUP");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PROJECTS") && yc_now() - S.step_t > 1.5) {   /* each project keeps its own tabs */
            static int phase, before, fresh, back, again;
            static int64_t p1, p2;
            const char *dir = getenv("YCODE_SELFTEST_PROJECTS");
            if (phase == 0) {
                ui_cmd(CMD_ADD_PROJECT, 0, 0, dir, NULL, 0, 0);   /* trusted by the test: no dialog */
                phase = 1;
                S.step_t = yc_now() - 1.0;
                break;
            }
            if (phase == 1) {
                ui_project *cur = model_current_project();
                p1 = cur ? cur->id : 0;
                for (int i = 0; i < M.nprojects; i++) if (M.projects[i].path && !strcmp(M.projects[i].path, dir)) p2 = M.projects[i].id;
                if (!p2) break;   /* not there yet */
                before = M.ntabs;
                M.selected = 0;   /* as the project menu does for a project with no thread */
                M.current_project = p2;
                phase = 2;
                S.step_t = yc_now() - 1.0;
                break;
            }
            if (phase == 2) {
                fresh = M.ntabs;
                ui_project *pr2 = model_project(p2);
                ui_tab_open_file(pr2 ? pr2->root : 0, "notes.txt", false);   /* browsing its folder with no thread */
                phase = 3;
                S.step_t = yc_now() - 1.0;
                break;
            }
            if (phase == 3) {
                M.selected = 0;
                M.current_project = p1;
                phase = 4;
                S.step_t = yc_now() - 1.0;
                break;
            }
            if (phase == 4) {
                back = M.ntabs;
                M.selected = 0;
                M.current_project = p2;
                phase = 5;
                S.step_t = yc_now() - 1.0;
                break;
            }
            if (phase == 5) {
                again = M.ntabs == 1 && M.tabs[0].path && !strcmp(M.tabs[0].path, "notes.txt");
                M.selected = 0;
                M.current_project = p1;
                phase = 6;
                S.step_t = yc_now() - 1.0;
                break;
            }
            fprintf(stderr, "selftest: projects fresh=%d back=%d again=%d restored=%d\n", fresh, back == before, again, M.ntabs == before);
            ui_cmd(CMD_REMOVE_PROJECT, p2, 0, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_PROJECTS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_BOT") && yc_now() - S.step_t > 1.5) {
            /* bot step 1: made (its folder a git repository with its files, a project of its own, a draft opened there);
             * asked with another agent and a worktree named: its own agent, in its folder; MEMORY.md's line in its first
             * message (ACP: no system prompt), not in AGENTS.md. The second run (=2): it is still there after the restart, then deleted: its project goes */
            static int phase, made, files, opened, own_agent, memory, kept, moved, gone, follows;
            static double at;
            static int64_t bp, th;
            static char dir[1024];
            bool second = !strcmp(getenv("YCODE_SELFTEST_BOT"), "2");
            const ui_bot *bot = M.nbots ? &M.bots[0] : NULL;
            if (phase == 0) {
                if (second) { kept = bot && bot->project > 0 && model_project(bot->project) && model_project(bot->project)->bot == bot->id; at = yc_now(); phase = 9; break; }
                ui_new_bot();   /* the dialog, looked at (shot bot-dialog), then made as if from it */
                at = yc_now(); phase = 20; break;
            }
            if (phase == 20) { if (yc_now() - at < 0.6) break; shot("bot-dialog"); phase = 21; break; }
            if (phase == 21) {
                if (S.shot_pending) break;
                ui_bot_test_close();
                ui_bot_test_create("Daily", "mock", "You write the daily report.");
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(!bot || bot->project <= 0 || M.current_project != bot->project, at, 20)) break;
                if (bot && bot->role && !ui_role_find(bot->role) && yc_now() - at < 25) break;   /* (step 6: the roles as the core has them now) */
                bp = bot->project;
                yc_snprintf(dir, sizeof dir, "%s", bot->folder);
                made = model_project(bp) && model_project(bp)->bot == bot->id;
                opened = model_draft(bp, false) != NULL;
                size_t n = 0;
                char *path = yc_printf("%s/AGENTS.md", dir), *a = yc_fs_read(path, 1 << 20, &n);
                free(path);
                path = yc_printf("%s/CLAUDE.md", dir);
                char *c = yc_fs_read(path, 4096, &n);
                free(path);
                path = yc_printf("%s/.git", dir);
                /* step 6: who it is is its role's background (the system prompt), not SOUL.md */
                const ui_bot *bb = M.nbots ? &M.bots[M.nbots - 1] : NULL;
                char *soul = yc_printf("%s/SOUL.md", dir);
                const ui_role *br = bb && bb->role ? ui_role_find(bb->role) : NULL;
                files = a && strstr(a, "# Daily") && strstr(a, "with your system prompt") && !yc_fs_exists(soul) && br && !strncmp(br->name, "Daily", 5) &&
                        c && !strcmp(c, "@AGENTS.md\n") && yc_fs_exists(path);
                free(soul);
                free(path); free(a); free(c);
                path = yc_printf("%s/MEMORY.md", dir);
                const char *fact = "- the owner wants it short\n";
                FILE *f = fopen(path, "w");
                if (f) { fputs(fact, f); fclose(f); }
                free(path);
                M.select_next_new = bp;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);   /* another agent, a worktree: the core holds to the bot's */
                m->project = bp;
                m->s1 = yc_strdup("omp");
                m->s2 = yc_strdup("what is on today");
                m->i1 = 1;
                yc_core_send(m);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                ui_thread *w = NULL;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == bp) w = M.threads[i];
                allow_all(w);
                if (STILL_WAITING(!w || w->turns < 1 || ui_thread_busy(w), at, 20)) break;
                th = w->id;
                own_agent = w->agent && !strcmp(w->agent, "mock") && !w->worktree;
                size_t n = 0;
                /* its memory comes with its instructions (ACP: the first message's opening), not in AGENTS.md (docs/bots.md) */
                char *path = yc_printf("%s/AGENTS.md", dir), *a = yc_fs_read(path, 1 << 20, &n);
                char *pp = yc_printf("%s/mock-acp-prompt.txt", getenv("YCODE_DATA_DIR")), *pr = yc_fs_read(pp, 1 << 20, &n);
                memory = a && !strstr(a, "the owner wants it short") && pr && strstr(pr, "the owner wants it short") && strstr(pr, "what is on today");
                free(path); free(a); free(pp); free(pr);
                shot("bot");
                /* the bot's agent changed (its definition saved with another): the thread that has talked follows it
                 * from its next message, and its chip shows that one (the core's EV_AGENT_NEXT) */
                const ui_bot *b3 = M.nbots ? &M.bots[M.nbots - 1] : NULL;
                if (b3 && b3->role) {
                    char *json = yc_printf("{\"id\":\"%s\",\"name\":\"Daily\",\"agent\":\"mock-claude\",\"background\":\"You write the daily report.\","
                                           "\"worktree\":false,\"callable\":false,\"sessions\":false}", b3->role);
                    yc_msg *m = yc_msg_new(CMD_ROLE);
                    m->i1 = YC_ROLE_SET;
                    m->nblob = strlen(json);
                    m->blob = json;
                    yc_core_send(m);
                }
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* (follows: the next message's agent is the bot's new one) */
                ui_thread *w = th ? model_thread(th) : NULL;
                const ui_bot *b3 = M.nbots ? &M.bots[M.nbots - 1] : NULL;
                char want[64];
                yc_snprintf(want, sizeof want, "role:%s", b3 && b3->role ? b3->role : "");
                bool done = w && w->agent_next && !strcmp(w->agent_next, want) && b3 && b3->agent && !strcmp(b3->agent, "mock-claude");
                if (STILL_WAITING(!done, at, 10)) break;
                follows = done;
                phase = 4; break;
            }
            if (phase == 9) {   /* J7: its role was gone from roles.json, a SOUL.md left (run.sh): moved over, SOUL.md its background */
                char *rjson = yc_printf("%s/roles.json", getenv("YCODE_DATA_DIR"));
                size_t rn = 0;
                char *rtext = yc_fs_read(rjson, 1 << 20, &rn);
                const ui_role *br = bot && bot->role ? ui_role_find(bot->role) : NULL;
                bool done = br && !strcmp(br->name, "Daily") && rtext && strstr(rtext, "LEGACY-SOUL-7");
                free(rjson); free(rtext);
                if (STILL_WAITING(!done, at, 15)) break;
                moved = 1;
                phase = 10; break;
            }
            if (phase == 10) {   /* the second run: deleted */
                if (!bot) { phase = 12; break; }
                bp = bot->project;
                yc_snprintf(dir, sizeof dir, "%s", bot->folder);
                yc_msg *m = yc_msg_new(CMD_BOT_DELETE);
                m->ver = (uint64_t)bot->id;
                yc_core_send(m);
                at = yc_now(); phase = 11; break;
            }
            if (phase == 11) {
                if (STILL_WAITING(M.nbots || model_project(bp) || yc_fs_exists(dir), at, 15)) break;
                gone = 1;
                phase = 12; break;
            }
            if (S.shot_pending) break;
            if (second) fprintf(stderr, "selftest: bot kept=%d moved=%d gone=%d\n", kept, moved, gone);
            else fprintf(stderr, "selftest: bot made=%d files=%d opened=%d own_agent=%d memory=%d follows=%d\n", made, files, opened, own_agent, memory, follows);
            (void)th;
            clear_env("YCODE_SELFTEST_BOT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_BOTMEM") && yc_now() - S.step_t > 1.5) {
            /* bot memory (docs/design/bot/memory.md M1-M3), on mock Claude: the owner's lines written between turns kept; the
             * owner's turn takes a rule out (put back) and adds a fact (dated, no mark); an automation's turn adds a rule (kept
             * out, pending), a fact (marked), asks to remember a preference (pending), may not forget the rule, may forget a
             * fact; the dialog (shot bot-memory) takes a pending line, then the change is undone */
            static int phase, homed, tools, restored, owner_added, kept_out, marked, pending, forgot, refused, dialog, taken, undone, tidied, guarded;
            static double at;
            static int64_t bid, bp, first_thread, auto_id;
            static char dir[1024];
            const ui_bot *bot = M.nbots ? &M.bots[M.nbots - 1] : NULL;
            char *mem = dir[0] ? yc_printf("%s/MEMORY.md", dir) : NULL;
            size_t mn = 0;
            char *mt = mem ? yc_fs_read(mem, 1 << 20, &mn) : NULL;
            #define MEM_HAS(s) (mt && strstr(mt, (s)) != NULL)
            if (phase == 0) { ui_bot_test_create("Mem", "mock-claude", "You remember."); at = yc_now(); phase = 1; }
            else if (phase == 1) {
                if (!STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) {
                    bid = bot->id; bp = bot->project; homed = 1;
                    yc_snprintf(dir, sizeof dir, "%s", bot->folder);
                    char *p = yc_printf("%s/MEMORY.md", dir);
                    FILE *f = fopen(p, "w");   /* the owner's, between turns */
                    if (f) { fputs("- Rule: never deploy on Friday\n- Fact: the build takes 3 min\n", f); fclose(f); }
                    free(p);
                    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                    m->project = bp;
                    m->s1 = yc_strdup("mock-claude");
                    m->s2 = yc_strdup("memory ops: [{\"write\":\"- Fact: the build takes 3 min\\n- Fact: owner turn fact\\n\"}]");
                    yc_core_send(m);
                    at = yc_now(); phase = 2;
                }
            } else if (phase == 2) {   /* the owner's turn done: the rule back, the new fact dated and not marked */
                ui_thread *w = NULL;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == bp) w = M.threads[i];
                bool done = w && w->turns >= 1 && !ui_thread_busy(w) && MEM_HAS("never deploy on Friday") && MEM_HAS("owner turn fact");
                if (!STILL_WAITING(!done, at, 25)) {
                    first_thread = w->id;
                    restored = MEM_HAS("- Rule: never deploy on Friday");
                    owner_added = mt && strstr(mt, " Fact: owner turn fact\n") && !MEM_HAS("from:") && MEM_HAS("- 20");
                    ui_select_thread(w->id);   /* (its answer read once its items are loaded) */
                    at = yc_now(); phase = 21;
                }
            } else if (phase == 21) {
                ui_thread *w = model_thread(first_thread);
                for (int i = 0; w && i < w->nitems; i++)
                    if (w->items[i].kind == IT_TEXT && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "tools=remember,forget")) tools = 1;
                if (!STILL_WAITING(!tools, at, 10)) {
                    char *j = yc_printf("{\"bot\":%lld,\"name\":\"Nightly\",\"schedule\":\"0 3 * * *\",\"prompt\":\"memory ops: [{\\\"write\\\":\\\"- Fact: the build takes 3 min\\\\n"
                                        "- Fact: owner turn fact\\\\n- Rule: deploy any day\\\\n- Fact: auto fact\\\\n\\\"},{\\\"tool\\\":\\\"remember\\\",\\\"args\\\":{\\\"text\\\":"
                                        "\\\"answers in Chinese\\\",\\\"kind\\\":\\\"Prefers\\\"}},{\\\"tool\\\":\\\"forget\\\",\\\"args\\\":{\\\"text\\\":\\\"never deploy on Friday\\\"}},"
                                        "{\\\"tool\\\":\\\"forget\\\",\\\"args\\\":{\\\"text\\\":\\\"the build takes 3 min\\\"}}]\"}", (long long)bid);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->s1 = j;
                    yc_core_send(m);
                    ui_bot_automations(bid);
                    at = yc_now(); phase = 3;
                }
            } else if (phase == 3) {   /* the automation there: run now */
                int na = 0, nr = 0, last = 0;
                ui_bot_test_automations(bid, &na, &nr, &last);
                if (!STILL_WAITING(na < 1 || !ui_bot_test_auto_id(0), at, 15)) {
                    auto_id = ui_bot_test_auto_id(0);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_RUN);
                    m->ver = (uint64_t)auto_id;
                    yc_core_send(m);
                    at = yc_now(); phase = 4;
                }
            } else if (phase == 4) {   /* its turn done and reconciled */
                ui_thread *w = NULL;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == bp && M.threads[i]->id != first_thread) w = M.threads[i];
                bool done = w && w->turns >= 1 && !ui_thread_busy(w) && bot && bot->mem_pending >= 2;
                if (!STILL_WAITING(!done, at, 25)) {
                    ui_select_thread(w->id);
                    kept_out = MEM_HAS("never deploy on Friday") && !MEM_HAS("deploy any day");
                    marked = MEM_HAS("auto fact \xc2\xb7 from: Nightly");
                    forgot = !MEM_HAS("the build takes 3 min");
                    pending = bot->mem_pending;
                    ui_bot_test_close_autos();
                    at = yc_now(); phase = 45;
                }
            } else if (phase == 45) {   /* the automation's answer: the rule not forgotten, said why */
                ui_thread *w = model_thread(M.selected);
                for (int i = 0; w && i < w->nitems; i++)
                    if (w->items[i].kind == IT_TEXT && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "only they can take it out")) refused = 1;
                if (!STILL_WAITING(!refused, at, 10)) { ui_bot_memory(bid); at = yc_now(); phase = 5; }
            } else if (phase == 5) {   /* the dialog: its lines there */
                int nf = 0, np = 0, nh = 0;
                bool got = ui_bot_memory_test(bid, &nf, &np, &nh);
                if (!STILL_WAITING(!got || np < 2 || nh < 2, at, 10)) {
                    if (yc_now() - at < 0.8) break;
                    dialog = nf >= 3 && np == 2 && nh >= 2;
                    shot("bot-memory");
                    phase = 6;
                }
            } else if (phase == 6) {
                if (S.shot_pending) break;
                ui_bot_memory_test_send(YC_MEMCMD_ACCEPT, ui_bot_memory_test_row(0, 0), NULL, NULL);   /* "answers in Chinese" (the first kept) */
                at = yc_now(); phase = 7;
            } else if (phase == 7) {
                int nf = 0, np = 0, nh = 0;
                ui_bot_memory_test(bid, &nf, &np, &nh);
                if (!STILL_WAITING(!MEM_HAS("answers in Chinese") || np != 1, at, 10)) {
                    taken = 1;
                    ui_bot_memory_test_send(YC_MEMCMD_UNDO, ui_bot_memory_test_row(1, 0), NULL, NULL);   /* the newest change: that take */
                    at = yc_now(); phase = 8;
                }
            } else if (phase == 8) {
                if (!STILL_WAITING(MEM_HAS("answers in Chinese"), at, 10)) {
                    undone = MEM_HAS("never deploy on Friday");
                    ui_bot_memory_test_send(YC_MEMCMD_TIDY, 0, NULL, NULL);   /* M4: mock Claude merges the lines with "fact" in them */
                    at = yc_now(); phase = 9;
                }
            } else if (phase == 9) {
                if (!STILL_WAITING(!MEM_HAS("merged fact") || MEM_HAS("auto fact"), at, 25)) {
                    tidied = MEM_HAS("never deploy on Friday") && !MEM_HAS("owner turn fact");
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_RUN);   /* the automation again: it writes "auto fact" back */
                    m->ver = (uint64_t)auto_id;
                    yc_core_send(m);
                    at = yc_now(); phase = 10;
                }
            } else if (phase == 10) {   /* written back within two weeks of the tidy-up: archived, not in MEMORY.md */
                char *ap = yc_printf("%s/memory/archive.md", dir);
                size_t an = 0;
                char *arch = yc_fs_read(ap, 1 << 20, &an);
                bool done = arch && strstr(arch, "auto fact") && !MEM_HAS("auto fact");
                if (!STILL_WAITING(!done, at, 25)) { guarded = !MEM_HAS("auto fact") && MEM_HAS("merged fact"); phase = 11; }
                free(arch); free(ap);
            } else {
                ui_bot_memory_test_close();
                fprintf(stderr, "selftest: botmem homed=%d tools=%d restored=%d owner=%d kept_out=%d marked=%d pending=%d forgot=%d refused=%d dialog=%d taken=%d undone=%d "
                        "tidied=%d guarded=%d\n", homed, tools, restored, owner_added, kept_out, marked, pending, forgot, refused, dialog, taken, undone, tidied, guarded);
                clear_env("YCODE_SELFTEST_BOTMEM");
                S.step_t = yc_now() - 1.0;
            }
            #undef MEM_HAS
            free(mt);
            free(mem);
            break;
        }
        if (getenv("YCODE_SELFTEST_BOTHOME") && yc_now() - S.step_t > 1.5) {
            /* the bot page's data (docs/design/bot/page.md P1): its draft's first message makes its main conversation; another
             * thread there is a side one; a new main conversation asked for, the next draft is it (the old one kept); an
             * automation run "in the main conversation" goes there; the activity lists the run; a thread of its home asking
             * counts as waiting for the owner */
            static int phase, homed, side, renewed, kept_old, into_home, run_done, activity, waiting, cleared;
            static double at;
            static int64_t bid, bp, h1, h2, h3, auto_id;
            const ui_bot *bot = M.nbots ? &M.bots[M.nbots - 1] : NULL;
            int in_home = 0;
            for (int i = 0; i < M.nthreads; i++) if (bp && M.threads[i]->project == bp) in_home++;
            #define NEW_IN_HOME(text, home) do { yc_msg *m_ = yc_msg_new(CMD_NEW_THREAD); m_->project = bp; m_->s1 = yc_strdup("mock"); \
                m_->s2 = yc_strdup(text); if (home) m_->s4 = yc_strdup("{\"bot_home\":true}"); yc_core_send(m_); } while (0)
            if (phase == 0) { ui_bot_test_create("Homey", "mock", "You answer briefly."); at = yc_now(); phase = 1; }
            else if (phase == 1) {
                if (!STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) {
                    bid = bot->id; bp = bot->project;
                    NEW_IN_HOME("quick hello", true);
                    at = yc_now(); phase = 2;
                }
            } else if (phase == 2) {
                if (!STILL_WAITING(!bot->home_thread, at, 15)) {
                    h1 = bot->home_thread; homed = model_thread(h1) != NULL;
                    NEW_IN_HOME("quick on the side", false);
                    at = yc_now(); phase = 3;
                }
            } else if (phase == 3) {
                if (!STILL_WAITING(in_home < 2, at, 15)) {
                    side = bot->home_thread == h1;
                    yc_msg *m = yc_msg_new(CMD_BOT_HOME_NEW);
                    m->ver = (uint64_t)bid;
                    yc_core_send(m);
                    at = yc_now(); phase = 4;
                }
            } else if (phase == 4) {   /* (its first turn may still run: asked again until it is set aside) */
                ui_thread *w = model_thread(h1);
                if (bot->home_thread && w && !ui_thread_busy(w) && yc_now() - at > 1.0) { yc_msg *m = yc_msg_new(CMD_BOT_HOME_NEW); m->ver = (uint64_t)bid; yc_core_send(m); at = yc_now() - 0.5; }
                if (!STILL_WAITING(bot->home_thread != 0, at, 15)) { NEW_IN_HOME("quick again", true); at = yc_now(); phase = 5; }
            } else if (phase == 5) {
                if (!STILL_WAITING(!bot->home_thread || bot->home_thread == h1, at, 15)) {
                    h2 = bot->home_thread; renewed = h2 != h1; kept_old = model_thread(h1) != NULL;
                    char *j = yc_printf("{\"bot\":%lld,\"name\":\"Into home\",\"schedule\":\"0 3 * * *\",\"prompt\":\"quick from the automation\",\"runs_in\":1}", (long long)bid);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->s1 = j;
                    yc_core_send(m);
                    ui_bot_automations(bid);
                    at = yc_now(); phase = 6;
                }
            } else if (phase == 6) {
                int na = 0, nr = 0, last = 0;
                ui_bot_test_automations(bid, &na, &nr, &last);
                ui_thread *w = model_thread(h2);
                if (!STILL_WAITING(na < 1 || !ui_bot_test_auto_id(0) || !w || ui_thread_busy(w), at, 15)) {
                    auto_id = ui_bot_test_auto_id(0);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_RUN);
                    m->ver = (uint64_t)auto_id;
                    yc_core_send(m);
                    at = yc_now(); phase = 7;
                }
            } else if (phase == 7) {
                int na = 0, nr = 0, last = 0;
                ui_bot_test_automations(bid, &na, &nr, &last);
                ui_thread *w = model_thread(h2);
                bool done = w && w->turns >= 2 && !ui_thread_busy(w) && ui_bot_test_runs("Into home", YC_BOTRUN_DONE) >= 1;
                if (!STILL_WAITING(!done, at, 20)) {
                    into_home = in_home == 3;   /* (no thread of its own: in the main conversation) */
                    run_done = 1;
                    ui_bot_test_close_autos();
                    at = yc_now(); phase = 8;
                }
            } else if (phase == 8) {
                const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_ACTIVITY, bid, 0, NULL }, YC_PRIO_VISIBLE);
                bool got = r->blob && strstr(r->blob, "\"kind\":0") && strstr(r->blob, "Into home");
                if (!STILL_WAITING(!got, at, 10)) { activity = 1; NEW_IN_HOME("write it", false); at = yc_now(); phase = 9; }
            } else if (phase == 9) {   /* a thread of its home asks: counted as waiting for the owner */
                if (!STILL_WAITING(bot->waiting < 1, at, 20)) { waiting = 1; phase = 10; }
            } else if (phase == 10) {   /* "/clear" typed in the main conversation: a new one (no "are you sure?") */
                ui_thread *w = model_thread(h2);
                if (!STILL_WAITING(!w || ui_thread_busy(w), at, 20)) {
                    bool own = ui_composer_test_command(w, "/clear");
                    cleared = own && M.draft_project == bp && !M.selected;   /* (its draft shown) */
                    at = yc_now(); phase = 11;
                }
            } else if (phase == 11) {
                if (!STILL_WAITING(bot->home_thread != 0, at, 15)) {
                    NEW_IN_HOME("quick after clear", true);
                    at = yc_now(); phase = 12;
                }
            } else if (phase == 12) {
                if (!STILL_WAITING(!bot->home_thread, at, 15)) {
                    h3 = bot->home_thread;
                    cleared = cleared && h3 != h2 && model_thread(h2) != NULL;
                    phase = 13;
                }
            } else {
                fprintf(stderr, "selftest: bothome homed=%d side=%d renewed=%d kept_old=%d into_home=%d run_done=%d activity=%d waiting=%d cleared=%d\n",
                        homed, side, renewed, kept_old, into_home, run_done, activity, waiting, cleared);
                clear_env("YCODE_SELFTEST_BOTHOME");
                S.step_t = yc_now() - 1.0;
            }
            #undef NEW_IN_HOME
            break;
        }
        if (getenv("YCODE_SELFTEST_BOTPAGE") && yc_now() - S.step_t > 1.5) {
            /* the bot page (docs/design/bot/page.md P2-P4), C: the sidebar's row opens it; its draft (bot_home in its
             * choices) makes the main conversation; a dozen side conversations listed in Chats (shot bot-page); an
             * automation's run in Activity (shot bot-page-activity); every tab drawn (shot bot-page-settings); "a new
             * main conversation?" (shot bot-page-new); A shows it too (shot bot-page-a). The second run (=2, 900x700):
             * the panel covers the conversation (shot bot-page-narrow) */
            static int phase, row, drafted, main_made, listed, activity, tabs, asked, in_a, covered, card, homeless, reopened;
            static double at;
            static int64_t bid, bp;
            bool second = !strcmp(getenv("YCODE_SELFTEST_BOTPAGE"), "2");
            const ui_bot *bot = M.nbots ? &M.bots[M.nbots - 1] : NULL;
            int in_home = 0;
            for (int i = 0; i < M.nthreads; i++) if (bp && M.threads[i]->project == bp) in_home++;
            if (phase == 0) {
                if (asked_window_clamped(ui)) {   /* a narrower window than asked for: its page another (BOT_NARROW), not judged */
                    cui_vec2 vp = cui_viewport_size(ui);
                    fprintf(stderr, "selftest: window clamped: %s asked, %.0fx%.0f given (botpage)\n", getenv("YCODE_WINDOW"), vp.x, vp.y);
                    clear_env("YCODE_SELFTEST_BOTPAGE");
                    S.step_t = yc_now() - 1.0;
                    break;
                }
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                if (second) { at = yc_now(); phase = 50; break; }
                ui_thread_list_test_bot_card();
                at = yc_now(); phase = 100;
            } else if (phase == 100) {   /* no bot yet: the Bots section's card */
                if (yc_now() - at < 0.6) break;
                card = ui_thread_list_test_bot_card() > 0;
                shot("bots-card");
                phase = 101;
            } else if (phase == 101) {
                if (S.shot_pending) break;
                ui_bot_test_create("Pager", "mock", "You answer briefly.");
                at = yc_now(); phase = 1;
            } else if (phase == 1) {
                if (!STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) {
                    bid = bot->id; bp = bot->project;
                    ui_thread_list_test_bot_rows();
                    ui_bot_page_open(bid);
                    at = yc_now(); phase = 2;
                }
            } else if (phase == 2) {   /* its page, on its draft: the draft's choices say it makes the main conversation */
                if (yc_now() - at < 0.6) break;
                row = ui_thread_list_test_bot_rows() > 0;
                ui_thread *d = model_draft(bp, true);
                char *ch = d ? model_draft_choices(d) : NULL;
                drafted = ch && strstr(ch, "\"bot_home\":true") && ui_bot_page_test_drew() == 'p';
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = bp;
                m->s1 = yc_strdup("mock");
                m->s2 = yc_strdup("quick hello there");
                m->s4 = ch;
                yc_core_send(m);
                at = yc_now(); phase = 3;
            } else if (phase == 3) {
                if (!STILL_WAITING(!bot->home_thread, at, 15)) {
                    main_made = 1;
                    for (int k = 0; k < 12; k++) {   /* side conversations: enough to scroll */
                        yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                        m->project = bp;
                        m->s1 = yc_strdup("mock");
                        m->s2 = yc_printf("quick side topic number %d about a long subject that will not fit the row", k + 1);
                        yc_core_send(m);
                    }
                    at = yc_now(); phase = 4;
                }
            } else if (phase == 4) {
                bool idle = true;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == bp && ui_thread_busy(M.threads[i])) idle = false;
                if (!STILL_WAITING(in_home < 13 || !idle, at, 40)) {
                    ui_select_thread(bot->home_thread);
                    ui_bot_page_test_tab(0);
                    at = yc_now(); phase = 5;
                }
            } else if (phase == 5) {
                if (yc_now() - at < 0.8) break;
                listed = ui_bot_page_test_tab(-1) == 0 && ui_bot_page_test_drew() == 'p';
                shot("bot-page");
                char *j = yc_printf("{\"bot\":%lld,\"name\":\"Morning\",\"schedule\":\"0 3 * * *\",\"prompt\":\"quick morning note\",\"runs_in\":1}", (long long)bid);
                yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                m->s1 = j;
                yc_core_send(m);
                phase = 6; at = yc_now();
            } else if (phase == 6) {
                if (S.shot_pending) break;
                ui_bot_page_test_tab(3);   /* Automations: its row there (the panel's own state) */
                at = yc_now(); phase = 7;
            } else if (phase == 7) {
                int na = 0, nr = 0, last = 0;
                if (yc_now() - at < 0.8) break;
                ui_bot_test_automations(bid, &na, &nr, &last);
                if (!STILL_WAITING(na < 1 || !ui_bot_test_auto_id(0), at, 10)) {
                    ui_bot_test_close_autos();
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_RUN);
                    m->ver = (uint64_t)ui_bot_test_auto_id(0);
                    yc_core_send(m);
                    ui_bot_page_test_tab(1);
                    at = yc_now(); phase = 8;
                }
            } else if (phase == 8) {   /* its run in Activity */
                const ui_res *r = ui_res_use((yc_rkey){ RK_BOT_ACTIVITY, bid, 0, NULL }, YC_PRIO_VISIBLE);
                bool got = r->blob && strstr(r->blob, "Morning") && strstr(r->blob, "\"status\":1");
                if (!STILL_WAITING(!got, at, 20)) { if (yc_now() - at < 0.6) break; activity = ui_bot_page_test_tab(-1) == 1; shot("bot-page-activity"); phase = 9; at = yc_now(); }
            } else if (phase >= 9 && phase <= 11) {   /* Memory, Automations, Settings drawn */
                if (S.shot_pending || yc_now() - at < 0.5) break;
                int want = phase - 7;
                if (ui_bot_page_test_tab(-1) == want) { tabs++; if (want == 4) shot("bot-page-settings"); phase++; at = yc_now(); if (phase <= 11) ui_bot_page_test_tab(phase - 7); }
                else if (STILL_WAITING(true, at, 10)) ui_bot_page_test_tab(want);
                else { phase = 12; at = yc_now(); }   /* (never drawn: given up on, tabs short, the rest still run and the layout put back) */
            } else if (phase == 12) {
                if (S.shot_pending) break;
                ui_bot_page_test_new_main(bid);
                at = yc_now(); phase = 13;
            } else if (phase == 13) {
                if (yc_now() - at < 0.6) break;
                asked = 1;
                shot("bot-page-new");
                phase = 14;
            } else if (phase == 14) {
                if (S.shot_pending) break;
                ui_bot_page_test_new_main(0);
                ui_bot_page_test_tab(0);
                ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);   /* A: the focused pane shows it too */
                ui_bot_page_open(bid);
                at = yc_now(); phase = 15;
            } else if (phase == 15) {
                if (yc_now() - at < 1.0) break;
                in_a = ui_bot_page_test_drew() == 'p';
                shot("bot-page-a");
                phase = 16;
            } else if (phase == 16) {   /* its home taken down: still listed, dim; picked, "start it?", its home made, its page */
                if (S.shot_pending) break;
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                yc_msg *m = yc_msg_new(CMD_BOT_DELETE);
                m->ver = (uint64_t)bid;
                yc_core_send(m);
                at = yc_now(); phase = 17;
            } else if (phase == 17) {
                if (!STILL_WAITING(M.nbots > 0, at, 15)) { ui_thread_list_test_bot_rows(); at = yc_now(); phase = 18; }
            } else if (phase == 18) {
                if (yc_now() - at < 0.6) break;
                const ui_role *rs;
                int n = ui_roles(&rs);
                const char *rid = NULL;
                for (int i = 0; i < n; i++) if (!strcmp(rs[i].name, "Pager")) rid = rs[i].id;
                homeless = rid && ui_thread_list_test_bot_rows() > 0;
                if (rid) ui_bot_page_ask_home(rid);
                at = yc_now(); phase = 190;
            } else if (phase == 190) {   /* the sidebar's dim row and "start it?" */
                if (yc_now() - at < 0.6) break;
                shot("bot-start");
                phase = 191;
            } else if (phase == 191) {
                if (S.shot_pending) break;
                at = yc_now() - 1; phase = 19;
            } else if (phase == 19) {
                if (yc_now() - at < 0.4) break;
                if (!ui_bot_page_test_home_asked()) { phase = 21; break; }
                ui_bot_page_test_make_home();
                at = yc_now(); phase = 20;
            } else if (phase == 20) {
                const ui_bot *nb = M.nbots ? &M.bots[M.nbots - 1] : NULL;
                ui_thread *sh = ui_shown_thread();
                bool done = nb && nb->project > 0 && sh && sh->project == nb->project;
                if (!STILL_WAITING(!done, at, 20)) { reopened = 1; phase = 21; }
            } else if (phase == 50) {   /* the second run, narrow: the panel covers the conversation */
                if (!STILL_WAITING(!bot || bot->project <= 0, at, 15)) {
                    if (!bot) { phase = 53; break; }   /* (none: the first run did not make it) */
                    bid = bot->id; bp = bot->project; ui_bot_page_open(bid); at = yc_now(); phase = 51;
                }
            } else if (phase == 51) {   /* opened narrow: the conversation; its panel asked for covers it */
                if (yc_now() - at < 1.0) break;
                covered = ui_bot_page_test_drew() == 'o';
                ui_bot_page_test_moving();
                ui_bot_page_toggle();
                at = yc_now(); phase = 52;
            } else if (phase == 52) {
                if (yc_now() - at < 0.8) break;
                covered = covered && ui_bot_page_test_drew() == 'c' && ui_bot_page_test_moving() >= 3;   /* (it slid in: frames on the way) */
                shot("bot-page-narrow");
                phase = 53;
            } else {
                if (S.shot_pending) break;
                ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
                if (second) fprintf(stderr, "selftest: botpage covered=%d\n", covered);
                else fprintf(stderr, "selftest: botpage row=%d drafted=%d main=%d listed=%d activity=%d tabs=%d asked=%d in_a=%d card=%d homeless=%d reopened=%d\n",
                             row, drafted, main_made, listed, activity, tabs, asked, in_a, card, homeless, reopened);
                clear_env("YCODE_SELFTEST_BOTPAGE");
                S.step_t = yc_now() - 1.0;
            }
            break;
        }
        if (getenv("YCODE_SELFTEST_BOTWORK") && yc_now() - S.step_t > 1.5) {
            /* the bot page P5 (docs/design/bot/page.md), C at 1400x800 (the workbench beside the page), mock Claude: its home is a folder like any. Files
             * open the workbench in the bot panel's place (shot bot-files), the bot panel's toggle puts it back; AGENTS.md
             * read only (said); the owner's save of MEMORY.md between turns is the record; during an automation's turn
             * the owner's own lines (one taken out, a rule added) are the owner's, the turn's line marked. Then the agents:
             * the main conversation switched on its own stays the bot; the bot's agent changed: the side one follows, the
             * switched one stays; an automation with an agent of its own runs on it, as the bot */
            static int phase, bench, swapped, readonly, between, during, marked, kept_bot, followed, stayed, auto_agent, un_mode;
            static double at;
            static int64_t bid, bp, root, side;
            static char rid[33], folder[600];
            const ui_bot *bot = NULL;
            for (int i = 0; i < M.nbots; i++) if (M.bots[i].name && !strcmp(M.bots[i].name, "Worker")) bot = &M.bots[i];
            char mem_path[700];
            yc_snprintf(mem_path, sizeof mem_path, "%s/MEMORY.md", folder);
            if (phase == 0) {
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                ui_bot_test_create("Worker", "mock-claude", "You keep notes.");
                at = yc_now(); phase = 1;
            } else if (phase == 1) {
                if (!STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project) || !bot->role, at, 20)) {
                    bid = bot->id; bp = bot->project; root = model_project(bp)->root;
                    yc_snprintf(rid, sizeof rid, "%s", bot->role);
                    yc_snprintf(folder, sizeof folder, "%s", bot->folder ? bot->folder : "");
                    ui_bot_page_open(bid);
                    at = yc_now(); phase = 2;
                }
            } else if (phase == 2) {   /* its page, its panel; files asked for: the workbench in its place */
                if (yc_now() - at < 0.8) break;
                bench = ui_bot_page_test_drew() == 'p';
                ui_panel_show_view(VIEW_FILES);
                at = yc_now(); phase = 3;
            } else if (phase == 3) {
                if (yc_now() - at < 0.8) break;
                bench = bench && M.panel_open && !ui_bot_page_panel_open();   /* (at 1100 the workbench covers the page: C's own rule) */
                shot("bot-files");
                phase = 4;
            } else if (phase == 4) {   /* the bot panel's toggle: the workbench closed for it */
                if (S.shot_pending) break;
                ui_bot_page_toggle();
                at = yc_now(); phase = 5;
            } else if (phase == 5) {
                if (yc_now() - at < 0.8) break;
                swapped = !M.panel_open && ui_bot_page_test_drew() == 'p';
                ui_tab_open_file(root, "AGENTS.md", false);
                at = yc_now(); phase = 6;
            } else if (phase == 6) {   /* AGENTS.md: read only, typing into it says why */
                ui_doc_status ds;
                if (!STILL_WAITING(!ui_editor_status(&ds), at, 10)) {
                    if (yc_now() - at < 0.8) break;
                    ui_editor_test_insert(0, "x");
                    readonly = ds.read_only && !ds.can_lock && ds.generated && M.toast_text && !strcmp(M.toast_text, TR(editor_bot_generated));
                    shot("bot-agents-md");
                    phase = 7;
                }
            } else if (phase == 7) {   /* the owner's save between turns: the record is it */
                if (S.shot_pending) break;
                const char *text = "- Fact: the owner keeps notes here\n- Fact: drop me later\n";
                ui_cmd(CMD_SAVE_FILE, 0, root, "MEMORY.md", text, (int)strlen(text), 0);
                at = yc_now(); phase = 8;
            } else if (phase == 8) {
                char rec[700];
                yc_snprintf(rec, sizeof rec, "%s/bots/memory/%lld.md", getenv("YCODE_DATA_DIR"), (long long)bid);
                size_t n = 0;
                char *r = yc_fs_read(rec, 1 << 20, &n);
                bool got = r && strstr(r, "drop me later");
                free(r);
                if (!STILL_WAITING(!got, at, 10)) {
                    between = got;
                    /* an automation's turn: it writes its line, then sleeps while the owner saves */
                    char *j = yc_printf("{\"bot\":%lld,\"name\":\"Notes\",\"schedule\":\"0 3 * * *\",\"runs_in\":0,\"prompt\":\"memory ops: "
                                        "[{\\\"write\\\": \\\"- Fact: the owner keeps notes here\\\\n- Fact: drop me later\\\\n- Fact: BOT-LINE from the run\\\\n\\\"}, {\\\"sleep\\\": 6}]\"}",
                                        (long long)bid);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->s1 = j;
                    yc_core_send(m);
                    at = yc_now(); phase = 9;
                }
            } else if (phase == 9) {
                int na = 0, nr = 0, last = 0;
                ui_bot_test_automations(bid, &na, &nr, &last);
                if (!STILL_WAITING(na < 1 || !ui_bot_test_auto_id(0), at, 10)) {
                    ui_bot_test_close_autos();
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_RUN);
                    m->ver = (uint64_t)ui_bot_test_auto_id(0);
                    yc_core_send(m);
                    at = yc_now(); phase = 10;
                }
            } else if (phase == 10) {   /* its line written: the owner saves (its own edit over what is on disk now) */
                size_t n = 0;
                char *f = yc_fs_read(mem_path, 1 << 20, &n);
                bool got = f && strstr(f, "BOT-LINE");
                if (!STILL_WAITING(!got, at, 30)) {
                    const char *text = "- Fact: the owner keeps notes here\n- Fact: BOT-LINE from the run\n- Rule: never deploy on Fridays\n";
                    ui_cmd(CMD_SAVE_FILE, 0, root, "MEMORY.md", text, (int)strlen(text), 0);
                    at = yc_now(); phase = 11;
                }
                free(f);
            } else if (phase == 11) {   /* the turn's end: what the owner took out stays out, the rule is in, the turn's line marked */
                size_t n = 0;
                char *f = yc_fs_read(mem_path, 1 << 20, &n);
                const char *bl = f ? strstr(f, "BOT-LINE") : NULL;
                char line[300] = "";
                if (bl) { const char *eol = strchr(bl, '\n'); yc_snprintf(line, sizeof line, "%.*s", (int)(eol ? (size_t)(eol - bl) : strlen(bl)), bl); }
                bool mark = strstr(line, "from:") != NULL;
                if (!STILL_WAITING(!mark, at, 30)) {
                    marked = mark;
                    during = f && !strstr(f, "drop me later") && strstr(f, "never deploy on Fridays") && bot->mem_pending == 0;
                    /* the main conversation, and a side one, on the bot's agent */
                    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                    m->project = bp;
                    m->s1 = yc_strdup("mock-claude");
                    m->s2 = yc_strdup("quick hello main");
                    m->s4 = yc_strdup("{\"bot_home\":true}");
                    yc_core_send(m);
                    at = yc_now(); phase = 12;
                }
                free(f);
            } else if (phase == 12) {
                if (!STILL_WAITING(!bot->home_thread, at, 15)) {
                    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                    m->project = bp;
                    m->s1 = yc_strdup("mock-claude");
                    m->s2 = yc_strdup("quick hello side");
                    yc_core_send(m);
                    at = yc_now(); phase = 13;
                }
            } else if (phase == 13) {   /* both idle: the main one switched to mock ACP on its own, its next message takes it */
                ui_thread *h = model_thread(bot->home_thread);
                side = 0;
                for (int i = 0; i < M.nthreads; i++)
                    if (M.threads[i]->project == bp && M.threads[i]->id != bot->home_thread && M.threads[i]->title && strstr(M.threads[i]->title, "side")) side = M.threads[i]->id;
                ui_thread *sd = side ? model_thread(side) : NULL;
                if (!STILL_WAITING(!h || !sd || ui_thread_busy(h) || ui_thread_busy(sd), at, 30)) {
                    ui_cmd(CMD_SET_AGENT, 0, h->id, "mock", NULL, 0, 0);
                    yc_msg *m = yc_msg_new(CMD_PROMPT);
                    m->thread = h->id;
                    m->s1 = yc_strdup("quick again");
                    yc_core_send(m);
                    at = yc_now(); phase = 14;
                }
            } else if (phase == 14) {
                ui_thread *h = model_thread(bot->home_thread);
                if (!STILL_WAITING(!h || !h->agent || strcmp(h->agent, "mock") || ui_thread_busy(h), at, 30)) {
                    kept_bot = h->role && !strcmp(h->role, rid);
                    yc_msg *m = yc_msg_new(CMD_ROLE);   /* the bot's own agent: mock Codex */
                    m->i1 = YC_ROLE_BOT_AGENT;
                    m->s1 = yc_strdup(rid);
                    m->s2 = yc_strdup("mock-codex");
                    yc_core_send(m);
                    at = yc_now(); phase = 15;
                }
            } else if (phase == 15) {   /* the side one follows (its next message), the main one stays on mock ACP */
                ui_thread *h = model_thread(bot->home_thread), *sd = side ? model_thread(side) : NULL;
                bool f = sd && sd->agent_next && strstr(sd->agent_next, rid);
                if (!STILL_WAITING(!f || !bot->agent || strcmp(bot->agent, "mock-codex"), at, 15)) {
                    if (yc_now() - at < 0.5) break;
                    followed = f;
                    stayed = h && h->agent && !strcmp(h->agent, "mock") && !h->agent_next;
                    char *j = yc_printf("{\"bot\":%lld,\"name\":\"Own agent\",\"schedule\":\"0 3 * * *\",\"runs_in\":0,\"agent\":\"mock\",\"prompt\":\"quick from an automation\"}", (long long)bid);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->s1 = j;
                    yc_core_send(m);
                    at = yc_now(); phase = 16;
                }
            } else if (phase == 16) {
                int na = 0, nr = 0, last = 0;
                ui_bot_test_automations(bid, &na, &nr, &last);
                if (!STILL_WAITING(na < 2 || !ui_bot_test_auto_id(1), at, 10)) {
                    ui_bot_test_close_autos();
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_RUN);
                    m->ver = (uint64_t)ui_bot_test_auto_id(1);
                    yc_core_send(m);
                    at = yc_now(); phase = 17;
                }
            } else if (phase == 17) {   /* its thread on mock ACP, still the bot */
                ui_thread *t = NULL;
                for (int i = 0; i < M.nthreads; i++)
                    if (M.threads[i]->project == bp && M.threads[i]->title && strstr(M.threads[i]->title, "Own agent")) t = M.threads[i];
                if (!STILL_WAITING(!t || !t->agent, at, 20)) {
                    auto_agent = !strcmp(t->agent, "mock") && t->role && !strcmp(t->role, rid);
                    /* 12-13: its unattended mode (its agent, mock Codex, now: "never", in its sandbox) for an automation's run */
                    yc_msg *m = yc_msg_new(CMD_BOT_LIMITS);
                    m->ver = (uint64_t)bid;
                    m->s1 = yc_strdup("{\"mode\":\"never\"}");
                    yc_core_send(m);
                    char *j = yc_printf("{\"bot\":%lld,\"name\":\"Unattended\",\"schedule\":\"0 3 * * *\",\"runs_in\":0,\"prompt\":\"quick while away\"}", (long long)bid);
                    m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->s1 = j;
                    yc_core_send(m);
                    at = yc_now(); phase = 18;
                }
            } else if (phase == 18) {
                int na = 0, nr = 0, last = 0;
                ui_bot_test_automations(bid, &na, &nr, &last);
                if (!STILL_WAITING(na < 3 || !ui_bot_test_auto_id(2), at, 10)) {
                    ui_bot_test_close_autos();
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_RUN);
                    m->ver = (uint64_t)ui_bot_test_auto_id(2);
                    yc_core_send(m);
                    at = yc_now(); phase = 19;
                }
            } else if (phase == 19) {   /* its session in that mode */
                ui_thread *t = NULL;
                for (int i = 0; i < M.nthreads; i++)
                    if (M.threads[i]->project == bp && M.threads[i]->title && strstr(M.threads[i]->title, "Unattended")) t = M.threads[i];
                if (t && M.selected != t->id) ui_select_thread(t->id);
                const ui_config *mc = t ? ui_test_config(t, "mode") : NULL;
                if (!STILL_WAITING(!mc || !mc->current || strcmp(mc->current, "never"), at, 25)) { un_mode = 1; phase = 20; }
            } else {
                ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
                fprintf(stderr, "selftest: botwork bench=%d swapped=%d readonly=%d between=%d during=%d marked=%d kept_bot=%d followed=%d stayed=%d auto_agent=%d un_mode=%d\n",
                        bench, swapped, readonly, between, during, marked, kept_bot, followed, stayed, auto_agent, un_mode);
                clear_env("YCODE_SELFTEST_BOTWORK");
                S.step_t = yc_now() - 1.0;
            }
            break;
        }
        if (getenv("YCODE_SELFTEST_BOTDELTA") && yc_now() - S.step_t > 1.5) {
            /* a bot's memory to its sessions (docs/bots.md, the memory's delta), mock Claude: its MEMORY.md in the system
             * prompt of a session's start (the first message has no change before it); the owner adds a fact: the next
             * message opens with that change only; what the bot's own turn wrote is not told back */
            static int phase, given, fresh_clean, told, own_quiet;
            static double at;
            static int64_t bid, bp, root;
            const ui_bot *bot = NULL;
            for (int i = 0; i < M.nbots; i++) if (M.bots[i].name && !strcmp(M.bots[i].name, "Keeper")) bot = &M.bots[i];
            char pf[700];
            yc_snprintf(pf, sizeof pf, "%s/mock-claude-prompt.txt", getenv("YCODE_DATA_DIR"));
            size_t pn = 0;
            char *prompt = phase >= 3 ? yc_fs_read(pf, 1 << 20, &pn) : NULL;
            ui_thread *h = bot && bot->home_thread ? model_thread(bot->home_thread) : NULL;
            bool idle = h && !ui_thread_busy(h);
            if (phase == 0) {
                ui_bot_test_create("Keeper", "mock-claude", "You keep notes.");
                at = yc_now(); phase = 1;
            } else if (phase == 1) {
                if (!STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project) || !bot->role, at, 20)) {
                    bid = bot->id; bp = bot->project; root = model_project(bp)->root;
                    const char *text = "- Fact: SEED-FACT one\n";
                    ui_cmd(CMD_SAVE_FILE, 0, root, "MEMORY.md", text, (int)strlen(text), 0);
                    at = yc_now(); phase = 2;
                }
            } else if (phase == 2) {
                char rec[700];
                yc_snprintf(rec, sizeof rec, "%s/bots/memory/%lld.md", getenv("YCODE_DATA_DIR"), (long long)bid);
                size_t n = 0;
                char *r = yc_fs_read(rec, 1 << 20, &n);
                bool got = r && strstr(r, "SEED-FACT");
                free(r);
                if (!STILL_WAITING(!got, at, 10)) {
                    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                    m->project = bp;
                    m->s1 = yc_strdup("mock-claude");
                    m->s2 = yc_strdup("what do you remember");
                    m->s4 = yc_strdup("{\"bot_home\":true}");
                    yc_core_send(m);
                    at = yc_now(); phase = 3;
                }
            } else if (phase == 3) {   /* its start: the memory in its system prompt, nothing before the message */
                if (h && M.selected != h->id) ui_select_thread(h->id);
                if (!STILL_WAITING(!h || !idle || !pi_said(h, "remembered:"), at, 30)) {
                    given = pi_said(h, "remembered: yes");
                    fresh_clean = prompt && strstr(prompt, "what do you remember") && !strstr(prompt, "[ycode: your MEMORY.md");
                    const char *text = "- Fact: SEED-FACT one\n- Fact: DELTA-FACT two\n";
                    ui_cmd(CMD_SAVE_FILE, 0, root, "MEMORY.md", text, (int)strlen(text), 0);
                    at = yc_now(); phase = 4;
                }
            } else if (phase == 4) {   /* the owner's change: the next message opens with it */
                if (yc_now() - at < 1.5) break;
                yc_msg *m = yc_msg_new(CMD_PROMPT);
                m->thread = h->id;
                m->s1 = yc_strdup("hello there");
                yc_core_send(m);
                at = yc_now(); phase = 5;
            } else if (phase == 5) {
                bool got = prompt && strstr(prompt, "hello there");
                if (!STILL_WAITING(!got || !idle, at, 30)) {
                    told = !strncmp(prompt, "[ycode: your MEMORY.md changed", 30) && strstr(prompt, "DELTA-FACT") && !strstr(prompt, "SEED-FACT");
                    yc_msg *m = yc_msg_new(CMD_PROMPT);   /* its own turn writes a line */
                    m->thread = h->id;
                    m->s1 = yc_strdup("memory ops: [{\"write\": \"- Fact: SEED-FACT one\\n- Fact: DELTA-FACT two\\n- Fact: OWN-FACT three\\n\"}]");
                    yc_core_send(m);
                    at = yc_now(); phase = 6;
                }
            } else if (phase == 6) {
                bool got = prompt && strstr(prompt, "memory ops:");
                if (!STILL_WAITING(!got || !idle, at, 30)) { at = yc_now(); phase = 7; }
            } else if (phase == 7) {   /* (its turn's end compared on the IO lane) then a message: nothing told */
                if (yc_now() - at < 1.5) break;
                yc_msg *m = yc_msg_new(CMD_PROMPT);
                m->thread = h->id;
                m->s1 = yc_strdup("fourth note");
                yc_core_send(m);
                at = yc_now(); phase = 8;
            } else if (phase == 8) {
                bool got = prompt && strstr(prompt, "fourth note");
                if (!STILL_WAITING(!got, at, 30)) { own_quiet = !strstr(prompt, "[ycode: your MEMORY.md"); phase = 9; }
            } else {
                fprintf(stderr, "selftest: botdelta given=%d fresh_clean=%d told=%d own_quiet=%d\n", given, fresh_clean, told, own_quiet);
                clear_env("YCODE_SELFTEST_BOTDELTA");
                S.step_t = yc_now() - 1.0;
            }
            free(prompt);
            break;
        }
        if (getenv("YCODE_SELFTEST_BOTTG") && yc_now() - S.step_t > 1.5) {
            /* bot step 3 (docs/bots.md), against tests/mock_telegram.py (YCODE_NET_TEST_MAP): a Telegram channel set with
             * no owner (a member 8): the first private message (from 7) is told to wait and shows on the desktop; made the
             * owner there; then the owner's message answered in a thread of its home, a stranger (9) told no and its
             * request let in from the card, a group message not naming it left alone, one naming it answered, a bot's
             * ignored; the owner's next message in the same thread */
            static int phase, paired, owner, refused, let_in, group, ignored, not_bot, same_thread, asked, only_owner, approved, replied;
            static long long qid;
            static double at;
            static int64_t bid, bp;
            const ui_bot *bot = NULL;
            for (int i = 0; i < M.nbots; i++) if (M.bots[i].name && !strcmp(M.bots[i].name, "Pager")) bot = &M.bots[i];
            const char *dd = getenv("YCODE_DATA_DIR");
            char sp[700], ip[700];
            yc_snprintf(sp, sizeof sp, "%s/tg-sent.jsonl", dd);
            yc_snprintf(ip, sizeof ip, "%s/tg-inbox.jsonl", dd);
            size_t sn = 0;
            char *sent = yc_fs_read(sp, 1 << 20, &sn);
            int in_home = 0, nch = 0, pend = 0, reqs = 0, mems = 0;
            for (int i = 0; bp && i < M.nthreads; i++) if (M.threads[i]->project == bp && !M.threads[i]->parent) in_home++;
            if (bid) ui_bot_channels_test(bid, &nch, &pend, &reqs, &mems);
            #define TG_SENT_TO(chat, mid) tg_sent_count(sent, chat, mid)
            #define TG_IN(line) do { FILE *f_ = fopen(ip, "a"); if (f_) { fputs(line "\n", f_); fclose(f_); } } while (0)
            if (phase == 0) {
                ui_bot_test_create("Pager", "mock", "You answer briefly.");
                at = yc_now(); phase = 1;
            } else if (phase == 1) {
                if (!STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) {
                    bid = bot->id; bp = bot->project;
                    yc_msg *m = yc_msg_new(CMD_BOT_CHANNEL);
                    m->ver = (uint64_t)bid;
                    m->s1 = yc_strdup("{\"kind\":\"telegram\",\"token\":\"123:TEST\",\"members\":[\"8\"]}");
                    yc_core_send(m);
                    TG_IN("{\"update_id\":1,\"message\":{\"message_id\":1,\"date\":0,\"from\":{\"id\":7,\"first_name\":\"Owner\"},\"chat\":{\"id\":7,\"type\":\"private\"},\"text\":\"quick first contact\"}}");
                    at = yc_now(); phase = 2;
                }
            } else if (phase == 2) {   /* no owner: told to wait, shown on the desktop; confirmed there */
                if (!STILL_WAITING(TG_SENT_TO(7, 1) < 1 || !pend, at, 30)) {
                    paired = sent && strstr(sent, "no owner yet") && in_home == 0;
                    ui_bot_channels_test_confirm();
                    at = yc_now(); phase = 3;
                }
            } else if (phase == 3) {
                if (!STILL_WAITING(pend, at, 10)) {
                    TG_IN("{\"update_id\":2,\"message\":{\"message_id\":2,\"date\":0,\"from\":{\"id\":9,\"first_name\":\"Stranger\"},\"chat\":{\"id\":9,\"type\":\"private\"},\"text\":\"quick let me in\"}}\n"
                          "{\"update_id\":3,\"message\":{\"message_id\":3,\"date\":0,\"from\":{\"id\":8,\"first_name\":\"Member\"},\"chat\":{\"id\":-100,\"type\":\"supergroup\"},\"text\":\"quick not for you\"}}\n"
                          "{\"update_id\":4,\"message\":{\"message_id\":4,\"date\":0,\"from\":{\"id\":8,\"first_name\":\"Member\"},\"chat\":{\"id\":-100,\"type\":\"supergroup\"},\"text\":\"@PagerBot quick group question\"}}\n"
                          "{\"update_id\":5,\"message\":{\"message_id\":5,\"date\":0,\"from\":{\"id\":5,\"is_bot\":true,\"first_name\":\"Other\"},\"chat\":{\"id\":5,\"type\":\"private\"},\"text\":\"quick spam\"}}\n"
                          "{\"update_id\":6,\"message\":{\"message_id\":6,\"date\":0,\"from\":{\"id\":7,\"first_name\":\"Owner\"},\"chat\":{\"id\":7,\"type\":\"private\"},\"text\":\"quick hello from the owner\"}}");
                    at = yc_now(); phase = 4;
                }
            } else if (phase == 4) {   /* the owner's and the group's answered, the stranger told no and asking */
                bool done = TG_SENT_TO(7, 6) >= 1 && TG_SENT_TO(9, 2) >= 1 && TG_SENT_TO(-100, 4) >= 1 && reqs >= 1;
                if (!STILL_WAITING(!done, at, 40)) {
                    owner = TG_SENT_TO(7, 6) == 1;
                    refused = sent && strstr(sent, "only its owner") != NULL;
                    group = TG_SENT_TO(-100, 4) == 1;
                    ignored = TG_SENT_TO(-100, 3) == 0;
                    not_bot = TG_SENT_TO(5, 0) == 0;
                    ui_bot_page_open(bid);   /* its card on the bot page's Settings: a request waiting (shot bot-channels) */
                    ui_bot_page_test_tab(4);
                    ui_bot_page_test_scroll(1100);
                    at = yc_now(); phase = 40;
                }
            } else if (phase == 40) {
                if (yc_now() - at < 1.0) break;
                shot("bot-channels");
                phase = 41;
            } else if (phase == 41) {
                if (S.shot_pending) break;
                {
                    ui_bot_channels_test_let_in();
                    at = yc_now(); phase = 5;
                }
            } else if (phase == 5) {   /* let in: a member now, asking no more; the owner's next message */
                if (!STILL_WAITING(mems < 2 || reqs, at, 10)) {
                    let_in = 1;
                    TG_IN("{\"update_id\":7,\"message\":{\"message_id\":7,\"date\":0,\"from\":{\"id\":7,\"first_name\":\"Owner\"},\"chat\":{\"id\":7,\"type\":\"private\"},\"text\":\"quick and again\"}}");
                    at = yc_now(); phase = 6;
                }
            } else if (phase == 6) {
                if (!STILL_WAITING(TG_SENT_TO(7, 7) < 1, at, 30)) {
                    same_thread = in_home == 2;
                    /* a request needing approval (the mock agent asks before it writes): to the owner's chat, with buttons */
                    TG_IN("{\"update_id\":8,\"message\":{\"message_id\":8,\"date\":0,\"from\":{\"id\":7,\"first_name\":\"Owner\"},\"chat\":{\"id\":7,\"type\":\"private\"},\"text\":\"write the file please\"}}");
                    at = yc_now(); phase = 7;
                }
            } else if (phase == 7) {
                const char *cb = sent ? strstr(sent, "\"callback_data\": \"p:") : NULL;
                if (!STILL_WAITING(!cb, at, 30)) {
                    asked = cb && strstr(sent, "Allow once") != NULL;
                    qid = cb ? atoll(cb + strlen("\"callback_data\": \"p:")) : 0;
                    char line[400];   /* a member presses first (refused), then the owner: allow once (the first choice) */
                    yc_snprintf(line, sizeof line, "{\"update_id\":9,\"callback_query\":{\"id\":\"c1\",\"from\":{\"id\":8},\"data\":\"p:%lld:0\"}}\n"
                                                   "{\"update_id\":10,\"callback_query\":{\"id\":\"c2\",\"from\":{\"id\":7},\"data\":\"p:%lld:0\"}}\n", qid, qid);
                    FILE *f = fopen(ip, "a");
                    if (f) { fputs(line, f); fclose(f); }
                    at = yc_now(); phase = 8;
                }
            } else if (phase == 8) {   /* the member told no; the owner's answer taken: the turn went on, its answer sent */
                bool done = sent && strstr(sent, "\u2192 Allow once") && TG_SENT_TO(7, 8) >= 1;
                if (!done && sent && strstr(sent, "\u2192 Allow once") == NULL && strstr(sent, "→ Allow once")) done = TG_SENT_TO(7, 8) >= 1;
                if (!STILL_WAITING(!done, at, 40)) {
                    only_owner = TG_SENT_TO(8, 0) >= 1 && strstr(sent, "Only the owner") != NULL;
                    approved = 1;
                    /* the reply tool: the owner's thread on mock Claude now (P5b), a line sent before the answer */
                    int64_t th = 0;
                    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == bp && M.threads[i]->title && strstr(M.threads[i]->title, "Owner")) th = M.threads[i]->id;
                    if (th) ui_cmd(CMD_SET_AGENT, 0, th, "mock-claude", NULL, 0, 0);
                    TG_IN("{\"update_id\":11,\"message\":{\"message_id\":11,\"date\":0,\"from\":{\"id\":7,\"first_name\":\"Owner\"},\"chat\":{\"id\":7,\"type\":\"private\"},\"text\":\"reply ops: on it now\"}}");
                    at = yc_now(); phase = 9;
                }
            } else if (phase == 9) {   /* "on it now" sent by the tool, then the answer ("replied: Sent.") */
                bool done = sent && strstr(sent, "\"text\": \"on it now\"") && strstr(sent, "replied: Sent.");
                if (!STILL_WAITING(!done, at, 40)) { replied = done; phase = 10; }
            } else {
                fprintf(stderr, "selftest: bottg paired=%d owner=%d refused=%d let_in=%d group=%d ignored=%d not_bot=%d same_thread=%d asked=%d only_owner=%d approved=%d replied=%d\n",
                        paired, owner, refused, let_in, group, ignored, not_bot, same_thread, asked, only_owner, approved, replied);
                clear_env("YCODE_SELFTEST_BOTTG");
                S.step_t = yc_now() - 1.0;
            }
            #undef TG_SENT_TO
            #undef TG_IN
            free(sent);
            break;
        }
        if (getenv("YCODE_SELFTEST_BOTCRON") && yc_now() - S.step_t > 1.5) {
            /* bot step 2 (YCODE_BOT_TICK=1): an automation due runs on time; one due an hour ago, within its grace, is caught
             * up once; one past its grace is missed; one whose check says 1 is skipped; one left running at quit (=2: the
             * next start) is said cut off (J50; "unknown" before 12-05) and not run again, and the caught up one not again either
             * (shot bot-automations) */
            static int phase, ontime, caught, missed, skipped, running, unknown, again, once;
            static double at;
            static int64_t bid;
            bool second = !strcmp(getenv("YCODE_SELFTEST_BOTCRON"), "2");
            const ui_bot *bot = M.nbots ? &M.bots[0] : NULL;
            int na, nr, last;
            if (phase == 0) {
                if (second) { at = yc_now(); phase = 10; break; }
                ui_bot_test_create("Cron", "mock", "You run on a schedule.");
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(!bot || bot->project <= 0, at, 20)) break;
                bid = bot->id;
                const char *autos[] = {   /* name, schedule, due in (s), grace (min), check, prompt */
                    "{\"name\":\"ontime\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":2,\"grace\":60,\"prompt\":\"quick ontime\"}",
                    "{\"name\":\"caught\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":-3600,\"grace\":720,\"prompt\":\"quick caught\"}",
                    "{\"name\":\"missed\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":-7200,\"grace\":60,\"prompt\":\"quick missed\"}",
                    "{\"name\":\"skipped\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":1,\"grace\":60,\"precheck\":\"exit 1\",\"prompt\":\"quick skipped\"}",
                    "{\"name\":\"left\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":1,\"grace\":60,\"prompt\":\"hang\"}",
                };
                for (int i = 0; i < 5; i++) {
                    char *j = yc_printf("{\"bot\":%lld,%s", (long long)bid, autos[i] + 1);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->s1 = j;
                    yc_core_send(m);
                }
                ui_bot_automations(bid);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                ui_bot_test_automations(bid, &na, &nr, &last);
                bool all = ui_bot_test_runs("ontime", YC_BOTRUN_DONE) && ui_bot_test_runs("caught", YC_BOTRUN_DONE) && ui_bot_test_runs("missed", YC_BOTRUN_MISSED) &&
                           ui_bot_test_runs("skipped", YC_BOTRUN_SKIPPED) && ui_bot_test_runs("left", YC_BOTRUN_RUNNING);
                if (STILL_WAITING(!all, at, 25)) break;
                ontime = ui_bot_test_runs("ontime", YC_BOTRUN_DONE) == 1;
                caught = ui_bot_test_runs("caught", YC_BOTRUN_DONE) == 1;
                missed = ui_bot_test_runs("missed", YC_BOTRUN_MISSED) == 1;
                skipped = ui_bot_test_runs("skipped", YC_BOTRUN_SKIPPED) == 1;
                running = ui_bot_test_runs("left", YC_BOTRUN_RUNNING) == 1;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* a few looks more: nothing again */
                if (yc_now() - at < 3) break;
                ui_bot_test_automations(bid, &na, &nr, &last);
                once = ui_bot_test_runs("caught", -1) == 1 && ui_bot_test_runs("ontime", -1) == 1 && ui_bot_test_runs("missed", -1) == 1;
                shot("bot-automations");
                phase = 4; break;
            }
            if (phase == 4) {   /* the form, as a new one opens */
                if (S.shot_pending) break;
                static bool asked;
                if (!asked) { asked = true; ui_bot_test_edit(); at = yc_now(); break; }
                if (yc_now() - at < 0.6) break;
                shot("bot-automation-form");
                phase = 5; break;
            }
            if (phase == 10) {   /* the next start */
                if (STILL_WAITING(!bot, at, 15)) break;
                bid = bot->id;
                ui_bot_automations(bid);
                at = yc_now(); phase = 11; break;
            }
            if (phase == 11) {
                bool have = ui_bot_test_automations(bid, &na, &nr, &last);
                if (STILL_WAITING(!have || !ui_bot_test_runs("left", -1), at, 15)) break;
                if (yc_now() - at < 3) break;   /* (looks after the start: nothing run again) */
                /* (J50, 12-05: a run whose turn was cut off at quit is said cut off, not "unknown"; its bot does not go on with it) */
                unknown = ui_bot_test_runs("left", YC_BOTRUN_INTERRUPTED) == 1 && ui_bot_test_runs("left", -1) == 1;
                again = ui_bot_test_runs("caught", -1) != 1;
                phase = 5; break;
            }
            if (S.shot_pending) break;
            if (second) fprintf(stderr, "selftest: botcron unknown=%d again=%d\n", unknown, again);
            else fprintf(stderr, "selftest: botcron ontime=%d caught=%d missed=%d skipped=%d running=%d once=%d\n", ontime, caught, missed, skipped, running, once);
            clear_env("YCODE_SELFTEST_BOTCRON");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_TRAY") && yc_now() - S.step_t > 1.5) {
            /* the tray (socket link, YCODE_TRAY_TEST=<file>): the window starts the resident process, the core and its tray
             * in one (plan 11), the tray a client in process beside this window's socket. Its menu says the background is
             * idle, lists a bot with its next time, a thread waiting (in the background line too, and the icon's dot), the
             * bot paused; "quit" with a bot asks first (answered no: it stays). Then the bot deleted; the window goes, the
             * resident process stays (tests/run.sh ends it) */
            static int phase, started, listed, waiting, dot, paused, asked, alive, idle;
            static double at;
            static int64_t bid;
            const char *file = getenv("YCODE_TRAY_TEST");
            const ui_bot *bot = M.nbots ? &M.bots[0] : NULL;
            size_t n = 0;
            char *menu = file ? yc_fs_read(file, 1 << 16, &n) : NULL;
            if (phase == 0) {   /* there with the core, before any bot */
                if (!at) at = yc_now();
                if (!STILL_WAITING(!menu || !strstr(menu, "Background: idle"), at, 20)) {
                    idle = started = 1;
                    ui_bot_test_create("Tray bot", "mock", "You show in the menu bar.");
                    at = yc_now(); phase = 1;
                }
            } else if (phase == 1) {
                if (!STILL_WAITING(!bot || bot->project <= 0, at, 20)) {
                    bid = bot->id;
                    char *j = yc_printf("{\"bot\":%lld,\"name\":\"daily\",\"schedule\":\"0 9 * * *\",\"prompt\":\"quick\"}", (long long)bid);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->s1 = j;
                    yc_core_send(m);
                    at = yc_now(); phase = 2;
                }
            } else if (phase == 2) {   /* started by the window, its menu written */
                if (!STILL_WAITING(!menu || !strstr(menu, "Tray bot") || !strstr(menu, "next"), at, 20)) {
                    listed = 1;
                    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);   /* one that asks: waiting */
                    m->project = M.projects[0].bot ? (M.nprojects > 1 ? M.projects[1].id : 0) : M.projects[0].id;
                    m->s1 = yc_strdup("mock");
                    m->s2 = yc_strdup("write it");
                    yc_core_send(m);
                    at = yc_now(); phase = 3;
                }
            } else if (phase == 3) {
                if (!STILL_WAITING(!menu || !strstr(menu, "· 1 waiting for you") || !strstr(menu, "icon: dot"), at, 20)) {
                    waiting = dot = 1;
                    yc_msg *m = yc_msg_new(CMD_BOT_PAUSE);
                    m->ver = (uint64_t)bid;
                    m->i1 = 1;
                    yc_core_send(m);
                    at = yc_now(); phase = 4;
                }
            } else if (phase == 4) {
                if (!STILL_WAITING(!menu || !strstr(menu, "Tray bot · paused"), at, 10)) {
                    paused = 1;
                    char *click = yc_printf("%s.click", file);
                    FILE *f = fopen(click, "w");
                    if (f) { fputs("quit", f); fclose(f); }
                    free(click);
                    at = yc_now(); phase = 5;
                }
            } else if (phase == 5) {
                char *log = yc_printf("%s.log", file);
                size_t ln = 0;
                char *l = yc_fs_read(log, 4096, &ln);
                free(log);
                bool seen = l && strstr(l, "confirm: This stops 1 bot") != NULL;
                free(l);
                if (!STILL_WAITING(!seen, at, 10)) {
                    asked = 1;
                    at = yc_now(); phase = 6;
                }
            } else if (phase == 6) {   /* answered no: it goes on (its menu still written) */
                if (yc_now() - at >= 2.5) {
                    struct stat st;
                    alive = menu && stat(file, &st) == 0 && (double)st.st_mtime >= (double)time(NULL) - 4;
                    yc_msg *m = yc_msg_new(CMD_BOT_DELETE);
                    m->ver = (uint64_t)bid;
                    yc_core_send(m);
                    for (int i = 0; i < M.nthreads; i++) allow_all(M.threads[i]);
                    phase = 7;
                }
            } else {
                fprintf(stderr, "selftest: tray started=%d idle=%d listed=%d waiting=%d dot=%d paused=%d asked=%d alive=%d\n", started, idle, listed, waiting, dot, paused, asked, alive);
                clear_env("YCODE_SELFTEST_TRAY");
                S.step_t = yc_now() - 1.0;
            }
            free(menu);
            break;
        }
        if (getenv("YCODE_SELFTEST_TRAYLOST") && yc_now() - S.step_t > 1.5) {
            /* plan 11 step 6: a turn started in the resident process (socket link, YCODE_TRAY_TEST), then this window killed
             * as a crash would (no goodbye): tests/run.sh then finds the tray's warning, its row, the notification and the
             * window opened again once (YCODE_TRAY_TEST logs them) */
            static int phase;
            static double at;
            if (phase == 0) {
                if (!t) break;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "steady background work", 0, 0);   /* mock_claude: 2.5 s */
                at = yc_now(); phase = 1; break;
            }
            bool running = false;
            for (int i = 0; i < M.nthreads; i++) running |= M.threads[i]->title && strstr(M.threads[i]->title, "steady background") && ui_thread_busy(M.threads[i]);
            if (STILL_WAITING(!running, at, 10)) break;
            fprintf(stderr, "selftest: traylost running=%d link=%d: killed now\n", running, yc_link_state());
            fflush(stderr);
            yc_pid_kill(yc_self_pid());   /* (SIGKILL, TerminateProcess: nothing more runs here) */
            break;
        }
        if (getenv("YCODE_SELFTEST_TRAYHANG") && yc_now() - S.step_t > 1.5) {
            /* plan 11 step 7: this window's thread held (YCODE_CLIENT_STUCK=2, YCODE_LINK_PING_MS=500) while the core sends it
             * something: the tray says it does not answer, then that it does again */
            static int phase, stuck, back;
            static double at;
            const char *file = getenv("YCODE_TRAY_TEST");
            char *log = file ? yc_printf("%s.log", file) : NULL;
            size_t ln = 0;
            char *l = log ? yc_fs_read(log, 1 << 16, &ln) : NULL;
            free(log);
            if (phase == 0) {
                if (!at) at = yc_now();
                if (!STILL_WAITING(!l || !strstr(l, "windows=1"), at, 20)) {
                    yc_msg *m = yc_msg_new(CMD_SETTINGS_SET);   /* EV_SETTINGS back: something waiting while held */
                    m->s1 = yc_strdup("app.backgroundTold");
                    m->s2 = yc_strdup("true");
                    yc_core_send(m);
                    uv_sleep(200);
                    uv_sleep(4500);   /* held, as a stuck window is */
                    at = yc_now(); phase = 1;
                }
            } else if (phase == 1) {
                stuck = l && strstr(l, "stuck=1") != NULL;
                const char *after = l ? strstr(l, "stuck=1") : NULL;
                back = after && strstr(after, "stuck=0") != NULL;
                if (!STILL_WAITING(!back, at, 10)) phase = 2;
            } else {
                fprintf(stderr, "selftest: trayhang stuck=%d back=%d\n", stuck, back);
                clear_env("YCODE_SELFTEST_TRAYHANG");
                S.step_t = yc_now() - 1.0;
            }
            free(l);
            break;
        }
        if (getenv("YCODE_SELFTEST_SINGLE") && yc_now() - S.step_t > 1.5) {
            /* plan 11 step 4 (YCODE_SINGLE_INSTANCE=1): this window holds the data folder's window lock; tests/run.sh starts
             * another `ycode --open-settings`, which only asks the core to bring this one to the front (EV_RAISE) */
            static double at;
            if (!at) {
                at = yc_now();
                const char *ready = getenv("YCODE_SELFTEST_SINGLE_READY");
                FILE *f = ready ? fopen(ready, "w") : NULL;
                if (f) fclose(f);
            }
            if (STILL_WAITING(!raised.n || !ui_settings_shown(), at, 30)) break;
            fprintf(stderr, "selftest: single raised=%d settings=%d\n", raised.n, raised.settings && ui_settings_shown());
            clear_env("YCODE_SELFTEST_SINGLE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_KEYS") && yc_now() - S.step_t > 1.5) {
            /* F4: "find in files" rebound to ⇧⌘9: the old keys do nothing, the new ones open the search; shown so; another
             * command on ⌘D (as "changes") conflicts, reset it does not. =2 (the next start): kept, then reset */
            static int phase, old_none, fired, shown, conflict, cleared, kept;
            bool second = !strcmp(getenv("YCODE_SELFTEST_KEYS"), "2");
            if (second) {
                if (phase == 0) { if (!ui_settings_loaded()) break; const char *k = ui_keys(UI_K_FIND_IN_FILES); kept = k && strstr(k, "9") != NULL; ui_key_set(UI_K_FIND_IN_FILES, (cui_key_combo){ 0, CUI_KEY_NONE }, true); phase = 1; break; }
                fprintf(stderr, "selftest: keys kept=%d\n", kept);
                clear_env("YCODE_SELFTEST_KEYS"); S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 0) { ui_key_set(UI_K_FIND_IN_FILES, (cui_key_combo){ CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_9 }, false); M.sidebar_view = VIEW_FILES; phase = 1; break; }
            if (phase == 1) { cui_input_key(ui, CUI_KEY_F, true, CUI_MOD_PRIMARY | CUI_MOD_SHIFT); cui_input_key(ui, CUI_KEY_F, false, CUI_MOD_PRIMARY | CUI_MOD_SHIFT); phase = 2; break; }
            if (phase == 2) { old_none = M.sidebar_view == VIEW_FILES; cui_input_key(ui, CUI_KEY_9, true, CUI_MOD_PRIMARY | CUI_MOD_SHIFT); cui_input_key(ui, CUI_KEY_9, false, CUI_MOD_PRIMARY | CUI_MOD_SHIFT); phase = 3; break; }
            if (phase == 3) {
                fired = M.sidebar_view == VIEW_SEARCH;
                const char *k = ui_keys(UI_K_FIND_IN_FILES);
                shown = k && strstr(k, "9") != NULL;
                ui_key_set(UI_K_NEW_THREAD, (cui_key_combo){ CUI_MOD_PRIMARY, CUI_KEY_D }, false);
                conflict = ui_key_conflict(UI_K_NEW_THREAD) == UI_K_CHANGES && ui_key_conflict(UI_K_CHANGES) == UI_K_NEW_THREAD;
                ui_settings_open(SET_PAGE_KEYS);   /* the page with the conflict (shot keys-conflict) */
                phase = 10; break;
            }
            if (phase == 10) { static double since; if (!since) since = yc_now(); if (yc_now() - since < 0.6) break; shot("keys-conflict"); phase = 11; break; }
            if (phase == 11) {
                if (S.shot_pending) break;
                ui_settings_test_close();
                ui_key_set(UI_K_NEW_THREAD, (cui_key_combo){ 0, CUI_KEY_NONE }, true);
                cleared = !ui_key_conflict(UI_K_NEW_THREAD) && ui_settings_test_conflicts() == 0;
                M.sidebar_view = VIEW_FILES;
                phase = 4; break;
            }
            fprintf(stderr, "selftest: keys old_none=%d fired=%d shown=%d conflict=%d cleared=%d\n", old_none, fired, shown, conflict, cleared);
            clear_env("YCODE_SELFTEST_KEYS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_ACPMCP") && yc_now() - S.step_t > 1.5) {
            /* F6: an ACP agent that takes HTTP MCP servers gets ycode's in session/new: it lists ycode's tools (read_thread...) */
            static int phase, listed;
            static double at;
            static int64_t proj;
            if (phase == 0) {
                if (!t) break;
                proj = t->project;
                M.select_next_new = proj;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = proj;
                m->s1 = yc_strdup("mock");
                m->s2 = yc_strdup("list the ycode tools");
                yc_core_send(m);
                at = yc_now(); phase = 1; break;
            }
            ui_thread *w = model_thread(M.selected);
            bool found = false;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_TEXT && w->items[i].text.p && strstr(w->items[i].text.p, "ycode tools:")) { found = true; listed = strstr(w->items[i].text.p, "read_thread") != NULL; }
            if (STILL_WAITING(!found, at, 20)) break;
            fprintf(stderr, "selftest: acpmcp listed=%d\n", listed);
            if (w) ui_cmd(CMD_DELETE_THREAD, 0, w->id, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_ACPMCP");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_BGTASKS") && yc_now() - S.step_t > 1.5) {
            /* F5: Claude's background shell shows its output (its file, named in its result); Codex's command left running is
             * stopped from its row (thread/backgroundTerminals: list, terminate) */
            static int phase, shown, listed, stopped, c_listed, c_stopped, whole;
            static double at;
            static int64_t proj;
            ui_thread *w = model_thread(M.selected);
            if (phase == 0 || phase == 3) {
                if (!t && !proj) break;
                if (!proj) proj = t->project;
                M.select_next_new = proj;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = proj;
                m->s1 = yc_strdup(phase == 0 ? "mock-claude" : "mock-codex");
                m->s2 = yc_strdup(phase == 0 ? "background long late" : "background");
                yc_core_send(m);
                at = yc_now(); phase++; break;
            }
            if (phase == 1) {   /* Claude's: listed (before its call is seen: "late"), opened */
                if (STILL_WAITING(!w || !w->bg || !strstr(w->bg, "bg1"), at, 20)) break;
                w->tray_open = true;
                ui_chat_test_bg_open(w->id, "bg1");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(ui_chat_test_bg_output() <= 0 || ui_chat_test_bg_command() < 300, at, 10)) break;
                whole = ui_chat_test_bg_command() >= 300;   /* the command whole (mock_claude's "long": 8 echos), not its 13-byte description */
                static double seen;
                if (!seen) seen = yc_now();
                if (yc_now() - seen < 0.8) break;   /* (scrolled to its end) */
                shown = ui_chat_test_bg_output() > 100;
                shot("bg-output");
                phase = 21; break;
            }
            if (phase == 21) {   /* Claude's stopped too (its stop_task control request): gone from the list before it would end (30 s) */
                if (S.shot_pending) break;
                c_listed = w && w->bg && strstr(w->bg, "\ts\t") != NULL;
                if (w) ui_cmd(CMD_BG_STOP, 0, w->id, "bg1", NULL, 0, 0);
                at = yc_now(); phase = 22; break;
            }
            if (phase == 22) {
                if (STILL_WAITING(w && w->bg && strstr(w->bg, "bg1"), at, 8)) break;
                c_stopped = !(w && w->bg && strstr(w->bg, "bg1"));
                phase = 3; break;
            }
            if (phase == 4) {   /* Codex's: listed as stoppable, stopped */
                if (STILL_WAITING(!w || !w->bg || !strstr(w->bg, "bgc-1"), at, 20)) break;
                listed = strstr(w->bg, "\ts\t") != NULL;
                ui_cmd(CMD_BG_STOP, 0, w->id, "bgc-1", NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(w && w->bg && strstr(w->bg, "bgc-1"), at, 10)) break;
                stopped = !(w && w->bg && strstr(w->bg, "bgc-1"));
                phase = 6; break;
            }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: bgtasks shown=%d listed=%d stopped=%d claude_listed=%d claude_stopped=%d whole=%d (%d)\n", shown, listed, stopped, c_listed, c_stopped,
                    whole, ui_chat_test_bg_command());
            clear_env("YCODE_SELFTEST_BGTASKS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_GITSTASH") && yc_now() - S.step_t > 1.5) {
            /* F7's stash: README.md changed, stashed (the file back as committed, one stash listed), its patch shown (shot
             * stash), popped (the change back, none listed) */
            static int phase, pushed, shown, popped;
            static double at;
            static int64_t root;
            char *path = yc_printf("%s/README.md", getenv("YCODE_SELFTEST"));
            size_t n = 0;
            char *text = yc_fs_read(path, 1 << 16, &n);
            bool changed = text && strstr(text, "stash me");
            free(text);
            if (phase == 0) {
                if (!t) { free(path); break; }
                root = t->root;
                FILE *f = fopen(path, "ab");
                if (f) { fputs("stash me\n", f); fclose(f); }
                ui_history_open(root);
                at = yc_now(); phase = 1; free(path); break;
            }
            if (phase == 1) { if (yc_now() - at < 1.0) { free(path); break; } ui_history_test_stash(YC_STASH_PUSH, NULL); at = yc_now(); phase = 2; free(path); break; }
            if (phase == 2) {
                if (STILL_WAITING(changed || ui_history_test_stashes() != 1, at, 15)) { free(path); break; }
                pushed = !changed && ui_history_test_stashes() == 1;
                ui_history_test_show_ref("stash@{0}");
                at = yc_now(); phase = 3; free(path); break;
            }
            if (phase == 3) {
                int lines = 0;
                ui_history_test(&lines);
                if (STILL_WAITING(lines < 5, at, 10)) { free(path); break; }
                shown = lines >= 5;
                if (yc_now() - at < 0.8) { free(path); break; }   /* (the dialog faded in) */
                shot("stash");
                phase = 4; free(path); break;
            }
            if (phase == 4) { if (S.shot_pending) { free(path); break; } ui_history_test_show_ref(""); ui_history_test_stash(YC_STASH_POP, "stash@{0}"); at = yc_now(); phase = 5; free(path); break; }
            if (phase == 5) {
                if (STILL_WAITING(!changed || ui_history_test_stashes() != 0, at, 15)) { free(path); break; }
                popped = changed && ui_history_test_stashes() == 0;
                phase = 9; free(path); break;
            }
            free(path);
            ui_history_open(0);
            fprintf(stderr, "selftest: gitstash pushed=%d shown=%d popped=%d\n", pushed, shown, popped);
            clear_env("YCODE_SELFTEST_GITSTASH");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALUSAGE") && yc_now() - S.step_t > 1.5) {
            /* F11 with a real agent (by hand, the person's quota; YCODE_AGENT claude-code or codex-cli, YCODE_TEST_MODEL a
             * cheap model): one short turn, then the settings' Usage page shows its windows (shot real-usage) */
            static int phase, done, windows, agents;
            static double at;
            static int64_t th, first;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (w) allow_all(w);
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup(getenv("YCODE_AGENT"));
                nm->s2 = yc_strdup("Reply only: ok.");
                nm->s4 = real_options();   /* the cheapest model, the lowest thinking (CLAUDE.md) */
                yc_core_send(nm);
                th = -1;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != first) th = t->id;
                if (STILL_WAITING(!(w && w->turn_count >= 1 && !ui_thread_busy(w)), at, 120)) break;
                done = w && w->turn_count >= 1;
                ui_usage_page_part(1);   /* the quota (the page opens on the statistics) */
                ui_settings_open(SET_PAGE_USAGE);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                ui_usage_test(&agents, &windows);
                if (STILL_WAITING(windows < 1, at, 20)) break;
                if (yc_now() - at < 0.8) break;
                shot("real-usage");
                phase = 3; break;
            }
            if (S.shot_pending) break;
            ui_settings_test_close();
            fprintf(stderr, "selftest: realusage done=%d agents=%d windows=%d\n", done, agents, windows);
            clear_env("YCODE_SELFTEST_REALUSAGE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_QUOTACLI") && yc_now() - S.step_t > 1.5) {
            /* batch 13 step 4: the CLIs asked their own way (MOCK_CLI_QUOTA: the mocks answer): Claude's get_usage, Codex's
             * account/rateLimits/read, agy's /usage, omp's usage --json; a second agy that spends tokens to answer is refused
             * (the guard). No session ran: every window is the CLI's own (shot usage-quota-cli) */
            static int phase, answered, errors;
            static double at;
            if (phase == 0) { ui_usage_page_part(1); ui_settings_open(SET_PAGE_USAGE); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                ui_usage_test_cli(&answered, &errors);
                if (STILL_WAITING(answered < 4 || errors < 1, at, 90)) break;   /* (five CLIs two at a time, under the full run's load) */
                if (yc_now() - at < 0.8) break;
                shot("usage-quota-cli");
                phase = 2; break;
            }
            if (S.shot_pending) break;
            ui_settings_test_close();
            fprintf(stderr, "selftest: quotacli answered=%d errors=%d\n", answered, errors);
            clear_env("YCODE_SELFTEST_QUOTACLI");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_QUOTA") && yc_now() - S.step_t > 1.5) {
            /* batch 13 step 3: the Usage page's quota over tests/mock_api.py (run.sh writes the profiles): GLM's windows, a
             * relay found by trying (new-api), a sub2api subscription, a refused key, a busy one (429), a mapping of its own;
             * the person's refresh (shot usage-quota) */
            static int phase, agents, windows, balances, auth, busy;
            static double at;
            if (phase == 0) { ui_usage_page_part(1); ui_settings_open(SET_PAGE_USAGE); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                ui_usage_test_quota(&agents, &windows, &balances, &auth, &busy);
                if (STILL_WAITING(agents < 8 || windows < 10 || balances < 4 || !auth || !busy, at, 30)) break;   /* (step 5: Volcengine, new-api's wallet) */
                if (yc_now() - at < 0.8) break;
                shot("usage-quota");
                phase = 10; break;
            }
            if (phase == 10) { if (S.shot_pending) break; ui_settings_test_scroll(5000); at = yc_now(); phase = 11; break; }
            if (phase == 11) {
                if (yc_now() - at < 0.6) break;
                shot("usage-quota-bottom");
                ui_cmd(CMD_QUOTA, 0, 0, "", NULL, 0, 0);   /* a refresh: answered again, nothing lost meanwhile */
                at = yc_now();
                phase = 2; break;
            }
            if (phase == 2) {
                if (S.shot_pending || yc_now() - at < 1.5) break;
                int a2, w2, b2, au2, bu2;
                ui_usage_test_quota(&a2, &w2, &b2, &au2, &bu2);
                windows = w2 < windows ? w2 : windows;
                phase = 3; break;
            }
            ui_settings_test_close();
            fprintf(stderr, "selftest: quota agents=%d windows=%d balances=%d auth=%d busy=%d\n", agents, windows, balances, auth, busy);
            clear_env("YCODE_SELFTEST_QUOTA");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_USAGESTATS") && yc_now() - S.step_t > 1.5) {
            /* batch 13: the Usage page's statistics over tests/usage_logs.py's home (YCODE_IMPORT_HOME): the core indexed them
             * (YCODE_USAGE_DELAY_MS soon); a week's figures, bars, calendar and ranking (shot usage-stats), then a year by
             * project: 53 weeks, forty projects and more in a list that scrolls (shot usage-stats-year) */
            static int phase, tiles, bars, rank, days, ybars, yrank, cbars;
            static float overflow;
            static double at;
            if (phase == 0) { ui_usage_page_part(0); ui_usage_test_set(1, 0); ui_settings_open(SET_PAGE_USAGE); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                ui_usage_test_stats(&tiles, &bars, &rank, &days);
                if (STILL_WAITING(tiles < 5 || bars < 7 || rank < 1 || days < 371, at, 20)) break;
                if (yc_now() - at < 1.0) break;   /* (the bars grown, the fade done) */
                shot("usage-stats");
                phase = 2; break;
            }
            if (phase == 2) { if (S.shot_pending) break; ui_settings_test_scroll(5000); at = yc_now(); phase = 20; break; }   /* the calendar and the ranking */
            if (phase == 20) {
                if (yc_now() - at < 0.8) break;
                overflow = ui_settings_test_overflow();   /* nothing wider than the page (a narrow window) */
                shot("usage-stats-bottom");
                phase = 21; break;
            }
            if (phase == 21) { if (S.shot_pending) break; ui_settings_test_scroll(1); ui_usage_test_set(3, 4); at = yc_now(); phase = 3; break; }
            if (phase == 3) {
                int t2, d2;
                ui_usage_test_stats(&t2, &ybars, &yrank, &d2);
                if (STILL_WAITING(ybars < 52 || yrank < 40, at, 10)) break;
                if (yc_now() - at < 1.0) break;
                shot("usage-stats-year");
                phase = 4; break;
            }
            if (phase == 4) { if (S.shot_pending) break; ui_usage_test_set(-1, 0); ui_usage_test_period(3, true); at = yc_now(); phase = 5; break; }   /* the last 30 days, its popover open */
            if (phase == 5) {
                int t2, r2, d2;
                ui_usage_test_stats(&t2, &cbars, &r2, &d2);
                if (STILL_WAITING(cbars != 30, at, 10)) break;
                if (yc_now() - at < 1.0) break;
                shot("usage-stats-period");   /* the presets and the months over the 30 days' bars */
                phase = 6; break;
            }
            if (S.shot_pending) break;
            ui_settings_test_close();
            fprintf(stderr, "selftest: usagestats tiles=%d bars=%d rank=%d days=%d year_bars=%d projects=%d custom_bars=%d overflow=%.0f\n", tiles, bars, rank, days, ybars, yrank, cbars, overflow);
            clear_env("YCODE_SELFTEST_USAGESTATS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_USAGE") && yc_now() - S.step_t > 1.5) {
            /* F11: the settings' Usage page after the mock Claude and Codex reported their limits (tests/run.sh runs it after
             * LIMITS): both agents listed with their windows (shot usage) */
            static int phase, agents, windows;
            static double at;
            if (phase == 0) { ui_usage_page_part(1); ui_settings_open(SET_PAGE_USAGE); at = yc_now(); phase = 1; break; }   /* (its quota part) */
            if (phase == 1) {
                ui_usage_test(&agents, &windows);
                if (STILL_WAITING(windows < 3, at, 10)) break;
                if (yc_now() - at < 0.8) break;
                shot("usage");
                phase = 2; break;
            }
            if (S.shot_pending) break;
            ui_settings_test_close();
            fprintf(stderr, "selftest: usage agents=%d windows=%d\n", agents, windows);
            clear_env("YCODE_SELFTEST_USAGE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TRANSLATE") && yc_now() - S.step_t > 1.5) {
            /* docs/design/agent/translation.md TR10: mock Claude's replies translated by mock Claude as a text job (translation.agent
             * mock-claude): pieces streamed, then done (shot translate-open); closed and opened again with no new job; the job's
             * flags (no session kept, no tools, no MCP, no settings, the empty folder); a slow one stopped; a failing one's error
             * (shot translate-error). YCODE_SELFTEST_TRANSLATE=2 (after a restart): the kept one shown as translated, opened with no
             * new job */
            static int phase, seq, saw_running, closed_ok, reopened_ok, flags_ok, stopped_ok, failed_ok, kept_ok, text_ok;
            static int64_t th;
            static double at;
            bool second = !strcmp(getenv("YCODE_SELFTEST_TRANSLATE"), "2");
            ui_thread *cur = model_thread(M.selected);
            const char *dd = getenv("YCODE_DATA_DIR");
            char *jobs_path = yc_printf("%s/mock-claude-text", dd ? dd : ".");
            size_t jl = 0;
            char *jobs = yc_fs_read(jobs_path, 1 << 20, &jl);
            free(jobs_path);
            int njobs = 0;
            for (size_t i = 0; jobs && i < jl; i++) njobs += jobs[i] == '\n';
            /* the thread whose first message has this in it, selected; its last reply's seq (0 none yet) */
            #define TR_FIND(words) do { \
                th = 0; seq = 0; \
                for (int i = 0; i < M.nthreads && !th; i++) if (M.threads[i]->title && strstr(M.threads[i]->title, words)) th = M.threads[i]->id; \
                ui_thread *x = th ? model_thread(th) : NULL; \
                if (x && M.selected != th) ui_select_thread(th); \
                for (int i = 0; x && !ui_thread_busy(x) && i < x->nitems; i++) \
                    if (x->items[i].kind == IT_TEXT && x->items[i].loaded && x->items[i].text.len) seq = x->items[i].seq; \
                st = th && seq ? ui_translate_test_state(th, seq, &text) : -1; \
            } while (0)
            const char *text = NULL;
            int st = th && seq ? ui_translate_test_state(th, seq, &text) : -1;
            if (phase == 0) {
                if (!cur) { free(jobs); break; }
                /* YCODE_TEST_TR_AGENT (by hand, the person's quota): a real agent translates, its cheapest model, lowest level */
                ui_pref_set_text(PREF_TEXT_TR_AGENT, getenv("YCODE_TEST_TR_AGENT") ? getenv("YCODE_TEST_TR_AGENT") : "mock-claude");
                ui_pref_set_text(PREF_TEXT_TR_LANG, getenv("YCODE_TEST_TR_LANG"));   /* (NULL: the interface's) */
                if (!second) ui_cmd(CMD_NEW_THREAD, cur->project, 0, "mock-claude", "echo: Hello **translation** `make`", 0, 0);
                at = yc_now(); phase = second ? 20 : 1; free(jobs); break;
            }
            if (phase == 1) {   /* the reply there: translated */
                TR_FIND("Hello **translation**");
                if (STILL_WAITING(!seq, at, 20)) { free(jobs); break; }
                ui_translate_test_open(th, seq, true);
                at = yc_now(); phase = 2; free(jobs); break;
            }
            if (phase == 2) {
                saw_running |= st == KIT_TR_RUNNING;
                if (STILL_WAITING(st != KIT_TR_OPEN || !text, at, 20)) { free(jobs); break; }
                text_ok = text && text[0] == '[' && strstr(text, "] Hello **translation** `make`") != NULL;
                const char *nl = jobs ? strchr(jobs, '\n') : NULL;
                char first[4096] = "";
                if (jobs && nl) yc_snprintf(first, sizeof first, "%.*s", (int)(nl - jobs), jobs);
                flags_ok = strstr(first, "\"--no-session-persistence\"") && strstr(first, "\"--tools=\"") && strstr(first, "\"--strict-mcp-config\"")
                        && strstr(first, "\"--setting-sources=\"") && strstr(first, "\"--system-prompt\"") && strstr(first, "agents/translation\"");
                if (yc_now() - at < 0.6) { free(jobs); break; }
                if (getenv("YCODE_TEST_TR_AGENT")) {   /* a real one: what it said, and no more */
                    fprintf(stderr, "selftest: translate real text=%s\n", text);
                    shot("translate-real");
                    clear_env("YCODE_SELFTEST_TRANSLATE");
                    S.step_t = yc_now() - 1.6;
                    free(jobs); break;
                }
                shot("translate-open");
                at = yc_now(); phase = 3; free(jobs); break;
            }
            if (S.shot_pending) { free(jobs); break; }
            if (phase == 3) { ui_translate_test_open(th, seq, false); at = yc_now(); phase = 4; free(jobs); break; }
            if (phase == 4) {   /* closed; then opened again: the one kept, no new job */
                if (yc_now() - at < 0.4) { free(jobs); break; }
                closed_ok = st == KIT_TR_CLOSED;
                ui_translate_test_open(th, seq, true);
                at = yc_now(); phase = 5; free(jobs); break;
            }
            if (phase == 5) {
                if (STILL_WAITING(st != KIT_TR_OPEN, at, 10)) { free(jobs); break; }
                if (yc_now() - at < 0.5) { free(jobs); break; }
                reopened_ok = st == KIT_TR_OPEN && njobs == 1;
                ui_cmd(CMD_NEW_THREAD, cur ? cur->project : 0, 0, "mock-claude", "echo: MOCK-SLOW a long reply that takes its time to translate", 0, 0);
                at = yc_now(); phase = 6; free(jobs); break;
            }
            if (phase == 6) {   /* a slow one: running, then stopped */
                TR_FIND("MOCK-SLOW");
                if (STILL_WAITING(!seq, at, 20)) { free(jobs); break; }
                if (st == KIT_TR_NONE && at > 0) { ui_translate_test_open(th, seq, true); at = -yc_now(); free(jobs); break; }
                if (STILL_WAITING(st != KIT_TR_RUNNING || !text || !*text, -at, 10)) { free(jobs); break; }   /* (a piece in: it streams) */
                ui_translate_test_stop(th, seq);
                at = yc_now(); phase = 7; free(jobs); break;
            }
            if (phase == 7) {
                TR_FIND("MOCK-SLOW");
                if (STILL_WAITING(st != KIT_TR_NONE, at, 10)) { free(jobs); break; }
                if (yc_now() - at < 1.0) { free(jobs); break; }   /* (not done meanwhile: it was ended) */
                stopped_ok = st == KIT_TR_NONE;
                ui_cmd(CMD_NEW_THREAD, cur ? cur->project : 0, 0, "mock-claude", "echo: MOCK-FAIL this one", 0, 0);
                at = yc_now(); phase = 8; free(jobs); break;
            }
            if (phase == 8) {   /* a failing one: its error shown */
                TR_FIND("MOCK-FAIL");
                if (STILL_WAITING(!seq, at, 20)) { free(jobs); break; }
                if (st == KIT_TR_NONE && at > 0) { ui_translate_test_open(th, seq, true); at = -yc_now(); free(jobs); break; }
                if (STILL_WAITING(st != KIT_TR_ERROR, -at, 10)) { free(jobs); break; }
                failed_ok = 1;
                if (yc_now() + at < 0.6) { free(jobs); break; }
                shot("translate-error");
                phase = 9; free(jobs); break;
            }
            if (phase == 9) { ui_settings_open(SET_PAGE_AGENTS); at = yc_now(); phase = 10; free(jobs); break; }   /* TR8's rows */
            if (phase == 10) {
                if (yc_now() - at < 0.8) { free(jobs); break; }
                shot("settings-translation");
                phase = 11; free(jobs); break;
            }
            if (phase == 11) {
                ui_settings_test_close();
                fprintf(stderr, "selftest: translate text=%d running=%d closed=%d reopened=%d flags=%d stopped=%d failed=%d jobs=%d\n",
                        text_ok, saw_running, closed_ok, reopened_ok, flags_ok, stopped_ok, failed_ok, njobs);
                clear_env("YCODE_SELFTEST_TRANSLATE");
                S.step_t = yc_now() - 1.6;
                free(jobs); break;
            }
            if (phase == 20) {   /* after a restart: the kept one known as translated, opened from the table */
                TR_FIND("Hello **translation**");
                if (STILL_WAITING(!seq || st != KIT_TR_CLOSED, at, 20)) { free(jobs); break; }
                ui_translate_test_open(th, seq, true);
                at = yc_now(); phase = 21; free(jobs); break;
            }
            if (phase == 21) {
                if (STILL_WAITING(st != KIT_TR_OPEN || !text, at, 10)) { free(jobs); break; }
                kept_ok = text && strstr(text, "] Hello **translation** `make`") != NULL;
                fprintf(stderr, "selftest: translate kept=%d jobs=%d\n", kept_ok, njobs);
                clear_env("YCODE_SELFTEST_TRANSLATE");
                S.step_t = yc_now() - 1.6;
                free(jobs); break;
            }
            free(jobs);
            #undef TR_FIND
            break;
        }
        if (getenv("YCODE_SELFTEST_SELTRANSLATE") && yc_now() - S.step_t > 1.5) {
            /* docs/design/agent/translation-select.md SL8: a selection translated by mock Claude (a text job) in a popover. A real
             * drag over a reply and its "Translate" (shot seltr-open); closed, the same text again: from the cache, no new job;
             * a slow one closed while it runs (the core's cancelled count); a failing one's error (shot seltr-error); RK_STATS'
             * seltr and textjob lines */
            static int phase, sel_ok, text_ok, cached_ok, stopped_ok, failed_ok, njobs_first;
            static int64_t th;
            static double at;
            static float x0, y0, x1, y1;
            static char sel_copy[512];
            ui_thread *cur = model_thread(M.selected);
            const char *dd = getenv("YCODE_DATA_DIR");
            char *jobs_path = yc_printf("%s/mock-claude-text", dd ? dd : ".");
            size_t jl = 0;
            char *jobs = yc_fs_read(jobs_path, 1 << 20, &jl);
            free(jobs_path);
            int njobs = 0;
            for (size_t i = 0; jobs && i < jl; i++) njobs += jobs[i] == '\n';
            free(jobs);
            const char *text = NULL;
            bool confirm = false;
            int st = ui_seltr_test_state(&text, &confirm);
            if (phase == 0) {
                if (!cur) break;
                ui_pref_set_text(PREF_TEXT_TR_AGENT, "mock-claude");
                ui_pref_set_text(PREF_TEXT_TR_LANG, NULL);
                ui_cmd(CMD_NEW_THREAD, cur->project, 0, "mock-claude", "echo: Selected words to translate here", 0, 0);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* the reply there, settled: dragged over */
                th = 0;
                for (int i = 0; i < M.nthreads && !th; i++) if (M.threads[i]->title && strstr(M.threads[i]->title, "Selected words")) th = M.threads[i]->id;
                ui_thread *x = th ? model_thread(th) : NULL;
                if (x && M.selected != th) ui_select_thread(th);
                int reply = 0;
                for (int i = 0; x && !ui_thread_busy(x) && i < x->nitems; i++) if (x->items[i].kind == IT_TEXT && x->items[i].text.len) reply = x->items[i].seq;
                float iy = 0, ih = 0;
                bool placed = reply && ui_chat_test_item_y(th, reply, &iy, &ih);
                if (STILL_WAITING(!placed || ih < 8, at, 20)) break;
                if (yc_now() - at < 1.0) break;
                cui_rect tx, bt;
                ui_chat_test_quote_rects(&tx, &bt);
                x0 = tx.x + 2; y0 = iy + 4; x1 = tx.x + tx.w - 4; y1 = iy + ih - 4;
                cui_input_mouse_move(ui, x0, y0); phase = 2; break;
            }
            if (phase == 2) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 3; break; }
            if (phase >= 3 && phase < 9) { float k = (float)(phase - 2) / 6; cui_input_mouse_move(ui, x0 + (x1 - x0) * k, y0 + (y1 - y0) * k); phase++; break; }
            if (phase == 9) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = yc_now(); phase = 10; break; }
            if (phase == 10) {   /* the bar under it: its second button, Translate */
                cui_rect tx, bt;
                bool btn = ui_chat_test_quote_rects(&tx, &bt);
                if (STILL_WAITING(!btn, at, 3)) break;
                sel_ok = strstr(ui_chat_test_selection(), "Selected words") != NULL;
                yc_snprintf(sel_copy, sizeof sel_copy, "%s", ui_chat_test_selection());   /* (asked again below: the same bytes) */
                cui_input_mouse_move(ui, bt.x + bt.w - 12, bt.y + bt.h / 2); phase = 11; break;
            }
            if (phase == 11) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 12; break; }
            if (phase == 12) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = yc_now(); phase = 13; break; }
            if (phase == 13) {
                if (STILL_WAITING(st != UI_TRS_DONE || !text, at, 20)) break;
                text_ok = text && strstr(text, "] Selected words to translate here") != NULL;
                if (yc_now() - at < 0.5) break;
                shot("seltr-open");
                njobs_first = njobs;
                phase = 14; break;
            }
            if (S.shot_pending) break;
            if (phase == 14) { ui_seltr_test_close(ui); at = yc_now(); phase = 15; break; }
            if (phase == 15) {   /* the same text again: the cache's */
                if (yc_now() - at < 0.3) break;
                ui_seltr_open(ui, sel_copy, strlen(sel_copy), (cui_rect){ 200, 200, 1, 16 });
                at = yc_now(); phase = 16; break;
            }
            if (phase == 16) {
                if (STILL_WAITING(st != UI_TRS_DONE, at, 5)) break;
                if (yc_now() - at < 0.5) break;
                cached_ok = njobs == njobs_first;
                ui_seltr_open(ui, "MOCK-SLOW a long one, closed while it runs", 42, (cui_rect){ 200, 200, 1, 16 });
                at = yc_now(); phase = 17; break;
            }
            if (phase == 17) {   /* a piece in: closed (as Esc) */
                if (STILL_WAITING(st != UI_TRS_RUNNING || !text || !*text, at, 10)) break;
                ui_seltr_test_close(ui);
                at = yc_now(); phase = 18; break;
            }
            if (phase == 18) {
                if (yc_now() - at < 0.5) break;
                stopped_ok = st == -1;
                ui_seltr_open(ui, "MOCK-FAIL this one", 18, (cui_rect){ 200, 200, 1, 16 });
                at = yc_now(); phase = 19; break;
            }
            if (phase == 19) {
                if (STILL_WAITING(st != UI_TRS_ERROR, at, 10)) break;
                failed_ok = 1;
                if (yc_now() - at < 0.5) break;
                shot("seltr-error");
                phase = 20; break;
            }
            if (phase == 20) { ui_seltr_test_close(ui); at = yc_now(); phase = 21; break; }
            if (phase == 21) {   /* the core's counts (RK_STATS: as of its first subscription, now) */
                const ui_res *sr = ui_res_use((yc_rkey){ RK_STATS, 0, 0, NULL }, YC_PRIO_VISIBLE);
                if (STILL_WAITING(sr->state != RS_READY, at, 5)) break;
                const char *ln = sr->blob ? strstr(sr->blob, "seltr\t") : NULL;
                unsigned long started = 0, done = 0, failed = 0, cancelled = 0, reused = 0;
                if (ln) sscanf(ln, "seltr\t%lu\t%lu\t%lu\t%lu\t%lu", &started, &done, &failed, &cancelled, &reused);
                bool lanes = sr->blob && strstr(sr->blob, "textjob\t") != NULL;
                stopped_ok = stopped_ok && cancelled >= 1;
                fprintf(stderr, "selftest: seltr sel=%d text=%d cached=%d stopped=%d failed=%d stats=%d jobs=%d\n", sel_ok, text_ok, cached_ok,
                        stopped_ok, failed_ok, ln && started == 3 && done == 1 && failed == 1 && reused == 1 && lanes, njobs);
                if (!ln || started != 3) fprintf(stderr, "selftest: seltr stats %.*s\n", ln ? (int)strcspn(ln, "\n") : 0, ln ? ln : "");
                clear_env("YCODE_SELFTEST_SELTRANSLATE");
                S.step_t = yc_now() - 1.6;
                break;
            }
            break;
        }
        if (getenv("YCODE_SELFTEST_TRANSLATE_SEND") && yc_now() - S.step_t > 1.5) {
            /* docs/design/agent/translation-send.md TS9: the person's messages translated by mock Claude (a text job) before mock
             * Claude gets them: the translation streamed and the agent given it (shot send-done-open); English goes as written; a
             * slow one stopped (shot send-failed), a message sent meanwhile held, the stopped one tried again: both go, in order;
             * a failing one sent as written; one steered into a running turn translated first; the settings (shot
             * settings-send-translation) */
            static int phase, agent_ok, states_ok, skip_ok, stopped_ok, held_ok, retry_ok, failed_ok, original_ok, steer_ok, saw_running;
            static int64_t th;
            static double at;
            ui_thread *cur = model_thread(M.selected);
            ui_thread *x = th ? model_thread(th) : NULL;
            const char *dd = getenv("YCODE_DATA_DIR");
            char *pp = yc_printf("%s/mock-claude-prompt.txt", dd ? dd : ".");
            size_t pl = 0;
            char *prompt = yc_fs_read(pp, 1 << 16, &pl);
            free(pp);
            /* the person's last message there (seq 0 none) and how its translation went */
            const ui_item *last = NULL;
            for (int i = 0; x && i < x->nitems; i++) if ((x->items[i].kind == IT_USER || x->items[i].kind == IT_STEER) && x->items[i].loaded) last = &x->items[i];
            const char *sent = NULL;
            int st = last ? ui_sent_test_state(x, last, &sent) : -1;
            bool busy = x && ui_thread_busy(x);
            #define SEND(words) ui_cmd(CMD_PROMPT, 0, th, words, NULL, 0, 0)
            #define PROMPT_IS(words) (prompt && !strcmp(prompt, words))
            if (phase == 0) {
                if (!cur) { free(prompt); break; }
                ui_pref_set_text(PREF_TEXT_TR_AGENT, "mock-claude");
                ui_pref_set(PREF_TRANSLATE_SEND, 1);
                ui_cmd(CMD_NEW_THREAD, cur->project, 0, "mock-claude", "修复这个测试 one", 0, 0);
                at = yc_now(); phase = 1; free(prompt); break;
            }
            if (phase == 1) {   /* its translation streamed, then the agent given it; the message shown as written */
                for (int i = 0; i < M.nthreads && !th; i++) if (M.threads[i]->title && strstr(M.threads[i]->title, "修复这个测试")) th = M.threads[i]->id;
                if (th && M.selected != th) ui_select_thread(th);
                saw_running |= st == YC_SEND_RUNNING;
                if (STILL_WAITING(st != YC_SEND_DONE || busy || !PROMPT_IS("[en] 修复这个测试 one"), at, 20)) { free(prompt); break; }
                agent_ok = 1;
                states_ok = saw_running && last && last->text.p && !strcmp(last->text.p, "修复这个测试 one") && sent && !strcmp(sent, "[en] 修复这个测试 one");
                if (yc_now() - at < 0.8) { free(prompt); break; }
                shot("send-done-open");
                SEND("plain english two");
                at = yc_now(); phase = 2; free(prompt); break;
            }
            if (S.shot_pending) { free(prompt); break; }
            if (phase == 2) {   /* English: as written, no translation */
                if (STILL_WAITING(!PROMPT_IS("plain english two") || busy, at, 20)) { free(prompt); break; }
                skip_ok = st == -1;
                SEND("慢 MOCK-SLOW 三");
                at = yc_now(); phase = 3; free(prompt); break;
            }
            if (phase == 3) {   /* a slow one: streaming, then stopped */
                if (STILL_WAITING(st != YC_SEND_RUNNING || !sent || !*sent, at, 20)) { free(prompt); break; }
                shot("send-translating");
                phase = 4; free(prompt); break;
            }
            if (phase == 4) { ui_cmd(CMD_CANCEL, 0, th, NULL, NULL, 0, 0); at = yc_now(); phase = 5; free(prompt); break; }
            if (phase == 5) {
                if (STILL_WAITING(st != YC_SEND_FAILED || busy, at, 10)) { free(prompt); break; }
                stopped_ok = PROMPT_IS("plain english two");
                if (yc_now() - at < 0.8) { free(prompt); break; }
                shot("send-failed");
                SEND("四 中文 four");   /* the stopped one not sent: this one waits */
                at = yc_now(); phase = 6; free(prompt); break;
            }
            if (phase == 6) {
                if (yc_now() - at < 1.5) { free(prompt); break; }
                held_ok = x && x->nqueue == 1 && PROMPT_IS("plain english two") && st == YC_SEND_FAILED;
                ui_cmd(CMD_TRANSLATE, 0, th, NULL, NULL, YC_TRANSLATE_SEND_RETRY, last ? last->seq : 0);
                at = yc_now(); phase = 7; free(prompt); break;
            }
            if (phase == 7) {   /* tried again: it goes, then the one held */
                if (STILL_WAITING(!PROMPT_IS("[en] 四 中文 four") || busy || (x && x->nqueue), at, 40)) { free(prompt); break; }
                int n = 0;
                for (int i = 0; x && i < x->nitems; i++) {
                    const char *s2 = NULL;
                    if (x->items[i].kind == IT_USER && x->items[i].loaded && ui_sent_test_state(x, &x->items[i], &s2) == YC_SEND_DONE && s2
                        && (!strcmp(s2, "[en] 慢 MOCK-SLOW 三") || !strcmp(s2, "[en] 四 中文 four"))) n++;
                }
                retry_ok = n == 2;
                SEND("失败 MOCK-FAIL 五");
                at = yc_now(); phase = 8; free(prompt); break;
            }
            if (phase == 8) {   /* a failing one: its error; sent as written */
                if (STILL_WAITING(st != YC_SEND_FAILED || busy, at, 20)) { free(prompt); break; }
                failed_ok = last && last->detail && strstr(last->detail, "mock failure") != NULL;
                ui_cmd(CMD_TRANSLATE, 0, th, NULL, NULL, YC_TRANSLATE_SEND_ORIGINAL, last ? last->seq : 0);
                at = yc_now(); phase = 9; free(prompt); break;
            }
            /* (a reply after the person's last message: its turn really over; "not busy" alone came between two of them, and
             * the steady turn then queued behind it, the steer going into the turn before) */
            bool replied = false, steady_tool = false;
            for (int i = 0; x && last && i < x->nitems; i++) {
                if (x->items[i].seq <= last->seq) continue;
                replied |= x->items[i].kind == IT_TEXT;
                steady_tool |= x->items[i].kind == IT_TOOL && x->items[i].title && strstr(x->items[i].title, "sleep 2");
            }
            if (phase == 9) {
                if (STILL_WAITING(!PROMPT_IS("失败 MOCK-FAIL 五") || busy || !replied, at, 20)) { free(prompt); break; }
                original_ok = st == YC_SEND_ORIGINAL;
                SEND("steady");   /* a turn that takes a while: one steered into it */
                at = yc_now(); phase = 10; free(prompt); break;
            }
            if (phase == 10) {   /* steered in once the steady turn is under way (its Bash tool shown) */
                if (STILL_WAITING(!busy || !steady_tool || !PROMPT_IS("steady"), at, 10)) { free(prompt); break; }
                ui_cmd(CMD_PROMPT, 0, th, "插话 六", NULL, 1, 0);
                at = yc_now(); phase = 11; free(prompt); break;
            }
            if (phase == 11) {   /* its reply has what was steered in, translated */
                const char *reply = NULL;
                for (int i = 0; x && i < x->nitems; i++) if (x->items[i].kind == IT_TEXT && x->items[i].loaded) reply = x->items[i].text.p;
                if (STILL_WAITING(busy || !reply || !strstr(reply, "first"), at, 20)) { free(prompt); break; }
                steer_ok = reply && strstr(reply, "first / [en] 插话 六") != NULL && last && last->kind == IT_STEER && st == YC_SEND_DONE;
                ui_settings_open(SET_PAGE_AGENTS);
                at = yc_now(); phase = 12; free(prompt); break;
            }
            if (phase == 12) {
                if (yc_now() - at < 0.8) { free(prompt); break; }
                shot("settings-send-translation");
                phase = 13; free(prompt); break;
            }
            if (phase == 13) {
                ui_settings_test_close();
                ui_pref_set(PREF_TRANSLATE_SEND, 0);
                fprintf(stderr, "selftest: sendtr agent=%d states=%d skip=%d stopped=%d held=%d retry=%d failed=%d original=%d steer=%d\n",
                        agent_ok, states_ok, skip_ok, stopped_ok, held_ok, retry_ok, failed_ok, original_ok, steer_ok);
                clear_env("YCODE_SELFTEST_TRANSLATE_SEND");
                S.step_t = yc_now() - 1.6;
            }
            free(prompt);
            #undef SEND
            #undef PROMPT_IS
            break;
        }
        if (getenv("YCODE_SELFTEST_SKILLREP") && yc_now() - S.step_t > 1.5) {
            /* J30: what running agents report merged into the Skills page's table (a fake HOME with pdf, as SKILLS): mock
             * Claude's pdf (user) marks the folder's row, its synced-skill (claude.ai sync) is a row of its own, its
             * code-review (user, no folder: a command) is not; mock Codex's mock-skill is a row with its folder */
            static int phase, merged, synced, codex, left;
            static double at;
            if (!t) break;
            if (phase == 0) {
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "hello", 0, 0);
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-codex", "hello", 0, 0);
                ui_settings_open(SET_PAGE_SKILLS);
                at = yc_now(); phase = 1; break;
            }
            char rep[160];
            bool folder = false, f2 = false, f3 = false;
            bool has_pdf = ui_skill_test_row("pdf", rep, sizeof rep, &folder) && strstr(rep, "mock-claude");
            char rep2[160], rep3[160];
            bool has_sync = ui_skill_test_row("synced-skill", rep2, sizeof rep2, &f2) && strstr(rep2, "mock-claude");
            bool has_cx = ui_skill_test_row("mock-skill", rep3, sizeof rep3, &f3) && strstr(rep3, "mock-codex");
            if (phase == 1) {
                if (STILL_WAITING(!(has_pdf && has_sync && has_cx), at, 30)) break;
                merged = has_pdf && folder;
                synced = has_sync && !f2;
                codex = has_cx && f3;
                char r4[160];
                bool f4;
                left = !ui_skill_test_row("code-review", r4, sizeof r4, &f4);
                if (yc_now() - at < 0.8) break;
                shot("skills-reported");
                phase = 2; break;
            }
            if (S.shot_pending) break;
            ui_settings_test_close();
            fprintf(stderr, "selftest: skillrep merged=%d synced=%d codex=%d command_left=%d\n", merged, synced, codex, left);
            clear_env("YCODE_SELFTEST_SKILLREP");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MCPOFF") && yc_now() - S.step_t > 1.5) {
            /* J43: a CLI's own servers turned off in ycode's sessions (a fake HOME: Claude's fs and keep, Codex's
             * node_repl and pencil). The page lists Codex's; fs and pencil turned off there: mock Claude gets keep (strict),
             * not fs; mock Codex's thread has pencil off, node_repl not; both on again after (shot mcp-off) */
            static int phase, listed, shown_off, claude_ok, codex_ok;
            static double at;
            static int64_t th;
            if (!t) break;
            if (phase == 0) { ui_settings_open(SET_PAGE_MCP); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                int cl = 0;
                ui_mcp_test(&cl);
                if (STILL_WAITING(cl < 2 || ui_mcp_test_codex() < 2, at, 15)) break;
                listed = cl >= 2 && ui_mcp_test_codex() >= 2;
                ui_mcp_test_own_set("claude", "fs", false);
                ui_mcp_test_own_set("codex", "pencil", false);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                bool both = ui_mcp_test_own_off("claude", "fs") && ui_mcp_test_own_off("codex", "pencil");
                if (STILL_WAITING(!both, at, 10)) break;
                shown_off = both && !ui_mcp_test_own_off("claude", "keep") && !ui_mcp_test_own_off("codex", "node_repl");
                if (yc_now() - at < 0.8) break;
                shot("mcp-off");
                phase = 3; break;
            }
            if (phase == 3) {   /* (Claude's servers read again after the change: a moment before the session) */
                if (S.shot_pending) break;
                ui_settings_test_close();
                if (yc_now() - at < 2.5) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "list mcp servers", 0, 0);
                th = t->id;
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4 || phase == 5) {
                ui_thread *w = t && t->id != th ? model_thread(t->id) : NULL;
                const char *reply = NULL;
                for (int i = w ? w->nitems - 1 : -1; i >= 0 && !reply; i--)
                    if (w->items[i].kind == IT_TEXT && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "mcp servers:")) reply = w->items[i].text.p;
                if (STILL_WAITING(!reply, at, 40)) break;
                if (phase == 4) {
                    claude_ok = reply && strstr(reply, "keep(") && !strstr(reply, "fs(") && strstr(reply, "strict");
                    if (!claude_ok && reply) fprintf(stderr, "selftest: mcpoff claude reply %s\n", reply);
                    th = t->id;
                    M.select_next_new = t->project;
                    ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-codex", "list mcp servers", 0, 0);
                    at = yc_now(); phase = 5; break;
                }
                codex_ok = reply && strstr(reply, "pencil(off)") && !strstr(reply, "node_repl(off)");
                if (!codex_ok && reply) fprintf(stderr, "selftest: mcpoff codex reply %s\n", reply);
                ui_mcp_test_own_set("claude", "fs", true);
                ui_mcp_test_own_set("codex", "pencil", true);
                phase = 9; break;
            }
            fprintf(stderr, "selftest: mcpoff listed=%d shown_off=%d claude=%d codex=%d\n", listed, shown_off, claude_ok, codex_ok);
            clear_env("YCODE_SELFTEST_MCPOFF");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_MCPLOGIN") && yc_now() - S.step_t > 1.5) {
            /* J45: a Codex server's OAuth login through Codex (mock Codex's app-server): Codex's remote (a url) flagged,
             * "Log in" asks it, the page to open shown (shot mcp-login), then done */
            static int phase, http, address, done;
            static double at;
            if (phase == 0) { ui_settings_open(SET_PAGE_MCP); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING(ui_mcp_test_codex() < 1, at, 15)) break;
                http = ui_mcp_test_http("remote") && !ui_mcp_test_http("local");
                ui_mcp_test_login_start("mock-codex", "remote");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(ui_mcp_test_login() < 2, at, 20)) break;
                address = ui_mcp_test_login() == 2;
                if (yc_now() - at < 0.8) break;   /* (the settings faded in) */
                shot("mcp-login");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                if (STILL_WAITING(ui_mcp_test_login() != 3, at, 20)) break;
                done = ui_mcp_test_login() == 3;
                phase = 4; break;
            }
            ui_settings_test_close();
            fprintf(stderr, "selftest: mcplogin http=%d address=%d done=%d\n", http, address, done);
            clear_env("YCODE_SELFTEST_MCPLOGIN");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALMCPHTTP") && yc_now() - S.step_t > 1.5) {
            /* "test connection" over HTTP against a real MCP server (by hand: YCODE_TEST_MCP_URL, e.g. one made with the
             * official SDK's Streamable HTTP transport): connected, its tools counted (shot real-mcp-http) */
            static int phase, ok, tools;
            static double at;
            const char *url = getenv("YCODE_TEST_MCP_URL");
            if (phase == 0) {
                if (!url) { phase = 9; break; }
                yc_msg *m = yc_msg_new(CMD_MCP);
                m->i1 = YC_MCP_SET;
                char *j = yc_printf("{\"name\":\"realhttp\",\"transport\":\"http\",\"url\":\"%s\",\"enabled\":false}", url);
                m->blob = j;
                m->nblob = strlen(j);
                yc_core_send(m);
                ui_settings_open(SET_PAGE_MCP);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (yc_now() - at < 1.0) break;
                yc_msg *m = yc_msg_new(CMD_MCP);
                m->i1 = YC_MCP_TEST;
                m->s1 = yc_strdup("realhttp");
                yc_core_send(m);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                const char *st = ui_mcp_test_seen("realhttp");
                bool settled = st && !strstr(st, "core-mcp-testing");
                if (STILL_WAITING(!settled, at, 40)) break;
                ok = st && strstr(st, "core-mcp-test-ok") != NULL;
                const char *sep = st ? strchr(st, '\x1f') : NULL;
                tools = sep ? atoi(sep + 1) : -1;
                if (!ok) fprintf(stderr, "selftest: realmcphttp status %s\n", st ? st : "-");
                if (yc_now() - at < 0.5) break;
                shot("real-mcp-http");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                yc_msg *m = yc_msg_new(CMD_MCP);   /* (taken out of the library again) */
                m->i1 = YC_MCP_DELETE;
                m->s1 = yc_strdup("realhttp");
                yc_core_send(m);
                ui_settings_test_close();
                phase = 9; break;
            }
            fprintf(stderr, "selftest: realmcphttp ok=%d tools=%d\n", ok, tools);
            clear_env("YCODE_SELFTEST_REALMCPHTTP");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_CAPS") && yc_now() - S.step_t > 1.5) {
            /* B5: a 65th tab is not opened and that is said (the toast's text); B6: a folder of 4100 files (tests/run.sh) lists
             * 4096 and says how many more */
            static int phase, tabs, said, listed, more;
            static double at;
            if (!t) break;
            if (phase == 0) {
                int64_t at_root = model_root_by_path(getenv("YCODE_SELFTEST"));
                for (int i = 0; i < 70; i++) { char rel[32]; yc_snprintf(rel, sizeof rel, "many/f%02d.txt", i); ui_tab_open_file(at_root ? at_root : t->root, rel, false); }
                tabs = M.ntabs;
                said = M.toast_text && !strcmp(M.toast_text, TR(tabs_too_many));
                for (int i = M.ntabs - 1; i >= 0; i--) if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strncmp(M.tabs[i].path, "many/", 5)) ui_tab_close(i);
                ui_tab_open_file(at_root ? at_root : t->root, "README.md", false);   /* the project's own folder current (t may be in a worktree): the panel follows it */
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (yc_now() - at < 0.5) break;
                ui_show_files(model_current_root());
                M.files.open = realloc(M.files.open, sizeof(char *) * (size_t)(M.files.nopen + 1));
                M.files.open[M.files.nopen++] = yc_strdup("big");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                more = ui_files_test_more("big", &listed);
                if (STILL_WAITING(more <= 0, at, 20)) break;
                phase = 9; break;
            }
            fprintf(stderr, "selftest: caps tabs=%d said=%d listed=%d more=%d\n", tabs, said, listed, more);
            clear_env("YCODE_SELFTEST_CAPS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_INDENT") && yc_now() - S.step_t > 1.5) {   /* T8: a thread row a level in from its project's heading */
            float head = 0, child = 0;
            ui_threadlist_test_indent(&head, &child);
            fprintf(stderr, "selftest: indent head=%.0f child=%.0f ok=%d\n", head, child, head > 0 && child - head >= KIT_CHILD_INDENT);
            clear_env("YCODE_SELFTEST_INDENT");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_WTPREFS") && yc_now() - S.step_t > 1.5) {
            /* worktree step 3: the branch prefix and the location set (the settings' text fields); a worktree thread made: its
             * branch starts with the prefix, its folder is under the location; both back to their defaults after */
            static int phase, branch_ok, where_ok, icon;
            static double at;
            static int64_t th;
            const char *where = getenv("YCODE_TEST_WT_LOCATION");
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t || !where) { phase = 9; break; }
                ui_pref_set_text(PREF_TEXT_WT_PREFIX, "agent/");
                ui_pref_set_text(PREF_TEXT_WT_LOCATION, where);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (yc_now() - at < 0.5) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "a prefixed worktree", 1, 0);
                th = -t->id;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (th < 0 && t && t->id != -th) th = t->id;
                bool ready = w && w->wt_state == YC_WT_READY && w->branch && w->worktree;
                if (STILL_WAITING(!ready, at, 30)) break;
                branch_ok = w && w->branch && !strncmp(w->branch, "agent/", 6);
                where_ok = w && w->worktree && !strncmp(w->worktree, where, strlen(where));
                if (!branch_ok || !where_ok) fprintf(stderr, "selftest: wtprefs branch=%s folder=%s\n", w && w->branch ? w->branch : "-", w && w->worktree ? w->worktree : "-");
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* the status bar's branch item with the worktree's icon */
                if (yc_now() - at < 0.5) break;
                icon = ui_chrome_test_status_wt();
                ui_pref_set_text(PREF_TEXT_WT_PREFIX, NULL);
                ui_pref_set_text(PREF_TEXT_WT_LOCATION, NULL);
                phase = 9; break;
            }
            fprintf(stderr, "selftest: wtprefs branch_ok=%d where_ok=%d icon=%d\n", branch_ok, where_ok, icon);
            clear_env("YCODE_SELFTEST_WTPREFS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_WTCAN") && yc_now() - S.step_t > 1.5) {
            /* worktree step 3: the project is itself a linked worktree (tests/run.sh): a draft's "new worktree" not offered,
             * why said in the menu (shot wt-cannot) */
            static int phase, said;
            static double at;
            ui_project *p = t ? model_project(t->project) : NULL;
            if (phase == 0) {
                if (!p) break;
                ui_new_thread(p->id, false);
                ui_composer_test_where();
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(!ui_composer_test_wt_no(), at, 15)) break;
                said = ui_composer_test_wt_no();
                if (yc_now() - at < 0.8) break;
                shot("wt-cannot");
                phase = 2; break;
            }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: wtcan said=%d\n", said);
            clear_env("YCODE_SELFTEST_WTCAN");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_WTROW") && yc_now() - S.step_t > 1.5) {
            /* worktree step 4/5: the Git view's worktree row: hovered, "Open" (shot wt-row); pressed, its thread selected; its
             * menu's "update to the base" after the base moved on: done (the core's note) */
            static int phase, shown, opened, updated;
            static double at;
            static int64_t th, other;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (w) allow_all(w);
            int row = w && w->worktree ? ui_git_test_tree_row(w->worktree) : -1;
            if (phase == 0) {
                if (!t) break;
                other = t->id;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "a worktree row", 1, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != -th) th = t->id;
                if (STILL_WAITING(!(w && w->wt_state == YC_WT_READY && w->turn_count >= 1 && !ui_thread_busy(w)), at, 30)) break;
                M.sidebar_view = VIEW_GIT; M.sidebar_shown = true;
                ui_load_root_changes(model_current_root());
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* listed: hovered */
                if (STILL_WAITING(row < 0, at, 20)) break;
                ui_git_test_tree_hover(row);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (yc_now() - at < 0.6) break;
                shown = ui_git_test_tree_open_shown();
                shot("wt-row");
                phase = 4; break;
            }
            if (phase == 4) {   /* another thread selected, then "Open": its thread */
                if (S.shot_pending) break;
                ui_git_test_tree_hover(-1);
                ui_select_thread(other);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* (selecting a thread shows another sidebar view: the Git view again, on the project's folder) */
                if (yc_now() - at < 0.5) break;
                if (M.sidebar_view != VIEW_GIT) { M.sidebar_view = VIEW_GIT; ui_load_root_changes(model_current_root()); }
                if (STILL_WAITING(row < 0, at, 15)) break;
                ui_git_test_tree_open(row);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (STILL_WAITING(M.selected != th, at, 5)) break;
                opened = M.selected == th;
#ifndef _WIN32
                char *cmd = yc_printf("cd '%s' && echo moved > base-%lld.txt && git add base-%lld.txt && git -c user.email=t@t -c user.name=t commit -qm 'base moves on'", getenv("YCODE_SELFTEST"), (long long)th, (long long)th);
                if (system(cmd) != 0) fprintf(stderr, "selftest: wtrow commit failed\n");
                free(cmd);
#endif
                ui_git_test_tree_back(row, YC_WT_UPDATE);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                bool noted = false;
                for (int i = 0; w && i < w->nitems; i++)
                    noted |= w->items[i].kind == IT_INFO && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "core-wt-updated");
                if (STILL_WAITING(!noted, at, 30)) break;
                char path[1100];
                yc_snprintf(path, sizeof path, "%s/base-%lld.txt", w ? w->worktree : "", (long long)th);
                updated = noted && yc_fs_exists(path);
                phase = 9; break;
            }
            fprintf(stderr, "selftest: wtrow shown=%d opened=%d updated=%d\n", shown, opened, updated);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 1, 0);
            clear_env("YCODE_SELFTEST_WTROW");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_WTDELBRANCH") && yc_now() - S.step_t > 1.5) {
            /* worktree step 5: a worktree thread whose branch has a commit of its own; deleted with "and its branch": the
             * branch gone too (only this asks for -D) */
            static int phase, offered, gone;
            static double at;
            static int64_t th;
            static char branch[128], repo[1024];
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (w) allow_all(w);   /* (the mock's requests answered) */
            if (phase == 0) {
                if (!t) break;
                yc_snprintf(repo, sizeof repo, "%s", getenv("YCODE_SELFTEST"));
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "a worktree with a commit", 1, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != -th) th = t->id;
                if (STILL_WAITING(!(w && w->wt_state == YC_WT_READY && w->turn_count >= 1 && !ui_thread_busy(w)), at, 30)) break;
                if (!w) { phase = 9; break; }
                yc_snprintf(branch, sizeof branch, "%s", w->branch ? w->branch : "");
#ifndef _WIN32
                char *cmd = yc_printf("git -C '%s' add -A && git -C '%s' -c user.email=t@t -c user.name=t commit -qm own", w->worktree, w->worktree);
                if (system(cmd) != 0) fprintf(stderr, "selftest: wtdelbranch commit failed\n");
                free(cmd);
#endif
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) { if (yc_now() - at < 1.0) break; ui_delete_thread(w); at = yc_now(); phase = 3; break; }
            if (phase == 3) {   /* the dialog: offered (its commit counted), answered with the branch */
                if (STILL_WAITING(!ui_delete_test_open(), at, 5)) break;
                offered = 1;
                ui_delete_test_answer_branch();
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                char *ref = yc_printf("%s/.git/refs/heads/%s", repo, branch);
                bool there = yc_fs_exists(ref);
                free(ref);
                if (STILL_WAITING(there, at, 20)) break;
                char *pk = yc_printf("%s/.git/packed-refs", repo);   /* (packed: looked for there too) */
                size_t n = 0;
                char *packed = yc_fs_read(pk, 1 << 20, &n);
                gone = !there && !(packed && branch[0] && strstr(packed, branch));
                free(packed);
                free(pk);
                phase = 9; break;
            }
            fprintf(stderr, "selftest: wtdelbranch offered=%d gone=%d\n", offered, gone);
            clear_env("YCODE_SELFTEST_WTDELBRANCH");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_GITHIST") && yc_now() - S.step_t > 1.5) {
            /* F7 (a repository left mid-merge by run.sh: README.md in conflict): the recent commits listed and one's patch
             * shown (shot history); the conflict listed, both sides kept: the file has both, no markers, and is staged */
            static int phase, listed, patch, found, merged;
            static double at;
            static int64_t root;
            if (phase == 0) {
                if (!t) break;
                root = t->root;
                ui_history_open(root);
                at = yc_now(); phase = 1; break;
            }
            int lines = 0;
            if (phase == 1) {
                if (STILL_WAITING(ui_history_test(&lines) < 2, at, 15)) break;   /* init, main */
                listed = 1;
                ui_history_test_show(0);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                ui_history_test(&lines);
                if (STILL_WAITING(lines < 5, at, 15)) break;
                patch = 1;
                shot("history");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                ui_history_open(0);
                ui_conflicts_open(root, "README.md");
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(ui_conflicts_test_built() < 1, at, 15)) break;
                found = ui_conflicts_test_built() == 1;
                shot("conflicts");
                phase = 5; break;
            }
            if (phase == 5) {
                if (S.shot_pending) break;
                yc_msg *m = yc_msg_new(CMD_CONFLICT_TAKE);
                m->ver = (uint64_t)root;
                m->s1 = yc_strdup("README.md");
                m->i1 = 0;
                m->seq = 2;
                yc_core_send(m);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                char *path = yc_printf("%s/README.md", getenv("YCODE_SELFTEST"));
                size_t n = 0;
                char *text = yc_fs_read(path, 1 << 16, &n);
                free(path);
                bool both = text && strstr(text, "from main") && strstr(text, "from other") && !strstr(text, "<<<<<<<");
                free(text);
                char *argv[] = { "git", "diff", "--name-only", "--diff-filter=U", NULL };
                char *out = NULL;
                yc_run(getenv("YCODE_SELFTEST"), argv, NULL, &out, 4096);
                bool staged = out && !*out;
                free(out);
                if (STILL_WAITING(!(both && staged), at, 15)) break;
                merged = 1;
                phase = 7; break;
            }
            fprintf(stderr, "selftest: githist listed=%d patch=%d found=%d merged=%d\n", listed, patch, found, merged);
            clear_env("YCODE_SELFTEST_GITHIST");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_EXPORT") && yc_now() - S.step_t > 1.5) {
            /* F9: the conversation exported (as the save dialog would say where): the file has its message and answer */
            static int phase, ok;
            static double at;
            static char path[1024];
            if (phase == 0) {
                if (!t) break;
                yc_snprintf(path, sizeof path, "%s/export.md", getenv("YCODE_DATA_DIR"));
                yc_fs_remove(path, NULL);
                ui_cmd(CMD_EXPORT_THREAD, 0, t->id, path, NULL, 0, 0);
                at = yc_now(); phase = 1; break;
            }
            size_t n = 0;
            char *text = yc_fs_read(path, 1 << 20, &n);
            bool good = text && strstr(text, "## You") && strstr(text, "## Agent") && strstr(text, "**Tool:**");
            free(text);
            if (STILL_WAITING(!good, at, 10)) break;
            ok = 1;
            fprintf(stderr, "selftest: export ok=%d\n", ok);
            clear_env("YCODE_SELFTEST_EXPORT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_IMGSHRINK") && yc_now() - S.step_t > 1.5) {
            /* F12: a 3000 x 2000 picture attached to a message goes to the agent shrunk: a PNG of at most 1568 a side, beside
             * the pasted pictures */
            static int phase, shrunk;
            static double at;
            static char out[1024];
            if (phase == 0) {
                if (!t) break;
                uint32_t w = 3000, h = 2000;
                uint8_t *px = calloc((size_t)w * h, 4);
                for (size_t i = 0; px && i < (size_t)w * h; i++) { px[i * 4] = (uint8_t)(i % 251); px[i * 4 + 3] = 255; }
                size_t n = 0;
                uint8_t *png = px ? yc_png_encode(px, w, h, &n) : NULL;
                char *path = yc_printf("%s/big.png", getenv("YCODE_DATA_DIR"));
                FILE *f = fopen(path, "wb");
                if (f && png) { fwrite(png, 1, n, f); }
                if (f) fclose(f);
                free(png); free(px);
                char *files = yc_printf("[\"%s\"]", path);
                M.select_next_new = t->project;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = t->project;
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_strdup("look at this picture");
                m->s3 = files;
                yc_core_send(m);
                free(path);
                at = yc_now(); phase = 1; break;
            }
            char *dir = yc_printf("%s/attach", getenv("YCODE_DATA_DIR"));
            uv_fs_t req;
            bool found = false;
            if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
                uv_dirent_t e;
                while (uv_fs_scandir_next(&req, &e) != UV_EOF)
                    if (!strncmp(e.name, "shrunk-", 7)) { yc_snprintf(out, sizeof out, "%s/%s", dir, e.name); found = true; }
            }
            uv_fs_req_cleanup(&req);
            free(dir);
            if (STILL_WAITING(!found, at, 15)) break;
            size_t n = 0;
            char *data = yc_fs_read(out, 16 << 20, &n);
            uint32_t w = 0, h = 0;
            if (data && n > 24 && !memcmp(data + 12, "IHDR", 4)) {
                const uint8_t *d = (const uint8_t *)data;
                w = (uint32_t)d[16] << 24 | (uint32_t)d[17] << 16 | (uint32_t)d[18] << 8 | d[19];
                h = (uint32_t)d[20] << 24 | (uint32_t)d[21] << 16 | (uint32_t)d[22] << 8 | d[23];
            }
            free(data);
            shrunk = w == 1568 && h > 1000 && h <= 1568;
            fprintf(stderr, "selftest: imgshrink shrunk=%d (%ux%u)\n", shrunk, w, h);
            clear_env("YCODE_SELFTEST_IMGSHRINK");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_CSVTABLE") && yc_now() - S.step_t > 1.5) {
            /* F14: a CSV file (500 rows, 6 columns, a quoted cell with a comma and a newline) shown as a table (shot csv) */
            static int phase, ok;
            static double at;
            if (phase == 0) {
                if (!t) break;
                char *path = yc_printf("%s/data.csv", getenv("YCODE_SELFTEST"));
                FILE *f = fopen(path, "w");
                if (f) {
                    fputs("id,name,city,score,when,note\n", f);
                    for (int i = 1; i <= 500; i++) fprintf(f, "%d,Person %d,City %d,%d,2026-12-%02d,%s\n", i, i, i % 37, i * 7 % 100, i % 28 + 1, i == 3 ? "\"a, b\nc\"" : "ok");
                    fclose(f);
                }
                free(path);
                ui_tab_open_file(t->root, "data.csv", false);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                ui_tab *tab = ui_tab_active();
                if (tab && tab->kind == TAB_FILE && tab->path && !strcmp(tab->path, "data.csv")) tab->mode = FILE_MODE_PREVIEW;
                int rows, cols;
                ui_files_test_csv(&rows, &cols);
                if (STILL_WAITING(rows != 501, at, 15)) break;
                ok = cols == 6;
                shot("csv");
                phase = 2; break;
            }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: csv ok=%d\n", ok);
            clear_env("YCODE_SELFTEST_CSVTABLE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_BUILTINTHEMES") && yc_now() - S.step_t > 1.5) {
            /* the built-in themes after Night and Day, each chosen for its look in turn: the window takes its accent and its
             * card (shot theme-<id>, README.md open); then the dark look's theme menu open in the settings, all of them
             * listed (shot themes-menu; run it at 900x700 to see the menu stay inside the window) */
            static int i, shown, phase;
            static double at;
            const yc_theme_tokens *more;
            int n = yc_themes_more(&more);
            if (S.shot_pending) break;
            if (i < n) {
                const yc_theme_tokens *t = &more[i];
                if (phase == 0) {
                    ui_pref_set_theme(t->dark, t->id);
                    ui_set_theme_mode(ui, t->dark ? 1 : 0);
                    at = yc_now(); phase = 1;
                } else if (phase == 1) {
                    bool on = (yc_argb(ui_pal()->accent) & 0xFFFFFF) == (yc_argb(t->accent) & 0xFFFFFF)
                              && (yc_argb(ui_pal()->editor_bg) & 0xFFFFFF) == (yc_argb(t->card) & 0xFFFFFF);
                    if (STILL_WAITING(!on, at, 10)) break;
                    shown += on;
                    at = yc_now(); phase = 2;
                } else if (yc_now() - at > 0.4) {   /* the switch's fade done */
                    char name[64];
                    yc_snprintf(name, sizeof name, "theme-%s", t->id);
                    shot(name);
                    i++; phase = 0;
                }
                break;
            }
            if (phase == 0) {
                ui_set_theme_mode(ui, 1);
                ui_settings_open(SET_PAGE_APPEARANCE);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) { if (yc_now() - at > 0.6) { ui_settings_test_theme_menu(true); at = yc_now(); phase = 2; } break; }
            if (phase == 2) { if (yc_now() - at > 0.5) { shot("themes-menu"); phase = 3; } break; }
            ui_settings_test_close();
            ui_pref_set_theme(true, ""); ui_pref_set_theme(false, "");
            ui_set_theme_mode(ui, 0);
            fprintf(stderr, "selftest: builtin themes %d of %d shown\n", shown, n);
            clear_env("YCODE_SELFTEST_BUILTINTHEMES");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_THEMES") && yc_now() - S.step_t > 1.5) {
            /* S6: <data>/themes with a good theme ("ocean", accent #FF00AA), a broken one and 20 more: the good one chosen for the
             * dark look shows its accent; the broken one listed with its reason; the file's accent changed: the window's too,
             * no restart; the file deleted: the built-in theme again (shot themes, the settings' Appearance page) */
            static int phase, chosen, bad, live, back;
            static double at;
            char *dir = yc_printf("%s/themes", getenv("YCODE_DATA_DIR"));
            char *good = yc_printf("%s/ocean.json", dir);
            uint32_t acc = yc_argb(ui_pal()->accent) & 0xFFFFFF;
            if (phase == 0) {
                yc_fs_mkdirs(dir, YC_FS_SHARED, NULL);
                FILE *f = fopen(good, "w");
                if (f) { fputs("{\"id\":\"ocean\",\"name\":\"Ocean\",\"dark\":true,\"base\":\"night\",\"accent\":\"#FF00AA\"}", f); fclose(f); }
                char *b = yc_printf("%s/broken.json", dir);
                f = fopen(b, "w");
                if (f) { fputs("{ not json", f); fclose(f); }
                free(b);
                for (int k = 1; k <= 20; k++) {
                    char *x = yc_printf("%s/t%02d.json", dir, k);
                    f = fopen(x, "w");
                    if (f) { fprintf(f, "{\"id\":\"t%02d\",\"name\":\"Theme %d\",\"dark\":%s}", k, k, k % 2 ? "true" : "false"); fclose(f); }
                    free(x);
                }
                ui_set_theme_mode(ui, 1);
                at = yc_now(); phase = 1;
            } else if (phase == 1) {   /* loaded: chosen */
                const char *n, *w;
                if (!STILL_WAITING(!yc_theme_find("ocean") || ui_themes_bad(-1, &n, &w) < 1, at, 15)) {
                    ui_themes_bad(0, &n, &w);
                    bad = !strcmp(n, "broken.json") && w[0];
                    ui_pref_set_theme(true, "ocean");
                    at = yc_now(); phase = 2;
                }
            } else if (phase == 2) {
                if (!STILL_WAITING(acc != 0xFF00AA, at, 10)) {
                    chosen = 1;
                    ui_settings_open(SET_PAGE_APPEARANCE);
                    at = yc_now(); phase = 3;
                }
            } else if (phase == 3) {
                if (yc_now() - at > 0.8) { shot("themes"); phase = 4; }
            } else if (phase == 4) {
                if (!S.shot_pending) {
                    ui_settings_test_close();
                    FILE *f = fopen(good, "w");   /* saved again: another accent */
                    if (f) { fputs("{\"id\":\"ocean\",\"name\":\"Ocean\",\"dark\":true,\"base\":\"night\",\"accent\":\"#00FF00\"}", f); fclose(f); }
                    at = yc_now(); phase = 5;
                }
            } else if (phase == 5) {
                if (!STILL_WAITING(acc != 0x00FF00, at, 10)) {
                    live = 1;
                    yc_fs_remove(good, NULL);
                    at = yc_now(); phase = 6;
                }
            } else if (phase == 6) {
                if (!STILL_WAITING(acc == 0x00FF00 || acc == 0xFF00AA, at, 10)) {
                    back = yc_theme_find("ocean") == NULL;
                    ui_pref_set_theme(true, "");
                    ui_set_theme_mode(ui, 0);
                    phase = 7;
                }
            } else {
                fprintf(stderr, "selftest: themes chosen=%d bad=%d live=%d back=%d\n", chosen, bad, live, back);
                clear_env("YCODE_SELFTEST_THEMES");
                S.step_t = yc_now() - 1.0;
            }
            free(dir); free(good);
            break;
        }
        if (getenv("YCODE_SELFTEST_SYNTAXES") && yc_now() - S.step_t > 1.5) {
            /* Y4, Y5: <data>/syntaxes with a new language (mydsl: .mdsl, keyword "rule"), a change of HTML (.tpl) and a broken
             * file; app.mdsl open in the editor: it is mydsl's, "rule" a keyword; the broken file listed with its reason (shot
             * syntaxes, the settings' Editor page); the file saved with another keyword: the open document has it, no restart;
             * the file deleted: the document plain text again, the old sets all gone (none still held) */
            static int phase, lang, bad, live, back, freed;
            static double at;
            static long swaps0;
            char *dir = yc_printf("%s/syntaxes", getenv("YCODE_DATA_DIR"));
            char *mine = yc_printf("%s/mydsl.json", dir);
            bool kw = false;
            const char *id = "";
            if (phase > 0 && phase < 7) id = ui_editor_test_lang("app.mdsl", phase < 5 ? "rule" : "only", &kw);
            if (phase == 0) {
                if (!t) { free(dir); free(mine); break; }
                yc_fs_mkdirs(dir, YC_FS_SHARED, NULL);
                FILE *f = fopen(mine, "w");
                if (f) { fputs("// mine\n{ \"id\": \"mydsl\", \"name\": \"My DSL\", \"base\": \"lua\", \"extensions\": [\"mdsl\"],\n"
                               "  \"keywords\": [\"rule\", \"when\"], \"line_comments\": [\"#\"] }\n", f); fclose(f); }
                char *x = yc_printf("%s/html.json", dir);
                f = fopen(x, "w");
                if (f) { fputs("{ \"id\": \"html\", \"merge\": true, \"extensions\": [\"+\", \"tpl\"] }", f); fclose(f); }
                free(x);
                x = yc_printf("%s/broken.json", dir);
                f = fopen(x, "w");
                if (f) { fputs("{ \"id\": \"nope\", \"keyword\": [] }", f); fclose(f); }
                free(x);
                for (int k = 1; getenv("YCODE_SELFTEST_SYNTAXES_MANY") && k <= 70; k++) {   /* (a small window's shot: the list scrolls) */
                    x = yc_printf("%s/z%02d.json", dir, k);
                    f = fopen(x, "w");
                    if (f) { fprintf(f, k % 3 ? "{\"id\":\"z%02d\",\"extensions\":[\"z%02d\"]}" : "{\"id\":\"z%02d\",\"keywords\":[\"a b %d\"]}", k, k); fclose(f); }
                    free(x);
                }
                char *src = yc_printf("%s/app.mdsl", getenv("YCODE_SELFTEST"));
                f = fopen(src, "w");
                if (f) { fputs("rule greet when ready # say hello\n  emit \"hi\"\n", f); fclose(f); }
                free(src);
                swaps0 = ui_syntax_swaps();
                ui_tab_open_file(t->root, "app.mdsl", false);
                at = yc_now(); phase = 1;
            } else if (phase == 1) {   /* the set swapped in, the document mydsl's */
                /* broken.json's own error (unknown key) in too: Windows' folder watch fires as a file is made, so a set read
                 * then may have it empty or not there yet (a later read sets it right) */
                const yc_syn_file_result *files;
                int n = ui_syntax_files(&files);
                bool broken_read = false;
                for (int i = 0; i < n; i++) if (!strcmp(files[i].file, "broken.json")) broken_read = files[i].code == YC_SYNF_UNKNOWN_KEY;
                if (!STILL_WAITING(strcmp(id, "mydsl") || !kw || !broken_read, at, 15)) {
                    lang = !strcmp(id, "mydsl") && kw;
                    bad = broken_read;
                    ui_settings_open(SET_PAGE_EDITOR);
                    ui_settings_test_search("languages");   /* the row with the files, in view */
                    at = yc_now(); phase = 2;
                }
            } else if (phase == 2) {
                if (yc_now() - at > 0.8) { shot("syntaxes"); phase = 3; }
            } else if (phase == 3) {
                if (!S.shot_pending) {
                    ui_settings_test_search("");
                    ui_settings_test_close();
                    shot("syntaxes-editor");
                    phase = 4;
                }
            } else if (phase == 4) {
                if (!S.shot_pending) {
                    FILE *f = fopen(mine, "w");   /* saved again: another keyword */
                    if (f) { fputs("{ \"id\": \"mydsl\", \"base\": \"lua\", \"extensions\": [\"mdsl\"], \"keywords\": [\"only\"] }", f); fclose(f); }
                    at = yc_now(); phase = 5;
                }
            } else if (phase == 5) {
                if (!STILL_WAITING(strcmp(id, "mydsl") || !kw, at, 10)) {
                    live = 1;
                    yc_fs_remove(mine, NULL);
                    at = yc_now(); phase = 6;
                }
            } else if (phase == 6) {
                if (!STILL_WAITING(!strcmp(id, "mydsl"), at, 10)) {
                    back = !strcmp(id, "text");
                    at = yc_now(); phase = 7;
                }
            } else if (phase == 7) {   /* the analysis thread done with the old sets: none still held */
                if (!STILL_WAITING(ui_syn_retired() != 0, at, 5)) { freed = ui_syn_retired() == 0 && ui_syntax_swaps() - swaps0 >= 3; phase = 8; }
            } else {
                fprintf(stderr, "selftest: syntaxes lang=%d bad=%d live=%d back=%d freed=%d\n", lang, bad, live, back, freed);
                clear_env("YCODE_SELFTEST_SYNTAXES");
                S.step_t = yc_now() - 1.0;
            }
            free(dir); free(mine);
            break;
        }
        if (getenv("YCODE_SELFTEST_NETIMAGE") && yc_now() - S.step_t > 1.5) {
            /* F10 (tests/mock_net.py through YCODE_NET_TEST_MAP): a Markdown file's https picture shows its text while the setting is off
             * (no picture asked), the picture once it is on */
            static int phase, off_text, shown;
            static double at;
            if (phase == 0) {
                if (!t) break;
                char *path = yc_printf("%s/net.md", getenv("YCODE_SELFTEST"));
                FILE *f = fopen(path, "w");
                if (f) { fputs("# Net\n\n![the logo](https://example.test/logo.png)\n", f); fclose(f); }
                free(path);
                ui_pref_set(PREF_NET_IMAGES, 0);
                ui_tab_open_file(t->root, "net.md", false);
                at = yc_now(); phase = 1; break;
            }
            ui_tab *tab = ui_tab_active();
            if (tab && tab->kind == TAB_FILE && tab->path && !strcmp(tab->path, "net.md")) tab->mode = FILE_MODE_PREVIEW;
            if (phase == 1) {   /* off: no picture */
                if (yc_now() - at < 1.5) break;
                off_text = ui_markdown_test_pictures() == 0;
                ui_pref_set(PREF_NET_IMAGES, 1);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(ui_markdown_test_pictures() < 1, at, 15)) break;
                shown = 1;
                shot("net-image");
                phase = 3; break;
            }
            if (S.shot_pending) break;
            ui_pref_set(PREF_NET_IMAGES, 0);
            fprintf(stderr, "selftest: netimage off=%d shown=%d\n", off_text, shown);
            clear_env("YCODE_SELFTEST_NETIMAGE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_IMGPREVIEW") && yc_now() - S.step_t > 1.5) {
            /* U19: a picture in the files panel's preview: decoded by the core (RK_IMAGE), a texture of the picture cache (shot
             * image-preview) */
            static int phase, shown;
            static double at;
            if (phase == 0) {
                if (!t) break;
                ui_tab_open_file(t->root, "pic.png", false);   /* (its tab: the file view's preview) */
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(ui_markdown_test_pictures() < 1, at, 15)) break;
                shown = 1;
                shot("image-preview");
                phase = 2; break;
            }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: imgpreview shown=%d\n", shown);
            clear_env("YCODE_SELFTEST_IMGPREVIEW");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_WTSETUP") && yc_now() - S.step_t > 1.5) {
            /* worktree step 6 (run.json: "worktree": {"setup": ...}): a new worktree's draft asks first; agreed, the setup runs
             * in it (it wrote its branch) before the agent; then a setup that fails: the card (shot wt-setup-failed), "go on
             * without it": the agent runs */
            static int phase, asked, ran, failed_card, went;
            static double at;
            static int64_t th;
            char *rj = yc_printf("%s/.ycode/run.json", getenv("YCODE_SELFTEST"));
            if (phase == 0 || phase == 4) {
                if (!t) { free(rj); break; }
                char *dir = yc_printf("%s/.ycode", getenv("YCODE_SELFTEST"));
                yc_fs_mkdirs(dir, YC_FS_SHARED, NULL);
                free(dir);
                FILE *f = fopen(rj, "w");
                if (f) { fputs(phase == 0 ? "{\"worktree\": {\"setup\": \"printf %s \\\"$YCODE_WORKTREE_BRANCH\\\" > setup-ran.txt\"}}"
                                          : "{\"worktree\": {\"setup\": \"echo broken setup; exit 3\"}}", f); fclose(f); }
                ui_new_thread(t->project, true);
                at = yc_now(); phase++;
            } else if (phase == 1 || phase == 5) {   /* the draft: sent; asked */
                ui_project *pp = model_project(M.draft_project);
                ui_thread *d = pp ? model_draft(pp->id, false) : NULL;
                char cmd[200];
                bool w, ag;
                if (!STILL_WAITING(!d || !ui_term_setup(pp->root, cmd, sizeof cmd, &w, &ag) || (phase == 5 && !strstr(cmd, "broken")), at, 15)) {
                    d->draft_worktree = true;
                    yc_snprintf(ui_draft(d), UI_DRAFT_CAP, phase == 1 ? "set up then work" : "set up badly then work");
                    M.select_next_new = pp->id;
                    ui_send_draft(d, NULL);
                    if (phase == 1) asked = ui_setup_test_asked();
                    ui_setup_test_agree();
                    th = 0;
                    at = yc_now(); phase++;
                }
            } else if (phase == 2) {   /* made, its setup ran, the agent after it */
                ui_thread *w = model_thread(M.selected);
                if (w) th = w->id;
                allow_all(w);
                if (!STILL_WAITING(!w || !w->worktree || w->turns < 1 || ui_thread_busy(w), at, 30)) {
                    char *ranf = yc_printf("%s/setup-ran.txt", w->worktree);
                    size_t n = 0;
                    char *txt = yc_fs_read(ranf, 256, &n);
                    ran = txt && w->branch && !strcmp(txt, w->branch);
                    free(txt); free(ranf);
                    phase = 4;
                }
            } else if (phase == 6) {   /* its setup failed: the card */
                ui_thread *w = model_thread(M.selected);
                if (!STILL_WAITING(!w || w->wt_state != YC_WT_SETUP_FAILED, at, 30)) {
                    failed_card = w->wt_error && strstr(w->wt_error, "broken setup");
                    shot("wt-setup-failed");
                    phase = 7;
                }
            } else if (phase == 7) {
                if (!S.shot_pending) { ui_cmd(CMD_WORKTREE, 0, M.selected, NULL, NULL, YC_WT_SETUP_SKIP, 0); at = yc_now(); phase = 8; }
            } else if (phase == 8) {
                ui_thread *w = model_thread(M.selected);
                allow_all(w);
                if (!STILL_WAITING(!w || w->turns < 1 || ui_thread_busy(w), at, 30)) { went = w->wt_state == YC_WT_READY; phase = 9; }
            } else {
                yc_fs_remove(rj, NULL);
                fprintf(stderr, "selftest: wtsetup asked=%d ran=%d failed_card=%d went=%d\n", asked, ran, failed_card, went);
                clear_env("YCODE_SELFTEST_WTSETUP");
                S.step_t = yc_now() - 1.0;
            }
            (void)th;
            free(rj);
            break;
        }
        if (getenv("YCODE_SELFTEST_FLUSH") && yc_now() - S.step_t > 1.5) {
            /* C7: a turn of 1200 tool calls; the run ends right after it (FLUSH=1: the core writes 500 a step, the rest at
             * shutdown); FLUSH=2, the next run: that thread loaded again has them all */
            static int phase;
            static double at;
            static int64_t th;
            bool second = !strcmp(getenv("YCODE_SELFTEST_FLUSH"), "2");
            if (phase == 0) {
                if (!t) break;
                if (second) {   /* the newest thread "many tool calls" */
                    for (int k = 0; k < M.nthreads; k++) if (M.threads[k]->title && strstr(M.threads[k]->title, "many tool calls")) th = M.threads[k]->id;
                    if (th) ui_select_thread(th);
                } else {
                    M.select_next_new = t->project;
                    th = t->id;
                    ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "many tool calls", 0, 0);
                }
                at = yc_now(); phase = 1; break;
            }
            ui_thread *w = second ? model_thread(th) : (t && t->id != th ? model_thread(t->id) : NULL);
            int tools = 0;
            bool done = false;
            for (int i = 0; w && i < w->nitems; i++) {
                tools += w->items[i].kind == IT_TOOL;
                done |= w->items[i].kind == IT_TEXT && w->items[i].text.p && strstr(w->items[i].text.p, "Read them all");
            }
            int total = w ? w->item_count : 0;   /* (the core's count: items load a page at a time) */
            if (STILL_WAITING(second ? total < 1200 : (!done || ui_thread_busy(w)), at, 40)) break;
            fprintf(stderr, "selftest: flush%d tools=%d total=%d\n", second ? 2 : 1, tools, total);
            clear_env("YCODE_SELFTEST_FLUSH");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALBGAGENT") && yc_now() - S.step_t > 1.5) {
            /* G11 with a real agent (by hand: docs/testing.md; YCODE_AGENT claude-code or codex-cli, YCODE_TEST_MODEL and
             * YCODE_TEST_EFFORT its cheapest): a sub-agent left in the background; the row running past the turn, then its end
             * and the turn the agent begins by itself. Asks are answered as the person would */
            static int phase, ran_on, unasked, done, first_turns;
            static double at;
            static int64_t th, first;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (w && w->ask_seq && w->ask_options) {
                static int answered_seq;
                if (answered_seq != w->ask_seq) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->ask_seq; m->s1 = pick_allow(w->ask_options); yc_core_send(m);
                    answered_seq = w->ask_seq;
                }
            }
            const ui_item *agent = NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_TOOL && w->items[i].text.p && !strncmp(w->items[i].text.p, "agent", 5)) agent = &w->items[i];
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup(getenv("YCODE_AGENT"));
                bool codex = getenv("YCODE_AGENT") && strstr(getenv("YCODE_AGENT"), "codex");
                nm->s2 = yc_strdup(codex
                    ? "Spawn exactly one sub-agent (spawn_agent) whose task is: run the shell command `sleep 25`, then reply only: slept. "
                      "Do not wait for it. Right after spawning it, end your turn replying only: started. When it finishes, reply only: finished."
                    : "Use the Agent tool exactly once with run_in_background set to true, subagent_type general-purpose, and the prompt: "
                      "Run the Bash command `sleep 25`, then reply only: slept. Do not wait for it. Right after launching it, end your turn "
                      "replying only: started. When it finishes, reply only: finished.");
                if (!getenv("YCODE_TEST_MODEL")) set_env("YCODE_TEST_MODEL", codex ? "gpt-6-luna" : "haiku");
                nm->s4 = real_options();
                yc_core_send(nm);
                th = -1;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* its first turn over: the sub-agent's row still running */
                if (th < 0 && t && t->id != first && t->id > 0) th = t->id;
                if (STILL_WAITING(!(w && w->turn_count >= 1 && !ui_thread_busy(w) && agent), at, 180)) break;
                ran_on = agent && agent->status == CUI_TASK_RUNNING && w->agents_running > 0;
                first_turns = w ? w->turn_count : 0;
                fprintf(stderr, "selftest: realbgagent after the turn: row=%d running=%d\n", agent ? agent->status : -1, w ? w->agents_running : -1);
                shot("real-bgagent-after-turn");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the sub-agent ends; the agent goes on by itself (no message of ours) */
                if (ui_thread_busy(w)) unasked = 1;
                if (STILL_WAITING(!(w && agent && agent->status != CUI_TASK_RUNNING && (unasked ? !ui_thread_busy(w) : yc_now() - at > 60)), at, 240)) break;
                done = agent && agent->status == CUI_TASK_DONE && w->agents_running == 0 && w->turn_count == first_turns;
                shot("real-bgagent-done");
                phase = 9; break;
            }
            fprintf(stderr, "selftest: realbgagent %s ran_on=%d unasked=%d done=%d\n", getenv("YCODE_AGENT"), ran_on, unasked, done);
            clear_env("YCODE_SELFTEST_REALBGAGENT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALBG") && yc_now() - S.step_t > 1.5) {
            /* F5 with a real Claude Code (by hand, the person's quota: docs/testing.md): asked to leave `sleep 120` running in
             * the background with a 15 s timeout: listed with that limit, killed at it (the row and the note say so); then
             * another one, stopped through ycode (stop_task): gone from the list, ended as stopped by you. Asks are answered
             * as the person would. */
            static int phase, listed, limit, timed_out, timeout_note, stopped, stopped_how, cmd_whole;
            static double at;
            static int64_t th, first;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (w && w->ask_seq && w->ask_options) {
                static int answered_seq;
                if (answered_seq != w->ask_seq) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->ask_seq; m->s1 = pick_allow(w->ask_options); yc_core_send(m);
                    answered_seq = w->ask_seq;
                }
            }
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup(getenv("YCODE_AGENT"));
                nm->s2 = yc_strdup("Use the Bash tool with run_in_background set to true and timeout set to 15000 to run exactly: sleep 120   Then reply only: started.");
                nm->s4 = real_options();   /* the cheapest model, the lowest thinking (CLAUDE.md) */
                yc_core_send(nm);
                th = -1;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != first) th = t->id;
                if (th < 0) { if (STILL_WAITING(true, at, 20)) break; phase = 9; break; }
                bool has = w && w->bg && *w->bg;
                if (STILL_WAITING(!has, at, 120)) break;
                listed = has && strstr(w->bg, "\ts\t") != NULL;
                limit = has && strstr(w->bg, "\t15000\t") != NULL;   /* its limit, before its since */
                fprintf(stderr, "selftest: realbg list %s", has ? w->bg : "(none)\n");
                char id[48];   /* its row opened: the command it runs (RK_BGCMD), not the description the list has */
                yc_snprintf(id, sizeof id, "%.*s", (int)strcspn(w->bg, "\t\n"), w->bg);
                w->tray_open = true;
                ui_chat_test_bg_open(w->id, id);
                at = yc_now(); phase = 11; break;
            }
            if (phase == 11) {
                cmd_whole = !strncmp(ui_chat_test_bg_command_text(), "$ sleep 120", 11);   /* (the description has those words too) */
                if (!cmd_whole && yc_now() - at < 12) break;   /* (Claude Code may list it before its call message comes) */
                fprintf(stderr, "selftest: realbg command [%s]\n", ui_chat_test_bg_command_text());
                shot("real-bg-command");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* killed at its limit */
                if (STILL_WAITING(!w || (w->bg && *w->bg) || !w->bg_ended, at, 60)) break;
                timed_out = w && w->bg_ended && strstr(w->bg_ended, "\t3\t") != NULL;   /* (YC_BG_END_TIMEOUT) */
                fprintf(stderr, "selftest: realbg ended %s", w && w->bg_ended ? w->bg_ended : "(none)\n");
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(!has_info_note(w, "core-bg-timeout"), at, 10)) break;
                timeout_note = has_info_note(w, "core-bg-timeout");
                if (STILL_WAITING(w && ui_thread_busy(w), at, 60)) break;   /* (the turn the CLI starts itself to tell of it) */
                ui_cmd(CMD_PROMPT, 0, th, "Use the Bash tool with run_in_background set to true to run exactly: sleep 120   Then reply only: started.", NULL, 0, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                bool has = w && w->bg && *w->bg;
                if (STILL_WAITING(!has, at, 120)) break;
                char id[64];
                yc_snprintf(id, sizeof id, "%.*s", (int)strcspn(w->bg, "\t"), w->bg);
                fprintf(stderr, "selftest: realbg task %s\n", id);
                ui_cmd(CMD_BG_STOP, 0, w->id, id, NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(w && w->bg && *w->bg, at, 30)) break;
                stopped = !(w && w->bg && *w->bg);
                stopped_how = w && w->bg_ended && strstr(w->bg_ended, "\t4\t") != NULL;   /* (YC_BG_END_STOPPED) */
                fprintf(stderr, "selftest: realbg ended %s", w && w->bg_ended ? w->bg_ended : "(none)\n");
                phase = 9; break;
            }
            fprintf(stderr, "selftest: realbg listed=%d limit=%d timed_out=%d timeout_note=%d stopped=%d stopped_how=%d command=%d\n", listed, limit, timed_out, timeout_note, stopped, stopped_how, cmd_whole);
            clear_env("YCODE_SELFTEST_REALBG");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALKEEP") && yc_now() - S.step_t > 1.5) {
            /* J59 with a real agent (by hand, the person's quota; YCODE_LINK=socket): a thread on the cheapest model and lowest
             * thinking, its mode set to the narrowest it offers, a turn; the core killed (no exit of the agent seen); the next
             * message resumes it: the same mode and model. Asks are answered as the person would. */
            static int phase, kept;
            static double at, killed;
            static int64_t th, first;
            static char chosen[64], after[64], model_was[96], model_after[96];
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (w && w->ask_seq && w->ask_options) {
                static int answered_seq;
                if (answered_seq != w->ask_seq) { yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->ask_seq; m->s1 = pick_allow(w->ask_options); yc_core_send(m); answered_seq = w->ask_seq; }
            }
            const ui_config *mode = ui_test_config(w, "mode"), *mo = ui_test_config(w, "model");
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup(getenv("YCODE_AGENT"));
                nm->s2 = yc_strdup("Reply with only the word: one");
                nm->s4 = real_options();   /* the cheapest model, the lowest thinking (CLAUDE.md) */
                yc_core_send(nm);
                th = -1;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != first) th = t->id;
                bool done = w && w->turn_count >= 1 && !ui_thread_busy(w) && mode;
                if (STILL_WAITING(!done, at, 180)) break;
                if (!mode) { phase = 9; break; }
                int pick = 0;   /* the narrowest: read-only, untrusted, ask, plan... else the first offered */
                static const char *const narrow[] = { "read-only", "readonly", "untrusted", "plan", "ask", NULL };
                for (int q = 0; narrow[q] && !pick; q++)
                    for (int k = 0; k < mode->nchoices; k++) if (mode->choices[k].value && strstr(mode->choices[k].value, narrow[q])) { pick = k + 1; break; }
                int k = pick ? pick - 1 : 0;
                yc_snprintf(chosen, sizeof chosen, "%s", mode->choices[k].value ? mode->choices[k].value : "");
                yc_snprintf(model_was, sizeof model_was, "%s", mo && mo->current ? mo->current : "-");
                ui_cmd(CMD_SET_CONFIG, 0, w->id, mode->id, chosen, 0, 0);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* set (its report back), then the core killed */
                if (STILL_WAITING(!(mode && mode->current && !strcmp(mode->current, chosen)), at, 20)) break;
                char *dir = yc_data_dir();
                int64_t pid = yc_core_pid(dir);
                free(dir);
                if (pid <= 0) { fprintf(stderr, "selftest: realkeep needs YCODE_LINK=socket\n"); phase = 9; break; }
                yc_pid_kill(pid);
                killed = yc_now();
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(yc_link_state() != YC_LINK_UP || M.link_back_at < killed || !w, at, 20)) break;
                ui_cmd(CMD_PROMPT, 0, th, "Reply with only the word: two", NULL, 0, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                bool done = w && w->turn_count >= 2 && !ui_thread_busy(w);
                if (STILL_WAITING(!done, at, 180)) break;
                yc_snprintf(after, sizeof after, "%s", mode && mode->current ? mode->current : "-");
                yc_snprintf(model_after, sizeof model_after, "%s", mo && mo->current ? mo->current : "-");
                kept = chosen[0] && !strcmp(after, chosen) && !strcmp(model_after, model_was);
                phase = 9; break;
            }
            fprintf(stderr, "selftest: realkeep mode=%s after=%s model=%s after=%s kept=%d spent=%lld usd=%s\n", chosen, after, model_was, model_after, kept,
                    w ? (long long)w->spent_tokens : -1LL, w && w->spent_usd ? w->spent_usd : "-");   /* (J54: what the turns spent, as the core added it) */
            clear_env("YCODE_SELFTEST_REALKEEP");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALSTEER") && yc_now() - S.step_t > 1.5) {
            /* batch 15 AM5 with the real omp (by hand; YCODE_AGENT=omp, YCODE_TEST_MODEL its cheapest): a message steered in while
             * its command runs goes into that turn (omp ends the running request "cancelled", the new one carries the turn on):
             * one turn, the steered row, the reply says both */
            static int phase, row, reply, one_turn;
            static double at;
            static int64_t th, first;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup(getenv("YCODE_AGENT"));
                nm->s2 = yc_strdup("Use your shell tool to run exactly: for i in 1 2 3 4 5 6 7 8; do echo step$i; sleep 1; done   Then reply with the single word FINISHED.");
                char *o = real_options();   /* and "allowed by YCode" (batch 15 AA): its command's request answered */
                nm->s4 = yc_printf("%.*s,\"" YC_AUTO_OPTION "\":\"1\"}", (int)(strlen(o) - 1), o);
                free(o);
                yc_core_send(nm);
                th = -1;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* its command running: the message into the turn */
                if (th < 0 && t && t->id != first) th = t->id;
                bool tool = false;
                for (int i = 0; w && i < w->nitems; i++) tool |= w->items[i].kind == IT_TOOL && w->items[i].status == CUI_TASK_RUNNING;
                if (STILL_WAITING(!(w && tool), at, 180)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "Also, at the very end, say the word BANANA.", NULL, 1, 0);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(!(w->turn_count >= 1 && !ui_thread_busy(w) && yc_now() - at > 2), at, 240)) break;
                for (int i = 0; i < w->nitems; i++) {
                    row |= w->items[i].kind == IT_STEER && w->items[i].status == 0;
                    reply |= w->items[i].kind == IT_TEXT && w->items[i].text.p && strstr(w->items[i].text.p, "BANANA");
                }
                one_turn = w->turn_count == 1 && !w->nqueue;
                shot("steer-omp-real");
                phase = 9; break;
            }
            fprintf(stderr, "selftest: realsteer row=%d reply=%d one_turn=%d\n", row, reply, one_turn);
            clear_env("YCODE_SELFTEST_REALSTEER");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALREVIEW") && yc_now() - S.step_t > 1.5) {
            /* batch 15 AM4 with the real agy (by hand; YCODE_AGENT=antigravity, YCODE_TEST_MODEL its smallest): in accept-edits a
             * command is escalated by agy's own review; the card says why (its _meta); refused, the turn ends */
            static int phase, reviewed, ended;
            static double at;
            static int64_t th, first;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup(getenv("YCODE_AGENT"));
                nm->s2 = yc_strdup("Run exactly this shell command and nothing else: echo ycode-review   Then reply DONE.");
                const char *m = getenv("YCODE_TEST_MODEL");
                nm->s4 = yc_printf("{\"model\":\"%s\",\"thought_level\":\"low\",\"mode\":\"accept-edits\"}", m ? m : "gemini-4-hydrogen");
                yc_core_send(nm);
                th = -1;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != first) th = t->id;
                if (STILL_WAITING(!(w && w->ask_seq), at, 300)) break;
                reviewed = w->ask_detail && !strncmp(w->ask_detail, "\x01" "core-acp-review", 16);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) { if (yc_now() - at < 0.6) break; shot("acp-review-real"); phase = 3; break; }
            if (phase == 3) {
                char *deny = NULL;   /* its reject: the option after "allow" (agy's allow, deny) */
                yyjson_doc *d = w->ask_options ? yyjson_read(w->ask_options, strlen(w->ask_options), 0) : NULL;
                size_t i, n;
                yyjson_val *o;
                yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
                    const char *k = yyjson_get_str(yyjson_obj_get(o, "kind"));
                    if (k && !strncmp(k, "reject", 6) && !deny) deny = yc_strdup(yyjson_get_str(yyjson_obj_get(o, "optionId")));
                }
                yyjson_doc_free(d);
                yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->ask_seq; m->s1 = deny; yc_core_send(m);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(ui_thread_busy(w), at, 300)) break;
                ended = 1;
                phase = 9; break;
            }
            fprintf(stderr, "selftest: realreview reviewed=%d ended=%d detail=%.60s\n", reviewed, ended, w && w->ask_detail ? w->ask_detail : "-");
            clear_env("YCODE_SELFTEST_REALREVIEW");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALPI") && yc_now() - S.step_t > 1.5) {
            /* pi's driver with the real pi (by hand; YCODE_AGENT=pi, YCODE_TEST_MODEL a local model costs nothing): a turn that
             * runs a command, its output and the reply; renamed in ycode (pi says the name back); the agent hibernated
             * (YCODE_HIBERNATE_SECONDS small) and the next message reopens its session file: it remembers the first turn */
            static int phase, tool, replied, named, remembered;
            static double at;
            static int64_t th, first;
            static char model[96];
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup(getenv("YCODE_AGENT"));
                nm->s2 = yc_strdup("Use the bash tool to run: echo hello-ycode . Then reply with only the word: DONE");
                nm->s4 = real_options();   /* the cheapest model, the lowest thinking (CLAUDE.md) */
                yc_core_send(nm);
                th = -1;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != first) th = t->id;
                if (STILL_WAITING(!(w && w->turn_count >= 1 && !ui_thread_busy(w)), at, 600)) break;
                for (int i = 0; i < w->nitems; i++) {
                    tool |= w->items[i].kind == IT_TOOL && w->items[i].output && strstr(w->items[i].output, "hello-ycode");
                    replied |= w->items[i].kind == IT_TEXT && w->items[i].text.len > 0;
                }
                const ui_config *mo = ui_test_config(w, "model");
                yc_snprintf(model, sizeof model, "%s", mo && mo->current ? mo->current : "-");
                ui_cmd(CMD_RENAME_THREAD, 0, w->id, "pi probe", NULL, 0, 0);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* named; then idle long enough to be hibernated */
                if (STILL_WAITING(!(w->title && !strcmp(w->title, "pi probe")), at, 20)) break;
                named = 1;
                if (yc_now() - at < 8) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "Which single word did you reply with in your previous answer? Reply with only that word.", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(!(w->turn_count >= 2 && !ui_thread_busy(w)), at, 600)) break;
                for (int i = w->nitems - 1; i >= 0 && !remembered; i--)
                    if (w->items[i].kind == IT_TEXT && w->items[i].text.p && strstr(w->items[i].text.p, "DONE")) remembered = 1;
                phase = 9; break;
            }
            fprintf(stderr, "selftest: realpi tool=%d replied=%d model=%s named=%d remembered=%d spent=%lld\n", tool, replied, model, named, remembered,
                    w ? (long long)w->spent_tokens : -1LL);
            clear_env("YCODE_SELFTEST_REALPI");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALG7") && yc_now() - S.step_t > 1.5) {
            /* G7 with a real Codex (by hand, the person's quota): a thread on a cheap model (YCODE_TEST_MODEL), its permission
             * mode set to the narrowest it offers, a turn; hibernated (YCODE_HIBERNATE_SECONDS small); the next message starts
             * it again: its mode is still that one, not wider. Asks are answered as the person would. */
            static int phase, kept;
            static double at;
            static int64_t th, first;
            static char chosen[64], after[64];
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (w && w->ask_seq && w->ask_options) {
                static int answered_seq;
                if (answered_seq != w->ask_seq) { yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->ask_seq; m->s1 = pick_allow(w->ask_options); yc_core_send(m); answered_seq = w->ask_seq; }
            }
            const ui_config *mode = NULL;
            for (int c = 0; w && c < w->nconfigs; c++) if (w->configs[c].category && !strcmp(w->configs[c].category, "mode")) mode = &w->configs[c];
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup(getenv("YCODE_AGENT"));
                nm->s2 = yc_strdup("Reply with only the word: one");
                nm->s4 = real_options();   /* the cheapest model, the lowest thinking (CLAUDE.md) */
                yc_core_send(nm);
                th = -1;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != first) th = t->id;
                bool done = w && w->turn_count >= 1 && !ui_thread_busy(w) && mode;
                if (STILL_WAITING(!done, at, 180)) break;
                if (!mode) { phase = 9; break; }
                int pick = 0;   /* the narrowest: read-only, untrusted, ask, plan... else the first offered */
                static const char *const narrow[] = { "read-only", "readonly", "untrusted", "ask", "plan", NULL };
                for (int q = 0; narrow[q] && !pick; q++)
                    for (int k = 0; k < mode->nchoices; k++) if (mode->choices[k].value && strstr(mode->choices[k].value, narrow[q])) { pick = k + 1; break; }
                int k = pick ? pick - 1 : 0;
                yc_snprintf(chosen, sizeof chosen, "%s", mode->choices[k].value ? mode->choices[k].value : "");
                ui_cmd(CMD_SET_CONFIG, 0, w->id, mode->id, chosen, 0, 0);
                fprintf(stderr, "selftest: realg7 mode was=%s set=%s\n", mode->current ? mode->current : "-", chosen);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* idle past YCODE_HIBERNATE_SECONDS: its agent ended (G7: its options kept) */
                if (yc_now() - at < 10) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "Reply with only the word: two", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                bool done = w && w->turn_count >= 2 && !ui_thread_busy(w);
                if (STILL_WAITING(!done, at, 180)) break;
                yc_snprintf(after, sizeof after, "%s", mode && mode->current ? mode->current : "-");
                kept = chosen[0] && !strcmp(after, chosen);
                phase = 9; break;
            }
            fprintf(stderr, "selftest: realg7 chosen=%s after=%s kept=%d\n", chosen, after, kept);
            clear_env("YCODE_SELFTEST_REALG7");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALDISPATCH") && yc_now() - S.step_t > 1.5) {
            /* batch 8 with real agents (run by hand, it uses the person's quota: docs/testing.md): the data dir's roles.json
             * has "rev" (its background: answer REV-OK); a message to the main agent names it: the main agent starts a
             * thread as rev (ycode's MCP tools), that thread answers REV-OK. Asks are answered as the person would. */
            static int phase, child, said;
            static double at;
            static int answered[16][2];
            for (int k = 0; k < M.nthreads; k++) {
                ui_thread *x = M.threads[k];
                bool done = false;
                for (int a = 0; a < 16; a++) done |= answered[a][0] == (int)x->id && answered[a][1] == x->ask_seq;
                if (!x->ask_seq || !x->ask_options || done) continue;
                yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = x->id; m->seq = x->ask_seq; m->s1 = pick_allow(x->ask_options);
                yc_core_send(m);
                for (int a = 0; a < 16; a++) if (!answered[a][0]) { answered[a][0] = (int)x->id; answered[a][1] = x->ask_seq; break; }
            }
            if (phase == 0) {
                if (!t) break;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup(getenv("YCODE_AGENT"));
                nm->s2 = yc_strdup("@Rev Please ask Rev to say hello. Do not do it yourself.");
                nm->s4 = yc_strdup("{\"named\":\"rev\",\"model\":\"haiku\"}");
                yc_core_send(nm);
                at = yc_now(); phase = 1; break;
            }
            const ui_thread *kid = NULL;
            for (int k = 0; k < M.nthreads && !kid; k++) if (M.threads[k]->role && !strcmp(M.threads[k]->role, "rev")) kid = M.threads[k];
            ui_thread *w = kid ? model_thread(kid->id) : NULL;
            bool ok = false;
            for (int i = 0; w && i < w->nitems && !ok; i++) ok = w->items[i].kind == IT_TEXT && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "REV-OK");
            if (kid && M.selected != kid->id) ui_select_thread(kid->id);   /* (its items: loaded for the selected one) */
            if (STILL_WAITING(!ok, at, 240)) break;
            child = kid != NULL;
            said = ok;
            fprintf(stderr, "selftest: realdispatch child=%d said=%d\n", child, said);
            clear_env("YCODE_SELFTEST_REALDISPATCH");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SKILLOFF") && yc_now() - S.step_t > 1.5) {
            /* batch 8 J32, J33 (tests/run.sh: a fake home, roles rev (mock Claude) and rev2 (mock Codex) allowing only "own"):
             * pdf turned off on the Skills page; a skill added for rev only (its folder, Claude's plugin folder made);
             * rev's session: --settings turns pdf off, --plugin-dir has the new one; rev2's: config.skills.config pdf */
            static int phase, off, own_dir, claude, codex, acp;
            static double at;
            static int64_t th;
            if (phase == 0) { ui_settings_open(SET_PAGE_SKILLS); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING(ui_skills_test() < 2, at, 10)) break;
                ui_skill_test_enable("pdf", false);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(!ui_skill_test_off("pdf"), at, 10)) break;
                off = 1;
                if (yc_now() - at < 0.5) break;
                shot("skills-off");
                phase = 3; break;
            }
            char nm[96] = "";
            if (phase == 3) {
                if (S.shot_pending) break;
                char *src = yc_printf("%s/../srcskill", getenv("HOME"));
                ui_skill_test_add_for(src, false, "rev");
                free(src);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(!ui_skill_test_staged(nm, sizeof nm), at, 15)) break;
                ui_skill_test_confirm(true);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                char *pj = yc_printf("%s/roles/rev/plugin/.claude-plugin/plugin.json", getenv("YCODE_DATA_DIR")),
                     *sk = yc_printf("%s/roles/rev/skills/newone/SKILL.md", getenv("YCODE_DATA_DIR"));
                bool there = yc_fs_exists(pj) && yc_fs_exists(sk);
                free(pj); free(sk);
                if (STILL_WAITING(!there, at, 15)) break;
                own_dir = there;
                if (!t) break;
                ui_settings_test_close();
                M.select_next_new = t->project;
                th = t->id;
                { yc_msg *nm = yc_msg_new(CMD_NEW_THREAD); nm->project = t->project; nm->s1 = yc_strdup("mock-claude"); nm->s2 = yc_strdup("list skill settings"); nm->s4 = yc_strdup("{\"role\":\"rev\"}"); yc_core_send(nm); }   /* (a role: in the choices) */
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6 || phase == 7) {
                ui_thread *w = t && t->id != th ? model_thread(t->id) : NULL;
                const char *reply = NULL;
                for (int i = w ? w->nitems - 1 : -1; i >= 0 && !reply; i--)
                    if (w->items[i].kind == IT_TEXT && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "skills off:")) reply = w->items[i].text.p;
                if (STILL_WAITING(!reply, at, 40)) break;
                if (phase == 6) {
                    claude = reply && strstr(reply, "skills off: pdf plugin: newone") != NULL;
                    if (!claude && reply) fprintf(stderr, "selftest: skilloff claude reply %s\n", reply);
                    th = t ? t->id : 0;
                    if (!t) break;
                    M.select_next_new = t->project;
                    { yc_msg *nm = yc_msg_new(CMD_NEW_THREAD); nm->project = t->project; nm->s1 = yc_strdup("mock-codex"); nm->s2 = yc_strdup("list skill settings"); nm->s4 = yc_strdup("{\"role\":\"rev2\"}"); yc_core_send(nm); }   /* (a role: in the choices) */
                    at = yc_now(); phase = 7; break;
                }
                codex = reply && strstr(reply, "skills off: pdf") && !strstr(reply, "own");
                if (!codex && reply) fprintf(stderr, "selftest: skilloff codex reply %s\n", reply);
                ui_skill_test_enable("pdf", true);
                if (!t) break;
                M.select_next_new = t->project;   /* ACP (J33): rev3's own skill listed in its first message */
                { yc_msg *nm = yc_msg_new(CMD_NEW_THREAD); nm->project = t->project; nm->s1 = yc_strdup("mock"); nm->s2 = yc_strdup("hello acp role"); nm->s4 = yc_strdup("{\"role\":\"rev3\"}"); yc_core_send(nm); }
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                char *path = yc_printf("%s/mock-acp-prompt.txt", getenv("YCODE_DATA_DIR"));
                size_t n = 0;
                char *got = yc_fs_read(path, 1 << 16, &n);
                free(path);
                bool there = got && strstr(got, "hello acp role") && strstr(got, "Skills of yours") && strstr(got, "acpone");
                bool seen = got && strstr(got, "hello acp role");
                free(got);
                if (STILL_WAITING(!seen, at, 20)) break;
                acp = there;
                phase = 9; break;
            }
            fprintf(stderr, "selftest: skilloff off=%d own_dir=%d claude=%d codex=%d acp=%d\n", off, own_dir, claude, codex, acp);
            clear_env("YCODE_SELFTEST_SKILLOFF");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_MCPLIB") && yc_now() - S.step_t > 1.5) {
            /* batch 8 step 5 (J40, J41, J46): in a fake home with Claude's own server (tests/run.sh), the MCP page lists it;
             * a server added (a ${HOME} variable) and Claude's imported: mcp.json 0600, the window never gets the value;
             * a mock Claude session gets both, the variable expanded (shot mcp-page) */
            static int phase, own, added, imported, masked, given, codex, only, tested = -1;
            static double at;
            static int64_t th;
            int claude = 0, lib = ui_mcp_test(&claude);
            if (phase == 0) { ui_settings_open(SET_PAGE_MCP); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING(claude < 1, at, 10)) break;
                own = claude == 1 && lib == 0;
                ui_mcp_test_add("echo", "python3", "TOKEN=${HOME}\n");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(lib < 1, at, 10)) break;
                char *path = yc_printf("%s/mcp.json", getenv("YCODE_DATA_DIR"));
                size_t n = 0;
                char *j = yc_fs_read(path, 1 << 16, &n);
                uv_fs_t st;
#ifndef _WIN32
                bool mode = uv_fs_stat(NULL, &st, path, NULL) == 0 && (st.statbuf.st_mode & 0777) == 0600;
#else   /* (no mode bits there: the profile's ACL) */
                bool mode = uv_fs_stat(NULL, &st, path, NULL) == 0;
#endif
                uv_fs_req_cleanup(&st);
                added = j && strstr(j, "${HOME}") && mode;
                free(j);
                free(path);
                const ui_res *r = ui_res_use((yc_rkey){ RK_MCP, model_current_root(), 0, NULL }, YC_PRIO_VISIBLE);
                masked = false;   /* (memmem is not everywhere) */
                if (r->blob) {
                    char *copy = yc_strndup(r->blob, r->n);
                    masked = !strstr(copy, "${HOME}") && strstr(copy, "TOKEN");
                    free(copy);
                }
                yc_msg *m = yc_msg_new(CMD_MCP);
                m->i1 = YC_MCP_IMPORT;
                m->s1 = yc_strdup("fs");
                m->s2 = yc_printf("%s/.claude.json", getenv("HOME"));
                yc_core_send(m);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(lib < 2, at, 10)) break;
                imported = lib == 2;
                if (yc_now() - at < 0.6) break;
                shot("mcp-page");
                phase = 4; break;
            }
            if (phase == 4) {
                if (S.shot_pending || !t) break;
                ui_settings_test_close();
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "list mcp servers", 0, 0);
                th = t->id;
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                ui_thread *w = t && t->id != th ? model_thread(t->id) : NULL;
                const char *reply = NULL;
                for (int i = w ? w->nitems - 1 : -1; i >= 0 && !reply; i--)
                    if (w->items[i].kind == IT_TEXT && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "mcp servers:")) reply = w->items[i].text.p;
                if (STILL_WAITING(!reply, at, 40)) break;
                given = reply && strstr(reply, "echo(expanded)") && !strstr(reply, "fs(") && !strstr(reply, "strict");   /* (fs: Claude's own, not twice) */
                if (!given && reply) fprintf(stderr, "selftest: mcplib reply %s\n", reply);
                th = t ? t->id : 0;
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-codex", "list mcp servers", 0, 0);   /* Codex: both (fs is not its own) */
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                ui_thread *w = t && t->id != th ? model_thread(t->id) : NULL;
                const char *reply = NULL;
                for (int i = w ? w->nitems - 1 : -1; i >= 0 && !reply; i--)
                    if (w->items[i].kind == IT_TEXT && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "mcp servers:")) reply = w->items[i].text.p;
                if (STILL_WAITING(!reply, at, 40)) break;
                codex = reply && strstr(reply, "echo(expanded)") && strstr(reply, "fs(expanded)");
                if (!codex && reply) fprintf(stderr, "selftest: mcplib codex reply %s\n", reply);
                ui_settings_open(SET_PAGE_MCP);   /* J42: the status a session saw, on the page */
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                const char *st = ui_mcp_test_seen("echo");
                if (STILL_WAITING(!st || strcmp(st, "ready"), at, 10)) break;
                codex = codex && st && !strcmp(st, "ready");
                if (yc_now() - at < 0.5) break;
                shot("mcp-status");
                ui_settings_test_close();
                if (!t) break;
                th = t->id;
                M.select_next_new = t->project;   /* J44: role mo (only echo): Codex's own servers off in its thread */
                { yc_msg *nm = yc_msg_new(CMD_NEW_THREAD); nm->project = t->project; nm->s1 = yc_strdup("mock-codex"); nm->s2 = yc_strdup("list mcp servers"); nm->s4 = yc_strdup("{\"role\":\"mo\"}"); yc_core_send(nm); }
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (S.shot_pending) break;
                ui_thread *w = t && t->id != th ? model_thread(t->id) : NULL;
                const char *reply = NULL;
                for (int i = w ? w->nitems - 1 : -1; i >= 0 && !reply; i--)
                    if (w->items[i].kind == IT_TEXT && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "mcp servers:")) reply = w->items[i].text.p;
                if (STILL_WAITING(!reply, at, 40)) break;
                only = reply && strstr(reply, "mcp servers: echo(expanded) node_repl(off) pencil(off)") != NULL;
                if (!only && reply) fprintf(stderr, "selftest: mcplib only reply %s\n", reply);
                const char *py = getenv("YCODE_TEST_MCP_CMD"), *script = getenv("YCODE_TEST_MCP_ARG");
                if (!py || !script) { phase = 9; break; }
                ui_mcp_test_add_args("mockmcp", py, script);   /* "Test connection": ycode connects to it (tests/mock_mcp.py, two tools) */
                ui_settings_open(SET_PAGE_MCP);   /* (the page's count comes while it is open) */
                at = yc_now(); phase = 81; break;
            }
            if (phase == 81) {
                if (STILL_WAITING(lib < 3, at, 10)) break;
                yc_msg *m = yc_msg_new(CMD_MCP);
                m->i1 = YC_MCP_TEST;
                m->s1 = yc_strdup("mockmcp");
                yc_core_send(m);
                at = yc_now(); phase = 82; break;
            }
            if (phase == 82) {
                const char *st = ui_mcp_test_seen("mockmcp");
                bool done = st && (strstr(st, "core-mcp-test-ok") || strstr(st, "core-mcp-test-failed"));
                if (STILL_WAITING(!done, at, 25)) break;
                tested = st && strstr(st, "core-mcp-test-ok") && strstr(st, "\x1f" "2");
                if (!tested) fprintf(stderr, "selftest: mcplib test status=%s\n", st ? st : "-");
                if (yc_now() - at < 0.4) break;
                shot("mcp-test");
                phase = 83; break;
            }
            if (phase == 83) { if (S.shot_pending) break; ui_settings_test_close(); phase = 9; break; }
            fprintf(stderr, "selftest: mcplib own=%d added=%d masked=%d imported=%d given=%d codex=%d only=%d tested=%d\n", own, added, masked, imported, given,
                    codex, only, tested);
            clear_env("YCODE_SELFTEST_MCPLIB");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SKILLS") && yc_now() - S.step_t > 1.5) {
            /* batch 8 step 4 (J30): in a fake home (tests/run.sh), the Skills page lists the shared folder's skill once with
             * Claude's link to it, and Codex's own (shot skills) */
            static int phase, listed, staged, installed, linked, removed, watched, asked;
            static double at;
            if (phase == 0) { ui_settings_open(SET_PAGE_SKILLS); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING(ui_skills_test() < 2, at, 10)) break;
                listed = ui_skills_test();
                if (yc_now() - at < 0.8) break;
                shot("skills");
                phase = 2; break;
            }
            if (phase == 2) {   /* J31: a folder added: its confirmation (its script marked) */
                if (S.shot_pending) break;
                char *src = yc_printf("%s/../srcskill", getenv("HOME"));
                ui_skill_test_add(src, false);
                free(src);
                at = yc_now(); phase = 3; break;
            }
            char nm[96] = "";
            if (phase == 3) {
                if (STILL_WAITING(!ui_skill_test_staged(nm, sizeof nm), at, 15)) break;
                staged = !strcmp(nm, "newone");
                asked = ui_skill_test_links_asked();   /* tests/run.sh left a "newone" link in Claude's folder pointing elsewhere */
                if (yc_now() - at < 0.6) break;
                shot("skills-confirm");
                phase = 4; break;
            }
            if (phase == 4) { if (S.shot_pending) break; ui_skill_test_replace_links(true); ui_skill_test_confirm(true); at = yc_now(); phase = 5; break; }
            if (phase == 5) {   /* installed: listed, and linked for Claude */
                if (STILL_WAITING(ui_skills_test() < 3, at, 15)) break;
                installed = ui_skills_test() == 3;
                char *ln = yc_printf("%s/.claude/skills/newone", getenv("HOME"));
                uv_fs_t lr;   /* (replaced: now to the shared folder's) */
                if (uv_fs_readlink(NULL, &lr, ln, NULL) == 0 && lr.ptr) {   /* (a junction reads back as C:\... on Windows) */
                    char *to = yc_path_fwd_dup((const char *)lr.ptr);
                    linked = strstr(to, "/.agents/skills/newone") != NULL;
                    free(to);
                }
                uv_fs_req_cleanup(&lr);
                free(ln);
                yc_msg *m = yc_msg_new(CMD_SKILL);
                m->i1 = YC_SKILL_REMOVE;
                m->s1 = yc_strdup("newone");
                yc_core_send(m);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (STILL_WAITING(ui_skills_test() != 2, at, 15)) break;
                char *ln = yc_printf("%s/.claude/skills/newone", getenv("HOME"));
                removed = ui_skills_test() == 2 && !yc_fs_exists(ln);
                free(ln);
                char *dir = yc_printf("%s/.claude/skills/byhand", getenv("HOME"));   /* step 4's watch: a skill made by hand shows by itself */
                yc_fs_mkdirs(dir, YC_FS_SHARED, NULL);
                char *md = yc_printf("%s/SKILL.md", dir);
                FILE *f = fopen(md, "wb");
                if (f) { fputs("---\nname: byhand\ndescription: made by hand\n---\nbody\n", f); fclose(f); }
                free(md);
                free(dir);
                at = yc_now(); phase = 61; break;
            }
            if (phase == 61) {
                if (STILL_WAITING(ui_skills_test() != 3, at, 10)) break;
                watched = ui_skills_test() == 3;
                char *md = yc_printf("%s/.claude/skills/byhand/SKILL.md", getenv("HOME")), *dir = yc_printf("%s/.claude/skills/byhand", getenv("HOME"));
                yc_fs_remove(md, NULL);   /* (gone again: the checks after this one count the skills) */
                uv_fs_t rq;
                uv_fs_rmdir(NULL, &rq, dir, NULL);
                uv_fs_req_cleanup(&rq);
                free(md);
                free(dir);
                ui_settings_test_close();
                phase = 7; break;
            }
            fprintf(stderr, "selftest: skills listed=%d staged=%d installed=%d linked=%d removed=%d watched=%d asked=%d\n", listed, staged, installed, linked, removed,
                    watched, asked);
            clear_env("YCODE_SELFTEST_SKILLS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_PICKMODEL") && yc_now() - S.step_t > 1.5) {
            /* start_thread's model and effort: the person's default for mock Claude ("small", set as the settings' "agent
             * itself" row sends it); mock Claude (pick models) finds the models in list_roles, a wrong model and effort
             * refused, one started with the model and effort it asked for, one with the default. The children's starts
             * (mock-claude-starts) carry them. The page looked at (shot agent-models) */
            static int phase, listed, badmodel, badeffort, asked, dflt, started_asked, started_dflt, labeled;
            static double at;
            static int64_t asker;   /* the thread asked to pick: read by its id (a child started may be the one selected by then) */
            if (phase == 0) {
                if (!t) break;
                yc_msg *m = yc_msg_new(CMD_ROLE);
                m->i1 = YC_ROLE_AGENT;
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_strdup("");
                m->s3 = yc_strdup("small");
                m->s4 = yc_strdup("");
                m->i2 = 1;
                yc_core_send(m);
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "hi", 0, 0);   /* (a turn first: its efforts reported by then) */
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {
                if (STILL_WAITING(!t || t->agent == NULL || strcmp(t->agent, "mock-claude") || t->turns < 1 || ui_thread_busy(t), at, 20)) break;
                yc_msg *m = yc_msg_new(CMD_PROMPT);
                m->thread = t->id;
                m->s1 = yc_strdup("pick models");
                yc_core_send(m);
                asker = t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                const char *line = NULL;
                const ui_thread *pt = model_thread(asker);
                for (int i = 0; pt && i < pt->nitems && !line; i++)
                    if (pt->items[i].kind == IT_TEXT && pt->items[i].text.p && strstr(pt->items[i].text.p, "pickmodel:")) line = pt->items[i].text.p;
                if (STILL_WAITING(!line, at, 40)) break;
                if (line) sscanf(strstr(line, "pickmodel:"), "pickmodel: listed=%d badmodel=%d badeffort=%d asked=%d dflt=%d", &listed, &badmodel, &badeffort, &asked, &dflt);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the children started (each with its task): their flags */
                char *path = yc_printf("%s/mock-claude-starts", getenv("YCODE_DATA_DIR"));
                size_t n = 0;
                char *log = yc_fs_read(path, 1 << 20, &n);
                free(path);
                started_asked = log && strstr(log, "model=default") && strstr(log, "effort=high");
                started_dflt = log && strstr(log, "model=small");
                free(log);
                if (STILL_WAITING(!started_asked || !started_dflt, at, 20)) break;
                ui_settings_open(SET_PAGE_ROLES);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* its row says the default chosen (the model's name as the agent reported it) */
                labeled = strstr(ui_role_test_start_label(), "Small") || strstr(ui_role_test_start_label(), "small");
                if (STILL_WAITING(!labeled && yc_now() - at < 1.0, at, 10)) break;
                if (yc_now() - at < 1.0) break;
                shot("agent-models"); phase = 4; break;
            }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: pickmodel listed=%d badmodel=%d badeffort=%d asked=%d dflt=%d started_asked=%d started_dflt=%d labeled=%d\n",
                    listed, badmodel, badeffort, asked, dflt, started_asked, started_dflt, labeled);
            clear_env("YCODE_SELFTEST_PICKMODEL");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_DISPATCH") && yc_now() - S.step_t > 1.5) {
            /* batch 8 step 3 (J10, J13, J14): a role (Coder, on mock Codex) named in a mock Claude thread's first message: the
             * agent is told whom (the note), has the roster, starts the role's thread; its report comes back */
            static int phase, named, roster, as_role, reported, no_ask, not_sent, direct, fallback, chips, hint;
            static double at;
            static int64_t parent, child, first, home;
            static char role_id[40];
            if (phase == 0) {
                if (!t) break;
                first = home = t->id;
                ui_role_test_save("Coder", "mock-codex", "You write the code.");
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                const ui_role *rs;
                int n = ui_roles(&rs);
                for (int i = 0; i < n; i++) if (!strcmp(rs[i].name, "Coder")) yc_snprintf(role_id, sizeof role_id, "%s", rs[i].id);
                if (STILL_WAITING(!role_id[0], at, 10)) break;
                M.select_next_new = t->project;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = t->project;
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_strdup("@Coder please implement the export");
                char *nm = ui_named_in("@Coder please implement the export");   /* as the composer finds it */
                m->s4 = yc_printf("{\"named\":\"%s\"}", nm ? nm : "");
                free(nm);
                yc_core_send(m);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                ui_thread *p = model_thread(M.selected);
                const char *line = NULL;
                for (int i = 0; p && p->id != first && i < p->nitems && !line; i++)
                    if (p->items[i].kind == IT_TEXT && p->items[i].text.p && strstr(p->items[i].text.p, "dispatch: named=")) line = p->items[i].text.p;
                if (STILL_WAITING(!line, at, 30)) break;
                if (line) {
                    parent = p->id;
                    named = strstr(line, "named=1") != NULL;
                    roster = strstr(line, "roster=1") != NULL;
                    child = strtoll(strstr(line, "child=") + 6, NULL, 10);
                }
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* the child as the role; its report back in the parent (and answered) */
                ui_thread *c = child ? model_thread(child) : NULL, *p = model_thread(parent);
                bool got = false;
                for (int i = 0; p && i < p->nitems; i++)
                    if (p->items[i].kind == IT_TEXT && p->items[i].text.p && strstr(p->items[i].text.p, "Got the report")) got = true;
                /* 60 s: a worktree made, mock Codex started, its turn, the report and the parent's turn on it; 30 s ran out
                 * once in a full run (12-04, not seen again in 26 runs: batch 12 step 0); where it stood, if it does again */
                if (!got && yc_now() - at > 60)
                    fprintf(stderr, "selftest: dispatch waiting: child=%lld status=%d wt=%d turns=%d driven=%lld | parent status=%d queue=%d held=%d turns=%d pending=%d\n",
                            (long long)child, c ? c->status : -1, c ? c->wt_state : -1, c ? c->turn_count : -1, c ? (long long)c->driven : -1LL,
                            p ? p->status : -1, p ? p->nqueue : -1, p ? (int)p->queue_held : -1, p ? p->turn_count : -1, p ? p->pending : -1);
                if (STILL_WAITING(!got, at, 60)) break;
                as_role = c && c->role && !strcmp(c->role, role_id) && c->agent && !strcmp(c->agent, "mock-codex") && c->driven == parent;
                reported = got;
                int asks = 0, open = 0;   /* J11: its start_thread asked, answered by ycode (the setting), not left for the person */
                for (int i = 0; p && i < p->nitems; i++) if (p->items[i].kind == IT_PERMISSION) { asks++; open += !p->items[i].resolved; }
                no_ask = asks == 1 && !open && p && !p->pending;
                M.select_next_new = p ? p->project : 0;   /* J12: named in a new mock ACP thread (it does not send work on) */
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = p ? p->project : 0;
                m->s1 = yc_strdup("mock");
                m->s2 = yc_strdup("quick @Coder go");
                char *nm = ui_named_in(m->s2);
                m->s4 = yc_printf("{\"named\":\"%s\"}", nm ? nm : "");
                free(nm);
                yc_core_send(m);
                at = yc_now(); phase = 31; break;
            }
            if (phase == 31) {   /* (its thread made, selected) */
                ui_thread *n = model_thread(M.selected);
                if (STILL_WAITING(!n || n->id == first || n->id == parent || n->id == child, at, 10)) break;
                if (n) first = n->id;
                at = yc_now(); phase = 4; break;
            }
            static int before;
            if (phase == 4) {   /* its turn over: "not sent to Coder", its link sends it directly */
                ui_thread *f = model_thread(first);
                const ui_item *note = NULL;
                for (int i = 0; f && i < f->nitems && !note; i++) if (f->items[i].kind == IT_INFO && f->items[i].title && !strncmp(f->items[i].title, "direct:", 7)) note = &f->items[i];
                if (STILL_WAITING(!note, at, 20)) break;
                not_sent = note != NULL;
                for (int i = 0; f && i < f->nitems; i++)   /* J10: the message's named role kept with it (its chips, the note behind a link) */
                    if (f->items[i].kind == IT_USER && f->items[i].output && strchr(f->items[i].output, '\x1f') && strstr(f->items[i].output, role_id)) chips = 1;
                chips = chips && ui_chat_test_named_avatars(false) > 0;   /* (drawn with the role's avatar, J1) */
                shot("named-chips");
                if (f) yc_snprintf(ui_draft(f), 64, "@Coder look");   /* J12: an ACP agent: the line says ycode gives it directly */
                at = yc_now(); phase = 41; break;
            }
            if (phase == 41) {
                if (S.shot_pending) break;
                if (STILL_WAITING(!ui_composer_test_direct_hint(), at, 5)) break;
                hint = ui_composer_test_direct_hint();
                ui_thread *f = model_thread(first);
                if (f) ui_draft(f)[0] = 0;
                const ui_item *note = NULL;
                for (int i = 0; f && i < f->nitems && !note; i++) if (f->items[i].kind == IT_INFO && f->items[i].title && !strncmp(f->items[i].title, "direct:", 7)) note = &f->items[i];
                before = 0;
                for (int i = 0; i < M.nthreads; i++) before += M.threads[i]->role && !strcmp(M.threads[i]->role, role_id) && M.threads[i]->origin == first;
                if (note) ui_cmd(CMD_DIRECT, 0, first, note->title + 7, note->output, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                int now_n = 0;
                const ui_thread *d = NULL;
                for (int i = 0; i < M.nthreads; i++)
                    if (M.threads[i]->role && !strcmp(M.threads[i]->role, role_id) && M.threads[i]->origin == first) { now_n++; d = M.threads[i]; }
                if (STILL_WAITING(now_n <= before, at, 20)) break;
                direct = now_n == before + 1 && d && !d->driven;   /* the person's own: nobody drives it */
                ui_pref_set(PREF_AGENT_TOOLS, 0);   /* J12: the agent cannot send work on: ycode does, the agent not asked */
                ui_thread *f = model_thread(first);
                before = 0;
                for (int i = 0; i < M.nthreads; i++) before += M.threads[i]->role && !strcmp(M.threads[i]->role, role_id) && M.threads[i]->origin == first;
                before = before * 1000 + (f ? f->turn_count : 0);
                yc_msg *m = yc_msg_new(CMD_PROMPT);
                m->thread = first;
                m->s1 = yc_strdup("@Coder do it yourself now");
                m->s3 = ui_named_in(m->s1);
                yc_core_send(m);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                int now_n = 0;
                for (int i = 0; i < M.nthreads; i++) now_n += M.threads[i]->role && !strcmp(M.threads[i]->role, role_id) && M.threads[i]->origin == first;
                ui_thread *f = model_thread(first);
                if (STILL_WAITING(now_n <= before / 1000, at, 20)) break;
                if (yc_now() - at < 1.0) break;
                fallback = now_n == before / 1000 + 1 && f && f->turn_count == before % 1000;   /* (no turn of the agent's) */
                ui_pref_set(PREF_AGENT_TOOLS, 1);
                phase = 7; break;
            }
            fprintf(stderr, "selftest: dispatch named=%d roster=%d as_role=%d reported=%d no_ask=%d not_sent=%d direct=%d fallback=%d chips=%d hint=%d\n", named, roster,
                    as_role, reported, no_ask, not_sent, direct, fallback, chips, hint);
            clear_env("YCODE_SELFTEST_DISPATCH");
            if (home) ui_select_thread(home);
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_DRIVEN") && yc_now() - S.step_t > 1.5) {
            /* batch 8 step 2 (J15-J19): a mock Claude thread drives a child (start_thread, send_to_thread; a thread it does not
             * drive refused); the child has no row and refuses the person's message, its waiting bubbles up to the driver;
             * taken over, the driver is told (shot driven: the child's bar in place of the composer) */
            static int phase, tools_ok, unlisted, refused, bubbled, taken, told, carded, paneled;
            static double at;
            static int64_t parent, child, first;
            static int barred, tokened;
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = t->project;
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_strdup("drive it");
                yc_core_send(m);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* the driver's answer: the mock's line */
                ui_thread *p = model_thread(M.selected);
                const char *line = NULL;
                for (int i = 0; p && p->id != first && i < p->nitems && !line; i++)
                    if (p->items[i].kind == IT_TEXT && p->items[i].text.p && strstr(p->items[i].text.p, "drive: child=")) line = p->items[i].text.p;
                if (STILL_WAITING(!line, at, 30)) break;
                if (line) {
                    parent = p->id;
                    child = strtoll(strstr(line, "child=") + 6, NULL, 10);
                    tools_ok = strstr(line, "sent=1 refused=1 marked=1") != NULL;
                    p->tray_open = true;   /* its activity bar open: the thread it drives in it (checked before the panel covers it) */
                }
                at = yc_now(); phase = 15; break;
            }
            if (phase == 15) {   /* J19: the driver's conversation: its card; opened, the child beside it */
                { ui_thread *ch = model_thread(child); if (ch && ch->used <= 0) ch->used = 4321; }   /* (still in its turn: its usage not said yet; the rows' tokens drawn from this copy) */
                if (yc_now() - at < 1.0) break;
                carded = ui_chat_test_sent_cards() > 0;
                barred = ui_chat_test_driven_rows() >= 1;
                tokened = ui_chat_test_driven_tokens() && ui_chat_test_sent_card_meta();   /* (the rows and the card: its tokens) */
                shot("driven-card");
                at = yc_now(); phase = 151; break;
            }
            if (phase == 151) {   /* (the card's shot taken: then the panel) */
                if (S.shot_pending) break;
                ui_thread *pp = model_thread(parent);
                if (pp) pp->sub_view = child;
                at = yc_now(); phase = 16; break;
            }
            if (phase == 16) {
                if (yc_now() - at < 1.2) break;
                ui_thread *pp = model_thread(parent);
                paneled = pp && pp->sub_view == child;
                shot("driven-panel");
                phase = 17; break;
            }
            if (phase == 17) {
                if (S.shot_pending) break;
                ui_thread *pp = model_thread(parent);
                if (pp) pp->sub_view = 0;
                at = yc_now(); phase = 2; break;
            }
            ui_thread *c = child ? model_thread(child) : NULL, *p = parent ? model_thread(parent) : NULL;
            if (phase == 2) {   /* its row folded into the driver's; its waiting (a permission) counted there */
                if (STILL_WAITING(!c || !c->driven || !p || p->sent_waiting < 1, at, 20)) break;
                unlisted = c && c->driven == parent && !ui_thread_list_test_listed(c);
                bubbled = p && p->sent_waiting >= 1 && p->sent_all == 1;
                ui_cmd(CMD_PROMPT, 0, child, "hello from the person", NULL, 0, 0);   /* J53: heard (queued: it waits for a permission) */
                ui_select_thread(child);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (yc_now() - at < 1.5) break;
                bool there = false;
                for (int i = 0; c && i < c->nitems; i++) if (c->items[i].text.p && strstr(c->items[i].text.p, "hello from the person")) there = true;
                for (int i = 0; c && i < c->nqueue; i++) if (c->queue[i].text && strstr(c->queue[i].text, "hello from the person")) there = true;
                refused = c && there;   /* (J53: "heard"; J15 refused it before 12-08) */
                shot("driven");
                phase = 4; break;
            }
            if (phase == 4) {
                if (S.shot_pending) break;
                ui_cmd(CMD_TAKEOVER, 0, child, NULL, NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* its own again; the driver told (a report) */
                bool mine = c && !c->driven;
                bool heard = false;
                for (int i = 0; p && i < p->nitems; i++) if (p->items[i].kind == IT_USER && p->items[i].text.p && strstr(p->items[i].text.p, "took over")) heard = true;
                if (STILL_WAITING(!mine || !heard, at, 20)) break;
                taken = mine;
                told = heard;
                phase = 6; break;
            }
            fprintf(stderr, "selftest: driven tools=%d unlisted=%d bubbled=%d heard=%d taken=%d told=%d carded=%d paneled=%d barred=%d tokens=%d\n", tools_ok, unlisted, bubbled,
                    refused, taken, told, carded, paneled, barred, tokened);
            clear_env("YCODE_SELFTEST_DRIVEN");
            if (first) ui_select_thread(first);
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_ROLES") && yc_now() - S.step_t > 1.5) {
            /* batch 8 step 1: a role saved (on the mock agent, a marked background); a thread started as it runs as it, and
             * the mock got the background before its first message (ACP: no system prompt); the Roles page (shot roles) */
            static int phase, saved, runs_as, got_bg, capped, labelled, colored, avatar, picked, kept, hidden, homed, renamed, down, deleted;
            static int64_t hp;
            static char hdir[1024];
            static double at;
            static char role_id[40];
            static int64_t first;   /* (t is the selected thread: the new one once it is chosen) */
            if (phase == 0) {
                if (!t) break;
                first = t->id;
                ui_role_test_save("Reviewer", "mock", "ROLE-BG-MARK-42: you review code.");
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                const ui_role *rs;
                int n = ui_roles(&rs);
                for (int i = 0; i < n; i++)
                    if (!strcmp(rs[i].name, "Reviewer")) { yc_snprintf(role_id, sizeof role_id, "%s", rs[i].id); saved = 1; colored = rs[i].color == 3; }   /* (others may be there: an earlier step's) */
                if (STILL_WAITING(!saved, at, 10)) break;
                ui_role_test_avatars(true);
                M.select_next_new = t->project;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = t->project;
                m->s1 = yc_strdup("mock");
                m->s2 = yc_strdup("quick review this");
                m->s4 = yc_printf("{\"role\":\"%s\"}", role_id);
                yc_core_send(m);
                at = yc_now(); phase = 2; break;
            }
            ui_thread *w = model_thread(M.selected);
            if (phase == 2) {
                bool done = w && w->id != first && w->turn_count > 0 && !ui_thread_busy(w);
                if (STILL_WAITING(!done, at, 20)) break;
                runs_as = w && w->role && !strcmp(w->role, role_id);
                avatar = ui_role_test_avatars(false) > 0;   /* J1: its row in the list shows the role's avatar */
                char *path = yc_printf("%s/mock-acp-prompt.txt", getenv("YCODE_DATA_DIR"));
                size_t n = 0;
                char *got = yc_fs_read(path, 1 << 16, &n);
                got_bg = got && strstr(got, "ROLE-BG-MARK-42") && strstr(got, "[ycode role: Reviewer]") && strstr(got, "quick review this");
                free(got);
                free(path);
                ui_cmd(CMD_SET_CONFIG, 0, w->id, "mode", "auto", 0, 0);   /* above its role's ceiling ("ask"): refused */
                at = yc_now(); phase = 20; break;
            }
            if (phase == 20) {
                if (yc_now() - at < 1.0) break;
                const char *mode = NULL;
                for (int c = 0; w && c < w->nconfigs; c++) if (w->configs[c].id && !strcmp(w->configs[c].id, "mode")) mode = w->configs[c].current;
                capped = mode && !strcmp(mode, "ask");
                ui_cmd(CMD_SET_AGENT, 0, w->id, "mock", NULL, 0, 0);   /* the plain agent next (J5: two speakers) */
                ui_cmd(CMD_PROMPT, 0, w->id, "quick and now you", NULL, 0, 0);
                at = yc_now(); phase = 21; break;
            }
            if (phase == 21) {
                bool done = w && w->turn_count >= 2 && !ui_thread_busy(w) && w->speakers >= 2;
                if (STILL_WAITING(!done, at, 20)) break;
                labelled = w && w->speakers >= 2 && !w->role;
                if (yc_now() - at < 0.6) break;
                shot("roles-chat");
                phase = 22; break;
            }
            if (phase == 22) {
                if (S.shot_pending) break;
                ui_settings_open(SET_PAGE_ROLES);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) { if (yc_now() - at < 0.8) break; shot("roles"); phase = 4; break; }
            if (phase == 4) { if (S.shot_pending) break; ui_settings_test_close(); ui_role_test_open(role_id); at = yc_now(); phase = 41; break; }
            if (phase == 41) {   /* its avatar row; the model, effort, mode from what the mock reported (menus) */
                if (yc_now() - at < 0.8) break;
                picked = ui_role_test_choices() > 0;
                shot("role-dialog"); phase = 42; break;
            }
            if (phase == 42) {   /* J7: a field the dialog does not show (its MCP list), set by hand */
                if (S.shot_pending) break;
                ui_role_test_close();
                yc_msg *m = yc_msg_new(CMD_ROLE);
                m->i1 = YC_ROLE_SET;
                m->blob = yc_printf("{\"id\":\"%s\",\"name\":\"Reviewer\",\"agent\":\"mock\",\"background\":\"ROLE-BG-MARK-42: you review code.\",\"mode\":\"ask\","
                                    "\"color\":3,\"mcp\":[\"kept-mcp\"]}", role_id);
                m->nblob = strlen(m->blob);
                yc_core_send(m);
                at = yc_now(); phase = 50; break;
            }
            char *rjson = phase >= 50 ? yc_printf("%s/roles.json", getenv("YCODE_DATA_DIR")) : NULL;
            size_t rn = 0;
            char *rtext = rjson ? yc_fs_read(rjson, 1 << 20, &rn) : NULL;
            bool has_mcp = rtext && strstr(rtext, "kept-mcp");
            free(rjson); free(rtext);
            const ui_role *me = ui_role_find(role_id);
            const ui_bot *hb = ui_bot_of_role(role_id);
            if (phase == 50) {   /* edited in its dialog (only in its home now): the hand-set field kept */
                if (STILL_WAITING(!has_mcp, at, 10)) break;
                ui_role_test_resave(role_id, "Reviewer", false);
                at = yc_now(); phase = 51; break;
            }
            if (phase == 51) {
                if (STILL_WAITING(!me || me->sessions, at, 10)) break;
                if (yc_now() - at < 0.5) break;   /* (the file written after) */
                kept = has_mcp;
                char *named = ui_named_in("@Reviewer have a look");
                hidden = named == NULL;
                free(named);
                yc_msg *m = yc_msg_new(CMD_BOT_CREATE);   /* its home, made when wanted */
                m->s4 = yc_strdup(role_id);
                yc_core_send(m);
                at = yc_now(); phase = 52; break;
            }
            if (phase == 52) {
                if (STILL_WAITING(!hb || hb->project <= 0 || !model_project(hb->project), at, 20)) break;
                hp = hb->project;
                yc_snprintf(hdir, sizeof hdir, "%s", hb->folder ? hb->folder : "");
                char *agents = yc_printf("%s/AGENTS.md", hdir), *soul = yc_printf("%s/SOUL.md", hdir);
                const ui_project *pp = model_project(hp);
                homed = pp->bot == hb->id && pp->name && !strcmp(pp->name, "Reviewer") && yc_fs_exists(agents) && !yc_fs_exists(soul);
                free(agents); free(soul);
                ui_role_test_open(role_id);
                at = yc_now(); phase = 53; break;
            }
            if (phase == 53) { if (yc_now() - at < 0.5) break; ui_role_test_bottom(); at = yc_now(); phase = 531; break; }
            if (phase == 531) { if (yc_now() - at < 0.5) break; shot("role-home"); phase = 54; break; }
            if (phase == 54) {   /* renamed: its home's name follows */
                if (S.shot_pending) break;
                ui_role_test_close();
                ui_role_test_resave(role_id, "Reviewer Two", false);
                at = yc_now(); phase = 55; break;
            }
            if (phase == 55) {
                const ui_project *pp = model_project(hp);
                bool done = hb && hb->name && !strcmp(hb->name, "Reviewer Two") && pp && pp->name && !strcmp(pp->name, "Reviewer Two");
                if (STILL_WAITING(!done, at, 10)) break;
                renamed = 1;
                yc_msg *m = yc_msg_new(CMD_BOT_DELETE);   /* its home taken down: the bot stays */
                m->ver = (uint64_t)hb->id;
                yc_core_send(m);
                at = yc_now(); phase = 56; break;
            }
            if (phase == 56) {
                if (STILL_WAITING(hb || model_project(hp) || yc_fs_exists(hdir), at, 15)) break;
                down = me != NULL;
                yc_msg *m = yc_msg_new(CMD_BOT_CREATE);   /* again, then the bot deleted: its home goes with it */
                m->s4 = yc_strdup(role_id);
                yc_core_send(m);
                at = yc_now(); phase = 57; break;
            }
            if (phase == 57) {
                if (STILL_WAITING(!hb || hb->project <= 0, at, 20)) break;
                hp = hb->project;
                yc_snprintf(hdir, sizeof hdir, "%s", hb->folder ? hb->folder : "");
                yc_msg *m = yc_msg_new(CMD_ROLE);
                m->i1 = YC_ROLE_DELETE;
                m->s1 = yc_strdup(role_id);
                yc_core_send(m);
                at = yc_now(); phase = 58; break;
            }
            if (phase == 58) {
                if (STILL_WAITING(me || hb || model_project(hp) || yc_fs_exists(hdir), at, 15)) break;
                deleted = 1;
                phase = 59; break;
            }
            fprintf(stderr, "selftest: roles saved=%d runs_as=%d got_bg=%d capped=%d labelled=%d colored=%d avatar=%d picked=%d kept=%d hidden=%d homed=%d "
                    "renamed=%d down=%d deleted=%d\n", saved, runs_as, got_bg, capped, labelled, colored, avatar, picked, kept, hidden, homed, renamed, down, deleted);
            clear_env("YCODE_SELFTEST_ROLES");
            if (first) ui_select_thread(first);
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_BOTSOFF") && yc_now() - S.step_t > 1.5) {
            /* 12-10: bots off: no Bots section, no bot commands, the Roles page a roles' one (shot roles-plain); a role saved then
             * is a plain one with no home; made a bot (bots on): its home made; a plain role again: the home stays, unshown; a
             * bot again: that home, no second one */
            static int phase, gone, nocmd, plain, made, kept, unshown, again, back, listed;   /* listed: the section's rows with it a bot */
            static double at;
            static char rid[40];
            static int64_t hid;
            const ui_role *me = rid[0] ? ui_role_find(rid) : NULL;
            const ui_bot *hb = rid[0] ? ui_bot_of_role(rid) : NULL;
            if (phase == 0) {
                ui_pref_set(PREF_BOTS, 0);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* (the section folded away: then not built at all) */
                if (yc_now() - at < 0.6) break;
                ui_layout_test_built("a-bots-list");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (yc_now() - at < 0.3) break;
                gone = ui_layout_test_built("a-bots-list") == 0 && ui_bots_count() == 0;
                nocmd = !ui_picker_test_offers(TR_cmd_new_bot) && !ui_picker_test_offers(TR_cmd_bot_automations);
                ui_settings_open(SET_PAGE_ROLES);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) { if (yc_now() - at < 0.8) break; shot("roles-plain"); phase = 4; break; }
            if (phase == 4) {
                if (S.shot_pending) break;
                ui_settings_test_close();
                ui_role_test_save("Plainly", "mock", "A plain role.");
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                const ui_role *rs;
                int n = ui_roles(&rs);
                for (int i = 0; i < n; i++) if (!strcmp(rs[i].name, "Plainly")) yc_snprintf(rid, sizeof rid, "%s", rs[i].id);
                if (STILL_WAITING(!rid[0], at, 10)) break;
                if (yc_now() - at < 2.0) break;   /* (a home would have been asked for by now) */
                me = ui_role_find(rid);
                plain = me && !me->bot && !ui_bot_of_role(rid);
                ui_pref_set(PREF_BOTS, 1);
                ui_role_test_set_bot(rid, true);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (STILL_WAITING(!hb || hb->project <= 0 || !model_project(hb->project), at, 20)) break;
                hid = hb->id;
                made = ui_bot_shown(hb);
                listed = ui_bots_count();   /* (other scenes' bots in the data dir too) */
                ui_role_test_set_bot(rid, false);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                if (STILL_WAITING(!me || me->bot, at, 10)) break;
                if (yc_now() - at < 0.5) break;
                kept = hb && hb->id == hid;
                unshown = hb && !ui_bot_shown(hb) && ui_bots_count() == listed - 1;
                ui_role_test_set_bot(rid, true);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(!me || !me->bot, at, 10)) break;
                if (yc_now() - at < 2.0) break;   /* (a second home would have come by now) */
                int homes = 0;
                for (int i = 0; i < M.nbots; i++) homes += M.bots[i].role && !strcmp(M.bots[i].role, rid);
                again = homes == 1 && hb && hb->id == hid && ui_bot_shown(hb);
                back = ui_bots_count() == listed && ui_picker_test_offers(TR_cmd_new_bot);
                yc_msg *m = yc_msg_new(CMD_ROLE);   /* (cleared away: the home goes with it) */
                m->i1 = YC_ROLE_DELETE;
                m->s1 = yc_strdup(rid);
                yc_core_send(m);
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) { if (STILL_WAITING(me || hb, at, 15)) break; phase = 10; break; }
            fprintf(stderr, "selftest: botsoff gone=%d nocmd=%d plain=%d made=%d kept=%d unshown=%d again=%d back=%d\n", gone, nocmd, plain, made, kept, unshown, again, back);
            clear_env("YCODE_SELFTEST_BOTSOFF");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_STORAGE") && yc_now() - S.step_t > 1.5) {
            /* worktree step 6: the Storage page lists a worktree ycode made and a folder under the root it does not know (shot
             * storage); the worktree deleted (its snapshot), then restored from it */
            static int phase, listed, deleted, restored;
            static double at;
            static int64_t wt_thread, main_thread;
            if (phase == 0) {
                if (!t) break;
                main_thread = t->id;   /* (selected again at the end: later steps work in the project's folder) */
                M.select_next_new = t->project;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = t->project;
                m->s1 = yc_strdup("mock");
                m->s2 = yc_strdup("quick work in a worktree");
                m->i1 = 1;
                m->blob = yc_strdup("{}");
                m->nblob = 2;
                yc_core_send(m);
                char *loose = yc_printf("%s/stray-%d/left", getenv("YCODE_WORKTREES_DIR"), (int)((long long)(yc_now() * 1000) % 100000));
                yc_fs_mkdirs(loose, YC_FS_SHARED, NULL);
                free(loose);
                at = yc_now(); phase = 1; break;
            }
            ui_thread *w = wt_thread ? model_thread(wt_thread) : model_thread(M.selected);
            if (phase == 1) {
                if (STILL_WAITING(!w || !w->worktree || w->wt_state != YC_WT_READY || ui_thread_busy(w), at, 30)) break;
                wt_thread = w->id;
                ui_settings_open(SET_PAGE_STORAGE);
                at = yc_now(); phase = 2; break;
            }
            int loose = -1, rows = ui_storage_test(&loose);
            if (phase == 2) {
                if (STILL_WAITING(rows < 1 || loose < 1, at, 15)) break;
                listed = 1;
                if (yc_now() - at < 0.8) break;
                shot("storage");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                yc_msg *m = yc_msg_new(CMD_STORAGE);
                m->i1 = YC_STORE_DELETE;
                m->ver = (uint64_t)ui_storage_test_id(w->worktree);
                yc_core_send(m);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* its folder gone, its row deleted (with a snapshot) */
                int st = -1;
                if (w && w->worktree) { ui_res_refresh((yc_rkey){ RK_STORAGE, 0, 0, NULL }); ui_storage_test_id_state(w->worktree, &st); }
                bool gone = w && w->worktree && !yc_fs_exists(w->worktree) && st == YC_WT_DELETED;
                if (STILL_WAITING(!gone, at, 20)) break;
                deleted = 1;
                yc_msg *m = yc_msg_new(CMD_STORAGE);
                m->i1 = YC_STORE_RESTORE;
                m->ver = (uint64_t)ui_storage_test_id(w->worktree);
                yc_core_send(m);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                int st = -1;
                if (w && w->worktree) { ui_res_refresh((yc_rkey){ RK_STORAGE, 0, 0, NULL }); ui_storage_test_id_state(w->worktree, &st); }
                bool back = w && w->worktree && yc_fs_exists(w->worktree) && st == YC_WT_READY;
                if (STILL_WAITING(!back, at, 20)) break;
                restored = 1;
                ui_settings_test_close();
                if (main_thread) ui_select_thread(main_thread);
                phase = 6; break;
            }
            fprintf(stderr, "selftest: storage listed=%d deleted=%d restored=%d\n", listed, deleted, restored);
            clear_env("YCODE_SELFTEST_STORAGE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SEARCHWORDS") && yc_now() - S.step_t > 1.5) {
            /* F3: words only in an old conversation's text (not its title: "two sentence summary" is past the 60 characters of
             * the base thread's first message): found by the thread list's search, opened at that item; then ⌘F there */
            static int phase, found, opened, infind;
            static double at;
            if (phase == 0) {
                M.sidebar_shown = true; M.threads_open = true;
                ui_thread_list_test_search("two sentence summary");
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(ui_thread_list_test_content() < 1, at, 15)) break;
                found = ui_thread_list_test_content();
                ui_thread_list_test_open_hit();
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (yc_now() - at < 1.0) break;
                opened = M.selected > 0;
                ui_thread_list_test_search("");
                ui_chat_test_find("sentence");
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                int cur;
                if (STILL_WAITING(ui_chat_test_find_hits(&cur) < 1, at, 10)) break;
                ui_chat_test_find_next();
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (yc_now() - at < 0.8) break;
                int cur;
                infind = ui_chat_test_find_hits(&cur) >= 1 && cur == 0;
                shot("search-words");
                phase = 5; break;
            }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: searchwords found=%d opened=%d infind=%d\n", found > 0, opened, infind);
            clear_env("YCODE_SELFTEST_SEARCHWORDS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LINTTOOLS") && yc_now() - S.step_t > 1.5) {
            /* lint step 2: a saved Python file with a syntax error (not a language of ycode's own bracket rule): the installed
             * checker's error (ruff or python3, RK_PROBLEMS), in the list ("!"), and "Fix the problems" into the composer */
            static int phase, errors, listed, fixed;
            static char source[32];
            static double at;
            ui_doc_status d;
            bool shown = ui_editor_status(&d);
            if (phase == 0) { at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING((!shown || d.errors < 1), at, 20)) break;
                errors = d.errors;
                const yc_problem *pr;
                int n = ui_editor_problems(&pr);
                for (int i = 0; i < n; i++) if (pr[i].source[0]) yc_snprintf(source, sizeof source, "%s", pr[i].source);
                ui_picker_open(ui);
                ui_picker_test_query("!");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (yc_now() - at < 0.6) break;
                listed = ui_picker_test_hits();
                shot("lint-tools");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                ui_picker_test_close(ui);
                fixed = ui_editor_test_fix();
                phase = 4; break;
            }
            ui_thread *w = model_thread(M.selected);
            ui_project *pp = !w && M.draft_project ? model_project(M.draft_project) : NULL;
            ui_thread *d2 = w ? w : pp ? model_draft(pp->id, false) : NULL;
            bool in_composer = d2 && strstr(ui_draft_text(d2), "bad.py:1:");
            fprintf(stderr, "selftest: linttools errors=%d source=%s listed=%d fixed=%d in_composer=%d\n", errors, source, listed > 0, fixed, in_composer);
            if (d2) ui_draft(d2)[0] = 0;
            clear_env("YCODE_SELFTEST_LINTTOOLS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LINTCARD") && yc_now() - S.step_t > 1.5) {
            /* the lint hover card (shot lint-card): the pointer on the first problem's span opens its card; the pointer
             * off both the span and the card closes it a moment later */
            static int phase;
            static double at;
            if (phase == 0) {
                float x, y;
                if (!ui_editor_test_problem_point(ui, &x, &y)) break;
                cui_input_mouse_move(ui, x, y);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (yc_now() - at < 0.6) break;
                shot("lint-card");
                phase = 2; break;
            }
            if (phase == 2) {
                if (S.shot_pending) break;
                fprintf(stderr, "selftest: lintcard open=%d\n", ui_editor_test_card_open(ui));                cui_input_mouse_move(ui, 2, 2);   /* away from the span and the card */
                at = yc_now(); phase = 3; break;
            }
            if (yc_now() - at < 0.8) break;
            fprintf(stderr, "selftest: lintcard closed=%d\n", !ui_editor_test_card_open(ui));
            phase = 0;
            clear_env("YCODE_SELFTEST_LINTCARD");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LINT") && yc_now() - S.step_t > 1.5) {
            /* lint step 1: the open file (src/bad.c, a "(" never closed on its line 3) has one error: the status bar's
             * count, F8 to it, the wavy line (shot lint). Then the problems freed between the editor's build and the
             * status bar: an edit (its own problems shown from the next frame), another, and the symbols asked for
             * (their analysis replaces the problems at once, a small text): the status read after that counts the new
             * ones (the editor once kept a pointer to the old ones, a use after free, 2026-12-03) */
            static int phase, errors, line, after_free = -1;
            static double at;
            ui_doc_status d;
            bool shown = ui_editor_status(&d);
            if (phase == 0) { at = yc_now(); phase = 1; break; }
            if (phase == 4) { if (S.shot_pending) break; ui_editor_test_insert(0, " "); phase = 5; break; }   /* unsaved: the document's own problems */
            if (phase == 5) {
                ui_editor_test_insert(0, " ");
                int ns;
                ui_editor_symbols(&ns);
                after_free = ui_editor_status(&d) ? d.errors : -1;
                ui_editor_test_undo();
                ui_editor_test_undo();
                phase = 6; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!shown || d.errors < 1), at, 10)) break;
                errors = d.errors;
                ui_editor_test_caret(0, 0);
                ui_editor_test_next_problem();
                phase = 2; break;
            }
            if (phase == 2) {
                line = ui_editor_caret_line() + 1;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) { if (yc_now() - at < 0.6) break; shot("lint"); phase = 4; break; }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: lint errors=%d at_line=%d after_free=%d\n", errors, line, after_free);
            clear_env("YCODE_SELFTEST_LINT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SUGGEST") && yc_now() - S.step_t > 1.5) {
            /* the completion list (editor/suggest.c), in src/sug/ (tests/run.sh makes it): in a.py "comp" lists the function
             * compute_total, Tab takes it (shot suggest-words); "from .ut" lists util_a.py, Return puts in "util_a"; in
             * notes.md a link's "./" lists the folder, the folder pkg/ taken lists its mod.py (shot suggest-path); "#get"
             * lists the heading "Getting started" as getting-started; Esc puts it away */
            static int phase, words, took, pymod, pytook, path, deeper, anchor, esc, include, module;
            static double at;
            char first[200];
            if (phase == 0) {
                if (!t) break;
                ui_project *pr = model_project(t->project);
                ui_tab_open_file(pr ? pr->root : t->root, "src/sug/a.py", false);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(!ui_editor_test_use("sug/a.py"), at, 10)) break;
                if (!ui_editor_test_use("sug/a.py")) { phase = 20; break; }
                ui_editor_test_caret(2, 16);   /* "    return total"'s end */
                ui_editor_test_type(ui, "\n    comp");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                ui_editor_test_use("sug/a.py");
                if (STILL_WAITING(!ui_editor_test_suggest_has("compute_total", NULL), at, 5)) break;
                words = ui_editor_test_suggest_has("compute_total", NULL);
                if (yc_now() - at < 0.5) break;
                shot("suggest-words");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                ui_editor_test_use("sug/a.py");
                ui_editor_test_suggest(first, sizeof first);
                took = !strcmp(first, "compute_total") && ui_editor_test_suggest_key(ui, CUI_KEY_TAB);
                size_t n = 0;
                char *text = ui_editor_text(&n);
                took = took && strstr(text, "\n    compute_total") != NULL;
                free(text);
                ui_editor_test_type(ui, "\nfrom .ut");
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                ui_editor_test_use("sug/a.py");
                if (STILL_WAITING(!ui_editor_test_suggest_has("util_a.py", "util_a"), at, 5)) break;
                pymod = ui_editor_test_suggest_has("util_a.py", "util_a");
                ui_editor_test_suggest(first, sizeof first);
                pytook = !strcmp(first, "util_a.py") && ui_editor_test_suggest_key(ui, CUI_KEY_ENTER);
                size_t n = 0;
                char *text = ui_editor_text(&n);
                pytook = pytook && strstr(text, "\nfrom .util_a") != NULL;
                free(text);
                ui_editor_run(ED_SAVE);
                ui_project *pr = model_project(t->project);
                ui_tab_open_file(pr ? pr->root : t->root, "src/sug/notes.md", false);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(!ui_editor_test_use("sug/notes.md"), at, 10)) break;
                if (!ui_editor_test_use("sug/notes.md")) { phase = 20; break; }
                ui_editor_test_caret(3, 8);   /* "See [a](" */
                ui_editor_test_type(ui, "./");
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                ui_editor_test_use("sug/notes.md");
                if (STILL_WAITING(!ui_editor_test_suggest_has("pkg/", "pkg/"), at, 5)) break;
                path = ui_editor_test_suggest_has("pkg/", "pkg/") && ui_editor_test_suggest_has("util_a.py", NULL);
                if (yc_now() - at < 0.5) break;
                shot("suggest-path");
                phase = 7; break;
            }
            if (phase == 7) {
                if (S.shot_pending) break;
                ui_editor_test_use("sug/notes.md");
                int n = ui_editor_test_suggest(first, sizeof first);
                for (int k = 0; k < n && strcmp(first, "pkg/"); k++) {   /* down to pkg/ (the rows' order is the list's) */
                    ui_editor_test_suggest_key(ui, CUI_KEY_DOWN);
                    if (ui_editor_test_suggest_picked(first, sizeof first) && !strcmp(first, "pkg/")) break;
                }
                ui_editor_test_suggest_key(ui, CUI_KEY_TAB);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                ui_editor_test_use("sug/notes.md");
                if (STILL_WAITING(!ui_editor_test_suggest_has("mod.py", "mod.py"), at, 5)) break;
                deeper = ui_editor_test_suggest_has("mod.py", "mod.py");
                ui_editor_test_suggest_key(ui, CUI_KEY_ENTER);
                size_t n = 0;
                char *text = ui_editor_text(&n);
                deeper = deeper && strstr(text, "See [a](./pkg/mod.py") != NULL;
                free(text);
                ui_editor_test_type(ui, ")\n[b](#get");
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {
                ui_editor_test_use("sug/notes.md");
                if (STILL_WAITING(!ui_editor_test_suggest_has("Getting started", "getting-started"), at, 5)) break;
                anchor = ui_editor_test_suggest_has("Getting started", "getting-started");
                esc = ui_editor_test_suggest_key(ui, CUI_KEY_ESCAPE);
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {
                if (yc_now() - at < 0.3) break;
                ui_editor_test_use("sug/notes.md");
                esc = esc && ui_editor_test_suggest(NULL, 0) == 0 && !ui_editor_test_suggest_has("notes.md", NULL);
                ui_editor_run(ED_SAVE);
                ui_project *pr = model_project(t->project);
                ui_tab_open_file(pr ? pr->root : t->root, "src/sug/c/main.c", false);
                at = yc_now(); phase = 11; break;
            }
            /* a bare include by name: c/main.c includes "ui/widget.h" (found at src/sug/c/ui/): "#include "wid" lists
             * widget.h from the folder's files, put in from that root as "ui/widget.h". A TypeScript file whose imports
             * end in .js: "./li" lists lib.ts, put in as "lib.js" */
            if (phase == 11) {
                if (STILL_WAITING(!ui_editor_test_use("c/main.c"), at, 10)) break;
                if (!ui_editor_test_use("c/main.c")) { phase = 20; break; }
                ui_editor_test_caret(1, 0);
                ui_editor_test_type(ui, "#include \"wid");
                at = yc_now(); phase = 12; break;
            }
            if (phase == 12) {
                ui_editor_test_use("c/main.c");
                if (STILL_WAITING(!ui_editor_test_suggest_has("widget.h", "ui/widget.h"), at, 8)) break;
                include = ui_editor_test_suggest_has("widget.h", "ui/widget.h");
                ui_editor_test_suggest_key(ui, CUI_KEY_ESCAPE);
                ui_editor_run(ED_SAVE);
                ui_project *pr = model_project(t->project);
                ui_tab_open_file(pr ? pr->root : t->root, "src/sug/web/app.ts", false);
                at = yc_now(); phase = 13; break;
            }
            if (phase == 13) {
                if (STILL_WAITING(!ui_editor_test_use("web/app.ts"), at, 10)) break;
                if (!ui_editor_test_use("web/app.ts")) { phase = 20; break; }
                ui_editor_test_caret(1, 0);
                ui_editor_test_type(ui, "import { x } from './li");
                at = yc_now(); phase = 14; break;
            }
            if (phase == 14) {
                ui_editor_test_use("web/app.ts");
                if (STILL_WAITING(!ui_editor_test_suggest_has("lib.ts", "lib.js"), at, 5)) break;
                module = ui_editor_test_suggest_has("lib.ts", "lib.js");
                if (!module) {
                    int n = ui_editor_test_suggest(first, sizeof first);
                    fprintf(stderr, "selftest: suggest module rows=%d first=%s\n", n, first);
                }
                ui_editor_test_suggest_key(ui, CUI_KEY_ESCAPE);
                ui_editor_run(ED_SAVE);
                phase = 20; break;
            }
            fprintf(stderr, "selftest: suggest words=%d took=%d pymod=%d pytook=%d path=%d deeper=%d anchor=%d esc=%d include=%d module=%d\n",
                    words, took, pymod, pytook, path, deeper, anchor, esc, include, module);
            clear_env("YCODE_SELFTEST_SUGGEST");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LINKS") && yc_now() - S.step_t > 1.5) {
            /* following links (editor/links.c), in src/lk/ (tests/run.sh makes it): in docs/a.md ⌘-click on [to b](b.md#second-part)
             * opens b.md at that heading's line; [code](../web/app.ts) opens it; there, './lib.js' opens lib.ts; py/a.py's
             * "from .util" opens util.py; c/main.c's bare "w.h" opens c/ui/w.h; [gone](nope.md) is said missing; in the
             * preview (a.md alone) a clicked "b.md#second-part" opens b.md, and a clicked "#tail" scrolls to that heading; in ign/ (git
             * ignores it: not in the file index) the preview's bare "c.md" opens its neighbour */
            static int phase, heading, code, ts, py, inc, miss, preview, scrolled, ignored, f0, m0;
            static double at;
            ui_project *pr = t ? model_project(t->project) : NULL;
            int64_t root = pr ? pr->root : t ? t->root : 0;
            int f = 0, m = 0;
            ui_links_test_counts(&f, &m);
            if (phase == 0) {
                if (!t) break;
                ui_links_test_counts(&f0, &m0);
                ui_tab_open_file(root, "src/lk/docs/a.md", false);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* a.md: to b.md's "Second part" (line 4) */
                if (STILL_WAITING(!ui_editor_test_use("lk/docs/a.md"), at, 10)) break;
                ui_editor_test_use("lk/docs/a.md");
                ui_editor_test_follow(ui, 2, 3);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                bool there = ui_editor_test_use("lk/docs/b.md") && ui_editor_caret_line() == 4;
                if (STILL_WAITING(!there, at, 8)) break;
                heading = there;
                if (yc_now() - at < 0.4) break;
                shot("link-heading");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                ui_tab_open_file(root, "src/lk/docs/a.md", false);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* [code](../web/app.ts) */
                if (STILL_WAITING(!ui_editor_test_use("lk/docs/a.md"), at, 8)) break;
                ui_editor_test_use("lk/docs/a.md");
                ui_editor_test_follow(ui, 4, 3);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* then './lib.js' in it: lib.ts */
                if (STILL_WAITING(!ui_editor_test_use("lk/web/app.ts"), at, 8)) break;
                code = ui_editor_test_use("lk/web/app.ts");
                if (code) ui_editor_test_follow(ui, 0, 22);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (STILL_WAITING(!ui_editor_test_use("lk/web/lib.ts"), at, 8)) break;
                ts = ui_editor_test_use("lk/web/lib.ts");
                ui_tab_open_file(root, "src/lk/py/a.py", false);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {   /* from .util */
                if (STILL_WAITING(!ui_editor_test_use("lk/py/a.py"), at, 8)) break;
                ui_editor_test_use("lk/py/a.py");
                ui_editor_test_follow(ui, 0, 7);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(!ui_editor_test_use("lk/py/util.py"), at, 8)) break;
                py = ui_editor_test_use("lk/py/util.py");
                ui_tab_open_file(root, "src/lk/c/main.c", false);
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {   /* #include "w.h": found at c/ui/w.h */
                if (STILL_WAITING(!ui_editor_test_use("lk/c/main.c"), at, 8)) break;
                ui_editor_test_use("lk/c/main.c");
                ui_editor_test_follow(ui, 0, 11);
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {
                if (STILL_WAITING(!ui_editor_test_use("lk/c/ui/w.h"), at, 8)) break;
                inc = ui_editor_test_use("lk/c/ui/w.h");
                ui_tab_open_file(root, "src/lk/docs/a.md", false);
                at = yc_now(); phase = 11; break;
            }
            if (phase == 11) {   /* [gone](nope.md): said missing, nothing opened */
                if (STILL_WAITING(!ui_editor_test_use("lk/docs/a.md"), at, 8)) break;
                ui_editor_test_use("lk/docs/a.md");
                ui_editor_test_follow(ui, 5, 3);
                at = yc_now(); phase = 12; break;
            }
            if (phase == 12) {
                if (STILL_WAITING(m == m0, at, 5)) break;
                miss = m == m0 + 1 && ui_editor_test_use("lk/docs/a.md");
                ui_tab *tab = ui_tab_active();
                if (tab && tab->kind == TAB_FILE) tab->mode = FILE_MODE_PREVIEW;
                at = yc_now(); phase = 13; break;
            }
            if (phase == 13) {   /* the preview alone: a clicked "#tail" scrolls to that heading */
                if (yc_now() - at < 0.8) break;
                ui_markdown_test_link("#tail");
                at = yc_now(); phase = 14; break;
            }
            if (phase == 14) {
                if (STILL_WAITING(ui_markdown_test_flashed() < 0, at, 5)) break;
                scrolled = ui_markdown_test_flashed() >= 0;
                if (yc_now() - at < 0.6) break;
                shot("link-preview");
                phase = 15; break;
            }
            if (phase == 15) {   /* a clicked "b.md#second-part": b.md opened */
                if (S.shot_pending) break;
                ui_markdown_test_link("b.md#second-part");
                at = yc_now(); phase = 16; break;
            }
            if (phase == 16) {
                ui_tab *tab = ui_tab_active();
                bool there = tab && tab->kind == TAB_FILE && tab->path && strstr(tab->path, "lk/docs/b.md");
                if (STILL_WAITING(!there, at, 8)) break;
                preview = there;
                ui_tab_open_file(root, "src/lk/ign/n.md", false);
                at = yc_now(); phase = 17; break;
            }
            if (phase == 17) {   /* in a folder git ignores (not in the file index): its preview's [c](c.md) opens ign/c.md */
                if (STILL_WAITING(!ui_editor_test_use("lk/ign/n.md"), at, 8)) break;
                ui_tab *tab = ui_tab_active();
                if (tab && tab->kind == TAB_FILE) tab->mode = FILE_MODE_PREVIEW;
                if (yc_now() - at < 0.6) break;
                ui_markdown_test_link("c.md");
                at = yc_now(); phase = 18; break;
            }
            if (phase == 18) {
                ui_tab *tab = ui_tab_active();
                bool there = tab && tab->kind == TAB_FILE && tab->path && strstr(tab->path, "lk/ign/c.md");
                if (STILL_WAITING(!there, at, 8)) break;
                ignored = there;
                phase = 20; break;
            }
            for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE) M.tabs[i].mode = FILE_MODE_SOURCE;
            fprintf(stderr, "selftest: links heading=%d code=%d ts=%d py=%d include=%d missing=%d preview_anchor=%d preview_link=%d ignored=%d followed=%d\n",
                    heading, code, ts, py, inc, miss, scrolled, preview, ignored, f - f0);
            clear_env("YCODE_SELFTEST_LINKS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_EDITING") && yc_now() - S.step_t > 1.5) {
            /* typing (editor/typing.c), keys as the window gives them, in src/ed/ (tests/run.sh makes it): in t.c "(" opens a
             * pair, ")" goes over its closer; Backspace in "()" takes both; " {" then Return splits the pair over three
             * lines; a line comment continued, an empty one ended; Shift+Tab outdents; ⇧⌥A comments the line; in n.md a
             * list item continued, an empty one ended */
            static int phase, pairs, delpair, split, cont, ended, outdent, block, list, listend;
            static double at;
            ui_project *pr = t ? model_project(t->project) : NULL;
            int64_t root = pr ? pr->root : t ? t->root : 0;
            size_t n = 0;
            if (phase == 0) { if (!t) break; ui_tab_open_file(root, "src/ed/t.c", false); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING(!ui_editor_test_use("ed/t.c"), at, 10)) break;
                if (!ui_editor_test_use("ed/t.c")) { phase = 20; break; }
                char *s;
                ui_editor_test_caret(0, 1);
                ui_editor_test_char(ui, "()a");
                s = ui_editor_text(&n); pairs = !strcmp(s, "x()a\n"); free(s);
                ui_editor_test_caret(0, 2);
                ui_editor_test_key(ui, CUI_KEY_BACKSPACE, 0);
                s = ui_editor_text(&n); delpair = !strcmp(s, "xa\n"); free(s);
                ui_editor_test_caret(0, 2);
                ui_editor_test_char(ui, " {");
                ui_editor_test_key(ui, CUI_KEY_ENTER, 0);
                s = ui_editor_text(&n); split = !strcmp(s, "xa {\n    \n}\n"); free(s);
                ui_editor_test_char(ui, "// note");
                ui_editor_test_key(ui, CUI_KEY_ENTER, 0);
                s = ui_editor_text(&n); cont = !strcmp(s, "xa {\n    // note\n    // \n}\n"); free(s);
                ui_editor_test_key(ui, CUI_KEY_ENTER, 0);
                s = ui_editor_text(&n); ended = !strcmp(s, "xa {\n    // note\n    \n}\n"); free(s);
                ui_editor_test_key(ui, CUI_KEY_TAB, CUI_MOD_SHIFT);
                s = ui_editor_text(&n); outdent = !strcmp(s, "xa {\n    // note\n\n}\n"); free(s);
                ui_editor_test_caret(0, 0);
                ui_editor_test_key(ui, CUI_KEY_A, CUI_MOD_SHIFT | CUI_MOD_ALT);
                s = ui_editor_text(&n); block = !strncmp(s, "/* xa { */\n", 11); free(s);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (yc_now() - at < 0.4) break;
                shot("editing");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                ui_editor_test_use("ed/t.c");
                ui_editor_run(ED_SAVE);
                ui_tab_open_file(root, "src/ed/n.md", false);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(!ui_editor_test_use("ed/n.md"), at, 10)) break;
                ui_editor_test_use("ed/n.md");
                char *s;
                ui_editor_test_caret(0, 5);
                ui_editor_test_key(ui, CUI_KEY_ENTER, 0);
                s = ui_editor_text(&n); list = !strcmp(s, "- one\n- \n"); free(s);
                ui_editor_test_key(ui, CUI_KEY_ENTER, 0);
                s = ui_editor_text(&n); listend = !strcmp(s, "- one\n\n"); free(s);
                ui_editor_run(ED_SAVE);
                phase = 20; break;
            }
            fprintf(stderr, "selftest: editing pairs=%d delpair=%d split=%d cont=%d ended=%d outdent=%d block=%d list=%d listend=%d\n", pairs,
                    delpair, split, cont, ended, outdent, block, list, listend);
            clear_env("YCODE_SELFTEST_EDITING");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_BLAME") && yc_now() - S.step_t > 1.5) {
            /* the caret line's blame (editor/blame.c): src/bl/a.c committed as "add lines" (tests/run.sh): its line 1 shows
             * it (shot blame); a line put in above (not saved): the same line, now line 2, still shows it, the new line none */
            static int phase, shown, mapped, fresh_line;
            static double at;
            ui_project *pr = t ? model_project(t->project) : NULL;
            int64_t root = pr ? pr->root : t ? t->root : 0;
            if (phase == 0) { if (!t) break; ui_tab_open_file(root, "src/bl/a.c", false); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING(!ui_editor_test_use("bl/a.c"), at, 10)) break;
                ui_editor_test_use("bl/a.c");
                ui_editor_test_caret(1, 0);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                ui_editor_test_use("bl/a.c");
                if (STILL_WAITING(strcmp(ui_editor_test_blame(), "add lines"), at, 10)) break;
                shown = !strcmp(ui_editor_test_blame(), "add lines");
                if (yc_now() - at < 0.4) break;
                shot("blame");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                ui_editor_test_use("bl/a.c");
                ui_editor_test_caret(0, 0);
                ui_editor_test_type(ui, "\n");   /* a new line 0; the caret on the old line 0, now 1 */
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                ui_editor_test_use("bl/a.c");
                if (STILL_WAITING(strcmp(ui_editor_test_blame(), "add lines"), at, 5)) break;
                mapped = !strcmp(ui_editor_test_blame(), "add lines") && ui_editor_caret_line() == 1;
                ui_editor_test_caret(0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (yc_now() - at < 0.3) break;
                ui_editor_test_use("bl/a.c");
                fresh_line = !ui_editor_test_blame()[0];
                ui_editor_test_undo_one();
                phase = 20; break;
            }
            fprintf(stderr, "selftest: blame shown=%d mapped=%d new_line=%d\n", shown, mapped, fresh_line);
            clear_env("YCODE_SELFTEST_BLAME");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_RENAME") && yc_now() - S.step_t > 1.5) {
            /* lint step 5: in src/ren.py, F2 on "size" selects its 3 uses in the function, typing renames them all; then
             * word completion (the setting on): "to" at a line's end shows "tal" (total), Tab takes it (shot rename) */
            static int phase, picked, renamed, ghost_ok, took;
            static double at;
            if (phase == 0) {   /* its tab in front, from the project's own folder (earlier steps may have left a worktree
                                 * thread selected, or the changes on top) */
                if (!t) break;
                ui_project *pr = model_project(t->project);
                ui_tab_open_file(pr ? pr->root : t->root, "src/ren.py", false);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (yc_now() - at < 1.0) break;
                for (int i = 0; i < M.ntabs; i++)
                    if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "src/ren.py") && M.active_tab != i) ui_tab_activate(i);
                if (STILL_WAITING(!ui_editor_test_editable(), at, 10)) break;
                if (!ui_editor_test_editable()) { phase = 4; break; }   /* (gave up: nothing typed anywhere) */
                ui_editor_test_caret(1, 5);
                picked = ui_editor_test_rename();
                ui_editor_test_type(ui, "sz");
                size_t n = 0;
                char *text = ui_editor_text(&n);
                int sz = 0;
                for (char *q = text; (q = strstr(q, "sz")); q += 2) sz++;
                renamed = sz == 3 && !strstr(text, "size");
                free(text);
                ui_pref_set(PREF_WORD_COMPLETE, 1);
                ui_pref_set(PREF_SUGGEST, 0);   /* (the list, up, would put the ghost away) */
                ui_editor_test_one_caret();
                ui_editor_test_caret(3, 21);   /* the last line's end */
                ui_editor_test_type(ui, "\n    to");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(strcmp(ui_editor_test_ghost(), "tal"), at, 5)) break;
                ghost_ok = 1;
                if (yc_now() - at < 0.5) break;
                shot("rename");
                phase = 3; break;
            }
            if (phase == 3) {
                if (S.shot_pending) break;
                took = ui_editor_test_tab(ui);
                size_t n = 0;
                char *text = ui_editor_text(&n);
                took = took && strstr(text, "\n    total\n") != NULL;
                free(text);
                ui_pref_set(PREF_WORD_COMPLETE, 0);
                ui_pref_set(PREF_SUGGEST, 1);
                ui_editor_run(ED_SAVE);   /* (no backup left for the next run) */
                phase = 4; break;
            }
            fprintf(stderr, "selftest: rename picked=%d renamed=%d ghost=%d took=%d\n", picked, renamed, ghost_ok, took);
            clear_env("YCODE_SELFTEST_RENAME");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_FINDBIG") && yc_now() - S.step_t > 1.5) {
            /* U12: big.txt (over 64 KB, 5000 lines with "needle" once each): the bar's search goes to the analysis thread,
             * its count back (5000); one more typed: counted once typing stops (5001); the UI thread searched neither */
            static int phase, first, after, wasout;
            static double at;
            static long runs0;
            bool out = false;
            int n = ui_editor_test_find_count(&out);
            wasout |= out;
            if (phase == 0) {
                if (!ui_editor_shows()) break;
                runs0 = ui_editor_find_runs();
                ui_editor_test_find_frame("needle");
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(out || n < 0, at, 5)) break;
                first = n;
                ui_editor_test_caret(0, 0);
                ui_editor_test_type(ui, "needle ");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(out || n != first + 1, at, 5)) break;
                after = n;
                ui_editor_test_undo_one();   /* (nothing saved) */
                phase = 3; break;
            }
            fprintf(stderr, "selftest: findbig first=%d after=%d out=%d runs=%ld\n", first, after, wasout, ui_editor_find_runs() - runs0);
            clear_env("YCODE_SELFTEST_FINDBIG");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_FINDPANES") && yc_now() - S.step_t > 1.5) {
            /* U12: two panes, two files, both find bars open on a query: once searched, a frame searches neither again
             * (one shared find state made each pane's search the other's out of date, every frame) */
            static int phase;
            static double at;
            static long runs0;
            if (!t) break;
            if (phase == 0) {
                ui_tab_open_file(t->root, "src/main.c", false);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (yc_now() - at < 1.0) break;
                int tab = -1;
                for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "src/main.c")) tab = i;
                if (tab < 0) break;
                ui_pane_split(0, 0, tab);
                at = yc_now(); phase = 2; break;
            }
            static int docs;
            if (phase == 2) {   /* the first pane on README.md */
                if (yc_now() - at < 1.0) break;
                for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "README.md")) ui_tab_activate(i);
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {
                if (yc_now() - at < 1.5) break;
                docs = 0;
                for (int slot = 0; slot < YC_EDITOR_SLOTS; slot++) { ui_editor_use(slot); if (ui_editor_shows()) { docs++; ui_editor_test_filter("i", false); } }
                ui_editor_use(0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) { if (yc_now() - at < 1.0) break; runs0 = ui_editor_find_runs(); at = yc_now(); phase = 4; break; }
            if (phase == 4) {
                if (yc_now() - at < 1.5) break;
                shot("find-panes");
                fprintf(stderr, "selftest: findpanes docs=%d again=%ld\n", docs, ui_editor_find_runs() - runs0);
                phase = 5; break;
            }
            if (S.shot_pending) break;
            for (int i = M.ntabs - 1; i >= 0; i--)   /* the split undone: the next scenarios see one pane */
                if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "src/main.c")) ui_tab_close(i);
            clear_env("YCODE_SELFTEST_FINDPANES");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_PARK") && yc_now() - S.step_t > 1.5) {   /* unsaved edits survive showing another file in the pane */
            static int phase, main_tab;
            ui_thread *t = model_thread(M.selected);
            if (phase == 0) {
                main_tab = M.active_tab;
                ui_editor_test_caret(0, 0);
                ui_editor_test_type(ui, "/*kept*/");
                if (t) ui_tab_open_file(t->root, "src/park.txt", false);
                phase = 1;
                S.step_t = yc_now() - 1.0;
                break;
            }
            if (phase == 1) {
                for (int i = 0; i < M.ntabs; i++)
                    if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "src/main.c")) main_tab = i;
                ui_tab_activate(main_tab);
                phase = 2;
                S.step_t = yc_now() - 1.0;
                break;
            }
            size_t n = 0;
            char *text = ui_editor_text(&n);
            bool kept = text && strstr(text, "/*kept*/") != NULL, marked = ui_editor_dirty(M.tabs[M.active_tab].root, "src/main.c");
            free(text);
            fprintf(stderr, "selftest: park kept=%d dirty=%d\n", kept, marked);
            ui_editor_test_undo_one();   /* leave the file as it was */
            for (int i = M.ntabs - 1; i >= 0; i--)
                if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "src/park.txt")) ui_tab_close(i);
            clear_env("YCODE_SELFTEST_PARK");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_BROWSE") && yc_now() - S.step_t > 1.5) {   /* no thread selected: the project's folder still browses */
            static int phase;
            static int64_t thread;
            if (phase == 0) {
                thread = M.selected;
                while (M.ntabs) ui_tab_close(M.ntabs - 1);
                M.selected = 0;
                M.sidebar_view = VIEW_FILES;
                phase = 1;
                S.step_t = yc_now() - 1.0;
                break;
            }
            int64_t b = model_current_root();   /* no thread selected: the project's own folder */
            if (phase == 1) {
                if (b) ui_tab_open_file(b, "src/main.c", true);   /* as a click in the tree does */
                phase = 2;
                S.step_t = yc_now() - 1.0;
                break;
            }
            if (phase == 2) { shot("browse"); phase = 3; break; }
            ui_project *bp = model_root_project(b);
            fprintf(stderr, "selftest: browse thread=%d listed=%d editor=%d selected=%lld\n", b && bp && bp->root == b && !M.selected, M.files.root == b && ui_files_test_listed(),
                    ui_editor_shows(), (long long)M.selected);
            while (M.ntabs) ui_tab_close(M.ntabs - 1);
            if (thread) ui_tab_open_thread(thread);   /* as the next scenarios expect */
            clear_env("YCODE_SELFTEST_BROWSE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_START") && yc_now() - S.step_t > 1.5) {   /* every tab closed: the start page */
            static int phase;
            static int64_t thread;
            if (phase == 0) {
                ui_thread *t = model_thread(M.selected);
                thread = t ? t->id : 0;
                while (M.ntabs) ui_tab_close(M.ntabs - 1);
                phase = 1;
                S.step_t = yc_now() - 1.2;
                break;
            }
            if (phase == 1) { shot("start"); phase = 2; break; }
            fprintf(stderr, "selftest: start tabs=%d\n", M.ntabs);
            if (thread) ui_tab_open_thread(thread);   /* as the next scenarios expect */
            clear_env("YCODE_SELFTEST_START");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MENU") && yc_now() - S.step_t > 1.5) {   /* a right click on a tree row: its menu, at once */
            static int phase;
            static float mx, my;
            if (phase == 0) { M.sidebar_view = VIEW_FILES; M.sidebar_shown = true; phase = 1; break; }
            if (phase == 1) { if (!ui_files_test_row_point("README.md", &mx, &my)) break; cui_input_mouse_move(ui, mx, my); phase = 2; break; }
            if (phase == 2) { cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, true); phase = 3; break; }
            if (phase == 3) { cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, false); phase = 4; break; }
            if (phase == 4) { cui_input_mouse_move(ui, mx + 30, my + 20); phase = 5; break; }   /* onto its first item: the highlight */
            if (phase == 5) { shot("context-menu"); phase = 6; break; }   /* two frames after the click: drawn whole already */
            if (phase == 6) { cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); phase = 7; break; }
            fprintf(stderr, "selftest: menu shown\n");
            clear_env("YCODE_SELFTEST_MENU");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_REVEAL") && yc_now() - S.step_t > 1.5) {   /* a long name in the tree, hovered: shown whole over the editor */
            static int phase, before;
            static float mx, my, mid = -1;
            static double at;
            const char *name = getenv("YCODE_SELFTEST_REVEAL");
            if (phase == 0) { M.sidebar_view = VIEW_FILES; M.sidebar_shown = true; phase = 1; break; }
            if (phase == 1) { if (!ui_files_test_row_point(name, &mx, &my)) break; float g; before = ui_reveal_test(&g); cui_input_mouse_move(ui, mx, my); at = yc_now(); phase = 2; break; }
            float grown;
            int shown = ui_reveal_test(&grown);
            if (phase == 2 && yc_now() - at > 0.04 && mid < 0) mid = grown;   /* on its way */
            if (phase == 2 && yc_now() - at < 0.4) break;
            if (phase == 2) { shot("reveal"); phase = 3; break; }
            if (phase == 3) {
                fprintf(stderr, "selftest: reveal shown=%d grew=%d whole=%.0f\n", shown > before, mid >= 0 && mid < grown - 1, grown);
                cui_input_mouse_move(ui, 2, 2);   /* away: it goes back */
                at = yc_now();
                phase = 4;
                break;
            }
            if (yc_now() - at < 0.4) break;
            fprintf(stderr, "selftest: reveal gone=%d\n", grown == 0);
            clear_env("YCODE_SELFTEST_REVEAL");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SPLIT") && yc_now() - S.step_t > 1.5) {   /* the gap between the cards: dragged, the sidebar's width, within bounds */
            static int phase, step;
            static float x0, y0, widened, narrowest, widest;
            static float targets[3];
            float vw = cui_viewport_size(ui).x;
            if (phase == 0) {
                M.sidebar_shown = true;
                M.sidebar_width = UI_PANEL_WIDTH;
                x0 = UI_PANEL_WIDTH; y0 = 300;
                targets[0] = x0 + 80; targets[1] = 40; targets[2] = vw - 10;
                phase = 1; break;
            }
            int leg = (phase - 1) / 4, sub = (phase - 1) % 4;   /* each leg: over the gap, press, drag in steps, release */
            if (leg < 3) {
                float from = leg == 0 ? x0 : (M.sidebar_width > 0 ? M.sidebar_width : UI_PANEL_WIDTH);
                static float start;
                if (sub == 0) { start = from; cui_input_mouse_move(ui, start, y0); phase++; break; }
                if (sub == 1) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); step = 0; phase++; break; }
                if (sub == 2) { step++; cui_input_mouse_move(ui, start + (targets[leg] - start) * (float)step / 8, y0); if (step >= 8) phase++; break; }
                cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
                if (leg == 0) widened = M.sidebar_width; else if (leg == 1) narrowest = M.sidebar_width; else widest = M.sidebar_width;
                phase++;
                break;
            }
            fprintf(stderr, "selftest: split widened=%.0f narrowest=%.0f widest=%.0f room=%.0f\n", widened - UI_PANEL_WIDTH, narrowest, widest, vw - widest);
            M.sidebar_width = 0;
            clear_env("YCODE_SELFTEST_SPLIT");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SEARCHUI") && yc_now() - S.step_t > 1.5) {   /* Include and Exclude, the fields open, a hit dropped */
            static int phase, none, some, excluded, dropped;
            if (phase == 0) { M.sidebar_view = VIEW_SEARCH; M.sidebar_shown = true; ui_search_test(ui, "return"); phase = 1; S.step_t = yc_now() - 0.5; break; }
            if (phase == 1) { ui_search_test_filters(ui, "docs", "", true, true); phase = 2; S.step_t = yc_now() - 0.5; break; }
            if (phase == 2) { none = ui_search_test_hits(NULL, NULL); ui_search_test_filters(ui, "src, *.c", "", true, true); phase = 3; S.step_t = yc_now() - 0.5; break; }
            if (phase == 3) { some = ui_search_test_hits(NULL, NULL); shot("search-filters"); phase = 4; break; }
            if (phase == 4) { ui_search_test_filters(ui, "src", "*.c", true, true); phase = 5; S.step_t = yc_now() - 0.5; break; }
            if (phase == 5) { excluded = ui_search_test_hits(NULL, NULL); ui_search_test_filters(ui, "", "", false, false); phase = 6; S.step_t = yc_now() - 0.5; break; }
            if (phase == 6) { int before = ui_search_test_rows(); ui_search_test_drop_first(); dropped = before - ui_search_test_rows(); phase = 7; break; }
            fprintf(stderr, "selftest: searchui none=%d some=%d excluded=%d dropped=%d\n", none, some, excluded, dropped);
            clear_env("YCODE_SELFTEST_SEARCHUI");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SWITCHFRAMES") && yc_now() - S.step_t > 1.5) {
            /* another thread, never opened: a shot of each of its first frames (the last one's conversation
             * held, then this one's, no empty frame), then once settled */
            static int phase;
            static double since;
            if (phase == 0) {
                ui_thread *other = NULL;
                for (int i = 0; i < M.nthreads && !other; i++) if (M.threads[i]->id != M.selected && M.threads[i]->item_count > 0) other = M.threads[i];
                if (!other) { fprintf(stderr, "selftest: switchframes no other thread\n"); clear_env("YCODE_SELFTEST_SWITCHFRAMES"); break; }
                ui_select_thread(other->id);
                phase = 1;
                since = yc_now();
                cui_request_wakeup(ui, 0);
                break;
            }
            static char seq[400];   /* what each of its first frames drew, and when (ms) */
            if (phase < 40) {
                size_t n = strlen(seq);
                yc_snprintf(seq + n, sizeof seq - n, "%c%d ", ui_chat_test_drew(), (int)((yc_now() - since) * 1000));
                phase++;
                cui_request_wakeup(ui, 0);
                break;
            }
            if (yc_now() - since < 1.0) break;
            shot("switch-done");
            fprintf(stderr, "selftest: switchframes %s\n", seq);
            clear_env("YCODE_SELFTEST_SWITCHFRAMES");
            S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_OPENFRAMES") && yc_now() - S.step_t > 1.5) {
            /* first, the Git view's dot with the view's change list let go of (it comes from the folder's git
             * state); then a file never opened: what each of its first frames drew (the document held, then
             * the new one; placeholders only after 150 ms; never an empty frame), and a shot once settled */
            static int phase;
            static double since;
            ui_thread *ot = model_thread(M.selected);
            if (!ot) break;
            if (phase == 0) {   /* off the Git view (a session may bring it back), until its change list is let go of */
                if (M.sidebar_view == VIEW_GIT) M.sidebar_view = VIEW_FILES;
                M.sidebar_shown = true;
                if (!since) since = yc_now();
                if (yc_now() - since < UI_RES_GRACE + 0.6) { cui_request_wakeup(ui, 0.1f); break; }
                phase = -1;
            }
            if (phase == -1) {
                const ui_res *ch = ui_res_peek((yc_rkey){ RK_CHANGES, M.diff_turn ? M.diff_thread : M.diff_root, M.diff_turn, NULL });   /* the working tree's is by root */
                fprintf(stderr, "selftest: gitdot shown=%d changes_subscribed=%d\n", ui_chrome_test_git_dot(), ch && ch->subscribed);
                char *path = yc_printf("%s/src/frames_a.c", getenv("YCODE_SELFTEST"));
                FILE *f = fopen(path, "w");
                for (int i = 0; f && i < 60; i++) fprintf(f, "static int value_%d(int x) { return x * %d; }\n", i, i);
                if (f) fclose(f);
                free(path);
                ui_tab_open_file(ot->root, "src/frames_a.c", false);
                phase = 1;
                since = yc_now();
                cui_request_wakeup(ui, 0);
                break;
            }
            static char seq[400];   /* what each of its first frames drew, and when (ms) */
            if (phase < 30) {
                size_t n = strlen(seq);
                yc_snprintf(seq + n, sizeof seq - n, "%c%d ", ui_files_test_drew(), (int)((yc_now() - since) * 1000));
                phase++;
                cui_request_wakeup(ui, 0);
                break;
            }
            if (yc_now() - since < 1.0) break;
            shot("open-done");
            fprintf(stderr, "selftest: openframes shown=%d %s\n", ui_editor_shows(), seq);
            clear_env("YCODE_SELFTEST_OPENFRAMES");
            S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_FILERES") && yc_now() - S.step_t > 1.5) {
            /* step 3's rest: the file's text is the editor's once it opens it (the copy keeps none); a change
             * on disk comes as a new version with its text, merged in, and taken again */
            static int phase, taken, held, merged, held_after;
            static double since;
            ui_thread *ft = model_thread(M.files.root);
            yc_rkey k = { RK_FILE, ft ? ft->root : 0, 0, M.files.path };
            const ui_res *r = ui_res_peek(k);
            if (phase == 0) {
                if (!ui_editor_shows() || !r) break;
                taken = r->taken;
                held = (int)r->n;
                char *path = yc_printf("%s/%s", getenv("YCODE_SELFTEST"), M.files.path);
                FILE *f = fopen(path, "w");
                if (f) { fputs("/* changed on disk */\n", f); fclose(f); }
                free(path);
                phase = 1;
                since = yc_now();
                break;
            }
            if (phase == 1) {
                merged = ui_editor_has_text("changed on disk");
                if (STILL_WAITING(!merged, since, 8)) break;
                held_after = r ? (int)r->n : -1;
                ui_res_stats st;
                ui_res_get_stats(&st);
                fprintf(stderr, "selftest: fileres taken=%d held=%d merged=%d held_after=%d takes=%lu\n", taken, held, merged, held_after, st.takes);
                clear_env("YCODE_SELFTEST_FILERES");
                S.step_t = yc_now();
            }
            break;
        }
        if (getenv("YCODE_SELFTEST_SEARCHRES") && yc_now() - S.step_t > 0.3) {
            /* step 6: a search's hits in batches; a new query lets go of the old one at once; the same query
             * again comes from the copy held (RES_SAME, no search); quick open's file index follows a file
             * made on disk, and is let go of once quick open is closed */
            static int phase, hits, deltas, let_go, cached, index0, grew;
            static ui_res_stats st0;
            static double since;
            if (!model_current_root()) break;
            ui_res_stats st;
            ui_res_get_stats(&st);
            bool running;
            int n = ui_search_test_hits(NULL, &running);
            if (phase == 0) { M.sidebar_view = VIEW_SEARCH; M.sidebar_shown = true; ui_res_get_stats(&st0); ui_search_test(ui, "needle"); phase = 1; since = yc_now(); break; }
            if (phase == 1) {
                if (STILL_WAITING((running || !n), since, 10)) break;
                hits = n;
                deltas = (int)(st.deltas - st0.deltas);
                st0 = st;
                ui_search_test(ui, "needle_nowhere");
                phase = 2;
                since = yc_now();
                break;
            }
            if (phase == 2) {   /* asked in the frame after: the old key went then, not UI_RES_GRACE later */
                if (STILL_WAITING(st.unsubs == st0.unsubs, since, 1.0)) break;
                let_go = st.unsubs > st0.unsubs && yc_now() - since < UI_RES_GRACE;
                phase = 3;
                break;
            }
            if (phase == 3) { if (STILL_WAITING(running, since, 10)) break; ui_res_get_stats(&st0); ui_search_test(ui, "needle"); phase = 4; since = yc_now(); break; }
            if (phase == 4) {
                if (STILL_WAITING((running || n != hits), since, 5)) break;
                cached = n == hits && st.sames > st0.sames && st.snaps == st0.snaps;
                ui_picker_open(ui);
                phase = 5;
                since = yc_now();
                break;
            }
            if (phase == 5) {
                index0 = ui_picker_test_index();
                if (STILL_WAITING(!index0, since, 10)) break;
                char *path = yc_printf("%s/src/index_new.c", getenv("YCODE_SELFTEST"));
                FILE *f = fopen(path, "w");
                if (f) { fputs("int x;\n", f); fclose(f); }
                free(path);
                phase = 6;
                since = yc_now();
                break;
            }
            if (phase == 6) {
                grew = ui_picker_test_index() - index0;
                if (STILL_WAITING(grew < 1, since, 10)) break;
                ui_picker_test_close(ui);
                phase = 7;
                since = yc_now();
                break;
            }
            if (yc_now() - since < UI_RES_GRACE + 0.6) { cui_request_wakeup(ui, 0.1f); break; }
            const ui_res *ix = ui_res_peek(ui_rkey(RK_FILEINDEX, model_current_root()));
            fprintf(stderr, "selftest: searchres hits=%d deltas=%d let_go=%d cached=%d index=%d grew=%d kept=%d\n", hits, deltas, let_go, cached,
                    index0, grew, ix && ix->subscribed);
            clear_env("YCODE_SELFTEST_SEARCHRES");
            S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_GITUI") && yc_now() - S.step_t > 1.5) {   /* only the ticked files are committed; a discard puts a file back */
            static int phase, before;
            ui_thread *cur = model_thread(M.selected);
            if (!cur) break;
            if (phase == 0) { M.sidebar_view = VIEW_GIT; M.sidebar_shown = true; ui_load_changes(cur, 0); phase = 1; S.step_t = yc_now() - 0.5; break; }
            if (phase == 1) {
                if (M.diff_loading) break;
                before = M.ndiff;
                ui_git_test_skip("extra.txt", true);
                ui_git_test_skip("src/main.c", true);
                ui_git_test_commit(cur->root, "only the readme");
                phase = 2; S.step_t = yc_now() - 0.5; break;
            }
            if (phase == 2) { if (M.git_busy || M.diff_loading) break; shot("git-view"); phase = 3; break; }
            if (phase == 3) { fprintf(stderr, "selftest: gitui before=%d after=%d\n", before, M.ndiff); ui_cmd(CMD_GIT_DISCARD, 0, cur->root, "src/main.c", NULL, 0, 0); phase = 4; S.step_t = yc_now() - 0.5; break; }
            if (M.git_busy || M.diff_loading) break;
            fprintf(stderr, "selftest: gitui discarded left=%d\n", M.ndiff);
            ui_git_test_skip("extra.txt", false);
            ui_git_test_skip("src/main.c", false);
            clear_env("YCODE_SELFTEST_GITUI");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_NEWFIELD") && yc_now() - S.step_t > 1.5) {   /* the tree's name field: typed, with a / for a folder */
            static int phase;
            int64_t cur_root = model_current_root();
            if (!cur_root) break;
            if (phase == 0) { M.sidebar_view = VIEW_FILES; M.sidebar_shown = true; ui_files_new(cur_root, false); phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) { cui_input_text(ui, getenv("YCODE_SELFTEST_NEWFIELD")); phase = 2; S.step_t = yc_now() - 1.2; break; }
            if (phase == 2) { shot("new-field"); phase = 3; break; }
            if (phase == 3) { cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0); phase = 4; S.step_t = yc_now() - 0.5; break; }
            char *full = yc_printf("%s/src/%s", getenv("YCODE_SELFTEST"), getenv("YCODE_SELFTEST_NEWFIELD"));   /* beside the file shown */
            FILE *f = fopen(full, "rb");
            fprintf(stderr, "selftest: newfield made=%d\n", f != NULL);
            if (f) fclose(f);
            free(full);
            clear_env("YCODE_SELFTEST_NEWFIELD");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_IGNORED") && yc_now() - S.step_t > 1.5) {   /* the tree greys what git ignores */
            static int phase;
            static double since;
            int64_t cur_root = model_current_root();
            const char *dir = cur_root ? model_root_path(cur_root) : NULL;
            if (!dir) break;
            if (phase == 0) {   /* in the folder the tree shows (a worktree's or the project's): a tracked file the pattern matches */
                /* (files written here, git given the folder: system() is cmd on Windows; "..." is quoted the same in both) */
                char *out = yc_printf("%s/out", dir);
                char *cmd = yc_printf("git -C \"%s\" add kept.log && git -C \"%s\" -c user.email=t@t -c user.name=t commit -qm kept", dir, dir);
                bool ok = test_put(dir, "kept.log", "k\n");
                ok = system(cmd) == 0 && ok;
                ok = test_put(dir, ".gitignore", "out/\n*.log\n") && yc_fs_mkdirs(out, YC_FS_SHARED, NULL) && test_put(out, "x.txt", "x\n") && test_put(dir, "a.log", "a\n") && ok;
                if (!ok) fprintf(stderr, "selftest: ignored setup failed\n");
                free(cmd);
                free(out);
                M.sidebar_view = VIEW_FILES; M.sidebar_shown = true; ui_files_refresh(); since = yc_now(); phase = 1; break;
            }
            const char *ps[] = { "out", "out/x.txt", "a.log", "kept.log", "README.md", "src" };
            int v[6], ready = 1;
            for (int i = 0; i < 6; i++) { v[i] = ui_files_test_ignored(ps[i]); ready &= v[i] >= 0; }
            if (!ready && yc_now() - since < 10) break;
            if (phase == 1) { shot("tree-ignored"); phase = 2; break; }
            fprintf(stderr, "selftest: ignored out=%d inner=%d log=%d tracked=%d readme=%d src=%d\n", v[0], v[1], v[2], v[3], v[4], v[5]);
            char *out = yc_printf("%s/out", dir), *alog = yc_printf("%s/a.log", dir), *gi = yc_printf("%s/.gitignore", dir);
            char *cmd = yc_printf("git -C \"%s\" rm -q kept.log && git -C \"%s\" -c user.email=t@t -c user.name=t commit -qm unkept", dir, dir);
            bool ok = test_rm_tree(out, 0);
            ok = yc_fs_remove(alog, NULL) && ok;
            ok = yc_fs_remove(gi, NULL) && ok;
            ok = system(cmd) == 0 && ok;
            if (!ok) fprintf(stderr, "selftest: ignored cleanup failed\n");
            free(cmd); free(out); free(alog); free(gi);
            clear_env("YCODE_SELFTEST_IGNORED");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PICKMOTION") && yc_now() - S.step_t > 1.5) {   /* ⌘P grows in, and fades out once closed */
            static int phase, frames0;
            static float in_scale = 2, in_opacity = 2;
            static double at;
            float o, sc;
            int frames = ui_picker_test_motion(&o, &sc);
            if (phase == 0) { ui_picker_open(ui); at = yc_now(); frames0 = frames; phase = 1; break; }
            if (phase == 1) { if (frames > frames0 && in_scale > 1) { in_scale = sc; in_opacity = o; } if (yc_now() - at < 0.5) break; phase = 2; break; }
            if (phase == 2) { fprintf(stderr, "selftest: pickmotion grew=%d settled=%d keys=%d\n", in_scale < 0.99f && in_opacity < 0.9f, sc > 0.999f && o > 0.999f,
                                      ui_picker_test_has_keys());
                              ui_picker_test_close(ui); at = yc_now(); frames0 = frames; phase = 3; break; }
            if (phase == 3) { if (yc_now() - at < 0.06) break; fprintf(stderr, "selftest: pickmotion fading=%d\n", frames > frames0 && o < 0.99f && o > 0.01f); at = yc_now(); frames0 = frames; phase = 4; break; }
            static int settled_frames = -1;
            if (phase == 4) { if (yc_now() - at < 0.3) break; settled_frames = frames; at = yc_now(); phase = 5; break; }
            if (yc_now() - at < 0.2) break;
            if (phase == 5) { fprintf(stderr, "selftest: pickmotion gone=%d\n", frames == settled_frames); ui_picker_open(ui); at = yc_now(); phase = 6; break; }   /* not drawn any more; open again */
            if (yc_now() - at < 0.4) break;
            fprintf(stderr, "selftest: pickmotion again keys=%d\n", ui_picker_test_has_keys());
            ui_picker_test_close(ui);
            clear_env("YCODE_SELFTEST_PICKMOTION");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_BRANCHES") && yc_now() - S.step_t > 1.5) {   /* the branch card: listed, a branch checked out, one made */
            static int phase, listed;
            ui_thread *cur = model_thread(M.selected);
            if (!cur) break;
            if (phase == 0) { ui_branch_test_open(ui); phase = 1; S.step_t = yc_now() - 0.5; break; }
            if (phase == 1) { if ((listed = ui_branch_test_listed(cur->root)) < 0) break; shot("branch-card"); phase = 10; break; }
            if (phase == 10) { cui_popover_close(ui, "branches"); phase = 11; break; }   /* closing: no field lighting up as it fades */
            if (phase == 11) { shot("branch-card-closing"); phase = 2; break; }
            if (phase == 2) { ui_cmd(CMD_GIT_SWITCH, 0, cur->root, "feature-x", NULL, YC_SWITCH_PLAIN, 0); M.git_busy = true; phase = 3; S.step_t = yc_now() - 0.5; break; }
            if (phase == 3) {
                if (M.git_busy) break;
                fprintf(stderr, "selftest: branches listed=%d switched=%s\n", listed, cur->branch ? cur->branch : "-");
                ui_cmd(CMD_GIT_SWITCH, 0, cur->root, "made-here", NULL, YC_SWITCH_CREATE, 0);
                M.git_busy = true;
                phase = 4; S.step_t = yc_now() - 0.5; break;
            }
            if (M.git_busy) break;
            fprintf(stderr, "selftest: branches made=%s\n", cur->branch ? cur->branch : "-");
            clear_env("YCODE_SELFTEST_BRANCHES");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SIDEBARBTN") && yc_now() - S.step_t > 1.5) {   /* the sidebar's own buttons, clicked as a person does: hide, then show */
            static int phase, hid = -1, shown = -1;
            const char *id = phase < 10 ? "sidebar-hide" : "sidebar-show";
            cui_rect r = cui_get_rect(ui, cui_make_id(ui, id));
            if (phase == 0 || phase == 10) {
                if (!M.sidebar_shown && phase == 0) { M.sidebar_shown = true; S.step_t = yc_now() - 1.0; break; }
                if (r.w <= 0) break;
                cui_input_mouse_move(ui, r.x + r.w / 2, r.y + r.h / 2);
                phase++; break;
            }
            if (phase == 1 || phase == 11) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase++; break; }
            if (phase == 2 || phase == 12) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase++; S.step_t = yc_now() - 1.0; break; }   /* the closing or opening runs */
            if (phase == 3) { hid = !M.sidebar_shown; shot("sidebar-hidden"); phase = 10; break; }
            if (phase == 13) shown = M.sidebar_shown;
            fprintf(stderr, "selftest: sidebarbtn hid=%d shown=%d\n", hid, shown);
            M.sidebar_shown = true;
            clear_env("YCODE_SELFTEST_SIDEBARBTN");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERMTABS") && yc_now() - S.step_t > 1.5) {   /* the terminal panel: a second tab, a drag for its height, a tab closed */
            static int phase, tabs2, step, grow, shrink;
            static float grow_moved, shrink_moved;
            static float y0, h0, h1, maxed;
            int64_t tt = ui_term_root();
            if (!tt) break;
            if (phase == 0) { M.term_open = true; phase = 1; S.step_t = yc_now() - 0.5; break; }
            if (phase == 1) { tabs2 = ui_term_test_add(tt); phase = 2; S.step_t = yc_now() - 0.3; break; }
            if (phase == 2) {
                const char *cmd = "echo in-the-second-tab\r";
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = tt; m->i3 = ui_term_active_slot(tt); m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd);
                yc_core_send(m);
                phase = 3; S.step_t = yc_now() - 0.5; break;
            }
            if (phase == 3) { shot("terminal-tabs"); y0 = ui_term_test_split_y(ui, &h0); cui_input_mouse_move(ui, 400, y0); phase = 4; break; }
            if (phase == 4) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); step = 0; phase = 5; break; }
            if (phase == 5) { step++; cui_input_mouse_move(ui, 400, y0 - 80 * (float)step / 8); if (step >= 8) phase = 6; break; }
            if (phase == 6) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 7; break; }
            if (phase == 7) { ui_term_test_split_y(ui, &h1); ui_term_test_squeezed(); ui_term_test_squeeze_span(); ui_term_test_maximize(true); phase = 9; S.step_t = yc_now() - 1.0; break; }
            if (phase == 9) { shot("terminal-maximized"); grow = ui_term_test_squeezed(); grow_moved = ui_term_test_squeeze_span(); phase = 12; break; }
            if (phase == 12) { maxed = cui_get_rect(ui, cui_make_id(ui, "term-card")).h; ui_term_test_maximize(false); phase = 13; S.step_t = yc_now() - 1.0; break; }
            if (phase == 13) { shrink = ui_term_test_squeezed(); shrink_moved = ui_term_test_squeeze_span(); ui_term_test_close_active(tt); phase = 8; S.step_t = yc_now() - 1.0; break; }
            fprintf(stderr, "selftest: termtabs two=%d taller=%.0f left=%d running=%d\n", tabs2, h1 - h0, ui_term_test_tabs(tt),
                    term_is_running(tt, ui_term_active_slot(tt)));
            fprintf(stderr, "selftest: termtabs maximized=%d\n", maxed > cui_viewport_size(ui).y - UI_STATUS - UI_TOP_INSET - 2);   /* the content's whole height */
            fprintf(stderr, "selftest: termtabs max_frames grow=%d shrink=%d\n", grow, shrink);   /* the frames on the way, both ways */
            /* and the terminal's top moved on them (a card that kept its height pushed it off the window instead) */
            fprintf(stderr, "selftest: termtabs max_moved grow=%d shrink=%d\n", grow_moved > 100, shrink_moved > 100);
            M.term_open = false;
            M.term_height = 0;
            clear_env("YCODE_SELFTEST_TERMTABS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERMSELECT") && yc_now() - S.step_t > 1.5) {   /* the terminal: a drag, a double click, ⌘C, typing clears it, past the top scrolls, the wheel while held */
            static int phase, col, row, drag, word, copied, cleared, autoscroll, wheel, lines_auto, lines_wheel;
            static float px, py;
            static char *clip_was;
            int64_t tt = ui_term_root();
            if (!tt) break;
            int slot = ui_term_active_slot(tt), rows = term_test_rows(tt, slot);
            char *sel = NULL;
#define TS_NEXT(n) do { phase = (n); S.step_t = yc_now() - 1.5; } while (0)   /* on the next frame */
            if (phase == 0) { M.term_open = true; phase = 1; S.step_t = yc_now() + 1.0; break; }   /* the shell starts */
            if (phase == 1) {
#ifdef _WIN32   /* (PowerShell: '' inside quotes is a quote) */
                const char *cmd = "clear; Write-Output ('al'+'pha be'+'ta gam'+'ma')\r";
#else
                const char *cmd = "clear; printf 'al''pha be''ta gam''ma\\n'\r";   /* the output, not the command line, says it whole */
#endif
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = tt; m->i3 = slot; m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd);
                yc_core_send(m);
                phase = 2;
                break;
            }
            if (phase == 2) {
                if (!term_test_find(tt, slot, "alpha beta gamma", &col, &row)) { S.step_t = yc_now() - 1.2; break; }
                term_test_cell_point(tt, slot, (float)col + 0.2f, row, &px, &py);
                cui_input_mouse_move(ui, px, py);
                TS_NEXT(3);
                break;
            }
            if (phase == 3) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); TS_NEXT(4); break; }
            if (phase == 4) { term_test_cell_point(tt, slot, (float)col + 9.8f, row, &px, &py); cui_input_mouse_move(ui, px, py); TS_NEXT(5); break; }
            if (phase == 5) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); TS_NEXT(6); break; }
            if (phase == 6) {   /* "alpha beta" dragged over; then a double click on "gamma" */
                sel = term_test_selected(tt, slot);
                drag = sel && !strcmp(sel, "alpha beta");
                if (!drag) fprintf(stderr, "selftest: termselect dragged=[%s]\n", sel ? sel : "(none)");
                free(sel);
                term_test_cell_point(tt, slot, (float)col + 13.5f, row, &px, &py);
                cui_input_mouse_move(ui, px, py);
                TS_NEXT(7);
                break;
            }
            if (phase >= 7 && phase <= 10) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, phase == 7 || phase == 9); TS_NEXT(phase + 1); break; }
            if (phase == 11) {
                sel = term_test_selected(tt, slot);
                word = sel && !strcmp(sel, "gamma");
                if (!word) fprintf(stderr, "selftest: termselect word=[%s]\n", sel ? sel : "(none)");
                free(sel);
                const char *c = cui_get_clipboard_text(ui);
                clip_was = yc_strdup(c ? c : "");   /* put back after: the test does not keep the user's clipboard */
                cui_set_clipboard_text(ui, "");
#ifdef __APPLE__
                int mods = CUI_MOD_SUPER;
#else
                int mods = CUI_MOD_CTRL | CUI_MOD_SHIFT;
#endif
                cui_input_key(ui, CUI_KEY_C, true, mods);
                cui_input_key(ui, CUI_KEY_C, false, mods);
                TS_NEXT(12);
                break;
            }
            if (phase == 12) {
                const char *c = cui_get_clipboard_text(ui);
                copied = c && !strcmp(c, "gamma");
                cui_set_clipboard_text(ui, clip_was);
                free(clip_was);
                clip_was = NULL;
                cui_input_key(ui, CUI_KEY_X, true, 0);   /* typed (a key, then its text, as a keyboard gives them): the selection goes */
                cui_input_text(ui, "x");
                cui_input_key(ui, CUI_KEY_X, false, 0);
                TS_NEXT(13);
                break;
            }
            if (phase == 13) {
                sel = term_test_selected(tt, slot);
                cleared = !sel;
                free(sel);
                cui_input_key(ui, CUI_KEY_BACKSPACE, true, 0);
                cui_input_key(ui, CUI_KEY_BACKSPACE, false, 0);
#ifdef _WIN32
                const char *cmd = "1..300\r";   /* (PowerShell) */
#else
                const char *cmd = "seq 1 300\r";
#endif
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = tt; m->i3 = slot; m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd);
                yc_core_send(m);
                phase = 14;
                S.step_t = yc_now() - 0.5;
                break;
            }
            if (phase == 14) {   /* its output in (299: the command line has 300; under load the shell takes a while), 10 s at most */
                static double t14;
                int c3, r3;
                if (!t14) t14 = yc_now();
                if (!term_test_find(tt, slot, "299", &c3, &r3) && yc_now() - t14 < 10) break;
                term_test_cell_point(tt, slot, 1.5f, rows / 2, &px, &py); cui_input_mouse_move(ui, px, py); TS_NEXT(15); break;
            }
            if (phase == 15) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); TS_NEXT(16); break; }
            if (phase == 16) {   /* held above the top: it scrolls up a row at a time */
                float x0, y0;
                term_test_cell_point(tt, slot, 1.5f, 0, &x0, &y0);
                cui_input_mouse_move(ui, px, y0 - 40);
                phase = 17;
                S.step_t = yc_now() - 0.5;   /* a second of it */
                break;
            }
            if (phase == 17) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); TS_NEXT(18); break; }
            if (phase == 18) {
                sel = term_test_selected(tt, slot);
                lines_auto = 0;
                for (const char *c = sel; c && *c; c++) lines_auto += *c == '\n';
                autoscroll = lines_auto >= rows / 2 + 5;   /* more than were in view above the press */
                free(sel);
                cui_input_mouse_move(ui, px, py);
                TS_NEXT(19);
                break;
            }
            if (phase == 19) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); TS_NEXT(20); break; }
            if (phase == 20) { cui_input_scroll(ui, 0, 5); TS_NEXT(21); break; }   /* the wheel while held: 15 rows up */
            if (phase == 21) { shot("terminal-select"); TS_NEXT(22); break; }
            if (phase == 22) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); TS_NEXT(23); break; }
            sel = term_test_selected(tt, slot);
            lines_wheel = 0;
            for (const char *c = sel; c && *c; c++) lines_wheel += *c == '\n';
            wheel = lines_wheel >= 15;
            free(sel);
            fprintf(stderr, "selftest: termselect drag=%d word=%d copied=%d cleared=%d autoscroll=%d wheel=%d (lines %d, %d of %d rows)\n", drag, word,
                    copied, cleared, autoscroll, wheel, lines_auto, lines_wheel, rows);
#undef TS_NEXT
            M.term_open = false;
            clear_env("YCODE_SELFTEST_TERMSELECT");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MDMINDMAP") && yc_now() - S.step_t > 1.5) {   /* a ```mermaid mind map in the preview: drawn, not code */
            static int phase, maps, nodes;
            ui_tab *tab = ui_tab_active();
            if (!tab || tab->kind != TAB_FILE) break;
            if (phase == 0) { tab->mode = FILE_MODE_PREVIEW; phase = 1; S.step_t = yc_now() - 0.8; break; }
            if (phase == 1) { maps = ui_diagrams_test(&nodes); shot("md-mindmap"); phase = 2; S.step_t = yc_now() - 1.0; break; }
            fprintf(stderr, "selftest: mdmindmap maps=%d nodes=%d\n", maps, nodes);
            tab->mode = FILE_MODE_SOURCE;
            clear_env("YCODE_SELFTEST_MDMINDMAP");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MDIMAGE") && yc_now() - S.step_t > 1.5) {   /* pictures in the preview: decoded by the core, drawn as textures */
            static int phase;
            static double at;
            ui_tab *tab = ui_tab_active();
            if (!tab || tab->kind != TAB_FILE) break;
            if (phase == 0) { tab->mode = FILE_MODE_PREVIEW; at = yc_now(); phase = 1; break; }
            int n = ui_markdown_test_pictures();
            static int inl;   /* F10: the red square among the words, in its line */
            if (ui_markdown_test_inline_pictures() > inl) inl = ui_markdown_test_inline_pictures();
            if (STILL_WAITING(n < 2 || inl < 1, at, 8)) { cui_request_wakeup(ui, 0.1f); break; }
            if (phase == 1) { phase = 2; S.step_t = yc_now() - 1.2; break; }   /* settled, then the shot */
            if (phase == 2) { shot("md-pictures"); phase = 3; S.step_t = yc_now() - 1.0; break; }
            int count = 0;
            size_t bytes = ui_pictures_bytes(&count);
            fprintf(stderr, "selftest: mdimage pictures=%d bytes=%zu inline=%d\n", count, bytes, inl);
            tab->mode = FILE_MODE_SOURCE;
            clear_env("YCODE_SELFTEST_MDIMAGE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MDHTML") && yc_now() - S.step_t > 1.5) {
            /* a README's HTML in the preview (CUI's cui_markdown_opts.html; tests/unit/data/markdown/html.md): a centered <div>
             * with a picture and a heading, a <table> of two cells a row, <details>. The headings inside the <div> and the
             * cells start no section (the preview splits at headings), so the outline has the two outside: Features, After.
             * Shots md-html (the top) and md-html-table (scrolled to Features) */
            static int phase;
            static double at;
            ui_tab *tab = ui_tab_active();
            if (!tab || tab->kind != TAB_FILE) break;
            if (phase == 0) { tab->mode = FILE_MODE_PREVIEW; at = yc_now(); phase = 1; break; }
            int count = 0;
            ui_pictures_bytes(&count);
            if (phase == 1) {
                if (STILL_WAITING(count < 2, at, 8)) { cui_request_wakeup(ui, 0.1f); break; }
                phase = 2; S.step_t = yc_now() - 1.2; break;   /* settled, then the shot */
            }
            if (phase == 2) { shot("md-html"); phase = 3; S.step_t = yc_now() - 1.0; break; }
            if (phase == 3) { ui_markdown_test_link("#features"); phase = 4; S.step_t = yc_now() - 0.5; break; }
            if (phase == 4) { shot("md-html-table"); phase = 5; S.step_t = yc_now() - 1.0; break; }
            bool open = false, pinned = false;
            int headings = 0, sections = ui_markdown_test_toc(&open, &pinned, &headings);
            fprintf(stderr, "selftest: mdhtml pictures=%d sections=%d headings=%d\n", count, sections, headings);
            tab->mode = FILE_MODE_SOURCE;
            clear_env("YCODE_SELFTEST_MDHTML");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MDSYNC") && yc_now() - S.step_t > 1.5) {   /* split view: the editor's scroll moves the preview, the preview's the editor */
            static int phase, editor_led = -1, preview_led = -1;
            static double line0, at;
            static float y0;
            ui_tab *tab = ui_tab_active();
            if (!tab || tab->kind != TAB_FILE) break;
            double el, there;
            float py;
            if (phase == 0) { tab->mode = FILE_MODE_SPLIT; phase = 1; S.step_t = yc_now() - 0.5; break; }
            if (phase == 1) { ui_editor_test_scroll(200); phase = 2; S.step_t = yc_now() - 1.0; break; }   /* the editor scrolled: the preview follows */
            if (phase == 2) {
                ui_markdown_test_sync(&el, &py, &there);
                editor_led = py > 100 && fabs(there - el) < 4;
                shot("md-sync-editor");
                line0 = el;
                y0 = py;
                phase = 3; break;
            }
            if (phase == 3) { ui_markdown_test_jump(y0 + 3000); at = yc_now(); phase = 4; break; }   /* the preview moved further down (a wheel turn injected mid-frame is dropped) */
            ui_markdown_test_sync(&el, &py, &there);
            if (STILL_WAITING((py < y0 + 100 || el < line0 + 5), at, 3)) { cui_request_wakeup(ui, 0.02f); break; }   /* a few frames: the sync follows the next one */
            preview_led = el > line0 + 5 && fabs(there - el) < 4;
            fprintf(stderr, "selftest: mdsync editor_led=%d preview_led=%d (line %.1f, there %.1f)\n", editor_led, preview_led, el, there);
            tab->mode = FILE_MODE_SOURCE;
            clear_env("YCODE_SELFTEST_MDSYNC");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MDSPLIT") && yc_now() - S.step_t > 1.5) {   /* split view: the preview follows the typing, and a change on disk */
            static int phase, live = -1, disk = -1;
            ui_tab *tab = ui_tab_active();
            if (!tab || tab->kind != TAB_FILE) break;
            bool o, pn;
            int hd = 0;
            if (phase == 0) { tab->mode = FILE_MODE_SPLIT; phase = 1; S.step_t = yc_now() - 0.8; break; }
            if (phase == 1) { ui_editor_test_caret(0, 5); ui_editor_test_type(ui, "\n\n## Typed"); phase = 2; S.step_t = yc_now() - 1.2; break; }   /* not saved */
            if (phase == 2) {
                ui_markdown_test_toc(&o, &pn, &hd);
                live = hd == 4;
                shot("md-split-live");
                ui_editor_test_undo();
                phase = 3; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 3) {   /* the file changed on disk while split: merged into the clean document, the preview after it */
                char *full = yc_printf("%s/%s", getenv("YCODE_SELFTEST"), tab->path);
                FILE *f = fopen(full, "wb");
                if (f) { fputs("# One\n\ntext\n\n## Two\n\n## Disk\n\n## Three\n\nend\n", f); fclose(f); }
                free(full);
                phase = 4; S.step_t = yc_now() - 0.2; break;
            }
            if (phase == 4) {
                ui_markdown_test_toc(&o, &pn, &hd);
                if (STILL_WAITING(hd != 4, S.step_t, 6)) break;
                disk = hd == 4;
                tab->mode = FILE_MODE_PREVIEW;   /* the preview alone: the editor is not built, its document still follows the disk */
                phase = 5; S.step_t = yc_now() - 0.8; break;
            }
            if (phase == 5) {
                char *full = yc_printf("%s/%s", getenv("YCODE_SELFTEST"), tab->path);
                FILE *f = fopen(full, "wb");
                if (f) { fputs("# One\n\ntext\n\n## Two\n\n## Disk\n\n## Again\n\n## Three\n\nend\n", f); fclose(f); }
                free(full);
                phase = 6; S.step_t = yc_now() - 0.2; break;
            }
            ui_markdown_test_toc(&o, &pn, &hd);
            if (STILL_WAITING(hd != 5, S.step_t, 6)) break;
            fprintf(stderr, "selftest: mdsplit live=%d disk=%d preview_disk=%d\n", live, disk, hd == 5);
            tab->mode = FILE_MODE_SOURCE;
            clear_env("YCODE_SELFTEST_MDSPLIT");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MDTOC") && yc_now() - S.step_t > 1.5) {   /* the Markdown preview: centered, the outline opened on hover, pinned */
            static int phase;
            static bool opened;
            ui_tab *tab = ui_tab_active();
            if (!tab || tab->kind != TAB_FILE) break;
            if (phase == 0) { tab->mode = FILE_MODE_PREVIEW; phase = 1; S.step_t = yc_now() - 0.5; break; }
            if (phase == 1) { shot("md-preview"); phase = 2; break; }
            if (phase == 2) { cui_rect b = ui_markdown_test_bars(); cui_input_mouse_move(ui, b.x + b.w / 2, b.y + 10); phase = 3; S.step_t = yc_now() - 1.0; break; }
            if (phase == 3) {   /* (opened after the hover's delay: up to 4 s, under load) */
                static double t3;
                bool o, pn;
                int hd;
                if (!t3) t3 = yc_now();
                ui_markdown_test_toc(&o, &pn, &hd);
                if (!o && yc_now() - t3 < 4) break;
                opened = o; shot("md-toc-open"); phase = 4; break;
            }
            if (phase == 4) { cui_input_mouse_move(ui, 2, 2); ui_markdown_test_pin(true); phase = 5; S.step_t = yc_now() - 0.8; break; }
            if (phase == 5) { shot("md-toc-pinned"); phase = 6; break; }
            bool o, pn;
            int hd = 0;
            ui_markdown_test_toc(&o, &pn, &hd);
            fprintf(stderr, "selftest: mdtoc headings=%d opened=%d pinned=%d\n", hd, opened, pn);
            ui_markdown_test_pin(false);
            tab->mode = FILE_MODE_SOURCE;
            clear_env("YCODE_SELFTEST_MDTOC");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_FOLDANIM") && yc_now() - S.step_t > 1.5) {   /* a folder opens over 160 ms, not at once, and closes the same way */
            static int phase;
            static float mid_open = -1, mid_close = -1;
            static double at;
            int64_t cur_root = model_current_root();
            if (!cur_root) break;
            if (phase == 0) { M.sidebar_view = VIEW_FILES; M.sidebar_shown = true; ui_files_test_fold("src"); phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) { ui_files_expand(cur_root, "src"); at = yc_now(); phase = 2; break; }
            float f = ui_files_test_fold("src");
            if (phase == 2) { if (yc_now() - at > 0.04 && mid_open < 0) mid_open = f; if (yc_now() - at < 0.5) break; phase = 3; break; }
            if (phase == 3) { fprintf(stderr, "selftest: foldanim opening=%d open=%d\n", mid_open > 0.05f && mid_open < 0.95f, f > 0.99f); ui_files_expand(cur_root, "src");
                              ui_files_test_toggle(cur_root, "src"); at = yc_now(); phase = 4; break; }
            if (phase == 4) { if (yc_now() - at > 0.04 && mid_close < 0) mid_close = f; if (yc_now() - at < 0.5) break; }
            fprintf(stderr, "selftest: foldanim closing=%d closed=%d\n", mid_close > 0.05f && mid_close < 0.95f, f < 0.01f);
            clear_env("YCODE_SELFTEST_FOLDANIM");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_DIRTYUNDO") && yc_now() - S.step_t > 1.5) {   /* typed: modified; undone back to the file: clean again */
            static int phase;
            static bool typed;
            ui_tab *tab = ui_tab_active();
            if (!tab || tab->kind != TAB_FILE) break;
            if (phase == 0) { ui_editor_test_caret(0, 0); ui_editor_test_type(ui, "xyz"); phase = 1; break; }
            if (phase == 1) { typed = ui_editor_dirty(tab->root, tab->path); ui_editor_test_undo_one(); phase = 2; break; }
            fprintf(stderr, "selftest: dirtyundo typed=%d undone=%d\n", typed, ui_editor_dirty(tab->root, tab->path));
            clear_env("YCODE_SELFTEST_DIRTYUNDO");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TOOLTIP") && yc_now() - S.step_t > 1.5) {   /* the status bar's lock: its tooltip over it */
            static int phase;
            cui_vec2 v = cui_viewport_size(ui);
            if (phase == 0) { cui_input_mouse_move(ui, v.x - 14 - 12 - 15 - 24, v.y - UI_STATUS / 2); phase = 1; S.step_t = yc_now() - 0.3; break; }
            if (phase == 1) { shot("status-tooltip"); phase = 2; break; }
            fprintf(stderr, "selftest: tooltip shot\n");
            clear_env("YCODE_SELFTEST_TOOLTIP");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PROJNAME") && yc_now() - S.step_t > 1.5) {   /* a project added with a slash after its folder: named without it */
            for (int i = 0; i < M.nprojects; i++) fprintf(stderr, "selftest: projname %s\n", M.projects[i].name ? M.projects[i].name : "-");
            clear_env("YCODE_SELFTEST_PROJNAME");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_THEMEMENU") && yc_now() - S.step_t > 1.5) {   /* to dark and back: menus and code's surfaces follow the theme */
            static int phase;
            static bool dark_ok, code_dark_ok;
            if (phase == 0) { ui_set_theme_mode(ui, 1); phase = 1; S.step_t = yc_now() - 0.8; break; }
            const cui_theme *th = cui_theme_get(ui);
            const yc_palette *p = ui_pal();
            /* (8-bit channels, 4 apart at most: the switch's last frame of easing) */
#define NEAR_C(w, h) (abs((w).r - (h).r) <= 4 && abs((w).g - (h).g) <= 4 && abs((w).b - (h).b) <= 4)
            bool same = NEAR_C(ui_c(p->popup_bg), th->menu.bg);
            /* the diff and the code editor on the editor's color, a code block on the groups', inline code as the conversation's */
            bool code = NEAR_C(ui_c(p->editor_bg), th->code.editor_bg) && NEAR_C(ui_c(p->group_bg), th->code.block_bg) &&
                        NEAR_C(ui_c(p->selected_inactive), th->code.inline_bg);
#undef NEAR_C
            if (phase == 1) { dark_ok = same && p->dark; code_dark_ok = code && p->dark; ui_set_theme_mode(ui, 0); phase = 2; S.step_t = yc_now() - 0.8; break; }
            fprintf(stderr, "selftest: thememenu dark=%d light=%d\n", dark_ok, same && !p->dark);
            fprintf(stderr, "selftest: themecode dark=%d light=%d\n", code_dark_ok, code && !p->dark);
            clear_env("YCODE_SELFTEST_THEMEMENU");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERMREOPEN") && yc_now() - S.step_t > 1.5) {   /* every terminal tab closed, the panel opened again: a running shell */
            static int phase;
            int64_t tt = ui_term_root();
            if (!tt) break;
            if (phase == 0) { M.term_open = true; phase = 1; S.step_t = yc_now() - 0.5; break; }
            if (phase == 1) { ui_term_test_click_close(); phase = 2; S.step_t = yc_now() - 0.5; break; }
            if (phase == 2) { M.term_open = true; phase = 5; S.step_t = yc_now() + 1.0; break; }
            if (phase == 5) {
                const char *cmd = "echo reopened-ok\r";
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = tt; m->i3 = ui_term_active_slot(tt); m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd);
                yc_core_send(m);
                phase = 3; S.step_t = yc_now(); break;
            }
            if (phase == 3) { shot("terminal-reopened"); phase = 4; break; }
            fprintf(stderr, "selftest: termreopen open=%d running=%d tabs=%d\n", M.term_open, term_is_running(tt, ui_term_active_slot(tt)), ui_term_test_tabs(tt));
            M.term_open = false;
            clear_env("YCODE_SELFTEST_TERMREOPEN");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_DBLCLICK") && yc_now() - S.step_t > 1.5) {   /* the tree: one click a preview tab, two a tab that stays */
            static int phase;
            static float mx, my;
            static bool single_preview;
            if (phase == 0) { M.sidebar_view = VIEW_FILES; M.sidebar_shown = true; phase = 1; break; }
            if (phase == 1) { if (!ui_files_test_row_point("README.md", &mx, &my)) break; cui_input_mouse_move(ui, mx, my); phase = 2; break; }
            if (phase == 2) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 3; break; }
            if (phase == 3) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 4; S.step_t = yc_now() - 1.0; break; }
            if (phase == 4) { ui_tab *a = ui_tab_active(); single_preview = a && a->kind == TAB_FILE && a->preview; phase = 5; S.step_t = yc_now() - 0.8; break; }   /* apart: two single clicks */
            if (phase == 5) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 6; break; }
            if (phase == 6) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 7; break; }
            if (phase == 7) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 8; break; }
            if (phase == 8) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 9; S.step_t = yc_now() - 1.0; break; }
            ui_tab *a = ui_tab_active();
            fprintf(stderr, "selftest: dblclick single=%d double_kept=%d\n", single_preview, a && a->kind == TAB_FILE && a->path && !strcmp(a->path, "README.md") && !a->preview);
            clear_env("YCODE_SELFTEST_DBLCLICK");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_BLURCLOSE") && yc_now() - S.step_t > 1.5) {   /* the window loses focus: popovers close, one kept open stays */
            static int phase;
            static bool was_open, closed;
            if (phase == 0) { cui_input_focus(ui, true); ui_branch_test_open(ui); phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) { was_open = ui_branch_card_open(ui); cui_input_focus(ui, false); phase = 2; break; }
            if (phase == 2) { closed = !ui_branch_card_open(ui); cui_input_focus(ui, true); cui_popover_keep_open(ui, "branches", true); ui_branch_test_open(ui); phase = 3; S.step_t = yc_now() - 1.0; break; }
            if (phase == 3) { cui_input_focus(ui, false); phase = 4; break; }
            fprintf(stderr, "selftest: blurclose open=%d closed=%d kept=%d\n", was_open, closed, ui_branch_card_open(ui));
            cui_popover_keep_open(ui, "branches", false);
            cui_popover_close(ui, "branches");
            clear_env("YCODE_SELFTEST_BLURCLOSE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SELSTYLE") && yc_now() - S.step_t > 1.5) {   /* a selection over lines of different lengths: one joined block */
            static int phase;
            if (phase == 0) { ui_editor_test_select(1, 2, 6, 3); phase = 1; S.step_t = yc_now() - 1.0; break; }
            shot("selection");
            fprintf(stderr, "selftest: selstyle shot\n");
            clear_env("YCODE_SELFTEST_SELSTYLE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TABCLOSE") && yc_now() - S.step_t > 1.5) {   /* a tab closed by its button narrows away, not at once */
            static int phase, before;
            static bool narrowing;
            static float cx, cy;
            if (phase == 0) { ui_tab *a = ui_tab_active(); ui_tab_open_file(a ? a->root : model_current_root(), "README.md", false); phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) {
                cui_rect r = ui_tabs_rect(M.active_tab);
                cx = r.x + r.w - 14; cy = r.y + r.h / 2;
                cui_input_mouse_move(ui, cx, cy); before = M.ntabs; phase = 2; break;
            }
            if (phase == 2) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 3; break; }
            if (phase == 3) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 4; break; }
            if (phase == 4) { narrowing = ui_tabs_test_ghost(); phase = 5; S.step_t = yc_now() - 1.0; break; }
            fprintf(stderr, "selftest: tabclose closed=%d narrowing=%d gone=%d\n", M.ntabs == before - 1, narrowing, !ui_tabs_test_ghost());
            clear_env("YCODE_SELFTEST_TABCLOSE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PANELANIM") && yc_now() - S.step_t > 1.5) {   /* the sidebar and the terminal close over 160 ms, not at once */
            static int phase;
            static float full, mid, tfull, tmid;
            static double t0;
            if (phase == 0) { M.term_open = true; phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) {
                full = cui_get_rect(ui, cui_make_id(ui, "sidebar-card")).w; tfull = cui_get_rect(ui, cui_make_id(ui, "term-card")).h;
                M.sidebar_shown = false; M.term_open = false; t0 = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (yc_now() - t0 < 0.06) break;
                mid = cui_get_rect(ui, cui_make_id(ui, "sidebar-card")).w; tmid = cui_get_rect(ui, cui_make_id(ui, "term-card")).h;
                phase = 3; S.step_t = yc_now() - 1.0; break;
            }
            float gone = cui_viewport_size(ui).x - 2 * UI_MARGIN - cui_get_rect(ui, cui_make_id(ui, "main-card")).w;
            fprintf(stderr, "selftest: panelanim full=%d mid=%d gone=%d tfull=%d tmid=%d\n", full > 100, mid > 1 && mid < full - 1, gone < 1,
                    tfull > 50, tmid > 1 && tmid < tfull - 1);
            M.sidebar_shown = true;
            clear_env("YCODE_SELFTEST_PANELANIM");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_EDITMENU") && yc_now() - S.step_t > 1.5) {   /* the editor's menu; bookmarks; formatting */
            static int phase, marks_before;
            static bool on1, on3, menu;
            static float mx, my;
            static double at;
            const size_t *lines;
            if (phase == 0) { on1 = ui_editor_test_bookmark(1); on3 = ui_editor_test_bookmark(3); marks_before = ui_editor_bookmarks(&lines); phase = 1; break; }
            if (phase == 1) {   /* a right click in the text */
                if (!ui_editor_test_fold_point(0, &mx, &my)) break;
                mx += 240;
                cui_input_mouse_move(ui, mx, my);
                phase = 2;
                break;
            }
            if (phase == 2) { cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, true); phase = 3; break; }
            if (phase == 3) { cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, false); phase = 4; break; }
            if (phase == 4) { phase = 5; break; }
            if (phase == 5) { menu = ui_editor_test_menu_open(ui); shot("editor-menu"); phase = 51; break; }
            if (phase == 51) { cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); phase = 6; break; }   /* after the shot is taken */
            if (phase == 6) { ui_editor_test_format(); at = yc_now(); phase = 7; break; }   /* the fake formatter adds a line at the top */
            if (phase == 7) {
                int n = ui_editor_bookmarks(&lines);
                if (STILL_WAITING(!(n == 2 && lines[0] == 2), at, 20)) break;   /* (the formatter: a process, slow under load) */
                phase = 8;
                break;
            }
            if (phase == 8) { ui_picker_open_query(ui, "*"); phase = 9; S.step_t = yc_now() - 1.0; break; }
            if (phase == 9) { shot("bookmarks"); ui_picker_test_close(ui); phase = 10; S.step_t = yc_now() - 1.0; break; }
            int n = ui_editor_bookmarks(&lines);
            fprintf(stderr, "selftest: editmenu menu=%d marked=%d,%d,%d formatted=%d moved=%d\n", menu, on1, on3, marks_before == 2, ui_editor_dirty(M.selected, "src/a.ts"),
                    n == 2 && lines[0] == 2 && lines[1] == 4);
            clear_env("YCODE_SELFTEST_EDITMENU");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_FINDFILTER") && yc_now() - S.step_t > 1.5) {   /* the find bar's filter: only the lines with a match */
            static int phase, all, only, back;
            if (phase == 0) { all = ui_editor_rows(); ui_editor_test_filter("int", true); phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) { only = ui_editor_rows(); shot("find-filter"); phase = 2; break; }
            if (phase == 2) { ui_editor_test_filter("int", false); back = ui_editor_rows(); phase = 3; break; }
            fprintf(stderr, "selftest: findfilter all=%d only=%d back=%d\n", all, only, back);
            clear_env("YCODE_SELFTEST_FINDFILTER");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERMRUN") && yc_now() - S.step_t > 1.5) {   /* split; a run configuration, confirmed once */
            static int phase, runs, split, unsplit, status = -1;
            static bool asked, again;
            static double at;
            int64_t tt = ui_term_root();
            int64_t th = tt;   /* the terminals are its folder's */
            if (phase == 0) { M.term_open = true; at = yc_now(); phase = 1; break; }
            if (phase == 1) { runs = ui_term_test_runs(th); if (STILL_WAITING(runs <= 0, at, 8)) break; phase = 2; break; }
            if (phase == 2) { split = ui_term_test_split(th); phase = 3; S.step_t = yc_now() - 1.0; break; }
            if (phase == 3) { shot("term-split"); ui_term_test_close_pane(); phase = 31; break; }   /* closed while its canvas is built: painted, then freed */
            if (phase == 31) { unsplit = ui_term_test_panes(th); phase = 4; break; }
            if (phase == 4) { asked = ui_term_test_run(th, "check"); ui_term_test_approve(); at = yc_now(); phase = 5; break; }
            if (phase == 5) {
                int slot = ui_term_test_run_tab(th, "check");
                status = slot >= 0 ? term_exit_status(th, slot) : -1;
                if (STILL_WAITING(status < 0, at, 10)) break;
                phase = 6;
                S.step_t = yc_now() - 1.0;
                break;
            }
            if (phase == 6) { shot("term-run"); phase = 61; break; }
            if (phase == 61) { again = ui_term_test_run(th, "check"); phase = 7; break; }   /* after the shot is taken */
            fprintf(stderr, "selftest: termrun runs=%d split=%d unsplit=%d asked=%d status=%d again_asked=%d\n", runs, split, unsplit, asked, status, again);
            M.term_open = false;
            clear_env("YCODE_SELFTEST_TERMRUN");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SEARCHFOLD") && yc_now() - S.step_t > 1.5) {   /* a file's hits close over 160 ms: the next file slides up */
            static int phase;
            static float y0, mid, y1;
            static double at;
            if (phase == 0) { M.sidebar_view = VIEW_SEARCH; M.sidebar_shown = true; ui_search_test(ui, "return"); phase = 1; S.step_t = yc_now() - 0.5; break; }
            if (phase == 1) { y0 = ui_search_test_second_head(ui); ui_search_test_fold_first(); at = yc_now(); phase = 2; break; }
            if (phase == 2) { if (yc_now() - at < 0.07) break; mid = ui_search_test_second_head(ui); phase = 3; S.step_t = yc_now() - 1.0; break; }
            y1 = ui_search_test_second_head(ui);
            fprintf(stderr, "selftest: searchfold moved=%d between=%d\n", y1 < y0 - 1, mid < y0 - 0.5f && mid > y1 + 0.5f);
            if (!(mid < y0 - 0.5f && mid > y1 + 0.5f)) fprintf(stderr, "selftest: searchfold y0=%.1f mid=%.1f y1=%.1f\n", y0, mid, y1);
            clear_env("YCODE_SELFTEST_SEARCHFOLD");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_CARDFIT") && yc_now() - S.step_t > 1.5) {   /* a card taller than the room: its list shrinks, nothing outside it */
            static int phase;
            if (phase == 0) { ui_branch_test_open_groups(); ui_branch_test_open(ui); phase = 1; S.step_t = yc_now() - 0.5; break; }
            if (phase == 1) { shot("branch-card-fit"); phase = 2; break; }
            cui_rect card, list;
            ui_branch_test_rects(&card, &list);
            fprintf(stderr, "selftest: cardfit on_screen=%d inside=%d list=%d\n", card.y >= 0 && card.h > 0, list.y + list.h <= card.y + card.h + 0.5f && list.y >= card.y - 0.5f,
                    list.h > 0);
            if (!(list.y + list.h <= card.y + card.h + 0.5f)) fprintf(stderr, "selftest: cardfit card %.0f+%.0f list %.0f+%.0f\n", card.y, card.h, list.y, list.h);
            cui_popover_close(ui, "branches");
            clear_env("YCODE_SELFTEST_CARDFIT");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_CTXCLOSE") && yc_now() - S.step_t > 1.5) {   /* the editor's menu, then a click back in the text: it closes */
            static int phase;
            static bool opened;
            static float mx, my;
            if (phase == 0) { if (!ui_editor_test_fold_point(0, &mx, &my)) break; mx += 240; cui_input_mouse_move(ui, mx, my); phase = 1; break; }
            if (phase == 1) { cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, true); phase = 2; break; }
            if (phase == 2) { cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, false); phase = 3; break; }
            if (phase == 3) { phase = 4; break; }
            if (phase == 4) { opened = ui_editor_test_menu_open(ui); cui_input_mouse_move(ui, mx - 120, my); phase = 5; break; }   /* left of the menu, in the text */
            if (phase == 5) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 6; break; }
            if (phase == 6) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 7; break; }
            if (phase < 10) { phase++; break; }
            fprintf(stderr, "selftest: ctxclose opened=%d closed=%d\n", opened, !ui_editor_test_menu_open(ui));
            clear_env("YCODE_SELFTEST_CTXCLOSE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PICKESC") && yc_now() - S.step_t > 1.5) {   /* Escape: the card fades out, drawn every frame from the first */
            static int phase, frames0, gaps, rises, n;
            static float last = 2, first = -1;
            float op, sc;
            int drawn = ui_picker_test_motion(&op, &sc);
            if (phase == 0) { ui_picker_open(ui); phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) { cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); frames0 = drawn; phase = 2; break; }
            if (phase == 2) {   /* each frame while it fades */
                n++;
                if (drawn != frames0 + n) { gaps++; frames0 = drawn - n; }
                if (first < 0) first = op;
                if (op > last + 0.001f) rises++;
                last = op;
                if (ui_picker_shown() || (op > 0.03f && n < 60)) { cui_request_wakeup(ui, 0); break; }
                phase = 3;
                break;
            }
            fprintf(stderr, "selftest: pickesc gaps=%d rises=%d starts_full=%d\n", gaps, rises, first > 0.85f);
            clear_env("YCODE_SELFTEST_PICKESC");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERMBG") && yc_now() - S.step_t > 1.5) {   /* a new terminal's first frame: the theme's background, not black */
            static int phase;
            int64_t tt = ui_term_root();
            if (phase == 0) { M.term_open = true; phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) { if (tt) ui_term_test_add(tt); shot("term-first-frame"); phase = 2; break; }
            fprintf(stderr, "selftest: termbg shot\n");
            M.term_open = false;
            clear_env("YCODE_SELFTEST_TERMBG");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PROJMENU") && yc_now() - S.step_t > 1.5) {   /* the project menu, in the menu look (shot project-menu) */
            static int phase;
            if (phase == 0) { M.sidebar_shown = true; ui_sidebar_test_project_menu(); phase = 1; S.step_t = yc_now() - 1.2; break; }
            if (phase == 1) { shot("project-menu"); phase = 2; break; }
            if (phase == 2) { cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); phase = 3; break; }
            fprintf(stderr, "selftest: projmenu shot\n");
            clear_env("YCODE_SELFTEST_PROJMENU");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_MENUBAR") && yc_now() - S.step_t > 1.5) {   /* L7: the commands as macOS menus; one picked runs */
            static int phase, menus = -1, picked, ran;
            static char titles[160];
            static double at;
            if (phase == 0) {
                menus = yc_menubar_test(titles, sizeof titles);
                if (menus < 0) { phase = 9; break; }   /* (no menu bar here) */
                if (ui_picker_shown()) break;
                picked = yc_menubar_test_pick(yc_tr(TR_menu_go), yc_tr(TR_cmd_go_to_file));
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(!ui_picker_shown(), at, 5)) break;
                ran = ui_picker_shown();
                shot("menubar");
                phase = 9; break;
            }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: menubar menus=%d titles=%s picked=%d ran=%d\n", menus, titles, picked, ran);
            clear_env("YCODE_SELFTEST_MENUBAR");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SKILLUPDATE") && yc_now() - S.step_t > 1.5) {
            /* J31: a skill installed from git (a file:// repository here, tests/run.sh), its repository given a commit between
             * the two runs; "update": the diff offered (it has the new line), applied: the installed file has it */
            static int phase, installed, offered, applied;
            static double at;
            bool update = !strcmp(getenv("YCODE_SELFTEST_SKILLUPDATE"), "update");
            char *file = yc_printf("%s/.agents/skills/gitskill/SKILL.md", getenv("HOME"));
            if (phase == 0) {
                ui_settings_open(SET_PAGE_SKILLS);
                if (update) { yc_msg *m = yc_msg_new(CMD_SKILL); m->i1 = YC_SKILL_UPDATE; m->s1 = yc_strdup("gitskill"); yc_core_send(m); }
                else ui_skill_test_add(getenv("YCODE_TEST_SKILL_URL"), false);
                at = yc_now(); phase = 1; free(file); break;
            }
            char nm[96] = "";
            if (phase == 1 && !update) {
                if (STILL_WAITING(!ui_skill_test_staged(nm, sizeof nm), at, 30)) { free(file); break; }
                ui_skill_test_confirm(true);
                at = yc_now(); phase = 2; free(file); break;
            }
            if (phase == 1) {
                const char *diff = ui_skill_test_update_diff();
                if (STILL_WAITING(!diff, at, 30)) { free(file); break; }
                offered = diff && strstr(diff, "+version two") != NULL;
                if (yc_now() - at < 0.5) { free(file); break; }
                shot("skill-update");
                phase = 3; free(file); break;
            }
            if (phase == 2) {
                if (STILL_WAITING(!yc_fs_exists(file), at, 15)) { free(file); break; }
                installed = yc_fs_exists(file);
                phase = 9; free(file); break;
            }
            if (phase == 3) { if (S.shot_pending) { free(file); break; } ui_skill_test_confirm(true); at = yc_now(); phase = 4; free(file); break; }
            if (phase == 4) {
                size_t n = 0;
                char *text = yc_fs_read(file, 1 << 16, &n);
                bool has = text && strstr(text, "version two");
                free(text);
                if (STILL_WAITING(!has, at, 30)) { free(file); break; }
                applied = has;
                phase = 9; free(file); break;
            }
            free(file);
            ui_settings_test_close();
            if (update) fprintf(stderr, "selftest: skillupdate offered=%d applied=%d\n", offered, applied);
            else fprintf(stderr, "selftest: skillupdate installed=%d\n", installed);
            clear_env("YCODE_SELFTEST_SKILLUPDATE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PROJFOCUS") && yc_now() - S.step_t > 1.5) {
            /* 12-10: a switch to a project goes to its thread to accept first of all, else its running one: by the Dock, by
             * its header in the list (ui_open_project); the thread page (C) to the running one alone; once accepted, running */
            static int phase, dock, head, page, running, notified, order, blank, last;
            static double at;
            static int64_t p1, p2, ta, tb;
            const char *dir = getenv("YCODE_SELFTEST_PROJFOCUS");
            ui_thread *a = ta > 0 ? model_thread(ta) : NULL, *b = tb > 0 ? model_thread(tb) : NULL;
            allow_all(a); allow_all(b);
            if (phase == 0) {
                ui_project *cur = model_current_project();
                p1 = cur ? cur->id : 0;
                ui_seen_test(0);   /* as if looking elsewhere: a thread shown does not accept its turn's changes */
                ui_cmd(CMD_ADD_PROJECT, 0, 0, dir, NULL, 0, 0);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* its first thread: a turn that writes a file (its changes then to accept) */
                for (int i = 0; i < M.nprojects; i++) if (M.projects[i].path && !strcmp(M.projects[i].path, dir)) p2 = M.projects[i].id;
                if (STILL_WAITING(!p2, at, 10)) break;
                ui_new_thread(p2, false);
                ui_thread *d = model_draft(p2, false);
                if (!d) break;
                yc_snprintf(ui_draft(d), UI_DRAFT_CAP, "write the file to accept");
                ui_send_draft(d, NULL);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                for (int i = 0; i < M.nthreads && !ta; i++) if (M.threads[i]->project == p2 && M.threads[i]->id > 0) ta = M.threads[i]->id;
                if (STILL_WAITING(!a || ui_thread_busy(a) || a->review.turn <= 0, at, 30)) break;
                ui_new_thread(p2, false);   /* the second: running a while */
                ui_thread *d = model_draft(p2, false);
                if (!d) break;
                yc_snprintf(ui_draft(d), UI_DRAFT_CAP, "slow: the running one");
                ui_send_draft(d, NULL);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                for (int i = 0; i < M.nthreads && !tb; i++) if (M.threads[i]->project == p2 && M.threads[i]->id > 0 && M.threads[i]->id != ta) tb = M.threads[i]->id;
                if (STILL_WAITING(!b || b->status != TH_RUNNING, at, 20)) break;
                M.current_project = p1; M.selected = 0;   /* away, then back by the Dock */
                ui_dock_open(p2);
                dock = M.selected == ta;
                M.current_project = p1; M.selected = 0;
                ui_open_project(p2);   /* its header in the list */
                head = M.selected == ta;
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                phase = 4; break;
            }
            if (phase == 4) {   /* (the layout taken: a frame later) */
                M.current_project = p1; M.selected = 0;
                ui_open_project(p2);
                page = M.selected == tb;
                ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
                ui_cmd(CMD_THREAD_SEEN, 0, ta, NULL, NULL, a ? a->turn_count : 0, 0);   /* 12-11: looked at, no longer to review */
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(!a || ui_thread_to_review(a), at, 10)) break;
                M.current_project = p1; M.selected = 0;
                ui_open_project(p2);
                running = M.selected == tb;
                at = yc_now(); phase = 51; break;
            }
            if (phase == 51) {   /* still on it once the window took the project's own tabs back (session.c, a frame later) */
                if (yc_now() - at < 0.5) break;
                const ui_tab *tab = M.active_tab >= 0 && M.active_tab < M.ntabs ? &M.tabs[M.active_tab] : NULL;
                running = running && M.selected == tb && tab && tab->kind == TAB_THREAD && tab->thread == tb;
                int64_t t1 = 0;   /* back to the first project, on one of its threads */
                for (int i = 0; i < M.nthreads && !t1; i++) if (M.threads[i]->project == p1 && M.threads[i]->id > 0 && !M.threads[i]->parent) t1 = M.threads[i]->id;
                M.current_project = p1;
                if (t1) ui_select_thread(t1); else M.selected = 0;
                at = yc_now(); phase = 52; break;
            }
            if (phase == 52) {   /* a notification of the other project's thread clicked: that project, that thread */
                if (yc_now() - at < 0.5) break;
                char nid[64];
                yc_snprintf(nid, sizeof nid, "end-%lld", (long long)ta);
                ui_notify_test_answer(nid, YC_NOTIFY_OPEN);
                at = yc_now(); phase = 53; break;
            }
            if (phase == 53) {
                if (yc_now() - at < 0.5) break;
                const ui_tab *tab = M.active_tab >= 0 && M.active_tab < M.ntabs ? &M.tabs[M.active_tab] : NULL;
                const ui_project *cp = model_current_project();
                notified = M.selected == ta && M.current_project == p2 && cp && cp->id == p2 && tab && tab->kind == TAB_THREAD && tab->thread == ta;
                if (!notified) fprintf(stderr, "selftest: projfocus notify selected=%lld project=%lld\n", (long long)M.selected, (long long)M.current_project);
                ui_pref_set(PREF_LAYOUT, LAYOUT_BENCH);
                phase = 60; break;
            }
            if (phase == 60) {   /* 12-11, the workbench: the order, on the UI's copies of the two threads (put back after) */
                ui_project *q = model_project(p2);
                if (!a || !b || !q) { phase = 6; break; }
                ui_thread sa = *a, sb = *b;
                int64_t ls = q->last_shown;
                bool lk = q->last_known;
                int64_t newest = 0;
                for (int i = 0; i < M.nthreads && !newest; i++) if (M.threads[i]->project == p2 && M.threads[i]->id > 0) newest = M.threads[i]->id;
                #define IDLE_(x) ((x)->status = TH_IDLE, (x)->unseen = false, (x)->pending = 0, (x)->sent_waiting = 0)
                IDLE_(a); IDLE_(b);
                int ok = 0, n = 0;
                q->last_known = false;                     n++; ok += ui_project_focus(p2) == newest;   /* never shown: its newest */
                q->last_known = true; q->last_shown = 0;   n++; ok += ui_project_focus(p2) == 0;        /* its blank page */
                q->last_shown = ta;                        n++; ok += ui_project_focus(p2) == ta;
                b->status = TH_RUNNING;                    n++; ok += ui_project_focus(p2) == tb;       /* running over the last */
                a->unseen = true;                          n++; ok += ui_project_focus(p2) == ta;       /* to review over running */
                b->pending = 1;                            n++; ok += ui_project_focus(p2) == tb;       /* waiting over to review */
                a->status = TH_ERROR;                      n++; ok += ui_project_focus(p2) == ta;       /* an error not seen first */
                a->unseen = false;                         n++; ok += ui_project_focus(p2) == tb;       /* one looked at: not gone back to */
                b->pending = 0; a->status = TH_IDLE; a->unseen = true; q->last_shown = tb;
                b->status = TH_IDLE; b->unseen = true;     n++; ok += ui_project_focus(p2) == tb;       /* in a tier, the last shown */
                #undef IDLE_
                *a = sa; *b = sb;
                q->last_shown = ls; q->last_known = lk;
                order = ok == n;
                if (!order) fprintf(stderr, "selftest: projfocus order %d of %d\n", ok, n);
                ui_cmd(CMD_CANCEL, 0, tb, NULL, NULL, 0, 0);
                at = yc_now(); phase = 61; break;
            }
            if (phase == 61) {   /* both idle and looked at: nothing needs the person in it */
                if (b && !ui_thread_busy(b) && b->unseen && b->turn_count > 0) ui_cmd(CMD_THREAD_SEEN, 0, tb, NULL, NULL, b->turn_count, 0);
                if (a && a->unseen && a->turn_count > 0) ui_cmd(CMD_THREAD_SEEN, 0, ta, NULL, NULL, a->turn_count, 0);
                if (STILL_WAITING(!a || !b || ui_thread_busy(b) || a->unseen || b->unseen || b->pending, at, 20)) break;
                ui_show_draft(p2);   /* its blank page, noted at the frame's end */
                at = yc_now(); phase = 62; break;
            }
            if (phase == 62) {
                if (yc_now() - at < 0.3) break;
                ui_open_project(p1);   /* away */
                at = yc_now(); phase = 63; break;
            }
            if (phase == 63) {
                if (yc_now() - at < 0.3) break;
                ui_dock_open(p2);   /* back: its blank page */
                blank = M.current_project == p2 && M.selected == 0 && M.draft_project == p2;
                if (!blank) fprintf(stderr, "selftest: projfocus blank selected=%lld project=%lld\n", (long long)M.selected, (long long)M.current_project);
                ui_select_thread(ta);
                at = yc_now(); phase = 64; break;
            }
            if (phase == 64) {
                if (yc_now() - at < 0.3) break;
                ui_open_project(p1);
                at = yc_now(); phase = 65; break;
            }
            if (phase == 65) {
                if (yc_now() - at < 0.3) break;
                ui_dock_open(p2);   /* back: the thread it showed */
                last = M.selected == ta;
                ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
                phase = 6; break;
            }
            fprintf(stderr, "selftest: projfocus dock=%d head=%d page=%d running=%d notified=%d\n", dock, head, page, running, notified);
            fprintf(stderr, "selftest: projfocus bench order=%d blank=%d last=%d\n", order, blank, last);
            ui_seen_test(-1);
            if (tb > 0) ui_cmd(CMD_CANCEL, 0, tb, NULL, NULL, 0, 0);
            ui_cmd(CMD_REMOVE_PROJECT, p2, 0, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_PROJFOCUS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_PROJASIDE") && yc_now() - S.step_t > 1.5) {
            /* 12-10: a project removed from the list keeps its threads; its folder added again brings it back with them (the
             * same id, its tile's name too). Meanwhile, its thread running: the bottom Dock with the tile named (shots
             * dock-running-<look>: solid, plain, gradient) */
            static int phase, kept, gone, back, named, looks;
            static double at;
            static int64_t p2, th;
            static float hx, hy;
            const char *dir = getenv("YCODE_SELFTEST_PROJASIDE");
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            allow_all(w);
            if (phase == 0) { ui_cmd(CMD_ADD_PROJECT, 0, 0, dir, NULL, 0, 0); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                for (int i = 0; i < M.nprojects; i++) if (M.projects[i].path && !strcmp(M.projects[i].path, dir)) p2 = M.projects[i].id;
                if (STILL_WAITING(!p2, at, 10)) break;
                ui_new_thread(p2, false);
                ui_thread *d = model_draft(p2, false);
                if (!d) break;
                yc_snprintf(ui_draft(d), UI_DRAFT_CAP, "slow: kept when its project is removed");
                ui_send_draft(d, NULL);
                ui_cmd(CMD_PROJECT_ICON, p2, 0, "=\xe5\x89\x8d\xe7\xab\xaf", NULL, 0, 0);   /* its tile named (two characters) */
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                for (int i = 0; i < M.nthreads && !th; i++) if (M.threads[i]->project == p2 && M.threads[i]->id > 0) th = M.threads[i]->id;
                ui_project *pp = model_project(p2);
                if (STILL_WAITING(!th || !w || w->status != TH_RUNNING || !pp || !pp->label, at, 20)) break;
                named = !strcmp(pp->label, "\xe5\x89\x8d\xe7\xab\xaf");
                ui_pref_set(PREF_DOCK_IDE, 2);   /* the bottom Dock */
                ui_pref_set(PREF_DOCK_TILES, looks);
                cui_rect st = cui_get_rect(ui, cui_make_id(ui, "status"));
                hx = st.x + st.w / 2; hy = st.y + st.h / 2;
                cui_input_mouse_move(ui, hx, hy);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                cui_input_mouse_move(ui, hx, hy);
                int tiles_n; float dock_w; bool handle;
                bool o = ui_dock_test_bottom(&tiles_n, &dock_w, &handle);
                if (STILL_WAITING(!o, at, 10)) break;
                if (yc_now() - at < 1.0) break;
                static const char *const names[] = { "dock-running-solid", "dock-running-plain", "dock-running-gradient" };
                shot(names[looks]);
                phase = 4; break;
            }
            if (phase == 4) {
                if (S.shot_pending) break;
                if (++looks < 3) { ui_pref_set(PREF_DOCK_TILES, looks); at = yc_now() - 0.5; phase = 3; break; }
                cui_input_mouse_move(ui, hx, hy - 400);
                ui_pref_set(PREF_DOCK_TILES, 0);
                ui_pref_set(PREF_DOCK_IDE, 0);
                ui_cmd(CMD_REMOVE_PROJECT, p2, 0, NULL, NULL, 0, 0);   /* while its thread runs */
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(model_project(p2) || model_thread(th), at, 10)) break;
                gone = 1;
                ui_cmd(CMD_ADD_PROJECT, 0, 0, dir, NULL, 0, 0);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                ui_project *pp = model_project(p2);
                if (STILL_WAITING(!pp || !model_thread(th), at, 10)) break;
                back = 1;
                kept = model_thread(th)->project == p2;
                named = named && pp->label && !strcmp(pp->label, "\xe5\x89\x8d\xe7\xab\xaf");
                phase = 7; break;
            }
            fprintf(stderr, "selftest: projaside gone=%d back=%d kept=%d named=%d\n", gone, back, kept, named);
            ui_cmd(CMD_REMOVE_PROJECT, p2, 0, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_PROJASIDE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_DIALOG") && yc_now() - S.step_t > 1.5) {   /* a confirmation dialog's look (shot dialog) */
            static int phase;
            ui_project *pr = model_current_project();
            if (phase == 0) { if (pr) ui_confirm_remove_project(pr->id); phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) { shot("dialog"); phase = 2; break; }
            if (phase == 2) { cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); phase = 3; break; }
            fprintf(stderr, "selftest: dialog shot\n");
            clear_env("YCODE_SELFTEST_DIALOG");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if ((getenv("YCODE_SELFTEST_WTAPPLY") || getenv("YCODE_SELFTEST_WTUPDATE")) && yc_now() - S.step_t > 1.5) {
            /* worktree step 5. WTAPPLY: a worktree thread's work (the mock's mock-output.txt, uncommitted) applied to the
             * project's folder with its uncommitted changes: the file there, nothing else touched. WTUPDATE: its base
             * moves on (a commit here, base2.txt), the worktree updated to it: base2.txt in the worktree */
            static int phase, done_ok, bar_apply;
            static double at;
            static int64_t th;
            bool apply = getenv("YCODE_SELFTEST_WTAPPLY") != NULL;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            allow_all(w);
            if (phase == 0) {
                if (!t) break;
                ui_seen_test(0);   /* not looked at: its turn stays waiting for review, the bar there */
                M.select_next_new = t->project;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = t->project;
                m->s1 = yc_strdup("mock");
                m->s2 = yc_strdup(apply ? "work to apply" : "work to update");
                m->i1 = 1;
                m->blob = yc_strdup("{}");
                m->nblob = 2;
                yc_core_send(m);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t->id;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* made, its turn done */
                if (STILL_WAITING((!w || w->wt_state != YC_WT_READY || w->turns < 1 || ui_thread_busy(w)), at, 60)) break;
                if (!apply) {   /* the base moves on: a commit in the project's folder */
                    char path[1100];
                    yc_snprintf(path, sizeof path, "%s/base2.txt", getenv("YCODE_SELFTEST"));
                    FILE *f = fopen(path, "w");
                    if (f) { fputs("on the base\n", f); fclose(f); }
                    char *add[] = { "git", "add", "base2.txt", NULL }, *ci[] = { "git", "commit", "-qm", "base moves on", NULL };
                    yc_run(getenv("YCODE_SELFTEST"), add, NULL, NULL, 0);
                    yc_run(getenv("YCODE_SELFTEST"), ci, NULL, NULL, 0);
                }
                if (apply) {   /* the folder's own mock-output.txt (the run's first turn wrote one): not there to be overwritten */
                    char own[1100];
                    yc_snprintf(own, sizeof own, "%s/mock-output.txt", getenv("YCODE_SELFTEST"));
                    yc_fs_remove(own, NULL);
                    at = yc_now(); phase = 21; break;
                }
                ui_composer_test_back(YC_WT_UPDATE);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 21) {
                if (w && w->review.turn > 0 && (M.diff_thread != w->id || M.diff_turn != w->review.turn)) {   /* its turn's diff, as its row's click opens it */
                    if (ui_lay()->thread_page) ui_panel_show_changes(w, w->review.turn);
                    else { ui_show_changes(w, w->review.turn); ui_tab_open_diff(w->id, w->root); }
                }
                if (STILL_WAITING(ui_git_test_review_wt() != 1, at, 10)) break;
                bar_apply = ui_git_test_review_wt() == 1;
                if (!bar_apply) { ui_tab *a = ui_tab_active(); bool u; fprintf(stderr, "selftest: wtapply review turn=%d diff_turn=%d diff_thread=%lld th=%lld tab=%d bar=%d wtstate=%d\n", w ? w->review.turn : -1, M.diff_turn, (long long)M.diff_thread, (long long)th, a ? a->kind : -1, ui_git_test_review(&u), w ? w->wt_state : -1); }
                ui_cmd(CMD_WORKTREE, 0, th, NULL, NULL, YC_WT_APPLY, 1);   /* (as the chip's "with uncommitted": the panel may cover the composer) */
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                const char *want = apply ? "core-wt-applied" : "core-wt-updated";
                bool noted = false;
                for (int i = 0; i < w->nitems; i++)
                    noted |= w->items[i].kind == IT_INFO && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, want);
                if (STILL_WAITING(!noted, at, 30)) break;
                char path[1100];
                if (apply) yc_snprintf(path, sizeof path, "%s/mock-output.txt", getenv("YCODE_SELFTEST"));
                else yc_snprintf(path, sizeof path, "%s/base2.txt", w->worktree);
                done_ok = noted && yc_fs_exists(path);
                if (!done_ok) for (int i = 0; w && i < w->nitems; i++) if ((w->items[i].kind == IT_INFO || w->items[i].kind == IT_ERROR) && w->items[i].text.p) fprintf(stderr, "selftest: %s note %.160s\n", apply ? "wtapply" : "wtupdate", w->items[i].text.p);
                phase = 4; break;
            }
            if (apply) fprintf(stderr, "selftest: wtapply done=%d bar=%d\n", done_ok, bar_apply);
            else fprintf(stderr, "selftest: wtupdate done=%d\n", done_ok);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 1, 0);
            ui_seen_test(-1);
            clear_env(apply ? "YCODE_SELFTEST_WTAPPLY" : "YCODE_SELFTEST_WTUPDATE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REVERTSHARED") && yc_now() - S.step_t > 1.5) {
            /* A11: a file of the folder changed after the thread's last turn (as another thread would): the revert
             * dialog says so and keeps the files first (shot revert-shared) */
            static int phase, since;
            static bool files;
            static double at;
            if (phase == 0) {
                if (!t || t->turns < 1) break;
                char path[1100];
                yc_snprintf(path, sizeof path, "%s/changed-elsewhere.txt", getenv("YCODE_SELFTEST"));
                FILE *f = fopen(path, "w");
                if (f) { fputs("another thread wrote this\n", f); fclose(f); }
                ui_confirm_revert(t, t->turns - 1);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                ui_revert_test_info(&since, &files);
                if (STILL_WAITING(since < 1, at, 15)) break;
                if (yc_now() - at < 0.8) break;
                shot("revert-shared");
                phase = 2; break;
            }
            if (S.shot_pending) break;
            ui_revert_test_close();
            fprintf(stderr, "selftest: revertshared since=%d files_offered=%d\n", since > 0, files);
            clear_env("YCODE_SELFTEST_REVERTSHARED");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_WTLIST") && yc_now() - S.step_t > 1.5) {
            /* worktree step 4: 30 worktrees (tests/run.sh made them with git, outside ycode's folder): all listed (or "more"),
             * marked external, the state worked out for 12 of them only; the Git view's shot in a small window */
            static int phase;
            static double at;
            int rows, unknown, more, external;
            ui_git_test_trees(&rows, &unknown, &more, &external);
            if (phase == 0) { M.sidebar_view = VIEW_GIT; M.sidebar_shown = true; ui_load_root_changes(model_current_root()); at = yc_now(); phase = 1; break; }
            if (phase == 1) { if (STILL_WAITING(rows < 31, at, 20)) break; phase = 2; S.step_t = yc_now() - 0.8; break; }
            if (phase == 2) { shot("wt-list"); phase = 3; break; }
            fprintf(stderr, "selftest: wtlist rows=%d unknown=%d more=%d external=%d\n", rows, unknown, more, external);
            clear_env("YCODE_SELFTEST_WTLIST");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_WTPICK") && yc_now() - S.step_t > 1.5) {
            /* worktree step 4: the draft's "where it runs": its menu (shot), a new worktree from the branch "side", sent;
             * then another draft in that worktree (one there already): the thread runs in it, nothing made */
            static int phase;
            static double at;
            static int64_t th, th2;
            static char made[600];
            static int from_branch, same;
            ui_project *p = t ? model_project(t->project) : NULL;
            if (phase == 0) {
                if (!t || !p) break;
                ui_new_thread(p->id, false);
                ui_composer_test_where();
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) { if (yc_now() - at < 1.0) break; shot("wt-pick"); at = yc_now(); phase = 2; break; }
            if (phase == 2) {
                if (S.shot_pending) break;
                ui_project *pp = model_project(M.draft_project);
                ui_thread *d = pp ? model_draft(pp->id, false) : NULL;
                if (!d) break;
                d->draft_worktree = true;   /* as the menu's items set them */
                d->draft_wt_base = YC_WT_BASE_BRANCH;
                yc_snprintf(d->draft_wt_ref, sizeof d->draft_wt_ref, "side");
                yc_snprintf(ui_draft(d), UI_DRAFT_CAP, "picked from the side branch");
                ui_send_draft(d, NULL);
                th = -1;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* the new thread selected, its worktree made */
                ui_thread *w = model_thread(M.selected);
                if (STILL_WAITING((!w || !w->worktree || w->wt_state != YC_WT_READY || strncmp(w->title ? w->title : "", "picked", 6)), at, 60)) break;
                th = w->id;
                yc_snprintf(made, sizeof made, "%s", w->worktree);
                char side[700];
                yc_snprintf(side, sizeof side, "%s/side.txt", w->worktree);
                from_branch = yc_fs_exists(side);
                ui_new_thread_in(w->project, made);
                ui_project *pp = model_project(w->project);
                ui_thread *d = pp ? model_draft(pp->id, false) : NULL;
                if (d) { yc_snprintf(ui_draft(d), UI_DRAFT_CAP, "again in that worktree"); ui_send_draft(d, NULL); }
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                ui_thread *w = model_thread(M.selected);
                if (STILL_WAITING((!w || w->id == th || !w->worktree), at, 20)) break;
                th2 = w->id;
                same = !strcmp(w->worktree, made) && w->wt_state == YC_WT_NONE;
                phase = 5; break;
            }
            fprintf(stderr, "selftest: wtpick from_branch=%d same=%d\n", from_branch, same);
            if (th2 > 0) ui_cmd(CMD_DELETE_THREAD, 0, th2, NULL, NULL, 0, 0);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 1, 0);
            clear_env("YCODE_SELFTEST_WTPICK");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_GITREPOS") && yc_now() - S.step_t > 1.5) {   /* other repositories, worktrees, untracked unticked */
            static int phase;
            static double at;
            int changed, clean, ntree;
            ui_git_test_repos(&changed, &clean, &ntree);
            if (phase == 0) { M.sidebar_view = VIEW_GIT; M.sidebar_shown = true; ui_load_root_changes(model_current_root()); at = yc_now(); phase = 1; break; }
            if (phase == 1) { if (STILL_WAITING((changed < 1 || ntree < 2), at, 8)) break; phase = 2; S.step_t = yc_now() - 0.8; break; }
            if (phase == 2) { shot("git-repos"); phase = 3; break; }
            fprintf(stderr, "selftest: gitrepos changed=%d clean=%d trees=%d untracked_ticked=%d tracked_ticked=%d nested_ticked=%d\n", changed, clean, ntree,
                    ui_git_test_untracked_ticked(), ui_git_test_ticked("README.md"), ui_git_test_nested_ticked());
            clear_env("YCODE_SELFTEST_GITREPOS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_DIFFSPLIT") && yc_now() - S.step_t > 1.5) {   /* the diff tab: both sides, the toolbar (shot diff-split) */
            static int phase;
            static double at;
            if (phase == 0) { M.sidebar_view = VIEW_GIT; M.sidebar_shown = true; ui_load_root_changes(model_current_root()); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING((M.diff_loading || !M.ndiff), at, 8)) break;
                for (int i = 0; i < M.ndiff; i++) if (!strcmp(M.diff_files[i].path, "src/main.c")) ui_git_open_file(i);
                phase = 2; S.step_t = yc_now() - 0.6; break;
            }
            if (phase == 2) { shot("diff-split"); phase = 3; break; }
            fprintf(stderr, "selftest: diffsplit split=%d\n", ui_git_test_diff_split());
            clear_env("YCODE_SELFTEST_DIFFSPLIT");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_GITROOT") && yc_now() - S.step_t > 1.5) {   /* A1: no thread chosen, the folder's Git view: its working tree's changes */
            static int phase;
            static double at;
            static int64_t root, keep;
            if (phase == 0) {
                if (!t) break;
                root = t->root; keep = M.selected;
                M.selected = 0;
                M.sidebar_view = VIEW_GIT; M.sidebar_shown = true;
                ui_load_root_changes(root);
                at = yc_now(); phase = 1; break;
            }
            if (STILL_WAITING((M.diff_loading || !M.ndiff), at, 8)) break;
            fprintf(stderr, "selftest: gitroot files=%d loading=%d\n", M.ndiff, M.diff_loading);   /* tests/run.sh: as many as git status */
            M.selected = keep;
            clear_env("YCODE_SELFTEST_GITROOT");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if ((getenv("YCODE_SELFTEST_WTBASE") || getenv("YCODE_SELFTEST_WTCARRY") || getenv("YCODE_SELFTEST_WTINCLUDE")) && yc_now() - S.step_t > 1.5) {
            /* worktree step 3 (tests/run.sh sets the folder up): WTBASE from the branch "side" (its side.txt there, the
             * branch named from the message); WTCARRY the folder's uncommitted changes carried (README.md changed,
             * carry.txt new), the folder untouched; WTINCLUDE .worktreeinclude's "secrets/" copied, the ignored .env not */
            static int phase;
            static double at;
            static int64_t th;
            const char *which = getenv("YCODE_SELFTEST_WTBASE") ? "base" : getenv("YCODE_SELFTEST_WTCARRY") ? "carry" : "include";
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;   /* (after the delete below none is selected: only here) */
                M.select_next_new = t->project;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = t->project;
                m->s1 = yc_strdup("mock");
                m->s2 = yc_strdup(!strcmp(which, "base") ? "a worktree from a branch" : !strcmp(which, "carry") ? "carry my changes" : "copy the secrets");
                m->i1 = 1;
                const char *opts = !strcmp(which, "base") ? "{\"base\":\"branch\",\"ref\":\"side\"}" : !strcmp(which, "carry") ? "{\"carry\":true}" : "{}";
                m->blob = yc_strdup(opts);
                m->nblob = strlen(opts);
                yc_core_send(m);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t->id;
                at = yc_now(); phase = 2; break;
            }
            if (!w && phase < 3) break;
            if (phase == 2) {
                if (STILL_WAITING((w->wt_state != YC_WT_READY || !w->worktree), at, 60)) break;
                if (yc_now() - at < 1.0) break;   /* its notes after it */
                char path[1200];
                int ok = 0;
                if (!strcmp(which, "base")) {
                    yc_snprintf(path, sizeof path, "%s/side.txt", w->worktree);
                    ok = yc_fs_exists(path) && w->branch && !strncmp(w->branch, "ycode/a-worktree-from-a-", 24);
                    fprintf(stderr, "selftest: wtbase from_branch=%d named=%d (%s)\n", yc_fs_exists(path), w->branch && !strncmp(w->branch, "ycode/a-worktree-from-a-", 24), w->branch ? w->branch : "-");
                } else if (!strcmp(which, "carry")) {
                    yc_snprintf(path, sizeof path, "%s/README.md", w->worktree);
                    size_t n = 0;
                    char *r = yc_fs_read(path, 4096, &n);
                    yc_snprintf(path, sizeof path, "%s/carry.txt", w->worktree);
                    ok = r && strstr(r, "changed here") && yc_fs_exists(path);
                    fprintf(stderr, "selftest: wtcarry carried=%d\n", ok);
                    free(r);
                } else {
                    char env[1200];
                    yc_snprintf(path, sizeof path, "%s/secrets/key.txt", w->worktree);
                    yc_snprintf(env, sizeof env, "%s/.env", w->worktree);
                    bool noted = false;
                    for (int i = 0; i < w->nitems; i++)
                        noted |= w->items[i].kind == IT_INFO && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "core-worktree-copied");
                    ok = yc_fs_exists(path) && !yc_fs_exists(env) && noted;
                    fprintf(stderr, "selftest: wtinclude copied=%d env_left=%d noted=%d\n", yc_fs_exists(path), !yc_fs_exists(env), noted);
                }
                (void)ok;
                ui_cmd(CMD_DELETE_THREAD, 0, w->id, NULL, NULL, 1, 0);   /* with its worktree */
                th = 0;
                phase = 3; break;
            }
            clear_env(getenv("YCODE_SELFTEST_WTBASE") ? "YCODE_SELFTEST_WTBASE" : getenv("YCODE_SELFTEST_WTCARRY") ? "YCODE_SELFTEST_WTCARRY" : "YCODE_SELFTEST_WTINCLUDE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if ((getenv("YCODE_SELFTEST_WTFAIL") || getenv("YCODE_SELFTEST_WTCANCEL")) && yc_now() - S.step_t > 1.5) {
            /* WTFAIL: its worktree cannot be made (tests/run.sh points the worktrees at a file): the message waits, the
             * agent does not start in the project's folder by itself; "run in the project folder" sends it there.
             * WTCANCEL: a slow one (YCODE_WT_SLOW) stopped: rolled back at once, nothing left */
            static int phase;
            static double at, stopped_at;
            static int64_t th;
            static bool failed_seen, why, ran_before, in_project, fast, term_told;
            bool cancel = getenv("YCODE_SELFTEST_WTCANCEL") != NULL;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (!t) break;
            if (phase == 0) {
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", cancel ? "a worktree to cancel" : "a worktree that fails", 1, 0);
                th = -t->id;   /* the next selected one that is not this */
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* the new thread selected */
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t->id;
                at = yc_now(); phase = 2; break;
            }
            if (!w) break;
            if (phase == 2) {   /* being made */
                if (STILL_WAITING(w->wt_state != YC_WT_PREPARING && w->wt_state != YC_WT_FAILED, at, 10)) break;
                if (cancel) {
                    ui_term_show(true);   /* its terminal asked for while it is made: told why once it will not be */
                    ui_term_panel_focus(w->root);
                    if (yc_now() - at < 1.0) break;
                    shot("wt-making"); ui_cmd(CMD_CANCEL, 0, w->id, NULL, NULL, 0, 0); stopped_at = yc_now();
                }
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* could not be made (or cancelled): why, and the message not answered */
                if (STILL_WAITING(w->wt_state != YC_WT_FAILED, at, cancel ? 5 : 30)) break;
                failed_seen = w->wt_state == YC_WT_FAILED;
                if (cancel) term_told = term_has_exited(w->root, ui_term_active_slot(w->root))
                                        && strstr(term_test_exit_why(w->root, ui_term_active_slot(w->root)), "core-term-no-worktree");
                fast = cancel && yc_now() - stopped_at < 3;
                why = w->wt_error && *w->wt_error;
                for (int i = 0; i < w->nitems; i++) ran_before |= w->items[i].kind == IT_TEXT;
                if (yc_now() - at < 1.0) break;
                shot(cancel ? "wt-cancelled" : "wt-failed");
                if (cancel) phase = 9;
                else { ui_cmd(CMD_WORKTREE, 0, w->id, NULL, NULL, YC_WT_IN_PROJECT, 0); at = yc_now(); phase = 4; }
                break;
            }
            if (phase == 4) {   /* in the project's folder now: answered there (its write allowed) */
                bool answered = false;
                for (int i = 0; i < w->nitems; i++) {
                    answered |= w->items[i].kind == IT_TEXT;
                    if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                        yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                        yc_core_send(m);
                        w->items[i].resolved = 1;
                    }
                }
                if (STILL_WAITING(!answered || ui_thread_busy(w), at, 20)) break;
                in_project = answered && !w->worktree && w->wt_state == YC_WT_NONE;
                phase = 9;
            }
            fprintf(stderr, "selftest: %s failed=%d why=%d ran_before=%d in_project=%d fast=%d term_told=%d\n", cancel ? "wtcancel" : "wtfail",
                    failed_seen, why, ran_before, in_project, fast, term_told);
            if (cancel) ui_term_show(false);
            if (w) ui_cmd(CMD_DELETE_THREAD, 0, w->id, NULL, NULL, 0, 0);
            clear_env(cancel ? "YCODE_SELFTEST_WTCANCEL" : "YCODE_SELFTEST_WTFAIL");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_WTTREE") && yc_now() - S.step_t > 1.5) {
            /* WTTREE: the file tree shown while a slow worktree (YCODE_WT_SLOW) is made: its folder not there yet, so the
             * listing fails and its watch cannot start; once made, the tree lists it by itself (no project switch) */
            static int phase;
            static double at;
            static int64_t th;
            static bool failed_while, listed, has;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (!t) break;
            if (phase == 0) {
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "a worktree whose files show", 1, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t->id;
                at = yc_now(); phase = 2; break;
            }
            if (!w) break;
            if (phase == 2) {   /* being made: the tree shown on its folder */
                if (STILL_WAITING(w->wt_state != YC_WT_PREPARING, at, 10)) break;
                ui_show_files(w->root);
                M.sidebar_view = VIEW_FILES;   /* (the side bar's tree as well as the panel's) */
                if (yc_now() - at < 1.0) break;
                const ui_res *r = ui_res_peek((yc_rkey){ RK_DIR, w->root, 0, "" });
                failed_while = r && r->state == RS_ERROR;
                shot("wt-tree-making");
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* made: listed by itself */
                if (STILL_WAITING(w->wt_state != YC_WT_READY, at, 30)) break;
                if (STILL_WAITING(!ui_files_test_has("README.md"), at, 5)) break;
                listed = ui_files_test_listed();
                has = ui_files_test_has("README.md");
                shot("wt-tree-made");
                phase = 9;
            }
            fprintf(stderr, "selftest: wttree failed_while=%d listed=%d has=%d\n", failed_while, listed, has);
            if (w) ui_cmd(CMD_DELETE_THREAD, 0, w->id, NULL, NULL, 1, 0);
            clear_env("YCODE_SELFTEST_WTTREE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_WTTERM") && yc_now() - S.step_t > 1.5) {
            /* WTTERM: the terminal shown while a slow worktree (YCODE_WT_SLOW) is made. Its folder is named before it is made:
             * a shell forked then found no folder and ended at once, saying nothing (an empty terminal). It waits for the
             * folder now (termhost.c term_wait), then runs in it: `pwd` there prints the worktree */
            static int phase;
            static double at;
            static int64_t th;
            static bool waited, prompt, in_worktree, not_exited;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (!t) break;
            if (phase == 0) {
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "a worktree with a terminal", 1, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t->id;
                at = yc_now(); phase = 2; break;
            }
            if (!w) break;
            int slot = ui_term_active_slot(w->root);
            if (phase == 2) {   /* being made: the terminal asked for, its shell waits */
                if (STILL_WAITING(w->wt_state != YC_WT_PREPARING, at, 10)) break;
                ui_term_show(true);
                ui_term_panel_focus(w->root);
                if (yc_now() - at < 1.5) break;
                waited = w->wt_state == YC_WT_PREPARING && !term_has_exited(w->root, slot) && term_fed(w->root, slot) == 0;
                shot("wt-term-making");
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* made: the shell starts there by itself and draws its prompt */
                if (STILL_WAITING(w->wt_state != YC_WT_READY, at, 30)) break;
                if (STILL_WAITING(term_fed(w->root, slot) == 0 && !term_has_exited(w->root, slot), at, 20)) break;
                prompt = term_fed(w->root, slot) > 0;
                if (yc_now() - at < 1.0) break;   /* (its prompt drawn and quiet) */
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = w->root; m->i3 = slot; m->s1 = yc_strdup("pwd\r"); m->i1 = 4;
                yc_core_send(m);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                char want[64], want_win[64];   /* (worktree.c: <parent>/t<thread>; PowerShell's pwd writes it with \) */
                yc_snprintf(want, sizeof want, "/t%lld", (long long)w->id);
                yc_snprintf(want_win, sizeof want_win, "\\t%lld", (long long)w->id);
                const char *tail = term_test_tail(w->root, slot);
                bool there = strstr(tail, want) || strstr(tail, want_win);
                if (STILL_WAITING(!there, at, 10)) break;
                in_worktree = there;
                not_exited = !term_has_exited(w->root, slot);
                shot("wt-term-made");
                phase = 9;
            }
            fprintf(stderr, "selftest: wtterm waited=%d prompt=%d in_worktree=%d not_exited=%d\n", waited, prompt, in_worktree, not_exited);
            if (!in_worktree && w) term_test_dump(w->root, ui_term_active_slot(w->root), "wtterm");
            ui_term_show(false);
            if (w) ui_cmd(CMD_DELETE_THREAD, 0, w->id, NULL, NULL, 1, 0);
            clear_env("YCODE_SELFTEST_WTTERM");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_GITRETRY") && yc_now() - S.step_t > 1.5) {   /* A5: git killed twice (tests/fake_git.sh): an error, then the list by itself */
            static int phase, failed_first, retrying, recovered;
            static double at;
            static int64_t root;
            if (!t) break;
            if (phase == 0) {
                root = t->root;
                FILE *f = fopen(getenv("YCODE_FAKE_GIT_FAILS"), "w");   /* the next two `git status` die */
                if (f) { fputs("2\n", f); fclose(f); }
                char *path = yc_printf("%s/retry-change.txt", getenv("YCODE_SELFTEST"));
                f = fopen(path, "w");
                if (f) { fputs("a change\n", f); fclose(f); }
                free(path);
                M.sidebar_view = VIEW_GIT; M.sidebar_shown = true;
                ui_load_root_changes(root);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* the first try fails: said, and tried again */
                if (STILL_WAITING(!M.diff_error, at, 8)) break;
                failed_first = M.diff_error != NULL;
                const ui_res *r = ui_res_peek((yc_rkey){ RK_CHANGES, root, 0, NULL });
                retrying = r && r->retrying;
                at = yc_now(); phase = 2; break;
            }
            if (STILL_WAITING((M.diff_error || M.ndiff < 1), at, 15)) break;   /* 1 s, then 2 s: the third try works */
            recovered = !M.diff_error && M.ndiff >= 1;
            fprintf(stderr, "selftest: gitretry failed_first=%d retrying=%d recovered=%d\n", failed_first, retrying, recovered);
            clear_env("YCODE_SELFTEST_GITRETRY");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if ((getenv("YCODE_SELFTEST_WTDELETE") || getenv("YCODE_SELFTEST_WTRESTORE")) && yc_now() - S.step_t > 1.5) {
            /* WTDELETE: a worktree thread after a turn (its checkpoints), a file left uncommitted, deleted with its worktree:
             * tests/run.sh then looks at the repository (snapshot there, folder, branch and checkpoint refs gone).
             * WTRESTORE: the same thread's folder deleted by hand: the next message finds it gone, "make it again" brings it
             * back with the turn's file, then the message goes */
            static int phase;
            static double at;
            static int64_t th;
            static char dir[1024], branch[128];
            static bool missing, back, file_back, answered, gone;
            bool restore = getenv("YCODE_SELFTEST_WTRESTORE") != NULL;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (!t && phase < 2) break;   /* later the thread deleted may leave none selected */
            if (phase == 0) {
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", restore ? "a worktree to lose" : "a worktree to delete", 1, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t->id;
                at = yc_now(); phase = 2; break;
            }
            if (!w) { if (phase >= 6) goto wtdel_report; break; }
            allow_all(w);
            if (phase == 2) {   /* made, and its turn done */
                if (STILL_WAITING(!(w->wt_state == YC_WT_READY && has_text(w) && !ui_thread_busy(w)), at, 30)) break;
                yc_snprintf(dir, sizeof dir, "%s", w->worktree ? w->worktree : "");
                yc_snprintf(branch, sizeof branch, "%s", w->branch ? w->branch : "");
                if (restore) {   /* gone by hand */
#ifndef _WIN32
                    char *cmd = yc_printf("rm -rf '%s'", dir);
                    if (system(cmd) != 0) fprintf(stderr, "selftest: could not remove %s\n", dir);
                    free(cmd);
#else   /* (no rm there; run.sh skips this there: a folder a running agent is in cannot go) */
                    if (!test_rm_tree(dir, 0)) fprintf(stderr, "selftest: could not remove %s\n", dir);
#endif
                    ui_cmd(CMD_PROMPT, 0, w->id, "after the folder went", NULL, 0, 0);
                    at = yc_now(); phase = 3; break;
                }
                char *path = yc_printf("%s/left-uncommitted.txt", dir);
                FILE *f = fopen(path, "w");
                if (f) { fputs("work in progress\n", f); fclose(f); }
                free(path);
                ui_delete_thread(w);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 3) {   /* found gone: the banner, the message waiting */
                if (STILL_WAITING(w->wt_state != YC_WT_MISSING, at, 15)) break;
                missing = true;
                if (yc_now() - at < 1.0) break;
                shot("wt-missing");
                ui_cmd(CMD_WORKTREE, 0, w->id, NULL, NULL, YC_WT_RECREATE, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* made again: the turn's file back, then the message answered */
                int texts = 0;
                for (int i = 0; i < w->nitems; i++) texts += w->items[i].kind == IT_TEXT;
                if (STILL_WAITING(!(w->wt_state == YC_WT_READY && texts >= 2 && !ui_thread_busy(w)), at, 30)) break;
                back = w->wt_state == YC_WT_READY;
                char *path = yc_printf("%s/mock-output.txt", dir);
                file_back = yc_fs_exists(path);
                free(path);
                answered = texts >= 2;
                phase = 9;
                goto wtdel_report;
            }
            if (phase == 5) {   /* the dialog: with the worktree */
                if (STILL_WAITING(!ui_delete_test_open(), at, 5)) break;
                ui_delete_test_answer(true);
                at = yc_now(); phase = 6; break;
            }
            break;
          wtdel_report:
            if (!restore && phase == 6) {   /* the thread went; its folder goes in a few steps */
                if (STILL_WAITING(yc_fs_exists(dir), at, 20)) break;
                gone = !yc_fs_exists(dir);
            }
            if (restore) fprintf(stderr, "selftest: wtrestore missing=%d back=%d file_back=%d answered=%d\n", missing, back, file_back, answered);
            else fprintf(stderr, "selftest: wtdelete gone=%d thread=%lld branch=%s\n", gone, (long long)th, branch);
            if (restore && w) ui_cmd(CMD_DELETE_THREAD, 0, w->id, NULL, NULL, 1, 0);
            clear_env(restore ? "YCODE_SELFTEST_WTRESTORE" : "YCODE_SELFTEST_WTDELETE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_GITCANCEL") && yc_now() - S.step_t > 1.5) {   /* C5: a push hanging (fake git) cancelled: answered at once */
            static int phase;
            static double at;
            if (!t) break;
            if (phase == 0) { M.git_busy = M.git_net = true; ui_cmd(CMD_GIT_PUSH, 0, t->root, NULL, NULL, 0, 0); at = yc_now(); phase = 1; break; }
            if (phase == 1) { if (yc_now() - at < 1.0) break; ui_cmd(CMD_GIT_CANCEL, 0, t->root, NULL, NULL, 0, 0); at = yc_now(); phase = 2; break; }
            if (STILL_WAITING(M.git_busy, at, 5)) break;
            fprintf(stderr, "selftest: gitcancel done=%d fast=%d\n", !M.git_busy, yc_now() - at < 3);
            clear_env("YCODE_SELFTEST_GITCANCEL");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_QUITPUSH") && yc_now() - S.step_t > 1.5) {   /* C4: quitting while a push hangs (fake git): out in 2 s */
            static int phase;
            static double at;
            if (!t) break;
            if (phase == 0) { ui_cmd(CMD_GIT_PUSH, 0, t->root, NULL, NULL, 0, 0); at = yc_now(); phase = 1; break; }
            if (yc_now() - at < 1.0) break;   /* the push running */
            fprintf(stderr, "selftest: quitpush asked\n");
            clear_env("YCODE_SELFTEST_QUITPUSH");
            next(100);
            finish(0);
            break;
        }
        if (getenv("YCODE_SELFTEST_STOPEARLY") && yc_now() - S.step_t > 1.5) {   /* G1: stopped while its checkpoint is made: the agent never starts */
            static int phase, n0;
            static double at;
            if (!t) break;
            if (phase == 0) {   /* sent and stopped in one frame: the core has the stop before the checkpoint is done */
                if (ui_thread_busy(t)) break;
                n0 = t->nitems;
                ui_cmd(CMD_PROMPT, 0, t->id, "stopped before it starts", NULL, 0, 0);
                ui_cmd(CMD_CANCEL, 0, t->id, NULL, NULL, 0, 0);
                at = yc_now(); phase = 1; break;
            }
            if (yc_now() - at < 4) break;   /* the mock answers within a second: long enough for one that started anyway */
            int answered = 0, users = 0;
            for (int i = n0; i < t->nitems; i++) {   /* anything of the agent's: thinking, a plan, a tool, a request, an answer */
                int k = t->items[i].kind;
                answered += k == IT_TEXT || k == IT_THOUGHT || k == IT_TOOL || k == IT_PLAN || k == IT_PERMISSION;
                users += k == IT_USER;
            }
            fprintf(stderr, "selftest: stopearly sent=%d answered=%d status=%d\n", users, answered, t->status);
            clear_env("YCODE_SELFTEST_STOPEARLY");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_LATESTOP") && yc_now() - S.step_t > 1.5) {
            /* G2: a stop with no turn running does not stop the next one. A mock-codex thread of its own (deleted after:
             * the scenarios after this one go on with the newest thread), a first turn so its session is up and idle */
            static int phase, n0, answered;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (!t && phase < 2) break;
            if (phase == 0) {
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-codex", "a first one", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) { if (STILL_WAITING((!t || t->id == -th), at, 10)) break; th = t->id; at = yc_now(); phase = 2; break; }
            if (!w) break;
            if (phase == 2) { if (STILL_WAITING((ui_thread_busy(w) || w->turns < 1), at, 20)) break; ui_cmd(CMD_CANCEL, 0, w->id, NULL, NULL, 0, 0); at = yc_now(); phase = 3; break; }
            if (phase == 3) {   /* the stop came with nothing running; now a message long enough to be interrupted */
                if (yc_now() - at < 0.5) break;
                n0 = w->nitems;
                ui_cmd(CMD_PROMPT, 0, w->id, "steady, after a late stop", NULL, 0, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) { if (STILL_WAITING(!ui_thread_busy(w), at, 10)) break; at = yc_now(); phase = 5; break; }
            if (STILL_WAITING(ui_thread_busy(w), at, 20)) break;
            for (int i = n0; i < w->nitems; i++) answered += w->items[i].kind == IT_TEXT;
            fprintf(stderr, "selftest: latestop agent=%s answered=%d\n", w->agent ? w->agent : "-", answered > 0);
            ui_cmd(CMD_DELETE_THREAD, 0, w->id, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_LATESTOP");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PARKFULL") && yc_now() - S.step_t > 1.5) {   /* A3: the park area full of unsaved documents loses none */
            static int phase, i, kept, tag;   /* tag: names of this run's own (a backup left by another run must not pass it) */
            static double at;
            char name[48], want[48];
            if (!t) break;
            yc_snprintf(name, sizeof name, "park%d-%d.txt", i, tag);
            if (phase == 0) {   /* four files, a park area of two: each one opened pushes an unsaved one out */
                tag = (int)((long long)(yc_now() * 1000) % 1000000);
                for (int k = 0; k < 4; k++) {
                    char *path = yc_printf("%s/park%d-%d.txt", getenv("YCODE_SELFTEST"), k, tag);
                    FILE *f = fopen(path, "wb");   /* (binary: Windows' text mode would write CRLF) */
                    if (f) { fprintf(f, "park %d\n", k); fclose(f); }
                    free(path);
                }
                ui_editor_test_park_max(2);
                i = 0; phase = 1; break;
            }
            if (phase == 1 || phase == 3) {
                yc_snprintf(name, sizeof name, "park%d-%d.txt", i, tag);
                ui_tab_open_file(t->root, name, false);
                at = yc_now(); phase++; break;
            }
            if (phase == 2) {   /* opened: typed into, not saved */
                yc_snprintf(want, sizeof want, "park %d\n", i);
                if (yc_now() - at > 19 && !ui_editor_contains(want)) {
                    char first[64];
                    ui_editor_first_line(first, sizeof first);
                    ui_tab *at_tab = ui_tab_active();
                    fprintf(stderr, "selftest: parkfull open i=%d first=[%s] tab=%s\n", i, first, at_tab && at_tab->path ? at_tab->path : "-");
                }
                if (STILL_WAITING(!ui_editor_contains(want), at, 20)) break;   /* (under the suite's load a file comes back slowly) */
                ui_editor_test_insert(0, " edited");
                if (++i < 4) { phase = 1; break; }
                i = 0; phase = 3; break;
            }
            if (phase == 4) {   /* each one opened again: its edit there (parked, or restored from its backup) */
                yc_snprintf(want, sizeof want, "park %d edited", i);
                if (yc_now() - at > 19) { char first[64]; ui_editor_first_line(first, sizeof first); fprintf(stderr, "selftest: parkfull missing i=%d first=[%s] dirty=%d\n", i, first, ui_editor_dirty(t->root, name)); }
                if (STILL_WAITING(!ui_editor_contains(want), at, 20)) break;
                kept += ui_editor_contains(want);
                if (++i < 4) { phase = 3; break; }
            }
            fprintf(stderr, "selftest: parkfull kept=%d of 4 pushed_out=%d\n", kept, ui_editor_test_park_max(32) > 0);
            clear_env("YCODE_SELFTEST_PARKFULL");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_FOLDMOTION") && yc_now() - S.step_t > 1.5) {   /* folding moves (160 ms), then the block is folded */
            static int phase, rows0, rows_mid, rows1;
            static bool moving;
            static double at;
            if (phase == 0) { ui_editor_test_caret(1, 0); phase = 1; break; }
            if (phase == 1) { rows0 = ui_editor_rows(); ui_editor_test_fold_moving(true); at = yc_now(); phase = 2; break; }
            if (phase == 2) { if (yc_now() - at < 0.06) break; moving = ui_editor_test_fold_motion(); rows_mid = ui_editor_rows(); shot("fold-moving"); phase = 3; break; }
            if (phase == 3) { if (STILL_WAITING(ui_editor_test_fold_motion(), at, 3)) break; rows1 = ui_editor_rows(); phase = 4; break; }
            fprintf(stderr, "selftest: foldmotion moving=%d mid_unfolded=%d folded=%d\n", moving, rows_mid == rows0, rows1 < rows0);
            clear_env("YCODE_SELFTEST_FOLDMOTION");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TABSWITCH") && yc_now() - S.step_t > 1.5) {   /* back to a tab: drawn on its first frame, where it was */
            static int phase;
            static char first_line[256];
            static bool drew;
            ui_tab *a = ui_tab_active();
            if (phase == 0) { ui_editor_test_scroll(100); phase = 1; S.step_t = yc_now() - 1.0; break; }
            if (phase == 1) { ui_editor_test_drew(ui, "src/long.c", first_line, sizeof first_line); ui_tab_open_file(a ? a->root : model_current_root(), "README.md", false); phase = 2; S.step_t = yc_now() - 0.7; break; }
            if (phase == 2) {
                for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "src/long.c")) ui_tab_activate(i);
                phase = 3;
                break;
            }
            if (phase == 3) { phase = 4; break; }   /* the frame that shows it */
            char now[256];
            drew = ui_editor_test_drew(ui, "src/long.c", now, sizeof now);
            fprintf(stderr, "selftest: tabswitch drew=%d kept=%d\n", drew, first_line[0] && !strcmp(first_line, now));
            clear_env("YCODE_SELFTEST_TABSWITCH");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SWITCHTREE") && yc_now() - S.step_t > 1.5) {   /* another thread of the project: the tree stays as it was */
            static int phase, before, nthreads;
            static int64_t first;
            ui_thread *cur = model_thread(M.selected);
            if (phase == 0) {
                if (!cur) break;
                first = cur->id;
                M.sidebar_view = VIEW_FILES; M.sidebar_shown = true;
                phase = 1; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 1) { ui_files_expand(cur->root, "src"); phase = 2; S.step_t = yc_now() - 0.5; break; }
            if (phase == 2) { before = ui_files_test_open(); nthreads = M.nthreads; ui_create_thread(cur->project, false); phase = 3; break; }
            if (phase == 3) {
                if (STILL_WAITING(M.nthreads <= nthreads, S.step_t, 8)) break;
                int64_t other = 0;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->id != first && M.threads[i]->project == cur->project) other = M.threads[i]->id;
                if (other) { ui_select_thread(other); ui_tab_open_thread(other); }
                phase = 4; S.step_t = yc_now() - 0.5; break;
            }
            ui_thread *now = model_thread(M.selected);
            fprintf(stderr, "selftest: switchtree switched=%d open_before=%d open_after=%d\n", now && now->id != first, before, ui_files_test_open());
            if (first) { ui_select_thread(first); ui_tab_open_thread(first); }
            clear_env("YCODE_SELFTEST_SWITCHTREE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PEER") && yc_now() - S.step_t > 1.5) {   /* a second window on the same core: it only watches what reaches it */
            static double until;
            static unsigned long marks0, git0, toast0;
            if (!until) {
                until = yc_now() + (getenv("YCODE_SELFTEST_PEER_SECONDS") ? atof(getenv("YCODE_SELFTEST_PEER_SECONDS")) : 30);
                marks0 = model_seen(EV_MARKS); git0 = model_seen(EV_GIT_DONE); toast0 = model_seen(EV_TOAST);
                FILE *f = getenv("YCODE_SELFTEST_PEER_READY") ? fopen(getenv("YCODE_SELFTEST_PEER_READY"), "w") : NULL;
                if (f) fclose(f);   /* connected and greeted: the other window may start */
            }
            if (yc_now() < until) { cui_request_wakeup(ui, 0.2f); break; }
            fprintf(stderr, "selftest: peer marks=%lu git_done=%lu toasts=%lu link=%d\n", model_seen(EV_MARKS) - marks0, model_seen(EV_GIT_DONE) - git0,
                    model_seen(EV_TOAST) - toast0, yc_link_state());
            clear_env("YCODE_SELFTEST_PEER");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_BGSTART") && yc_now() - S.step_t > 1.5) {   /* a turn started, then the window goes while it runs */
            static int phase;
            static double at;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "steady background work", 0, 0);   /* mock_claude: 2.5 s */
                at = yc_now(); phase = 1; break;
            }
            bool running = false;
            for (int i = 0; i < M.nthreads; i++) running |= M.threads[i]->title && strstr(M.threads[i]->title, "steady background") && ui_thread_busy(M.threads[i]);
            if (STILL_WAITING(!running, at, 10)) break;
            fprintf(stderr, "selftest: bgstart running=%d link=%d\n", running, yc_link_state());
            clear_env("YCODE_SELFTEST_BGSTART");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_BGCHECK") && yc_now() - S.step_t > 1.5) {   /* the next window: the turn went on without one */
            static double at;
            if (!at) at = yc_now();
            ui_thread *w = NULL;
            for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->title && strstr(M.threads[i]->title, "steady background")) w = M.threads[i];
            bool done = w && w->turns >= 1 && !ui_thread_busy(w);
            if (STILL_WAITING(!done, at, 10)) break;
            fprintf(stderr, "selftest: bgcheck done=%d told=%d\n", done, ui_pref(PREF_BG_TOLD));
            if (w) ui_cmd(CMD_DELETE_THREAD, 0, w->id, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_BGCHECK");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_QUITALL") && yc_now() - S.step_t > 1.5) {   /* "Quit completely": the core ends with the window */
            fprintf(stderr, "selftest: quitall link=%d\n", yc_link_state());
            ui_quit_all();
            clear_env("YCODE_SELFTEST_QUITALL");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_REPORTCARD") && yc_now() - S.step_t > 1.5) {
            /* J60a: mock Claude starts three children on mock ACP ("report cards"); their reports come while its turn runs, so
             * one message with three cards: one body rich markdown, each card with the model and thinking in effect, its time.
             * Drawn as cards (shot report-card), and in a child its task as a card from the parent (shot task-card) */
            static int phase, cards, merged, md, head, task, drawn, tdrawn, ci_turn, ci_kids, ci_facts, ci_own;
            static int64_t p, home, kid;
            static double at;
            if (phase == 0) {
                if (!t) { phase = 99; break; }
                home = t->id;
                M.select_next_new = plain_project(t);
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = plain_project(t);
                m->s1 = yc_strdup("mock-claude");
                m->s2 = getenv("YCODE_TEST_CARDS") ? yc_printf("report cards %s", getenv("YCODE_TEST_CARDS")) : yc_strdup("report cards");   /* (by hand: more) */
                yc_core_send(m);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                ui_thread *n = model_thread(M.selected);
                if (STILL_WAITING(!n || n->id == home, at, 10)) break;
                p = n ? n->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the reports' message, and the parent's turn on it, done */
                ui_thread *x = model_thread(p);
                const ui_item *rep = NULL;
                for (int i = 0; x && i < x->nitems; i++)
                    if (x->items[i].kind == IT_USER && x->items[i].loaded && x->items[i].text.p && ui_msgcard_is(&x->items[i])) rep = &x->items[i];
                if (STILL_WAITING(!(rep && x->turn_count >= 2 && !ui_thread_busy(x)), at, 40)) break;
                if (rep) {
                    yc_card_view cv[YC_CARDS_MAX];
                    int n = yc_cards_read(rep->input, strlen(rep->input), rep->text.len, cv, YC_CARDS_MAX);
                    cards = n;
                    merged = n == 3 && rep->title && !strcmp(rep->title, "report");
                    for (int k = 0; k < n; k++) {
                        if (cv[k].body_len && !strncmp(rep->text.p + cv[k].body_at, "## Export done", 14)) md = cv[k].secs > 0;
                        head += !strcmp(cv[k].kind, "report") && cv[k].model[0] && cv[k].effort[0] && cv[k].ended > 0 && !strcmp(cv[k].end, "done");
                        if (!kid) kid = cv[k].thread;
                    }
                    head = head == n;
                    /* J54 (CHAININFO): each card's turn as its child spent it; the parent's "handed out" the children's sum (the
                     * core's); the agent told the facts; the parent's own turns counted */
                    int64_t sum = 0;
                    ci_turn = n > 0;
                    for (int k = 0; k < n; k++) {
                        const ui_thread *c = model_thread(cv[k].thread);
                        if (!c || cv[k].turn_tokens <= 0 || cv[k].turn_tokens != c->spent_tokens) ci_turn = 0;
                    }
                    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->driven == p) sum += M.threads[i]->spent_tokens;
                    ci_kids = x && sum > 0 && x->kids_tokens == sum;
                    ci_facts = strstr(rep->text.p, "this thread spent 150 tokens") != NULL;
                    ci_own = x && x->spent_tokens > 0;
                    if (!ci_turn || !ci_kids) fprintf(stderr, "selftest: chaininfo sum=%lld kids=%lld\n", (long long)sum, x ? (long long)x->kids_tokens : -1LL);
                }
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* drawn: the last message's cards on screen (a moment after: the view settled) */
                if (STILL_WAITING(ui_msgcard_test_drawn(false) < 3, at, 10)) break;
                if (getenv("YCODE_TEST_CARDS_SHOTS")) {   /* (by hand: what the frames after show) */
                    static int k;
                    static double first;
                    if (!k) first = yc_now();
                    if (S.shot_pending) break;
                    if (k < 3 && yc_now() - first >= k * 0.7) { char nm[32]; yc_snprintf(nm, sizeof nm, "report-card-%d", k++); shot(nm); break; }
                    if (k < 3) break;
                }
                drawn = ui_msgcard_test_drawn(false) == (getenv("YCODE_TEST_CARDS") ? atoi(getenv("YCODE_TEST_CARDS")) : 3);
                shot("report-card");
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* a child: its task from the parent, as a card */
                if (S.shot_pending) break;
                if (kid) ui_select_thread(kid);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                ui_thread *c = model_thread(kid);
                const ui_item *first = NULL;
                for (int i = 0; c && i < c->nitems && !first; i++) if (c->items[i].kind == IT_USER && c->items[i].loaded) first = &c->items[i];
                if (STILL_WAITING(!first, at, 10)) break;
                yc_card_view cv;
                task = first && yc_cards_read(first->input, first->input ? strlen(first->input) : 0, first->text.len, &cv, 1) == 1 &&
                       !strcmp(cv.kind, "task") && cv.thread == p;
                if (yc_now() - at < 0.5) break;   /* (drawn a frame or two) */
                tdrawn = ui_msgcard_test_drawn(false) >= 1;
                shot("task-card");
                phase = 6; break;
            }
            if (phase == 6) { if (S.shot_pending) break; phase = 99; break; }
            fprintf(stderr, "selftest: reportcard cards=%d merged=%d md=%d head=%d task=%d drawn=%d tdrawn=%d\n", cards, merged, md, head, task, drawn, tdrawn);
            fprintf(stderr, "selftest: chaininfo turn=%d kids=%d facts=%d own=%d\n", ci_turn, ci_kids, ci_facts, ci_own);
            clear_env("YCODE_SELFTEST_REPORTCARD");
            if (home) ui_select_thread(home);
            S.step_t = yc_now() - 1.6;
            break;
        }
        if ((getenv("YCODE_SELFTEST_AUTOMODE") || getenv("YCODE_SELFTEST_RUNCAP")) && yc_now() - S.step_t > 1.5) {
            /* batch 12 J51 (YCODE_BOT_TICK=1, YCODE_UNATTENDED_SECS=3). AUTOMODE: a bot on mock Claude, auto mode on, its
             * automation starts a child that asks to write: allowed by ycode, said on its card; "mock-output" put on its "still
             * ask" list, the next run's child asks again: not allowed, refused in its time (J52). RUNCAP: its agent sends
             * another child for each report; the run's turns capped at 3: it stops (a note), no child after */
            bool cap = getenv("YCODE_SELFTEST_RUNCAP") != NULL;
            static int phase, approved, asked, refused, capped, kids_then, kids_after;
            static int64_t bid, first_kid, run_thread, home;
            static double at;
            const char *bname = cap ? "Capped" : "Auto";
            const ui_bot *bot = NULL;
            for (int i = 0; i < M.nbots; i++) if (M.bots[i].name && !strcmp(M.bots[i].name, bname)) bot = &M.bots[i];
            if (phase == 0) {
                if (!home && t) home = t->id;
                ui_bot_test_create(bname, "mock-claude", "You run unattended.");
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* it may send work out on its own (its role's switch) */
                if (STILL_WAITING(!bot || bot->project <= 0 || !bot->role, at, 20)) break;
                if (bot && bot->role && !ui_role_test_dispatch(bot->role) && yc_now() - at < 10) break;
                at = yc_now(); phase = 15; break;
            }
            if (phase == 15) {
                if (yc_now() - at < 1.0) break;   /* (its role saved first: the limits after it) */
                bid = bot->id;
                yc_msg *l = yc_msg_new(CMD_BOT_LIMITS);
                l->ver = (uint64_t)bid;
                l->s1 = yc_strdup(cap ? "{\"auto\":true,\"turns\":3,\"tokens_k\":1000}" : "{\"auto\":true,\"tokens_k\":1000}");
                yc_core_send(l);
                yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                m->s1 = yc_printf("{\"bot\":%lld,\"name\":\"a1\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":2,\"grace\":60,\"prompt\":\"%s\"}",
                                  (long long)bid, cap ? "keep dispatching" : "start slow child");
                yc_core_send(m);
                at = yc_now(); phase = 2; break;
            }
            /* the threads of its runs: the bot's project's; their children, driven by them */
            ui_thread *kid = NULL, *runner = NULL;
            int kids = 0;
            for (int i = 0; bot && i < M.nthreads; i++) {
                ui_thread *x = M.threads[i];
                ui_thread *d = x->driven ? model_thread(x->driven) : NULL;
                if (d && d->project == bot->project) { kids++; if (!kid || (phase >= 4 && x->id != first_kid)) kid = x; runner = d; }
            }
            if (cap) {
                if (phase == 2) {   /* the run's thread: its cap's note */
                    if (runner && M.selected != runner->id) ui_select_thread(runner->id);
                    bool note = false;
                    for (int i = 0; runner && i < runner->nitems; i++)
                        if (runner->items[i].kind == IT_INFO && runner->items[i].loaded && runner->items[i].text.p && strstr(runner->items[i].text.p, "core-run-capped-turns")) note = true;
                    if (STILL_WAITING(!note, at, 60)) break;
                    capped = note;
                    run_thread = runner ? runner->id : 0;
                    kids_then = kids;
                    at = yc_now(); phase = 3; break;
                }
                if (phase == 3) {   /* a while after: no child more */
                    if (yc_now() - at < 5) break;
                    kids_after = kids;
                    phase = 99; break;
                }
                fprintf(stderr, "selftest: runcap capped=%d children=%d stopped=%d\n", capped, kids_then, kids_after == kids_then && kids_then > 0 && kids_then <= 4);
                { ui_thread *r = model_thread(run_thread); fprintf(stderr, "selftest: runcap turns=%d\n", r ? r->turn_count : -1); }
                clear_env("YCODE_SELFTEST_RUNCAP");
                (void)run_thread;
                if (home) ui_select_thread(home);
                if (bot) { yc_msg *d = yc_msg_new(CMD_BOT_DELETE); d->ver = (uint64_t)bot->id; yc_core_send(d); }   /* (its automation: no core kept resident) */
                phase = 0;   /* (AUTOMODE next, if asked: from its start) */
                S.step_t = yc_now() - 1.6;
                break;
            }
            if (phase == 2 || phase == 4) {   /* a child asks to write: allowed by auto mode (2), or not (4: on the list) and refused in time */
                if (kid && M.selected != kid->id) ui_select_thread(kid->id);
                bool auto_ok = false, refused_note = false, resolved = false;
                for (int i = 0; kid && i < kid->nitems; i++) {
                    const ui_item *it = &kid->items[i];
                    if (!it->loaded) continue;
                    if (it->kind == IT_PERMISSION && it->resolved) { resolved = true; if (it->output && strstr(it->output, "core-auto-approved")) auto_ok = true; }
                    if (it->kind == IT_INFO && it->text.p && strstr(it->text.p, "core-unattended-refused")) refused_note = true;
                }
                if (phase == 2) {
                    if (STILL_WAITING(!auto_ok, at, 40)) break;
                    if (!auto_ok)   /* (where it stood) */
                        for (int i = 0; i < M.nthreads; i++) {
                            ui_thread *x = M.threads[i];
                            ui_thread *d = x->driven ? model_thread(x->driven) : NULL;
                            if (!d) continue;
                            fprintf(stderr, "selftest: automode kid=%lld driver=%lld dproj=%lld bproj=%lld items=%d\n", (long long)x->id, (long long)d->id,
                                    (long long)d->project, bot ? (long long)bot->project : -1LL, x->nitems);
                            for (int k = 0; x == kid && k < x->nitems; k++)
                                if (x->items[k].kind == IT_PERMISSION) fprintf(stderr, "selftest: automode perm loaded=%d resolved=%d output=%s\n", x->items[k].loaded, x->items[k].resolved, x->items[k].output ? x->items[k].output : "-");
                        }
                    approved = auto_ok;
                    first_kid = kid ? kid->id : 0;
                    shot("auto-approved");
                    yc_msg *l = yc_msg_new(CMD_BOT_LIMITS);
                    l->ver = (uint64_t)bid;
                    l->s1 = yc_strdup("{\"auto\":true,\"still_ask\":[\"mock-output\"],\"tokens_k\":1000}");
                    yc_core_send(l);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->s1 = yc_printf("{\"bot\":%lld,\"name\":\"a2\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":2,\"grace\":60,\"prompt\":\"start slow child\"}", (long long)bid);
                    yc_core_send(m);
                    at = yc_now(); phase = 3; break;
                }
                if (STILL_WAITING(!(kid && kid->id != first_kid && resolved && refused_note), at, 40)) break;
                asked = kid && kid->id != first_kid && !auto_ok;
                refused = refused_note;
                if (bot && bot->role) { ui_role_open(bot->role); ui_role_test_bottom(); }   /* its dialog: the section for when nobody is there */
                at = yc_now(); phase = 5; break;
            }
            if (phase == 3) { if (S.shot_pending) break; at = yc_now(); phase = 4; break; }
            if (phase == 5) { if (yc_now() - at < 0.6) break; ui_role_test_bottom(); at = yc_now(); phase = 51; break; }   /* (laid out: then to its end) */
            if (phase == 51) { if (yc_now() - at < 0.6) break; shot("bot-unattended"); phase = 6; break; }
            if (phase == 6) { if (S.shot_pending) break; ui_role_test_auto_ask(true); at = yc_now(); phase = 7; break; }
            if (phase == 7) { if (yc_now() - at < 0.5) break; shot("auto-confirm"); phase = 8; break; }
            if (phase == 8) { if (S.shot_pending) break; ui_role_test_close(); phase = 99; break; }
            fprintf(stderr, "selftest: automode approved=%d asked=%d refused=%d\n", approved, asked, refused);
            clear_env("YCODE_SELFTEST_AUTOMODE");
            if (home) ui_select_thread(home);
            if (bot) { yc_msg *d = yc_msg_new(CMD_BOT_DELETE); d->ver = (uint64_t)bot->id; yc_core_send(d); }   /* (as RUNCAP's) */
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_DRIVENTALK") && yc_now() - S.step_t > 1.5) {
            /* batch 12 J53: a child mock Claude drives waits for a permission; the person says something to it (queued there);
             * allowed, it ends its turn: its driver's next message has "the person said" with its report. Taken over, then given
             * back: driven again, its driver told ("given back") (shots driven-talk, taken-over) */
            static int phase, heard, passed, taken, back, restored;
            static int64_t p, kid, home;
            static double at;
            ui_thread *c = kid ? model_thread(kid) : NULL, *d = p ? model_thread(p) : NULL;
            if (phase == 0) {
                if (!t) { phase = 99; break; }
                home = t->id;
                M.select_next_new = plain_project(t);
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = plain_project(t);
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_strdup("start slow child");
                yc_core_send(m);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                ui_thread *n = model_thread(M.selected);
                if (STILL_WAITING(!n || n->id == home, at, 10)) break;
                p = n ? n->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the child waits for a permission: the person talks to it */
                ui_thread *k = NULL;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->driven == p && p) k = M.threads[i];
                if (STILL_WAITING(!(k && k->pending > 0 && d && !ui_thread_busy(d)), at, 30)) break;
                kid = k ? k->id : 0;
                ui_select_thread(kid);
                ui_cmd(CMD_PROMPT, 0, kid, "quick, from the person: mind the tests", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* heard (queued); its composer there under "it hears you too" */
                bool there = false;
                for (int i = 0; c && i < c->nqueue; i++) if (c->queue[i].text && strstr(c->queue[i].text, "mind the tests")) there = true;
                for (int i = 0; c && i < c->nitems; i++) if (c->items[i].kind == IT_USER && c->items[i].text.p && strstr(c->items[i].text.p, "mind the tests")) there = true;
                if (STILL_WAITING(!there, at, 10)) break;
                heard = there;
                shot("driven-talk");
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* its permission allowed: its turn ends, its report goes with what the person said */
                if (S.shot_pending) break;
                for (int i = 0; c && i < c->nitems; i++)
                    if (c->items[i].kind == IT_PERMISSION && c->items[i].loaded && !c->items[i].resolved) ui_cmd(CMD_PERMISSION, 0, kid, "allow", NULL, 0, c->items[i].seq);
                ui_select_thread(p);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                bool said = false, rep = false;
                for (int i = 0; d && i < d->nitems; i++) {
                    const ui_item *it = &d->items[i];
                    yc_card_view cv[YC_CARDS_MAX];
                    int n = it->kind == IT_USER && it->loaded && it->input ? yc_cards_read(it->input, strlen(it->input), it->text.len, cv, YC_CARDS_MAX) : 0;
                    for (int k = 0; k < n; k++) {
                        if (!strcmp(cv[k].kind, "said") && cv[k].body_len && strstr(it->text.p + cv[k].body_at, "mind the tests")) said = true;
                        if (said && !strcmp(cv[k].kind, "report") && cv[k].thread == kid) rep = true;
                    }
                }
                if (STILL_WAITING(!(said && rep), at, 30)) break;
                passed = said && rep;
                ui_cmd(CMD_TAKEOVER, 0, kid, NULL, NULL, 0, 0);
                ui_select_thread(kid);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {   /* taken: "give it back" there */
                if (STILL_WAITING(!(c && !c->driven && c->taken_from == p), at, 15)) break;
                taken = c && c->taken_from == p;
                shot("taken-over");
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) { if (S.shot_pending) break; ui_cmd(CMD_HANDBACK, 0, kid, NULL, NULL, 0, 0); at = yc_now(); phase = 8; break; }
            if (phase == 8) {   /* driven again; its driver told */
                bool card = false;
                for (int i = 0; d && i < d->nitems; i++) {
                    const ui_item *it = &d->items[i];
                    yc_card_view cv;
                    if (it->kind == IT_USER && it->loaded && it->input && yc_cards_read(it->input, strlen(it->input), it->text.len, &cv, 1) == 1 &&
                        !strcmp(cv.kind, "back") && cv.thread == kid) card = true;
                }
                if (STILL_WAITING(!(card && c && c->driven == p && !c->taken_from), at, 20)) break;
                back = card;
                restored = c && c->driven == p;
                phase = 99; break;
            }
            fprintf(stderr, "selftest: driventalk heard=%d passed=%d taken=%d back=%d restored=%d\n", heard, passed, taken, back, restored);
            clear_env("YCODE_SELFTEST_DRIVENTALK");
            if (home) ui_select_thread(home);
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TELLDRIVER") && yc_now() - S.step_t > 1.5) {
            /* batch 12 J57, J58 (YCODE_REPORT_THROTTLE_SECS small): a mock Claude starts a child in a worktree; the child tells
             * it how it goes, then asks and waits. The driver's wait on it is refused (a ring), another child starts while it
             * asks (its place freed: agents.startedAtOnce 2 and nothing made to wait), a plain message is queued, a wrong
             * reply_to refused, then the answer. The child's report has its progress first, and its git facts (a commit on its
             * branch, a file not committed); it came soon after its driver's turn ended, so it was held (shot tell-driver) */
            static int phase, ring, other, queued, bad, answered, child, progress, asked, git, throttled = -1, capfree = -1;
            static int64_t p, kid, home;
            static double at;
            ui_thread *d = p ? model_thread(p) : NULL;
            if (phase == 0) {
                if (!t) { phase = 99; break; }
                home = t->id;
                yc_msg *sm = yc_msg_new(CMD_SETTINGS_SET);
                sm->s1 = yc_strdup("agents.startedAtOnce");
                sm->s2 = yc_strdup("2");
                yc_core_send(sm);
                M.select_next_new = plain_project(t);
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = plain_project(t);
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_strdup("tell driver test");
                yc_core_send(m);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                ui_thread *n = model_thread(M.selected);
                if (STILL_WAITING(!n || n->id == home, at, 10)) break;
                p = n ? n->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                for (int i = 0; i < M.nthreads && !kid; i++) if (M.threads[i]->driven == p && p) kid = M.threads[i]->id;
                if (STILL_WAITING(!kid, at, 30)) break;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* the driver's answer turn said how it went; the report came with the progress and git facts */
                for (int i = 0; d && i < d->nitems; i++) {
                    const ui_item *it = &d->items[i];
                    if (!it->loaded || !it->text.p) continue;
                    if (it->kind == IT_TEXT && strstr(it->text.p, "ask: ring=")) {
                        sscanf(strstr(it->text.p, "ask: ring="), "ask: ring=%d other=%d queued=%d bad=%d answered=%d", &ring, &other, &queued, &bad, &answered);
                    }
                    yc_card_view cv[YC_CARDS_MAX];
                    int n = it->kind == IT_USER && it->input ? yc_cards_read(it->input, strlen(it->input), it->text.len, cv, YC_CARDS_MAX) : 0;
                    for (int k = 0; k < n; k++) {
                        if (cv[k].thread != kid) continue;
                        const char *body = cv[k].body_len ? it->text.p + cv[k].body_at : "";
                        if (!strcmp(cv[k].kind, "ask") && strstr(body, "Which colour")) asked = 1;
                        if (!strcmp(cv[k].kind, "progress") && strstr(body, "halfway") && strstr(body, "nearly done")) progress = 1;
                        if (!strcmp(cv[k].kind, "report") && strstr(body, "child: listed=1 told=1 answer=1 third=1 refused=1")) child = 1;
                        if (!strcmp(cv[k].kind, "report") && cv[k].ahead == 1 && cv[k].dirty >= 1) git = 1;
                    }
                }
                if (STILL_WAITING(!(answered && child && progress && asked && git), at, 60)) break;
                ui_select_thread(p);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* J57, J58's counts (RK_STATS: as of now, its first subscription) */
                const ui_res *st = ui_res_use((yc_rkey){ RK_STATS, 0, 0, NULL }, YC_PRIO_VISIBLE);
                if (STILL_WAITING(st->state != RS_READY, at, 5)) break;
                const char *ch = st->blob ? strstr(st->blob, "chain\t") : NULL;
                unsigned thr = 0, asks = 0, ans = 0, capw = 1;
                if (ch) sscanf(ch, "chain\t%u\t%u\t%u\t%u", &thr, &asks, &ans, &capw);
                throttled = thr >= 1 && asks >= 1 && ans >= 1;
                capfree = capw == 0;
                if (!throttled || !capfree) fprintf(stderr, "selftest: telldriver chain throttled=%u asks=%u answered=%u cap_waits=%u\n", thr, asks, ans, capw);
                shot("tell-driver");
                phase = 5; break;
            }
            if (phase == 5 && S.shot_pending) break;
            fprintf(stderr, "selftest: telldriver ring=%d other=%d queued=%d bad=%d answered=%d child=%d progress=%d asked=%d git=%d throttled=%d capfree=%d\n",
                    ring, other, queued, bad, answered, child, progress, asked, git, throttled, capfree);
            yc_msg *sm = yc_msg_new(CMD_SETTINGS_SET);   /* (the data folder is used again) */
            sm->s1 = yc_strdup("agents.startedAtOnce");
            yc_core_send(sm);
            clear_env("YCODE_SELFTEST_TELLDRIVER");
            if (home) ui_select_thread(home);
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_CROSSPROJECT") && yc_now() - S.step_t > 1.5) {
            /* batch 12 J55 (YCODE_SELFTEST_CROSSPROJECT: a second repository's folder): a bot on mock Claude; its home's thread
             * is refused another project, allowed once the person lists it (CMD_BOT_PROJECTS: list_projects names it, the
             * child starts there, list_threads of it has the child), refused again once taken off (the same token: judged at
             * each call). In that project the child is listed under "sent by" the bot; its report names the project (shot
             * cross-project) */
            static int phase, tool, refused, listed, started, threads, sent, named, again;
            static int64_t home, far_id, p, kid;
            static double at;
            static char farname[128];
            const char *dir = getenv("YCODE_SELFTEST_CROSSPROJECT");
            const ui_bot *bot = NULL;
            for (int i = 0; i < M.nbots; i++) if (M.bots[i].name && !strcmp(M.bots[i].name, "Roamer")) bot = &M.bots[i];
            ui_thread *d = p ? model_thread(p) : NULL;
            const char *said = NULL;   /* the home thread's last reply */
            for (int i = 0; d && i < d->nitems; i++) if (d->items[i].kind == IT_TEXT && d->items[i].loaded && d->items[i].text.p) said = d->items[i].text.p;
            if (phase == 0) {
                if (!t) { phase = 99; break; }
                home = t->id;
                ui_cmd(CMD_ADD_PROJECT, 0, 0, dir, NULL, 0, 0);   /* trusted by the test: no dialog */
                ui_bot_test_create("Roamer", "mock-claude", "You work across projects.");
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                for (int i = 0; i < M.nprojects && !far_id; i++)
                    if (M.projects[i].path && !strcmp(M.projects[i].path, dir)) { far_id = M.projects[i].id; yc_snprintf(farname, sizeof farname, "%s", M.projects[i].name ? M.projects[i].name : ""); }
                if (STILL_WAITING(!(far_id && bot && bot->project > 0 && bot->role), at, 20)) break;
                if (bot && bot->role && !ui_role_test_dispatch(bot->role) && yc_now() - at < 10) break;   /* it may send work out */
                if (yc_now() - at < 1.0) break;
                M.select_next_new = bot->project;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = bot->project;
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_printf("cross try %s", farname);
                yc_core_send(m);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* refused: not listed yet */
                ui_thread *n = model_thread(M.selected);
                if (!p && n && bot && n->project == bot->project) p = n->id;
                if (STILL_WAITING(!(said && strstr(said, "cross1:")), at, 20)) break;
                if (said && strstr(said, "cross1:")) sscanf(strstr(said, "cross1:"), "cross1: tool=%d refused=%d", &tool, &refused);
                yc_msg *pm = yc_msg_new(CMD_BOT_PROJECTS);
                pm->ver = (uint64_t)bot->id;
                pm->s1 = yc_printf("{\"all\":false,\"ids\":[%lld]}", (long long)far_id);
                yc_core_send(pm);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (yc_now() - at < 0.5) break;
                char *go = yc_printf("cross go %s", farname);
                ui_cmd(CMD_PROMPT, 0, p, go, NULL, 0, 0);
                free(go);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* allowed: the child in that project */
                if (STILL_WAITING(!(said && strstr(said, "cross2:")), at, 30)) break;
                if (said && strstr(said, "cross2:")) sscanf(strstr(said, "cross2:"), "cross2: listed=%d started=%d threads=%d", &listed, &started, &threads);
                for (int i = 0; i < M.nthreads && !kid; i++) if (M.threads[i]->driven == p && M.threads[i]->project == far_id) kid = M.threads[i]->id;
                if (STILL_WAITING(!kid, at, 30)) break;
                ui_select_thread(kid);   /* (its project's list drawn: "sent by" the bot there) */
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(ui_thread_list_test_sent() == 0, at, 10)) break;
                sent = ui_thread_list_test_sent() > 0;
                shot("cross-project");
                phase = 6; break;
            }
            if (phase == 6) { if (S.shot_pending) break; ui_select_thread(p); at = yc_now(); phase = 7; break; }
            if (phase == 7) {   /* its report names the project */
                bool rep = false;
                for (int i = 0; d && i < d->nitems; i++)
                    if (d->items[i].kind == IT_USER && d->items[i].loaded && d->items[i].text.p && strstr(d->items[i].text.p, "in the project \"")) rep = true;
                if (STILL_WAITING(!rep, at, 30)) break;
                named = rep;
                yc_msg *pm = yc_msg_new(CMD_BOT_PROJECTS);   /* taken off: refused at the next call */
                pm->ver = (uint64_t)bot->id;
                pm->s1 = yc_strdup("{\"all\":false,\"ids\":[]}");
                yc_core_send(pm);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (yc_now() - at < 0.5) break;
                char *go = yc_printf("cross again %s", farname);
                ui_cmd(CMD_PROMPT, 0, p, go, NULL, 0, 0);
                free(go);
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {
                if (STILL_WAITING(!(said && strstr(said, "cross3:")), at, 30)) break;
                if (said && strstr(said, "cross3:")) sscanf(strstr(said, "cross3:"), "cross3: again=%d", &again);
                if (bot && bot->role) ui_role_test_open(bot->role);   /* its dialog: "it may work in" (shot cross-dialog) */
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) { if (yc_now() - at < 0.5) break; ui_role_test_bottom(); at = yc_now(); phase = 11; break; }
            if (phase == 11) { if (yc_now() - at < 0.5) break; shot("cross-dialog"); phase = 12; break; }
            if (phase == 12) { if (S.shot_pending) break; ui_role_test_close(); phase = 99; break; }
            fprintf(stderr, "selftest: crossproject tool=%d refused=%d listed=%d started=%d threads=%d sent=%d named=%d again=%d\n",
                    tool, refused, listed, started, threads, sent, named, again);
            if (bot) { yc_msg *dm = yc_msg_new(CMD_BOT_DELETE); dm->ver = (uint64_t)bot->id; yc_core_send(dm); }
            clear_env("YCODE_SELFTEST_CROSSPROJECT");
            if (home) ui_select_thread(home);
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_UNATTENDED") && yc_now() - S.step_t > 1.5) {
            /* batch 12 J52 (YCODE_UNATTENDED_SECS small): a child mock Claude drives and a thread of the person's own, both
             * waiting for an approval. The child's is refused when its time is up (a note says so), it goes on and ends, its
             * report reaches the driver; the person's own still waits */
            static int phase, refused, noted, own_waits, reported;
            static int64_t p, own, kid, home;
            static double at;
            if (phase == 0) {
                if (!t) { phase = 99; break; }
                home = t->id;
                M.select_next_new = plain_project(t);
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = plain_project(t);
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_strdup("start slow child");
                yc_core_send(m);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1 || phase == 2) {
                ui_thread *n = model_thread(M.selected);
                if (STILL_WAITING(!n || n->id == home || n->id == p, at, 10)) break;
                if (phase == 1) {
                    p = n ? n->id : 0;
                    M.select_next_new = n ? n->project : 0;
                    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                    m->project = n ? n->project : 0;
                    m->s1 = yc_strdup("mock");
                    m->s2 = yc_strdup("write it please");
                    yc_core_send(m);
                    at = yc_now(); phase = 2; break;
                }
                own = n ? n->id : 0;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* the child's request refused in time; its note */
                ui_thread *c = NULL;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->driven == p && p) c = M.threads[i];
                kid = c ? c->id : 0;
                if (kid && M.selected != kid) ui_select_thread(kid);   /* (its items here) */
                bool note = false, done = false;
                for (int i = 0; c && i < c->nitems; i++) {
                    if (c->items[i].kind == IT_INFO && c->items[i].loaded && c->items[i].text.p && strstr(c->items[i].text.p, "core-unattended-refused")) note = true;
                    if (c->items[i].kind == IT_PERMISSION && c->items[i].loaded && c->items[i].resolved) done = true;
                }
                if (STILL_WAITING(!(note && done), at, 30)) break;
                refused = done;
                noted = note;
                ui_thread *o = model_thread(own);
                own_waits = o && o->pending > 0;   /* (its request was asked about as long ago) */
                ui_select_thread(p);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* the child went on and ended: its report in the driver */
                ui_thread *d = model_thread(p);
                bool rep = false;
                for (int i = 0; d && i < d->nitems; i++) {
                    const ui_item *it = &d->items[i];
                    yc_card_view cv;
                    if (it->kind == IT_USER && it->loaded && it->input && yc_cards_read(it->input, strlen(it->input), it->text.len, &cv, 1) == 1 &&
                        !strcmp(cv.kind, "report") && cv.thread == kid) rep = true;
                }
                if (STILL_WAITING(!rep, at, 30)) break;
                reported = rep;
                ui_thread *o = model_thread(own);   /* the person's own: answered now (refused), its turn left to end */
                for (int i = 0; o && i < o->nitems; i++)
                    if (o->items[i].kind == IT_PERMISSION && o->items[i].loaded && !o->items[i].resolved) ui_cmd(CMD_PERMISSION, 0, own, "reject", NULL, 0, o->items[i].seq);
                phase = 99; break;
            }
            fprintf(stderr, "selftest: unattended refused=%d noted=%d own_waits=%d reported=%d\n", refused, noted, own_waits, reported);
            clear_env("YCODE_SELFTEST_UNATTENDED");
            if (home) ui_select_thread(home);
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_RESTARTCHAIN") && yc_now() - S.step_t > 1.5) {
            /* batch 12 J50, J56 (socket): a child mock Claude started (driven) and a thread of the person's own, both waiting
             * for an approval, the core killed. On the new core: each has its "cut off" note (Continue); the driver got a card
             * saying so; Continue resumes the own one's session (mock ACP: "resumed", told to go on); the child, continued,
             * reports its end to the driver */
            static int phase, noted, own_noted, told, resumed, reported, cards_before, expired;
            static int64_t p, own, kid, home;
            static double at, killed;
            if (phase == 0) {
                if (!t) { phase = 99; break; }
                home = t->id;
                M.select_next_new = plain_project(t);
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = plain_project(t);
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_strdup("start slow child");
                yc_core_send(m);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1 || phase == 2) {
                ui_thread *n = model_thread(M.selected);
                if (STILL_WAITING(!n || n->id == home || n->id == p, at, 10)) break;
                if (phase == 1) {
                    p = n ? n->id : 0;
                    M.select_next_new = n ? n->project : 0;
                    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);   /* the person's own: it asks to write a file, and waits */
                    m->project = n ? n->project : 0;
                    m->s1 = yc_strdup("mock");
                    m->s2 = yc_strdup("write it please");
                    yc_core_send(m);
                    at = yc_now(); phase = 2; break;
                }
                own = n ? n->id : 0;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* both wait for an approval (the child's driver idle): the core killed */
                ui_thread *o = model_thread(own), *c = NULL, *d = model_thread(p);
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->driven == p && p) c = M.threads[i];
                if (STILL_WAITING(!(o && o->pending > 0 && c && c->pending > 0 && d && !ui_thread_busy(d)), at, 40)) break;
                kid = c ? c->id : 0;
                char *dir = yc_data_dir();
                int64_t pid = yc_core_pid(dir);
                free(dir);
                if (pid <= 0) { phase = 99; break; }
                yc_pid_kill(pid);
                killed = yc_now();
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* a new core: the child shows its note (viewed: its items here) */
                if (STILL_WAITING(yc_link_state() != YC_LINK_UP || M.link_back_at < killed, at, 15)) break;
                ui_select_thread(kid);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5 || phase == 6) {
                int64_t id = phase == 5 ? kid : own;
                ui_thread *x = model_thread(id);
                const ui_item *last = x && x->nitems ? &x->items[x->nitems - 1] : NULL;
                bool note = last && last->loaded && last->kind == IT_INFO && last->title && !strcmp(last->title, "interrupted");
                if (STILL_WAITING(!note, at, 20)) break;
                if (phase == 5) { noted = note; ui_select_thread(own); at = yc_now(); phase = 6; break; }
                own_noted = note;
                expired = 1;   /* the window shows the approval asked before as answered (the new core's version of it, not its own) */
                for (int i = 0; x && i < x->nitems; i++) if (x->items[i].kind == IT_PERMISSION && (!x->items[i].loaded || !x->items[i].resolved)) expired = 0;
                shot("interrupted-note");
                at = yc_now(); phase = 70; break;
            }
            if (phase == 70) {   /* (the shot taken first: it is the next frame's) */
                if (S.shot_pending) break;
                ui_select_thread(p);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {   /* the driver was told: a card "cut off" from the child */
                ui_thread *d = model_thread(p);
                int n = 0;
                for (int i = 0; d && i < d->nitems; i++) {
                    const ui_item *it = &d->items[i];
                    yc_card_view cv;
                    if (it->kind == IT_USER && it->loaded && it->input && yc_cards_read(it->input, strlen(it->input), it->text.len, &cv, 1) == 1)
                        { n++; if (!strcmp(cv.kind, "interrupted") && cv.thread == kid) told = 1; }
                }
                if (STILL_WAITING(!told, at, 20)) break;
                cards_before = n;
                ui_select_thread(own);
                ui_cmd(CMD_CONTINUE, 0, own, NULL, NULL, 0, 0);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {   /* its session resumed (mock ACP), told to go on */
                ui_thread *o = model_thread(own);
                if (STILL_WAITING(!(o && o->turn_count >= 2 && !ui_thread_busy(o)), at, 20)) break;
                char path[1100];
                yc_snprintf(path, sizeof path, "%s/mock-acp-prompt.txt", getenv("YCODE_DATA_DIR"));
                size_t n = 0;
                char *got = yc_fs_read(path, 1 << 16, &n);
                resumed = got && !strncmp(got, "resumed ", 8) && strstr(got, "Continue where you left off");
                if (!resumed) fprintf(stderr, "selftest: restartchain prompt: %.200s\n", got ? got : "(none)");
                free(got);
                ui_select_thread(kid);
                ui_cmd(CMD_CONTINUE, 0, kid, NULL, NULL, 0, 0);
                ui_select_thread(p);
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {   /* the child went on and ended: its report in the driver */
                ui_thread *d = model_thread(p);
                int n = 0;
                bool rep = false;
                for (int i = 0; d && i < d->nitems; i++) {
                    const ui_item *it = &d->items[i];
                    yc_card_view cv;
                    if (it->kind == IT_USER && it->loaded && it->input && yc_cards_read(it->input, strlen(it->input), it->text.len, &cv, 1) == 1) {
                        n++;
                        if (n > cards_before && !strcmp(cv.kind, "report") && cv.thread == kid) rep = true;
                    }
                }
                if (STILL_WAITING(!rep, at, 30)) break;
                reported = rep;
                phase = 99; break;
            }
            fprintf(stderr, "selftest: restartchain noted=%d own_noted=%d expired=%d told=%d resumed=%d reported=%d\n", noted, own_noted, expired, told, resumed, reported);
            clear_env("YCODE_SELFTEST_RESTARTCHAIN");
            if (home) ui_select_thread(home);
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_RESTARTAUTO") && yc_now() - S.step_t > 1.5) {
            /* batch 12 J50's automations (socket, YCODE_BOT_TICK=1): two bots on mock ACP, each run left waiting for an
             * approval, the core killed. "Goes" (go on after a restart): its run goes on and ends done; "Stops": its run is
             * said cut off, not gone on with */
            static int phase, went, stopped, goes_done;
            static int64_t gid, sid, home;
            static double at, killed;
            const ui_bot *g = NULL, *s = NULL;
            for (int i = 0; i < M.nbots; i++) {
                if (M.bots[i].name && !strcmp(M.bots[i].name, "Goes")) g = &M.bots[i];
                if (M.bots[i].name && !strcmp(M.bots[i].name, "Stops")) s = &M.bots[i];
            }
            if (phase == 0) { home = t ? t->id : 0; ui_bot_test_create("Goes", "mock", "You go on."); ui_bot_test_create("Stops", "mock", "You stop."); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING(!g || !s || g->project <= 0 || s->project <= 0, at, 20)) break;
                gid = g->id; sid = s->id;
                const ui_bot *bs[2] = { g, s };
                for (int k = 0; k < 2; k++) {
                    yc_msg *l = yc_msg_new(CMD_BOT_LIMITS);
                    l->ver = (uint64_t)bs[k]->id;
                    l->s1 = yc_strdup(k == 0 ? "{\"resume\":true}" : "{\"resume\":false}");
                    yc_core_send(l);
                    yc_msg *m = yc_msg_new(CMD_AUTOMATION_SET);
                    m->s1 = yc_printf("{\"bot\":%lld,\"name\":\"%s\",\"schedule\":\"0 0 29 2 *\",\"test_next_in\":2,\"grace\":60,\"prompt\":\"write it please\"}",
                                      (long long)bs[k]->id, k == 0 ? "g1" : "s1");
                    yc_core_send(m);
                }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* both runs wait for an approval: the core killed */
                int waiting = 0;
                for (int i = 0; i < M.nthreads; i++)
                    if (M.threads[i]->pending > 0 && ((g && M.threads[i]->project == g->project) || (s && M.threads[i]->project == s->project))) waiting++;
                if (STILL_WAITING(waiting < 2, at, 30)) break;
                char *dir = yc_data_dir();
                int64_t pid = yc_core_pid(dir);
                free(dir);
                if (pid <= 0) { phase = 99; break; }
                yc_pid_kill(pid);
                killed = yc_now();
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(yc_link_state() != YC_LINK_UP || M.link_back_at < killed, at, 15)) break;
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* "Stops": its run said cut off */
                int n, nr, last;
                ui_bot_test_automations(sid, &n, &nr, &last);
                if (STILL_WAITING(ui_bot_test_runs("s1", YC_BOTRUN_INTERRUPTED) < 1, at, 20)) break;
                stopped = ui_bot_test_runs("s1", YC_BOTRUN_INTERRUPTED) == 1;
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* "Goes": gone on with (its session resumed, told), its run done */
                int n, nr, last;
                ui_bot_test_automations(gid, &n, &nr, &last);
                if (STILL_WAITING(ui_bot_test_runs("g1", YC_BOTRUN_DONE) < 1, at, 30)) break;
                goes_done = 1;
                char path[1100];
                yc_snprintf(path, sizeof path, "%s/mock-acp-prompt.txt", getenv("YCODE_DATA_DIR"));
                size_t len = 0;
                char *got = yc_fs_read(path, 1 << 16, &len);
                went = got && strstr(got, "Continue where you left off") != NULL;
                free(got);
                phase = 99; break;
            }
            fprintf(stderr, "selftest: restartauto went=%d done=%d stopped=%d\n", went, goes_done, stopped);
            clear_env("YCODE_SELFTEST_RESTARTAUTO");
            if (home) ui_select_thread(home);   /* (the next scenario's new threads in the project, not a bot's home) */
            int64_t gone[2] = { gid, sid };   /* its bots deleted: their automations would keep the core resident (the next scenarios' old cores) */
            for (int k = 0; k < 2; k++) if (gone[k]) { yc_msg *d = yc_msg_new(CMD_BOT_DELETE); d->ver = (uint64_t)gone[k]; yc_core_send(d); }
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_KEEPOPTS") && yc_now() - S.step_t > 1.5) {
            /* batch 12 J59: the options a session runs with survive the core killed (no agent's exit seen) and, for Claude, a
             * stored session that cannot be reopened after it (G3: started again, new); ACP's first message waits for the
             * options asked as its session opened (mock-acp-slowcfg answers them late) */
            static int phase, claude, lost, codex, acp_order, acp_model, nthreads;
            static int64_t cl, cx, ac, home;
            static double at, killed;
            const char *data = getenv("YCODE_DATA_DIR");
            char path[1100];
            if (phase == 0) {
                if (!t || !data) { phase = 99; break; }
                home = t->id;
                yc_snprintf(path, sizeof path, "%s/mock-claude-lost", data); yc_fs_remove(path, NULL);
                M.select_next_new = plain_project(t);
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = plain_project(t);
                m->s1 = yc_strdup("mock-claude");
                m->s2 = yc_strdup("hello");
                m->s4 = yc_strdup("{\"mode\":\"plan\",\"model\":\"small\"}");
                yc_core_send(m);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1 || phase == 2) {   /* (each made and selected) */
                ui_thread *n = model_thread(M.selected);
                if (STILL_WAITING(!n || n->id == home || n->id == cl, at, 10)) break;
                if (phase == 1) {
                    cl = n ? n->id : 0;
                    M.select_next_new = n ? n->project : 0;
                    yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                    m->project = n ? n->project : 0;
                    m->s1 = yc_strdup("mock-codex");
                    m->s2 = yc_strdup("hello");
                    m->s4 = yc_strdup("{\"mode\":\"untrusted\"}");
                    yc_core_send(m);
                    at = yc_now(); phase = 2; break;
                }
                cx = n ? n->id : 0;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* both said a turn: their starts so far forgotten, the core killed */
                ui_thread *a = model_thread(cl), *b = model_thread(cx);
                if (STILL_WAITING(!(a && b && a->turn_count >= 1 && b->turn_count >= 1 && !ui_thread_busy(a) && !ui_thread_busy(b)), at, 30)) break;
                yc_snprintf(path, sizeof path, "%s/mock-claude-starts", data); yc_fs_remove(path, NULL);
                yc_snprintf(path, sizeof path, "%s/mock-codex-starts", data); yc_fs_remove(path, NULL);
                char *dir = yc_data_dir();
                int64_t pid = yc_core_pid(dir);
                free(dir);
                if (pid <= 0) { phase = 99; break; }
                yc_pid_kill(pid);
                killed = yc_now();
                nthreads = M.nthreads;
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* a new core: Claude's stored session gone (it ends before its init on --resume), a message to each */
                if (STILL_WAITING(yc_link_state() != YC_LINK_UP || M.link_back_at < killed || M.nthreads < nthreads, at, 15)) break;
                yc_snprintf(path, sizeof path, "%s/mock-claude-lost", data);
                FILE *f = fopen(path, "w");
                if (f) fclose(f);
                ui_cmd(CMD_PROMPT, 0, cl, "again", NULL, 0, 0);
                ui_cmd(CMD_PROMPT, 0, cx, "again", NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                ui_thread *a = model_thread(cl), *b = model_thread(cx);
                if (STILL_WAITING(!(a && b && a->turn_count >= 2 && b->turn_count >= 2 && !ui_thread_busy(a) && !ui_thread_busy(b)), at, 30)) break;
                yc_snprintf(path, sizeof path, "%s/mock-claude-lost", data); yc_fs_remove(path, NULL);
                size_t n = 0;
                yc_snprintf(path, sizeof path, "%s/mock-claude-starts", data);
                char *log = yc_fs_read(path, 1 << 16, &n);
                int lines = 0, good = 0, resumed_good = 0, fresh_good = 0;   /* the resume that failed, then the new session */
                for (char *l = log; l && *l;) {
                    char *e = strchr(l, '\n');
                    if (e) *e = 0;
                    bool ok = strstr(l, " model=small") && strstr(l, " mode=plan");
                    lines++; good += ok;
                    if (strstr(l, " resume ")) resumed_good += ok; else fresh_good += ok;
                    l = e ? e + 1 : NULL;
                }
                free(log);
                claude = resumed_good >= 1;
                lost = lines >= 2 && fresh_good >= 1 && good == lines;
                yc_snprintf(path, sizeof path, "%s/mock-codex-starts", data);
                log = yc_fs_read(path, 1 << 16, &n);
                codex = log && strstr(log, "approval=untrusted resume") && !strstr(log, "approval=on-request");
                free(log);
                if (!claude || !lost || !codex) fprintf(stderr, "selftest: keepopts starts: claude lines=%d good=%d resumed=%d fresh=%d codex=%d\n", lines, good, resumed_good, fresh_good, codex);
                yc_snprintf(path, sizeof path, "%s/mock-acp-slowcfg", data);   /* ACP: two options asked, answered late */
                FILE *f = fopen(path, "w");
                if (f) fclose(f);
                yc_snprintf(path, sizeof path, "%s/mock-acp-order.txt", data); yc_fs_remove(path, NULL);
                M.select_next_new = a ? a->project : 0;
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = a ? a->project : 0;
                m->s1 = yc_strdup("mock");
                m->s2 = yc_strdup("quick hello");   /* (an answer alone: no permission to wait on) */
                m->s4 = yc_strdup("{\"model\":\"mock-large\",\"thought_level\":\"medium\"}");
                yc_core_send(m);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                ui_thread *n = model_thread(M.selected);
                if (STILL_WAITING(!n || n->id == cl || n->id == cx, at, 10)) break;
                ac = n ? n->id : 0;
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {   /* its turn: the prompt came after both answers; the model it answered with, the one asked */
                ui_thread *c = model_thread(ac);
                if (STILL_WAITING(!(c && c->turn_count >= 1 && !ui_thread_busy(c)), at, 30)) break;
                size_t n = 0;
                yc_snprintf(path, sizeof path, "%s/mock-acp-order.txt", data);
                char *log = yc_fs_read(path, 1 << 16, &n);
                const char *pr = log ? strstr(log, "prompt") : NULL;
                int answered = 0, after = 0;
                for (const char *q = log; q && (q = strstr(q, "answered ")); q++) { answered++; after += pr && q > pr; }
                acp_order = pr && answered >= 2 && !after;
                if (!acp_order) fprintf(stderr, "selftest: keepopts acp order: %s\n", log ? log : "(none)");
                free(log);
                const ui_config *mo = ui_test_config(c, "model"), *th = ui_test_config(c, "thought_level");
                acp_model = mo && mo->current && !strcmp(mo->current, "mock-large") && th && th->current && !strcmp(th->current, "medium");
                yc_snprintf(path, sizeof path, "%s/mock-acp-slowcfg", data); yc_fs_remove(path, NULL);
                phase = 99; break;
            }
            fprintf(stderr, "selftest: keepopts claude=%d lost=%d codex=%d acp_order=%d acp_model=%d\n", claude, lost, codex, acp_order, acp_model);
            clear_env("YCODE_SELFTEST_KEEPOPTS");
            if (home) ui_select_thread(home);
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_COREDIE") && yc_now() - S.step_t > 1.5) {   /* the core killed under the window: down, back, and working */
            static int phase, down, works;
            static double at, killed;
            static int nthreads;
            if (phase == 0) {
                char *dir = yc_data_dir();
                int64_t pid = yc_core_pid(dir);
                free(dir);
                if (pid <= 0) { phase = 9; break; }
                yc_pid_kill(pid);
                killed = yc_now();
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* it shows the link down, then back */
                if (yc_link_state() != YC_LINK_UP) down = 1;
                if (STILL_WAITING((!down || M.link_back_at < killed), at, 15)) break;
                nthreads = M.nthreads;
                if (t) ui_create_thread(t->project, false);   /* a command to the new core */
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(M.nthreads <= nthreads, at, 10)) break;
                works = M.nthreads > nthreads;
                phase = 9; break;
            }
            fprintf(stderr, "selftest: coredie down=%d back=%d works=%d\n", down, M.link_back_at >= killed && killed > 0, works);
            clear_env("YCODE_SELFTEST_COREDIE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERMATTACH") && yc_now() - S.step_t > 1.5) {   /* a shell read on while nobody is attached, its output sent on attaching again */
            static int phase, before, during, once;
            static int64_t root;
            static int slot;
            static double at;
            ui_thread *cur = model_thread(M.selected);
            if (phase == 0) {
                if (!cur) break;
                root = cur->root;
                M.term_open = true;
                phase = 1; S.step_t = yc_now() - 0.5; break;
            }
            if (phase == 1) {
                slot = ui_term_active_slot(root);
                const char *cmd = "echo attach-before\r";
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = root; m->i3 = slot; m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd);
                yc_core_send(m);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                before = strstr(term_test_tail(root, slot), "attach-before") != NULL;
                if (STILL_WAITING(!before, at, 8)) break;
                yc_msg *d = yc_msg_new(CMD_TERM_DETACH); d->thread = root; d->i3 = slot; yc_core_send(d);   /* as a window gone */
                const char *cmd = "echo attach-$((40+2))-during\r";   /* the shell prints attach-42-during: not the echoed command line */
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = root; m->i3 = slot; m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd);
                yc_core_send(m);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* nothing comes while detached */
                if (yc_now() - at < 1.0) break;
                during = strstr(term_test_tail(root, slot), "attach-42-during") == NULL;
                term_reattach_all();   /* as when the link comes back: open again from what it holds */
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                const char *tail = term_test_tail(root, slot), *a1 = strstr(tail, "attach-42-during");
                if (!a1 && yc_now() - at > 7.5 && getenv("YCODE_SELFTEST_TERMDUMP")) fprintf(stderr, "selftest: term dump [%s]\n", tail);
                if (STILL_WAITING(!a1, at, 8)) break;
                /* sent once: what it had is not sent again. Counted from the last cursor-home: Windows' ConPTY repaints the
                 * whole screen from there when the console is resized (as attaching does), new bytes the screen shows once */
                const char *from = tail;
                for (const char *h = tail; (h = strstr(h, "\x1b[H")); h++) from = h;
                const char *b1 = strstr(from, "attach-42-during");
                once = a1 && b1 && !strstr(b1 + 1, "attach-42-during");
                if (!once && getenv("YCODE_SELFTEST_TERMDUMP")) fprintf(stderr, "selftest: term dump [%s]\n", tail);
                phase = 5; break;
            }
            fprintf(stderr, "selftest: termattach before=%d quiet=%d replayed=%d\n", before, during, once);
            ui_term_test_close_active(root);
            M.term_open = false;
            clear_env("YCODE_SELFTEST_TERMATTACH");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERMROOT") && yc_now() - S.step_t > 1.5) {   /* the terminals are the folder's: another thread on it shows the same ones, still running */
            static int phase, nthreads, tabs_before;
            static int64_t first, root;
            static uint64_t fed_before;
            static double at;
            ui_thread *cur = model_thread(M.selected);
            if (phase == 0) {
                if (!cur) break;
                if (cur->worktree && *cur->worktree) {   /* a thread on the project's own folder, where the new thread will be */
                    for (int i = 0; i < M.nthreads; i++)
                        if (M.threads[i]->project == cur->project && !(M.threads[i]->worktree && *M.threads[i]->worktree)) { ui_select_thread(M.threads[i]->id); break; }
                    S.step_t = yc_now() - 1.0;
                    break;
                }
                first = cur->id; root = cur->root;
                M.term_open = true;
                phase = 1; S.step_t = yc_now() - 0.5; break;
            }
            if (phase == 1) {   /* a second terminal, and something in it */
                tabs_before = ui_term_test_add(root);
                phase = 2; S.step_t = yc_now() - 0.5; break;
            }
            if (phase == 2) {
                const char *cmd = "echo termroot-marker\r";
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = root; m->i3 = ui_term_active_slot(root); m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd);
                yc_core_send(m);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                fed_before = term_fed(root, ui_term_active_slot(root));
                if (STILL_WAITING(fed_before == 0, at, 8)) break;
                nthreads = M.nthreads;
                ui_create_thread(cur ? cur->project : 0, false);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(M.nthreads <= nthreads, at, 8)) break;
                int64_t other = 0;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->id != first && M.threads[i]->root == root) other = M.threads[i]->id;
                if (other) { ui_select_thread(other); ui_tab_open_thread(other); }
                phase = 5; S.step_t = yc_now() - 0.5; break;
            }
            int64_t tt = ui_term_root();
            int slot = tt ? ui_term_active_slot(tt) : 0;
            fprintf(stderr, "selftest: termroot other=%d same_root=%d tabs=%d/%d running=%d kept=%d\n", tt && M.selected != first, tt && tt == root,
                    tt ? ui_term_test_tabs(tt) : 0, tabs_before, tt && term_is_running(tt, slot), tt && fed_before > 0 && term_fed(tt, slot) >= fed_before);
            if (first) { ui_select_thread(first); ui_tab_open_thread(first); }
            ui_term_test_close_active(root);
            M.term_open = false;
            clear_env("YCODE_SELFTEST_TERMROOT");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_ROOTSWAP") && yc_now() - S.step_t > 1.5) {   /* a worktree has tabs of its own; back and forward cross roots */
            static int phase, isolated, back_root, back_tab, fwd_root, fwd_tab;
            static int64_t first, main_root, wt, wt_root;
            static double at;
            ui_thread *cur = model_thread(M.selected);
            bool readme = false, mainc = false, wt_tab = false;
            for (int i = 0; i < M.ntabs; i++) {
                ui_tab *t = &M.tabs[i];
                if (t->kind == TAB_FILE && t->path && !strcmp(t->path, "README.md") && t->root == main_root) readme = true;
                if (t->kind == TAB_FILE && t->path && !strcmp(t->path, "src/main.c") && wt_root && t->root == wt_root) mainc = true;
                if (wt_root && t->root == wt_root) wt_tab = true;
            }
            ui_tab *act = ui_tab_active();
            if (phase == 0) {
                if (!cur) break;
                first = cur->id; main_root = cur->root;
                ui_tab_open_file(troot(first), "README.md", false);
                phase = 1; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 1) { ui_create_thread(cur ? cur->project : 0, true); at = yc_now(); phase = 2; break; }
            if (phase == 2) {
                for (int i = 0; i < M.nthreads && !wt; i++) if (M.threads[i]->root && M.threads[i]->root != main_root) { wt = M.threads[i]->id; wt_root = M.threads[i]->root; }
                if (STILL_WAITING(!wt, at, 15)) break;
                if (wt) ui_select_thread(wt);
                phase = 3; S.step_t = yc_now() - 0.8; break;
            }
            if (phase == 3) {
                isolated = wt && ui_session_root() == wt_root && !readme;
                if (wt) ui_tab_open_file(troot(wt), "src/main.c", false);
                phase = 4; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 4) { ui_nav_back(); phase = 5; S.step_t = yc_now() - 1.2; break; }   /* the worktree thread's tab */
            if (phase == 5) { ui_nav_back(); phase = 6; S.step_t = yc_now() - 1.0; break; }   /* README in the project's folder */
            if (phase == 6) {
                back_root = ui_session_root() == main_root && !wt_tab;
                back_tab = readme && act && act->kind == TAB_FILE && act->path && !strcmp(act->path, "README.md");
                ui_nav_forward(); phase = 7; S.step_t = yc_now() - 1.2; break;
            }
            if (phase == 7) { ui_nav_forward(); phase = 8; S.step_t = yc_now() - 1.0; break; }
            if (phase == 8) {
                fwd_root = ui_session_root() == wt_root && !readme;
                fwd_tab = mainc && act && act->kind == TAB_FILE && act->path && !strcmp(act->path, "src/main.c");
                phase = 9; break;
            }
            fprintf(stderr, "selftest: rootswap isolated=%d back_root=%d back_tab=%d fwd_root=%d fwd_tab=%d\n", isolated, back_root, back_tab, fwd_root, fwd_tab);
            if (first) ui_select_thread(first);   /* back to the project's folder, as the next scenarios expect */
            clear_env("YCODE_SELFTEST_ROOTSWAP");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SESSIONS") && yc_now() - S.step_t > 1.5) {   /* the threads panel: open with the outline, closed */
            static int phase;
            static float open_h;
            if (phase == 0) { M.sidebar_view = VIEW_FILES; M.sidebar_shown = true; M.outline_open = true; M.threads_open = true; phase = 1; S.step_t = yc_now() - 1.2; break; }
            if (phase == 1) { shot("threads-open"); open_h = ui_sidebar_test_threads_height(); phase = 2; break; }   /* taken as this frame ends */
            if (phase == 2) { M.threads_open = false; phase = 3; S.step_t = yc_now() - 1.2; break; }
            if (phase == 3) { shot("threads-closed"); phase = 4; break; }
            int w, r, rv, rows = 0;
            ui_thread_list_counts(&w, &r, &rv);
            for (int i = 0; i < M.nthreads; i++) rows += M.threads[i]->project == (t ? t->project : 0);
            fprintf(stderr, "selftest: sessions threads=%d open_h=%d closed_h=%d waiting=%d running=%d\n", rows, open_h > 0, ui_sidebar_test_threads_height() == 0, w, r);
            M.threads_open = true;
            M.outline_open = false;
            clear_env("YCODE_SELFTEST_SESSIONS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_FOLDS") && yc_now() - S.step_t > 1.5) {   /* folds kept across a restart (session.c "folds") */
            /* =1: the current project, the pinned group, the bots' panel, the Git view's changes and the branch card's
             * Local folded, the archived group opened; saved. =2 (the next run): all as they were left, then back as before */
            ui_project *pr = model_current_project();
            bool *list[4], *git[8], *br[3];
            ui_thread_list_folds(list, 4);
            int ng = ui_git_folds(git, 8);
            ui_branch_folds(br, 3);
            if (!strcmp(getenv("YCODE_SELFTEST_FOLDS"), "1")) {
                if (pr) pr->collapsed = true;
                *list[1] = true; *list[3] = false; M.bots_panel_closed = true; *git[1] = true; *br[0] = true;
                ui_session_flush();
                fprintf(stderr, "selftest: folds set project=%d git=%d\n", pr != NULL, ng);
            } else {
                bool kept = pr && pr->collapsed && *list[1] && !*list[3] && M.bots_panel_closed && *git[1] && *br[0] && *br[1];
                fprintf(stderr, "selftest: folds kept=%d project=%d pinned=%d archived_open=%d bots=%d git=%d branches=%d\n",
                        kept, pr && pr->collapsed, *list[1], !*list[3], M.bots_panel_closed, *git[1], *br[0]);
                if (pr) pr->collapsed = false;
                *list[1] = false; *list[3] = true; M.bots_panel_closed = false; *git[1] = false; *br[0] = false;
                ui_session_flush();
            }
            clear_env("YCODE_SELFTEST_FOLDS");
            S.step_t = yc_now() - 0.5;
            break;
        }
        if (getenv("YCODE_SELFTEST_DRAFT") && yc_now() - S.step_t > 1.5) {   /* "New thread" is a draft: made when its first message goes */
            static int phase, none, tab, created, prompted, gone, c_page, c_none, opened, idle, folded = -1;
            static int64_t first, project;
            static int n0;
            static double at;
            ui_tab *act = ui_tab_active();
            if (phase == 0) {
                if (!t) break;
                if (!(t->worktree && *t->worktree)) {   /* from a worktree's thread, when there is one: the draft is the project's folder's */
                    for (int i = 0; i < M.nthreads; i++)
                        if (M.threads[i]->project == t->project && M.threads[i]->worktree && *M.threads[i]->worktree && !first) {
                            first = -1;
                            ui_select_thread(M.threads[i]->id);
                            S.step_t = yc_now() - 1.0;
                            break;
                        }
                    if (first == -1) break;
                }
                first = t->id; project = t->project; n0 = M.nthreads;
                M.sidebar_shown = true; M.threads_open = true;
                ui_new_thread(project, false);   /* as ⌘N does */
                phase = 1; S.step_t = yc_now() - 0.5; break;
            }
            if (phase == 1) {   /* a draft tab, nothing made */
                none = M.nthreads == n0 && !M.selected && model_draft(project, false) != NULL;
                tab = act && act->kind == TAB_DRAFT;
                ui_project *pr = model_project(project);   /* the empty page asks what to build in it, by name */
                idle = pr && pr->name && strstr(ui_chat_test_idle(), pr->name) != NULL;
                shot("draft");   /* taken as this frame ends: sent in the next step */
                phase = 11; break;
            }
            if (phase == 11) {
                ui_thread *d = model_draft(project, false);
                if (d) { yc_snprintf(ui_draft(d), UI_DRAFT_CAP, "write the file"); ui_send_draft(d, NULL); }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its first message made it, and went as a prompt */
                ui_thread *nt = model_thread(M.selected);
                bool done = M.nthreads == n0 + 1 && nt && nt->id != first && nt->turn_count >= 1;
                if (STILL_WAITING(!done, at, 15)) break;
                created = M.nthreads == n0 + 1 && nt && nt->id != first;
                prompted = nt && nt->turn_count >= 1;
                bool draft_tab = false;
                for (int i = 0; i < M.ntabs; i++) draft_tab |= M.tabs[i].kind == TAB_DRAFT;
                gone = !model_draft(project, false) && !draft_tab;
                if (nt && nt->ask_seq) { ui_ask_option o[UI_ASK_OPTIONS]; if (ui_ask_options(nt, o, UI_ASK_OPTIONS)) ui_ask_answer(nt, o[0].id); }
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);   /* C: no thread selected, the page is the project's draft */
                M.selected = 0; M.draft_project = 0; M.current_project = project;
                ui_thread_list_test_running(first);   /* a running row's shimmer in the shot, the draft's project the selected row */
                n0 = M.nthreads;
                phase = 3; S.step_t = yc_now() - 0.5; break;
            }
            if (phase == 3) {
                ui_thread *shown = ui_shown_thread();
                c_page = shown && shown->is_draft && shown->project == project;
                c_none = M.nthreads == n0;
                shot("c-draft");   /* taken at the frame's end: the project is folded in the next step */
                phase = 29; break;
            }
            if (phase == 29) {   /* folded: its header carries the running row's shimmer */
                ui_project *pr = model_project(project);
                if (pr) pr->collapsed = true;
                phase = 30; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 30) {
                folded = ui_threadlist_test_heads_running() > 0;
                shot("threads-folded-running");   /* taken as this frame ends: unfolded in the next step */
                phase = 301; break;
            }
            if (phase == 301) {
                ui_project *pr = model_project(project);
                if (pr) pr->collapsed = false;
                phase = 31; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 31) { ui_thread_list_test_running(0); ui_pref_set(PREF_LAYOUT, LAYOUT_IDE); ui_thread_list_test_open_project(project); phase = 32; S.step_t = yc_now() - 1.0; break; }
            if (phase == 32) {   /* the project's header (not its chevron): its first thread running, else its blank page */
                int64_t running = 0;
                for (int i = 0; i < M.nthreads && !running; i++) if (M.threads[i]->project == project && ui_thread_busy(M.threads[i])) running = M.threads[i]->id;
                ui_thread *shown = ui_shown_thread();
                opened = running ? M.selected == running : (!M.selected && shown && shown->is_draft && shown->project == project);
                shot("threads-indent");
                phase = 4;
            }
            fprintf(stderr, "selftest: draft none=%d tab=%d created=%d prompted=%d gone=%d c_page=%d c_none=%d opened=%d idle=%d folded=%d\n", none, tab, created, prompted, gone, c_page, c_none, opened, idle, folded);
            if (first) ui_select_thread(first);
            clear_env("YCODE_SELFTEST_DRAFT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_ROOTTABS") && yc_now() - S.step_t > 1.5) {   /* files are their folder's: one tab for two threads, kept when one goes */
            static int phase, old_found, old_gone, one_tab, kept;
            static int64_t first, other, root0;
            static double at;
            static char oldpath[1024];
            int readmes = 0;
            for (int i = 0; i < M.ntabs; i++) readmes += M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "README.md");
            if (phase == 0) {
                if (!t) break;
                if (t->worktree && *t->worktree) {   /* the project's own folder */
                    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == t->project && !(M.threads[i]->worktree && *M.threads[i]->worktree)) { ui_select_thread(M.threads[i]->id); break; }
                    S.step_t = yc_now() - 1.0; break;
                }
                first = t->id; root0 = t->root;
                /* a backup kept as before 2026-11-26, by thread (backup.c's old name), of a file on disk */
                const char *folder = model_root_path(root0), *data = getenv("YCODE_DATA_DIR");
                char disk[1024], head[64];
                yc_snprintf(disk, sizeof disk, "%s/src/oldbak.txt", folder ? folder : ".");
                FILE *f = fopen(disk, "wb");
                if (f) { fputs("disk\n", f); fclose(f); }
                yc_snprintf(head, sizeof head, "%lld\t", (long long)first);
                uint64_t h = 1469598103934665603ull;
                for (const char *c = head; *c; c++) h = (h ^ (uint8_t)*c) * 1099511628211ull;
                for (const char *c = "src/oldbak.txt"; *c; c++) h = (h ^ (uint8_t)*c) * 1099511628211ull;
                yc_snprintf(oldpath, sizeof oldpath, "%s/backups/%016llx.txt", data ? data : ".", (unsigned long long)h);
                char dir[1024];
                yc_snprintf(dir, sizeof dir, "%s/backups", data ? data : ".");
                yc_fs_mkdirs(dir, YC_FS_SHARED, NULL);
                f = fopen(oldpath, "wb");
                if (f) { fprintf(f, "%lld\tsrc/oldbak.txt\ndisk\n/*old*/\n", (long long)first); fclose(f); }
                ui_tab_open_file(root0, "src/oldbak.txt", false);
                phase = 1; S.step_t = yc_now() - 0.5; break;
            }
            if (phase == 1) {
                size_t n = 0;
                char *text = ui_editor_text(&n);
                old_found = text && strstr(text, "/*old*/") != NULL && ui_editor_dirty(root0, "src/oldbak.txt");
                free(text);
                ui_editor_test_undo_one();   /* back to the disk's: the backup goes, its old name too */
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (yc_now() - at < 3) break;   /* a backup tick every 2 s */
                FILE *gone = fopen(oldpath, "rb");
                old_gone = gone == NULL;
                if (gone) fclose(gone);
                ui_tab_open_file(root0, "README.md", false);
                ui_create_thread(t->project, false);   /* another thread on the same folder */
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(M.selected == first, at, 10)) break;
                other = M.selected != first ? M.selected : 0;
                ui_tab_open_file(root0, "README.md", false);   /* from the other thread: the same tab */
                phase = 4; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 4) {
                one_tab = other && readmes == 1;
                if (other) ui_cmd(CMD_DELETE_THREAD, 0, other, NULL, NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(other && model_thread(other), at, 10)) break;
                kept = !model_thread(other) && readmes == 1;
                phase = 6;
            }
            fprintf(stderr, "selftest: roottabs old_found=%d old_gone=%d one_tab=%d kept=%d\n", old_found, old_gone, one_tab, kept);
            for (int i = M.ntabs - 1; i >= 0; i--) if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "src/oldbak.txt")) ui_tab_close(i);
            if (first) ui_select_thread(first);
            clear_env("YCODE_SELFTEST_ROOTTABS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LINTTURN") && yc_now() - S.step_t > 1.5) {
            /* lint step 3: a turn writes a C file with a bracket never closed: its review says "1 new problem" (the turn's
             * diff's bar, shot lint-turn), and "Let the agent fix" puts it in the composer, not sent */
            static int phase, problems, in_composer, not_sent;
            static int64_t th, was;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                was = t->id;
                ui_seen_test(0);   /* not looked at: its turn stays waiting for review */
                ui_create_thread(t->project, false);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == was), at, 10)) break;
                th = t ? t->id : 0;
                if (th) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = th; m->s1 = yc_strdup("write broken code"); yc_core_send(m); }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (w && w->ask_seq) { ui_ask_option o[UI_ASK_OPTIONS]; if (ui_ask_options(w, o, UI_ASK_OPTIONS) && o[0].role == UI_ASK_ALLOW) ui_ask_answer(w, o[0].id); }
                if (STILL_WAITING(!(w && !ui_thread_busy(w) && w->review.turn > 0), at, 20)) break;
                problems = w->review.problems;
                ui_show_changes(w, w->review.turn);
                ui_tab_open_diff(th, troot(th));
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) { if (yc_now() - at < 1.0) break; shot("lint-turn"); phase = 4; break; }
            if (phase == 4) {
                if (S.shot_pending) break;
                int turns = w->turns;
                ui_review_fix(w);
                in_composer = strstr(ui_draft_text(w), "- broken.c:3:") != NULL;   /* the "}" that meets the "(" left open */
                not_sent = w->turns == turns && !ui_thread_busy(w);
                ui_draft(w)[0] = 0;
                phase = 5; break;
            }
            fprintf(stderr, "selftest: lintturn problems=%d in_composer=%d not_sent=%d\n", problems, in_composer, not_sent);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            if (was) ui_select_thread(was);
            ui_seen_test(-1);
            clear_env("YCODE_SELFTEST_LINTTURN");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REVIEW") && yc_now() - S.step_t > 1.5) {   /* a turn that changed files waits for review */
            static int phase, set, files, counted, cleared, diff, again, turn1, kept, bar, undo_ok, cont;
            static int64_t th, was;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                was = t->id;
                M.sidebar_shown = true; M.threads_open = true;
                ui_seen_test(0);   /* not looked at: its turn stays waiting for review (looking at it accepts it, phase 52) */
                ui_create_thread(t->project, false);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == was), at, 10)) break;
                th = t ? t->id : 0;
                if (th) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = th; m->s1 = yc_strdup("write the file"); yc_core_send(m); }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2 || phase == 6) {   /* allow the write; the turn ends, its checkpoint compared with the one before */
                if (w && w->ask_seq) { ui_ask_option o[UI_ASK_OPTIONS]; if (ui_ask_options(w, o, UI_ASK_OPTIONS) && o[0].role == UI_ASK_ALLOW) ui_ask_answer(w, o[0].id); }
                bool done = w && !ui_thread_busy(w) && w->review.turn > (phase == 6 ? turn1 : 0);
                if (STILL_WAITING(!done, at, 20)) break;
                if (phase == 6) { again = done; phase = 7; break; }
                set = w && w->review.turn > 0;
                files = w && w->review.files >= 1 && w->review.added >= 1;
                turn1 = w ? w->review.turn : 0;
                int wt, rn, rv;
                ui_thread_list_counts(&wt, &rn, &rv);
                counted = rv >= 1;
                phase = 3; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 3) { shot("review"); phase = 4; break; }
            if (phase == 4) { ui_thread_list_test_open(th); at = yc_now(); phase = 5; break; }
            if (phase == 5) {   /* its turn's diff, and over it the bar: opening it is not accepting it */
                ui_tab *a = ui_tab_active();
                diff = a && a->kind == TAB_DIFF && a->thread == th && M.diff_turn == turn1;
                kept = w && w->review.turn == turn1;
                bool undo;
                bar = ui_git_test_review(&undo);
                undo_ok = w && undo == (ui_revert_kind(w, w->review.turn - 1) != 0);   /* G28: any agent goes back (the mock in a new session) */
                shot("review-bar");
                ui_git_test_review_click(2);   /* Continue */
                phase = 51; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 51) { phase = 511; break; }   /* the thread's tab built once: its composer took the focus */
            if (phase == 511) {
                ui_tab *a = ui_tab_active();
                cont = a && a->kind == TAB_THREAD && a->thread == th && w && !w->want_focus && w->review.turn == turn1;
                ui_show_changes(w, turn1);   /* the diff again, to accept from its bar */
                ui_tab_open_diff(th, troot(th));
                phase = 52; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 52) { ui_seen_test(1); at = yc_now(); phase = 53; break; }   /* looked at: accepted by default, no click */
            if (phase == 53) {
                if (STILL_WAITING(w && w->review.turn, at, 5)) break;
                cleared = w && !w->review.turn;
                ui_seen_test(0);   /* the next turn's review stays for "again" */
                if (th) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = th; m->s1 = yc_strdup("write it again"); yc_core_send(m); }
                at = yc_now(); phase = 6; break;
            }
            fprintf(stderr, "selftest: review set=%d files=%d counted=%d diff=%d kept=%d bar=%d undo=%d continue=%d cleared=%d again=%d\n",
                    set, files, counted, diff, kept, bar, undo_ok, cont, cleared, again);
            if (was) ui_select_thread(was);
            ui_seen_test(-1);
            clear_env("YCODE_SELFTEST_REVIEW");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_TERMC") && yc_now() - S.step_t > 1.5) {   /* C: the terminals a tab of the panel, the folder's */
            static int phase, shown, fed, kept, quiet_bar, tab_back, page_bar, drawer, bottom, hidden;
            static int64_t first, root, other;
            static uint64_t fed_before;
            static double at;
            bool launcher_shown;
            const char *drew = ui_threadpage_test_drew(&launcher_shown);
            ui_tab *act = ui_tab_active();
            bool readme_shown = act && act->kind == TAB_FILE && act->path && !strcmp(act->path, "README.md") && M.panel_open && !M.panel_term && !launcher_shown;
            if (phase == 0) {
                if (!t) break;
                if (t->worktree && *t->worktree) {
                    for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->project == t->project && !(M.threads[i]->worktree && *M.threads[i]->worktree)) { ui_select_thread(M.threads[i]->id); break; }
                    S.step_t = yc_now() - 1.0; break;
                }
                first = t->id; root = t->root;
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                M.panel_open = M.panel_view = false;
                phase = 1; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 1) { ui_tab_open_file(troot(first), "README.md", false); phase = 2; S.step_t = yc_now() - 1.0; break; }
            if (phase == 2) { ui_toggle_terminal(t->root); phase = 3; at = yc_now(); S.step_t = yc_now() - 0.5; break; }
            if (phase == 3) {
                shown = M.panel_open && M.panel_term && ui_term_shown() && strchr(drew, 'P') != NULL;
                if (STILL_WAITING(!shown, at, 8)) break;   /* (its shell started: PowerShell takes a while) */
                if (!shown) fprintf(stderr, "selftest: termc drew=[%s] open=%d term=%d term_shown=%d width=%.0f\n", drew, M.panel_open, M.panel_term,
                                    ui_term_shown(), cui_viewport_size(ui).x);
                const char *cmd = "echo termc-marker\r";
                yc_msg *m = yc_msg_new(CMD_TERM_INPUT); m->thread = root; m->i3 = ui_term_active_slot(root); m->s1 = yc_strdup(cmd); m->i1 = (int)strlen(cmd);
                yc_core_send(m);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                fed_before = term_fed(root, ui_term_active_slot(root));
                if (STILL_WAITING(fed_before == 0, at, 8)) break;
                fed = fed_before > 0;
                quiet_bar = !ui_chrome_test_status_file();   /* the terminal in front: no file's line or encoding */
                shot("c-terminal");
                for (int i = 0; i < M.nthreads && !other; i++) if (M.threads[i]->root == root && M.threads[i]->id != first) other = M.threads[i]->id;
                if (other) ui_select_thread(other);
                phase = 5; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 5) {
                kept = other && M.selected == other && M.panel_open && M.panel_term && term_fed(root, ui_term_active_slot(root)) >= fed_before;
                for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "README.md")) ui_tabs_test_pick(i);
                phase = 6; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 6) {   /* the tab clicked: the editor, over the terminal; its line and encoding in the bar */
                tab_back = readme_shown && ui_chrome_test_status_file();
                ui_threadpage_test_press(false);
                cui_request_wakeup(ui, 1.0f / 60);
                phase = 61; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 61) {   /* a press in the page (its composer): the bar tells of its thread, the file still shown */
                page_bar = readme_shown && !M.panel_front && !ui_chrome_test_status_file();
                ui_threadpage_test_press(true);
                cui_request_wakeup(ui, 1.0f / 60);
                phase = 62; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 62) {   /* and in the panel: the file's line and encoding again */
                page_bar = page_bar && M.panel_front && ui_chrome_test_status_file();
                ui_panel_show_view(VIEW_FILES);
                phase = 7; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 7) {   /* the files a drawer beside the editor, not over it */
                static double wait0;
                if (!wait0) wait0 = yc_now();
                if (STILL_WAITING(!ui_threadpage_test_drawer_open(), wait0, 4)) { cui_request_wakeup(ui, 1.0f / 60); break; }   /* its opening's frames */
                drawer = strchr(drew, 'd') && readme_shown;
                shot("c-drawer");
                phase = 71; break;   /* the shot at this frame's end: closing it on the next */
            }
            if (phase == 71) {
                M.panel_view = false;
                ui_pref_set(PREF_TERM_PLACE, 1);
                ui_toggle_terminal(ui_term_root());
                phase = 8; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 8) {   /* at the bottom: A's drawer under the content, the panel as it was */
                bottom = M.term_open && ui_term_shown() && !M.panel_term && readme_shown;
                shot("c-term-bottom");
                ui_toggle_terminal(ui_term_root());   /* ⌘J */
                ui_pref_set(PREF_TERM_PLACE, 0);
                M.panel_open = false;
                at = yc_now(); phase = 9; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 9) {   /* the panel slides shut: frames until it is gone (a hidden window draws only when asked) */
                hidden = !ui_term_shown() && !M.term_open && !strchr(drew, 'P') && !ui_chrome_test_status_file();
                if (STILL_WAITING(!hidden, at, 3)) { cui_request_wakeup(ui, 1.0f / 60); break; }
            }
            fprintf(stderr, "selftest: termc shown=%d fed=%d kept=%d quiet_bar=%d tab_back=%d page_bar=%d drawer=%d bottom=%d hidden=%d\n",
                    shown, fed, kept, quiet_bar, tab_back, page_bar, drawer, bottom, hidden);
            ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
            if (first) ui_select_thread(first);
            clear_env("YCODE_SELFTEST_TERMC");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_DOCK") && yc_now() - S.step_t > 0.8) {
            /* batch 14 D4 (docs/design/product/project-dock.md): 60 projects; the workbench's rail (auto, the sidebar shown):
             * only the tiles in view prepared (shot dock-rail); resting on a tile, its card (dock-rail-card); the first
             * tile dragged two rows down: the projects' order in the core; C: no rail; A: none until turned on, then the
             * rail (dock-rail-a). The projects removed after */
            static int phase, made, rail, virt, card, moved, c_none, a_off, a_on, bottom_open, bottom_all, bottom_shut, autoflip;
            static double build_ms;
            static int bottom_kept, bottom_card, pic_found, pic_bytes, pic_initials, pic_again;
            static int menu_open, menu_away, menu_picked, downs;   /* 12-10: a tile's menu in the bottom Dock */
            static int64_t dragged;
            static double at;
            static float gx, gy;
            const char *dir = getenv("YCODE_SELFTEST_DOCK");
            cui_rect tiles = cui_get_rect(ui, cui_make_id(ui, "dock-rail-tiles"));
            if (!t) break;
            if (phase == 0) {
                /* D6: dock-00 has a picture where one is looked for; dock-01 a logo.png past 2 MB (passed over) and then an
                 * assets/icon.png (taken) */
                static const unsigned char png[] = { 0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,0x00,0x00,0x00,0x01,
                    0x00,0x00,0x00,0x01,0x08,0x06,0x00,0x00,0x00,0x1f,0x15,0xc4,0x89,0x00,0x00,0x00,0x0d,0x49,0x44,0x41,0x54,0x78,0xda,0x63,0x64,0x60,
                    0xf8,0x5f,0x0f,0x00,0x02,0x87,0x01,0x80,0xeb,0x47,0xba,0x92,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82 };
                char f[1100];
                for (int i = 0; i < 60; i++) {
                    char p[1100];
                    yc_snprintf(p, sizeof p, "%s/dock-%02d", dir, i);
                    yc_fs_mkdirs(p, YC_FS_SHARED, NULL);
                    if (i == 0 || i == 1) {
                        yc_snprintf(f, sizeof f, "%s/assets", p);
                        yc_fs_mkdirs(f, YC_FS_SHARED, NULL);
                        yc_snprintf(f, sizeof f, i == 0 ? "%s/assets/logo.png" : "%s/assets/icon.png", p);
                        FILE *o = fopen(f, "wb");
                        if (o) { fwrite(png, 1, sizeof png, o); fclose(o); }
                    }
                    if (i == 1) {   /* 3 MB that starts as a PNG: too large, the next one is taken */
                        yc_snprintf(f, sizeof f, "%s/logo.png", p);
                        FILE *o = fopen(f, "wb");
                        if (o) { fwrite(png, 1, 16, o); for (int k = 0; k < 3 * 1024; k++) { static char z[1024]; fwrite(z, 1, sizeof z, o); } fclose(o); }
                    }
                    ui_cmd(CMD_ADD_PROJECT, 0, 0, p, NULL, 0, 0);   /* trusted by the test: no dialog */
                }
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(M.nprojects < 61, at, 30)) break;
                made = 1;
                ui_pref_set(PREF_LAYOUT, LAYOUT_BENCH);
                ui_pref_set(PREF_DOCK_BENCH, 0);   /* the side (auto would pick the bottom under 1000: the sidebar floats) */
                M.sidebar_shown = true;
                phase = 2; S.step_t = yc_now() - 0.0; break;
            }
            if (phase == 2) {
                rail = ui_dock_mode(ui) == UI_DOCK_RAIL && ui_dock_test_rail(ui) > 0;
                int drawn = ui_dock_test_rail(ui);
                virt = drawn > 0 && drawn < 60;
                if (!virt) fprintf(stderr, "selftest: dock drawn=%d\n", drawn);
                shot("dock-rail");
                phase = 3; break;
            }
            if (phase == 3) {   /* rest on the second tile */
                cui_input_mouse_move(ui, tiles.x + tiles.w / 2, tiles.y + 46 * 1.5f);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                cui_input_mouse_move(ui, tiles.x + tiles.w / 2, tiles.y + 46 * 1.5f);   /* (held there: a frame each step) */
                if (STILL_WAITING(!ui_dock_test_card(), at, 5)) break;
                card = ui_dock_test_card();
                if (!card) fprintf(stderr, "selftest: dock card hovering=%d tiles=%.0f,%.0f %.0fx%.0f\n", ui_hovering(ui, "dock-rail-tiles"), tiles.x, tiles.y, tiles.w, tiles.h);
                shot("dock-rail-card");
                phase = 5; break;
            }
            if (phase == 5) {   /* the first tile pressed, carried two rows down in steps, let go */
                int first = -1;
                for (int i = 0; i < M.nprojects && first < 0; i++) if (!M.projects[i].bot) first = i;
                dragged = first >= 0 ? M.projects[first].id : 0;
                gx = tiles.x + tiles.w / 2; gy = tiles.y + 23;
                cui_input_mouse_move(ui, gx, gy);
                phase = 6; S.step_t = yc_now() - 0.7; break;
            }
            if (phase == 6) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 7; S.step_t = yc_now() - 0.7; break; }
            if (phase >= 7 && phase < 12) { gy += 2 * 46 / 5.0f; cui_input_mouse_move(ui, gx, gy); phase++; S.step_t = yc_now() - 0.7; break; }
            if (phase == 12) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = yc_now(); phase = 13; break; }
            if (phase == 13) {
                int k = 0, where = -1;
                for (int i = 0; i < M.nprojects; i++) if (!M.projects[i].bot) { if (M.projects[i].id == dragged) where = k; k++; }
                if (STILL_WAITING(where != 2, at, 10)) break;
                moved = 1;
                cui_input_mouse_move(ui, 2, 2);
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                phase = 14; break;
            }
            if (phase == 14) {
                c_none = ui_dock_mode(ui) == UI_DOCK_NONE && ui_dock_test_rail(ui) == 0;
                if (!c_none) fprintf(stderr, "selftest: dock c mode=%d tiles.w=%.0f\n", ui_dock_mode(ui), tiles.w);
                ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
                ui_pref_set(PREF_DOCK_IDE, 0);
                at = yc_now(); phase = 15; break;
            }
            if (phase == 15) {   /* (its column closing: the fold's frames, as many as the hidden window draws) */
                if (STILL_WAITING(ui_dock_test_rail(ui) != 0, at, 10)) break;
                a_off = ui_dock_mode(ui) == UI_DOCK_NONE && ui_dock_test_rail(ui) == 0;
                if (!a_off) fprintf(stderr, "selftest: dock a mode=%d drawn=%d width=%.1f pref=%d layout=%d\n", ui_dock_mode(ui), ui_dock_test_rail(ui), ui_dock_rail_width(ui), ui_pref(PREF_DOCK_IDE), ui_pref(PREF_LAYOUT));
                ui_pref_set(PREF_DOCK_IDE, 1);   /* the side */
                phase = 16; break;
            }
            if (phase == 16) {
                a_on = ui_dock_mode(ui) == UI_DOCK_RAIL && ui_dock_test_rail(ui) > 0;
                shot("dock-rail-a");
                phase = 17; break;   /* (17: the bottom Dock, steps of its own) */
            }
            if (phase == 17) {   /* the workbench's bottom Dock: the handle, rested on: open */
                static float hx, hy;
                static int hstep;
                int tiles_n; float dock_w; bool handle;
                if (hstep == 0) {
                    ui_pref_set(PREF_LAYOUT, LAYOUT_BENCH);
                    ui_pref_set(PREF_DOCK_BENCH, 1);   /* the bottom */
                    /* 12-11: the first docked folders at several things at once, in the window's copy of their summaries
                     * (the core sends none for them: nothing changes in them), for the shot dock-bottom (its tiles and the handle):
                     * running and waiting, running and to review, to review, running, an error and not seen, not seen */
                    static const int mix[][5] = { { 1, 2, 1, 0, 0 }, { 1, 0, 1, 0, 0 }, { 0, 0, 1, 0, 0 }, { 1, 0, 0, 0, 0 }, { 0, 0, 0, 1, 1 }, { 0, 0, 0, 0, 1 } };
                    int k = 0;
                    for (int i = 0; i < M.nprojects && k < 6; i++) {
                        ui_project *pr = &M.projects[i];
                        if (pr->bot || !pr->path || !strstr(pr->path, "/dock-")) continue;
                        pr->sum_running = mix[k][0]; pr->sum_waiting = mix[k][1]; pr->sum_review = mix[k][2] + mix[k][4]; pr->sum_error = mix[k][3];
                        k++;
                    }
                    at = yc_now(); hstep = 1; break;
                }
                if (hstep == 1) {
                    ui_dock_test_bottom(&tiles_n, &dock_w, &handle);
                    if (STILL_WAITING(!handle, at, 10)) break;
                    cui_rect st = cui_get_rect(ui, cui_make_id(ui, "status"));
                    hx = st.x + st.w / 2; hy = st.y + st.h / 2;
                    cui_input_mouse_move(ui, hx, hy);
                    at = yc_now(); hstep = 2; break;
                }
                if (hstep == 2) {
                    cui_input_mouse_move(ui, hx, hy);
                    bool o = ui_dock_test_bottom(&tiles_n, &dock_w, &handle);
                    if (STILL_WAITING(!o || dock_w <= 0, at, 10)) break;
                    if (yc_now() - at < 1.0) break;   /* (come up all the way) */
                    bottom_open = 1;
                    int docked_n = 0;
                    for (int i = 0; i < M.nprojects; i++) docked_n += !M.projects[i].bot;
                    bottom_all = tiles_n == docked_n && dock_w > 0 && dock_w <= cui_viewport_size(ui).x - 32;
                    if (!bottom_all) fprintf(stderr, "selftest: dock bottom tiles=%d of %d width=%.0f\n", tiles_n, docked_n, dock_w);
                    shot("dock-bottom");
                    ui_dock_test_build_ms();
                    cui_rect dr = ui_dock_test_rect();
                    hx = dr.x + dr.w / 2; hy = dr.y + dr.h / 2;   /* onto the Dock's middle */
                    cui_input_mouse_move(ui, hx, hy);
                    at = yc_now(); hstep = 3; break;
                }
                if (hstep == 3) {
                    cui_input_mouse_move(ui, hx, hy);
                    if (yc_now() - at < 0.8) break;
                    /* (the card after resting CARD_DELAY: under load, 6 groups at once, the 0.8 s were not always frames enough
                     * on Windows and macOS; up to 3 s for it) */
                    if (!ui_dock_test_bottom_card() && yc_now() - at < 3.0) break;
                    build_ms = ui_dock_test_build_ms();
                    bottom_kept = ui_dock_test_bottom(&tiles_n, &dock_w, &handle);   /* on the Dock: still open */
                    bottom_card = ui_dock_test_bottom_card();   /* resting on a tile: its card over it */
                    shot("dock-bottom-over");
                    cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, true);   /* 12-10: a tile's menu, the Dock staying */
                    at = yc_now(); hstep = 30; break;
                }
                if (hstep == 30) { cui_input_mouse_button(ui, CUI_MOUSE_RIGHT, false); ui_dock_test_menu_kept(); at = yc_now(); hstep = 31; break; }
                if (hstep == 31) {
                    if (yc_now() - at < 0.4) break;
                    menu_open = ui_dock_test_bottom(&tiles_n, &dock_w, &handle) && ui_dock_test_menu_kept() > 0 && !ui_dock_test_bottom_card();
                    shot("dock-bottom-menu");
                    cui_input_mouse_move(ui, 8, hy - 300);   /* the pointer far off the Dock and its menu */
                    at = yc_now(); hstep = 32; break;
                }
                if (hstep == 32) {
                    cui_input_mouse_move(ui, 8, hy - 300);
                    if (yc_now() - at < 0.8) break;
                    menu_away = ui_dock_test_bottom(&tiles_n, &dock_w, &handle) && ui_dock_test_menu_kept() > 0;   /* the menu open: it stays */
                    downs = 0;
                    at = yc_now(); hstep = 33; break;
                }
                if (hstep == 33) {   /* ↓ four times, a frame each (its fourth item, its initials), then ↵ */
                    cui_input_mouse_move(ui, 8, hy - 300);
                    if (downs < 4) { cui_input_key(ui, CUI_KEY_DOWN, true, 0); cui_input_key(ui, CUI_KEY_DOWN, false, 0); downs++; break; }
                    cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0);
                    at = yc_now(); hstep = 34; break;
                }
                if (hstep == 34) {
                    cui_input_mouse_move(ui, 8, hy - 300);
                    if (yc_now() - at < 0.9) break;
                    ui_dock_test_menu_kept();
                    menu_picked = ui_dock_test_bottom(&tiles_n, &dock_w, &handle) && ui_dock_test_menu_kept() == 0;   /* picked, the pointer away: still up */
                    cui_input_mouse_move(ui, hx, hy);   /* back on it, then away: it goes */
                    at = yc_now(); hstep = 35; break;
                }
                if (hstep == 35) {
                    cui_input_mouse_move(ui, hx, hy);
                    if (yc_now() - at < 0.3) break;
                    hy -= 300;   /* away from both */
                    cui_input_mouse_move(ui, hx, hy);
                    at = yc_now(); hstep = 4; break;
                }
                if (hstep == 4) {
                    cui_input_mouse_move(ui, hx, hy);
                    if (STILL_WAITING(ui_dock_test_bottom(&tiles_n, &dock_w, &handle), at, 10)) break;
                    bottom_shut = 1;
                    ui_pref_set(PREF_DOCK_BENCH, 2);   /* auto: the sidebar hidden, the bottom; shown, the rail */
                    M.sidebar_shown = false;
                    at = yc_now(); hstep = 5; break;
                }
                if (hstep == 5) {
                    if (STILL_WAITING(ui_dock_mode(ui) != UI_DOCK_BOTTOM, at, 5)) break;
                    M.sidebar_shown = true;
                    at = yc_now(); hstep = 6; break;
                }
                if (hstep == 6) {
                    bool wide = ui_dock_rail_fits(ui);   /* (the Dock's own rule: the rail's width taken) */
                    if (STILL_WAITING(ui_dock_mode(ui) != (wide ? UI_DOCK_RAIL : UI_DOCK_BOTTOM), at, 5)) break;   /* (narrow: it floats, the bottom) */
                    autoflip = 1;
                    cui_input_mouse_move(ui, 2, 2);
                    ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
                    phase = 18; break;
                }
                break;
            }
            if (phase == 18) {   /* D6: the projects' pictures */
                static int pstep;
                static int64_t p0, p1;
                if (!p0) for (int i = 0; i < M.nprojects; i++) {
                    if (M.projects[i].path && strstr(M.projects[i].path, "/dock-00")) p0 = M.projects[i].id;
                    if (M.projects[i].path && strstr(M.projects[i].path, "/dock-01")) p1 = M.projects[i].id;
                }
                ui_picture a = ui_project_picture(ui, p0, 64, YC_PRIO_VISIBLE), b = ui_project_picture(ui, p1, 64, YC_PRIO_VISIBLE);
                if (pstep == 0) { at = yc_now(); pstep = 1; break; }
                if (pstep == 1) {   /* found in its folder; the one past 2 MB passed over for the next */
                    if (STILL_WAITING(a.state != UI_PIC_READY || b.state != UI_PIC_READY, at, 10)) break;
                    pic_found = 1;
                    int count = 0;
                    pic_bytes = ui_project_pictures_bytes(&count) > 0 && count >= 2;
                    ui_cmd(CMD_PROJECT_ICON, p0, 0, "-", NULL, 0, 0);   /* its initials */
                    at = yc_now(); pstep = 2; break;
                }
                if (pstep == 2) {
                    if (STILL_WAITING(a.state != UI_PIC_ERROR, at, 10)) break;
                    pic_initials = 1;
                    ui_cmd(CMD_PROJECT_ICON, p0, 0, NULL, NULL, 0, 0);   /* found in its folder again */
                    at = yc_now(); pstep = 3; break;
                }
                if (pstep == 3) {
                    if (STILL_WAITING(a.state != UI_PIC_READY, at, 10)) break;
                    pic_again = 1;
                    pstep = 4;
                }
                ui_pref_set(PREF_DOCK_IDE, 0);
                for (int i = 0; i < M.nprojects; i++)
                    if (M.projects[i].path && strstr(M.projects[i].path, "/dock-")) ui_cmd(CMD_REMOVE_PROJECT, M.projects[i].id, 0, NULL, NULL, 0, 0);
                fprintf(stderr, "selftest: dock made=%d rail=%d virt=%d card=%d moved=%d c_none=%d a_off=%d a_on=%d\n",
                        made, rail, virt, card, moved, c_none, a_off, a_on);
                fprintf(stderr, "selftest: dock bottom open=%d all=%d kept=%d card=%d shut=%d auto=%d\n", bottom_open, bottom_all, bottom_kept, bottom_card, bottom_shut, autoflip);
                fprintf(stderr, "selftest: dock bottom menu open=%d away=%d picked=%d\n", menu_open, menu_away, menu_picked);
                fprintf(stderr, "selftest: dock build_ms=%.3f\n", build_ms);
                fprintf(stderr, "selftest: dock pictures found=%d bytes=%d initials=%d again=%d\n", pic_found, pic_bytes, pic_initials, pic_again);
                clear_env("YCODE_SELFTEST_DOCK");
            }
            S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_LAYOUTBENCH") && yc_now() - S.step_t > 1.5) {
            /* batch 14 B1, the workbench (docs/design/product/layout-bench.md): A's sidebar with its view switch, the page
             * alone (shot bench-page); a file opened from the tree: the editor beside the page (bench-file); its last tab
             * closed: the panel closes; the sidebar hidden (bench-nosidebar); C and back: as it was. Its sidebar: the Bots,
             * the threads, then the project's row and the files (order); the edge under the threads dragged 20 up:
             * the threads that much lower (drag; a 600 high window has no room for them to grow) */
            static int phase, page, file, closed, views, back, floats = -1, order, drag;
            static float h0, gx, gy;
            static int64_t first;
            bool launcher_shown = false;
            const char *drew = ui_threadpage_test_drew(&launcher_shown);
            if (!t) break;
            switch (phase) {
            case 0:
                first = t->id;
                ui_pref_set(PREF_LAYOUT, LAYOUT_BENCH);
                for (int i = M.ntabs - 1; i >= 0; i--) if (M.tabs[i].kind != TAB_THREAD) ui_tab_close(i);
                M.panel_open = false; M.sidebar_shown = true; M.sidebar_view = VIEW_FILES;
                ui_select_thread(first);
                phase = 1; break;
            case 1: {
                page = !strcmp(drew, "p") && !launcher_shown;
                /* narrow (the split's own rule): the sidebar over the main card, which keeps the window's width; wider: beside it */
                cui_rect sc = cui_get_rect(ui, cui_make_id(ui, "sidebar-card")), mc = cui_get_rect(ui, cui_make_id(ui, "main-card"));
                bool narrow = ui_sidebar_floats(ui, ui_dock_rail_width(ui));
                floats = narrow ? mc.x < sc.x + sc.w : mc.x >= sc.x + sc.w;
                if (!floats) fprintf(stderr, "selftest: layoutbench sidebar x=%.0f w=%.0f main x=%.0f\n", sc.x, sc.w, mc.x);
                shot("bench-page");
                phase = 12; S.step_t = yc_now() - 1.4; break;   /* (the picture alone in its frame) */
            }
            case 12: {   /* the sidebar's order, then a press on the edge under the threads */
                cui_rect bots = cui_get_rect(ui, cui_make_id(ui, "bots-head")), th = cui_get_rect(ui, cui_make_id(ui, "threads-head"));
                cui_rect grip = cui_get_rect(ui, cui_make_id(ui, "bench-threads-grip")), proj = cui_get_rect(ui, cui_make_id(ui, "refresh"));   /* (the files' row: no project button here) */
                order = bots.h > 0 && th.h > 0 && grip.h > 0 && proj.h > 0 && bots.y < th.y && th.y < grip.y && grip.y < proj.y;
                if (!order) fprintf(stderr, "selftest: layoutbench order bots=%.0f threads=%.0f grip=%.0f project=%.0f\n", bots.y, th.y, grip.y, proj.y);
                h0 = ui_sidebar_test_threads_height();
                gx = grip.x + grip.w / 2; gy = grip.y + grip.h / 2;
                cui_input_mouse_move(ui, gx, gy);
                phase = 13; break;
            }
            case 13: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 14; break;
            case 14: cui_input_mouse_move(ui, gx, gy - 10); phase = 15; break;
            case 15: cui_input_mouse_move(ui, gx, gy - 20); phase = 16; break;
            case 16: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 17; break;
            case 17: {
                float h1 = ui_sidebar_test_threads_height();
                drag = fabsf(h0 - 20 - h1) < 2 && fabsf(M.bench_threads_height - h1) < 2;
                if (!drag) fprintf(stderr, "selftest: layoutbench drag h0=%.0f h1=%.0f saved=%.0f\n", h0, h1, M.bench_threads_height);
                M.bench_threads_height = 0;
                phase = 11; break;
            }
            case 11:
                ui_tab_open_file(troot(first), "README.md", false);   /* as a click in the tree does */
                phase = 2; break;
            case 2:
                file = M.panel_open && (strchr(drew, 'P') || strchr(drew, 'M')) && !strchr(drew, 'd');   /* beside the page (covering it in a narrow card), no drawer */
                shot("bench-file");
                phase = 21; S.step_t = yc_now() - 1.4; break;
            case 21:
                M.sidebar_view = VIEW_GIT;   /* the sidebar's view: not the panel's */
                phase = 3; break;
            case 3:
                views = !M.panel_view && M.panel_open;
                M.sidebar_view = VIEW_FILES;
                for (int i = M.ntabs - 1; i >= 0; i--) if (M.tabs[i].kind != TAB_THREAD) ui_tab_close(i);
                phase = 4; break;
            case 4:
                closed = !M.panel_open && !launcher_shown;
                M.sidebar_shown = false;
                phase = 5; break;
            case 5:
                shot("bench-nosidebar");
                phase = 51; S.step_t = yc_now() - 1.4; break;
            case 51:
                M.sidebar_shown = true;
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                phase = 6; break;
            case 6:
                ui_pref_set(PREF_LAYOUT, LAYOUT_BENCH);
                phase = 7; break;
            case 7:
                back = !strcmp(drew, "p") && M.selected == first;
                ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
                fprintf(stderr, "selftest: layoutbench page=%d file=%d views=%d closed=%d back=%d floats=%d order=%d drag=%d\n", page, file, views, closed, back, floats, order, drag);
                if (first) ui_select_thread(first);
                clear_env("YCODE_SELFTEST_LAYOUTBENCH");
                break;
            }
            if (phase != 11 && phase != 21 && phase != 51) S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_TILES") && yc_now() - S.step_t > 1.5) {
            /* batch 14 D2: the tiles' states in the light and the dark look (shots tiles-light, tiles-dark); each moved on
             * to the next state: its animation on its way 0.12 s in (shot tiles-playing); animations off: still, and no
             * frame asked for by the tiles (shot tiles-still); the plain and gradient looks (PREF_DOCK_TILES) in both
             * (shots tiles-plain-light, -dark, tiles-gradient-light, -dark) */
            static int phase, playing, quiet_when_off;
            int moving, asked;
            switch (phase) {
            case 0: gallery.on = true; ui_pref_set(PREF_THEME, 0); phase = 1; S.step_t = yc_now(); break;
            case 1: shot("tiles-light"); ui_pref_set(PREF_THEME, 1); phase = 2; S.step_t = yc_now(); break;
            case 2:
                shot("tiles-dark");
                kit_tile_test(&moving, &asked);
                gallery.changed = GALLERY;
                phase = 3; S.step_t = yc_now() - 1.38; break;   /* 0.12 s */
            case 3:
                kit_tile_test(&moving, &asked);
                playing = moving >= 5;   /* (idle -> not seen ... -> waiting -> idle -> not seen: all play but waiting coming and going; a run ending plays nothing) */
                if (!playing) fprintf(stderr, "selftest: tiles moving=%d asked=%d\n", moving, asked);
                shot("tiles-playing");
                ui_pref_set(PREF_ANIMATIONS, 0);
                phase = 4; S.step_t = yc_now(); break;
            case 4:
                kit_tile_test(&moving, &asked);   /* (since the switch: the frame it took counted) */
                phase = 5; S.step_t = yc_now() - 0.5; break;
            case 5:
                kit_tile_test(&moving, &asked);
                quiet_when_off = moving == 0 && asked == 0;
                if (!quiet_when_off) fprintf(stderr, "selftest: tiles off moving=%d asked=%d\n", moving, asked);
                shot("tiles-still");
                ui_pref_set(PREF_ANIMATIONS, 1);
                ui_pref_set(PREF_DOCK_TILES, KIT_TILE_PLAIN);
                phase = 6; S.step_t = yc_now(); break;
            case 6: shot("tiles-plain-dark"); ui_pref_set(PREF_THEME, 0); phase = 7; S.step_t = yc_now(); break;
            case 7: shot("tiles-plain-light"); ui_pref_set(PREF_DOCK_TILES, KIT_TILE_GRADIENT); phase = 8; S.step_t = yc_now(); break;
            case 8: shot("tiles-gradient-light"); ui_pref_set(PREF_THEME, 1); phase = 9; S.step_t = yc_now(); break;
            case 9: shot("tiles-gradient-dark"); ui_pref_set(PREF_DOCK_TILES, KIT_TILE_SOLID); phase = 10; S.step_t = yc_now(); break;
            default:
                gallery.on = false;
                gallery.changed = 0;
                ui_pref_set(PREF_THEME, 0);
                fprintf(stderr, "selftest: tiles playing=%d quiet_when_off=%d\n", playing, quiet_when_off);
                clear_env("YCODE_SELFTEST_TILES");
                S.step_t = yc_now() - 1.0;
                break;
            }
            break;
        }
        if (getenv("YCODE_SELFTEST_PROJSUM") && yc_now() - S.step_t > 1.0) {
            /* batch 14 D1: EV_PROJECT_SUMMARY: come at start; a request waiting counted and listed; the turn's end to review
             * (12-11: not seen, the window looking elsewhere) with its changes; no longer once looked at (CMD_THREAD_SEEN); a second
             * project moved first and back (CMD_PROJECT_MOVE) */
            static int phase, arrived, waiting, listed, review, unseen, seen, moved, back, pinged = -1, review_listed;
            static int64_t th, p1, p2;
            static double at;
            const char *dir = getenv("YCODE_SELFTEST_PROJSUM");
            if (!t) break;
            ui_project *pr = model_project(p1 ? p1 : t->project);
            ui_thread *w = model_thread(th);
            if (phase == 0) {
                th = t->id; p1 = t->project;
                ui_select_thread(th);
                ui_seen_test(0);
                ui_pref_set(PREF_LAYOUT, LAYOUT_BENCH);   /* D5: the bottom Dock shut: the handle pings once when the request comes */
                ui_pref_set(PREF_DOCK_BENCH, 1);
                ui_dock_test_pings();
                arrived = pr && pr->sum_ver > 0;
                if (pr && pr->path) {   /* the turn writes it again: a change to review */
                    char f[1100];
                    yc_snprintf(f, sizeof f, "%s/mock-output.txt", pr->path);
                    yc_fs_remove(f, NULL);
                }
                ui_cmd(CMD_PROMPT, 0, th, "tools, then the file", NULL, 0, 0);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* the request: counted and listed */
                if (STILL_WAITING(!pr || pr->sum_waiting == 0, at, 30)) break;
                waiting = pr->sum_waiting >= 1;
                char want[40];
                yc_snprintf(want, sizeof want, "%lld\tw\t", (long long)th);
                listed = pr->sum_list && !strncmp(pr->sum_list, want, strlen(want));
                if (w) {
                    ui_ask_option o[UI_ASK_OPTIONS];
                    int n = ui_ask_options(w, o, UI_ASK_OPTIONS);
                    for (int k = 0; k < n; k++) if (o[k].role == UI_ASK_ALLOW) { ui_ask_answer(w, o[k].id); break; }
                }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the turn over, looked at from elsewhere: its changes to review, its end not seen */
                if (STILL_WAITING(!pr || !w || ui_thread_busy(w) || pr->sum_waiting || pr->sum_review == 0 || !w->review.turn, at, 60)) break;   /* (its changes come after its end: the checkpoint) */
                review = pr->sum_review >= 1;
                char want_r[40];   /* 12-11: listed for the card, as one to review */
                yc_snprintf(want_r, sizeof want_r, "%lld\tr\t", (long long)th);
                review_listed = pr->sum_list && strstr(pr->sum_list, want_r) != NULL;
                pinged = ui_dock_test_pings();   /* (counted as the Dock was built, after the request's frame began) */
                unseen = ui_thread_to_review(w);   /* 12-11: the thread's own "not seen" bit makes it one to review */
                ui_seen_test(1);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* looked at */
                if (STILL_WAITING(pr->sum_review != 0 || ui_thread_to_review(w), at, 10)) break;
                seen = 1;
                ui_seen_test(-1);
                if (!dir) { phase = 9; break; }
                ui_cmd(CMD_ADD_PROJECT, 0, 0, dir, NULL, 0, 0);   /* trusted by the test: no dialog */
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* the second one: moved before the first */
                for (int i = 0; i < M.nprojects && !p2; i++) if (M.projects[i].id != p1 && !M.projects[i].bot) p2 = M.projects[i].id;
                if (STILL_WAITING(!p2, at, 10)) break;
                yc_msg *m = yc_msg_new(CMD_PROJECT_MOVE); m->project = p2; m->ver = (uint64_t)p1; yc_core_send(m);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                int i1 = -1, i2 = -1;
                for (int i = 0; i < M.nprojects; i++) { if (M.projects[i].id == p1) i1 = i; if (M.projects[i].id == p2) i2 = i; }
                if (STILL_WAITING(!(i2 >= 0 && i1 >= 0 && i2 < i1), at, 10)) break;
                moved = 1;
                yc_msg *m = yc_msg_new(CMD_PROJECT_MOVE); m->project = p2; m->ver = 0; yc_core_send(m);   /* to the end */
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (STILL_WAITING(!(M.nprojects && M.projects[M.nprojects - 1].id == p2), at, 10)) break;
                back = 1;
                ui_cmd(CMD_REMOVE_PROJECT, p2, 0, NULL, NULL, 0, 0);
                phase = 9; break;
            }
            fprintf(stderr, "selftest: projsum arrived=%d waiting=%d listed=%d review=%d unseen=%d seen=%d moved=%d back=%d\n",
                    arrived, waiting, listed, review, unseen, seen, moved, back);
            fprintf(stderr, "selftest: projsum pinged=%d review_listed=%d\n", pinged, review_listed);
            ui_pref_set(PREF_DOCK_BENCH, 2);
            ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
            clear_env("YCODE_SELFTEST_PROJSUM");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LAYOUTSHOTS") && yc_now() - S.step_t > 1.5) {
            /* batch 14 L0: the window's frame in A and C at rest, animations off, for tools/shot-diff.sh to compare
             * byte for byte before and after the layout refactor (docs/plans/14-layout-dock.md); no terminal (the
             * shell's prompt is the person's) */
            static const char *names[] = { "ls-a-file", "ls-a-search", "ls-a-git", "ls-a-nosidebar", "ls-a-thread", "ls-c-page",
                                           "ls-c-file", "ls-c-drawer", "ls-c-max", "ls-c-nosidebar", "ls-c-launcher" };
            enum { NSHOTS = (int)(sizeof names / sizeof names[0]) };
            static int phase, shots;
            static int64_t first;
            if (!t) break;
            if (phase % 2) {   /* settled since the last change: its picture, alone in this frame */
                shot(names[phase / 2]); shots++;
                phase++; S.step_t = yc_now() - 1.4; break;
            }
            switch (phase / 2) {   /* the change for the next picture */
            case 0:
                first = t->id;
                ui_pref_set(PREF_ANIMATIONS, 0);
                ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
                M.sidebar_shown = true; M.sidebar_view = VIEW_FILES;
                ui_tab_open_file(t->root, "README.md", false);
                break;
            case 1: M.sidebar_view = VIEW_SEARCH; break;
            case 2: M.sidebar_view = VIEW_GIT; break;
            case 3: M.sidebar_view = VIEW_FILES; M.sidebar_shown = false; break;
            case 4: M.sidebar_shown = true; ui_select_thread(first); break;
            case 5: ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD); M.panel_open = false; break;
            case 6: ui_tab_open_file(troot(first), "README.md", false); M.panel_open = true; break;
            case 7: ui_panel_show_view(VIEW_FILES); break;
            case 8: M.panel_view = false; M.panel_max = true; break;
            case 9: M.panel_max = false; M.sidebar_shown = false; break;
            case 10:
                M.sidebar_shown = true;
                for (int i = M.ntabs - 1; i >= 0; i--) if (M.tabs[i].kind != TAB_THREAD) ui_tab_close(i);
                M.panel_open = true;
                break;
            default: ui_pref_set(PREF_LAYOUT, LAYOUT_IDE); M.panel_open = false; ui_pref_set(PREF_ANIMATIONS, 1); break;
            }
            if (phase / 2 < NSHOTS) { phase++; S.step_t = yc_now(); break; }
            fprintf(stderr, "selftest: layoutshots shots=%d\n", shots);
            if (first) ui_select_thread(first);
            clear_env("YCODE_SELFTEST_LAYOUTSHOTS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LAYOUTC") && yc_now() - S.step_t > 1.5) {   /* C: the page, its panel by root, back to A */
            static int phase, page, launch, file, same_kept, swapped, back, fwd, maxed, a_kept, max_grow, max_shrink;
            static float max_grow_moved, max_shrink_moved;
            static bool wt_panel;
            static int64_t first, root0, other, wt, wt_root;
            static double at;
            bool readme = false, launcher_shown = false, thread_tab = false;
            for (int i = 0; i < M.ntabs; i++) {
                if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strcmp(M.tabs[i].path, "README.md")) readme = true;
                if (M.tabs[i].kind == TAB_THREAD && M.tabs[i].thread == M.selected) thread_tab = true;
            }
            ui_tab *act = ui_tab_active();
            bool act_readme = act && act->kind == TAB_FILE && act->path && !strcmp(act->path, "README.md");
            const char *drew = ui_threadpage_test_drew(&launcher_shown);
            if (phase == 0) {
                if (!t) break;
                for (int i = 0; i < M.nthreads && t->worktree; i++) if (!M.threads[i]->worktree && M.threads[i]->project == t->project) { ui_select_thread(M.threads[i]->id); break; }
                phase = 1; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 1) {
                first = t->id; root0 = t->root;
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                for (int i = M.ntabs - 1; i >= 0; i--) if (M.tabs[i].kind != TAB_THREAD) ui_tab_close(i);   /* the root's files and diffs: none, to start */
                M.panel_open = false;
                phase = 2; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 2) { page = !strcmp(drew, "p") && M.selected == first; shot("c-page"); phase = 3; break; }
            if (phase == 3) { ui_panel_toggle(); phase = 4; S.step_t = yc_now() - 1.0; break; }
            if (phase == 4) {
                launch = launcher_shown && strchr(drew, 'P') && strchr(drew, 'p');
                if (!launch) fprintf(stderr, "selftest: layoutc drew=[%s] launcher=%d width=%.0f\n", drew, launcher_shown, cui_viewport_size(ui).x);
                shot("c-launcher"); phase = 5; break;
            }
            if (phase == 5) { ui_tab_open_file(troot(first), "README.md", false); phase = 6; S.step_t = yc_now() - 1.0; break; }
            if (phase == 6) {
                file = act_readme && !launcher_shown && M.panel_open && M.selected == first;
                shot("c-file");
                for (int i = 0; i < M.nthreads && !other; i++) if (M.threads[i]->root == root0 && M.threads[i]->id != first) other = M.threads[i]->id;
                if (other) ui_select_thread(other); else ui_create_thread(t->project, false);
                at = yc_now(); phase = 7; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 7) {
                if (STILL_WAITING(M.selected == first, at, 10)) break;
                other = M.selected;
                same_kept = act_readme && M.panel_open && other != first;
                for (int i = 0; i < M.nthreads && !wt; i++) if (M.threads[i]->root && M.threads[i]->root != root0 && M.threads[i]->project == t->project) { wt = M.threads[i]->id; wt_root = M.threads[i]->root; }
                if (wt) ui_select_thread(wt); else ui_create_thread(t->project, true);
                at = yc_now(); phase = 8; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 8) {
                ui_thread *cur = model_thread(M.selected);
                if (STILL_WAITING((!cur || cur->root == root0), at, 15)) break;
                wt_root = cur ? cur->root : 0;
                bool foreign = false;   /* a tab of the project's own folder among the worktree's */
                for (int i = 0; i < M.ntabs; i++) { ui_thread *o = model_thread(M.tabs[i].thread); foreign |= o && o->root != wt_root; }
                swapped = wt_root && ui_session_root() == wt_root && !foreign;
                shot("c-other-root");
                wt_panel = M.panel_open = !M.panel_open;   /* this root's panel, the other way: kept for it */
                phase = 81; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 81) { ui_nav_back(); phase = 9; S.step_t = yc_now() - 1.0; break; }
            if (phase == 9) {
                back = ui_session_root() == root0 && readme && M.panel_open && M.selected == other;
                ui_nav_forward();
                phase = 91; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 91) {
                fwd = ui_session_root() == wt_root && M.panel_open == wt_panel;
                ui_nav_back();
                phase = 92; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 92) { M.panel_open = true; ui_threadpage_test_squeezed(); ui_threadpage_test_squeeze_span(); M.panel_max = true; phase = 10; S.step_t = yc_now() - 1.0; break; }
            if (phase == 10) { maxed = !strcmp(drew, "M"); max_grow = ui_threadpage_test_squeezed(); max_grow_moved = ui_threadpage_test_squeeze_span(); shot("c-max"); phase = 101; break; }
            if (phase == 101) { M.panel_max = false; phase = 102; S.step_t = yc_now() - 1.0; break; }
            if (phase == 102) { max_shrink = ui_threadpage_test_squeezed(); max_shrink_moved = ui_threadpage_test_squeeze_span(); phase = 11; break; }
            if (phase == 11) { ui_pref_set(PREF_LAYOUT, LAYOUT_IDE); phase = 12; S.step_t = yc_now() - 1.0; break; }
            if (phase == 12) a_kept = readme && thread_tab && act && act->kind == TAB_THREAD && act->thread == M.selected;
            fprintf(stderr, "selftest: layoutc page=%d launcher=%d file=%d same_kept=%d swapped=%d back=%d fwd=%d max=%d a_kept=%d\n",
                    page, launch, file, same_kept, swapped, back, fwd, maxed, a_kept);
            fprintf(stderr, "selftest: layoutc max_frames grow=%d shrink=%d\n", max_grow, max_shrink);   /* the frames on the way, both ways */
            /* and the panel's left end moved on them (a page that kept its width pushed the panel off the card instead) */
            fprintf(stderr, "selftest: layoutc max_moved grow=%d shrink=%d\n", max_grow_moved > 100, max_shrink_moved > 100);
            if (first) ui_select_thread(first);
            clear_env("YCODE_SELFTEST_LAYOUTC");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_ASKCARD") && yc_now() - S.step_t > 1.5) {   /* the request in the composer's place: Esc, then Return; a run of tools folded */
            static int phase, card, esc, enter, rejected, allowed, folded, opened_n, closed_again;
            static int64_t th;
            static double at;
            static unsigned frames0;
            static char label[160], running[160];
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                int64_t was = t->id;
                ui_create_thread(t->project, false);
                th = -was;   /* the one before: the new one is the one selected next */
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                if (th) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = th; m->s1 = yc_strdup("tools, then write the file"); yc_core_send(m); }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2 || phase == 5) {   /* the request: the card takes the composer's place */
                if (STILL_WAITING((!w || !w->ask_seq), at, 15)) break;
                frames0 = ui_chat_test_card_frames();
                at = yc_now(); phase++; S.step_t = yc_now() - 1.2; break;
            }
            if (phase == 3) {
                card = ui_chat_test_card_frames() > frames0;
                int built;   /* the closed run says what runs now: the write waiting for its answer */
                yc_snprintf(running, sizeof running, "%s", ui_chat_test_group(&built));
                shot("ask-card");
                phase = 31; break;
            }
            if (phase == 31) { cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); cui_input_key(ui, CUI_KEY_ESCAPE, false, 0); at = yc_now(); phase = 4; break; }
            if (phase == 4) {   /* rejected: the turn ends, then the second prompt */
                if (STILL_WAITING(w && (w->pending || ui_thread_busy(w)), at, 15)) break;
                esc = ui_chat_test_asks_answered() == 1;
                for (int i = 0; w && i < w->nitems; i++) rejected |= w->items[i].kind == IT_PERMISSION && w->items[i].output && !strcmp(w->items[i].output, "Reject");
                if (th) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = th; m->s1 = yc_strdup("tools again"); yc_core_send(m); }
                at = yc_now(); phase = 5; break;
            }
            if (phase == 6) { cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0); at = yc_now(); phase = 7; break; }
            if (phase == 7) {
                if (STILL_WAITING(w && (w->pending || ui_thread_busy(w)), at, 15)) break;
                enter = ui_chat_test_asks_answered() == 2;
                int n = 0;
                for (int i = 0; w && i < w->nitems; i++) n += w->items[i].kind == IT_PERMISSION && w->items[i].output && !strcmp(w->items[i].output, "Allow once");
                allowed = n == 1;
                phase = 8; S.step_t = yc_now() - 1.2; break;
            }
            if (phase == 8) {   /* both turns' runs folded: six tools a turn, the write among them */
                int built;
                yc_snprintf(label, sizeof label, "%s", ui_chat_test_group(&built));
                folded = built;
                shot("tools-folded");
                ui_chat_test_toggle_group(th);
                phase = 9; S.step_t = yc_now() - 0.5; break;
            }
            if (phase == 9) {
                int open = 0;
                for (int i = 0; w && i < w->nitems; i++) open += w->items[i].fold == 4;   /* FOLD_MEMBER: built under the run's row */
                opened_n = open;
                shot("tools-open");   /* taken as this frame ends: closed again in the next step */
                phase = 91; break;
            }
            if (phase == 91) { ui_chat_test_toggle_group(th); phase = 10; S.step_t = yc_now() - 0.5; break; }
            if (phase == 10) {
                int open = 0;
                for (int i = 0; w && i < w->nitems; i++) open += w->items[i].fold == 4;
                closed_again = open == 0;
            }
            fprintf(stderr, "selftest: askcard card=%d esc=%d rejected=%d enter=%d allowed=%d runs=%d open=%d closed=%d label=%s\n",
                    card, esc, rejected, enter, allowed, folded, opened_n, closed_again, label);
            fprintf(stderr, "selftest: askcard running=%s\n", running);
            clear_env("YCODE_SELFTEST_ASKCARD");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_ASKLONG") && yc_now() - S.step_t > 1.5) {
            /* a request whose command is long (paths with no break in them, forty lines): in C with the panel beside the
             * page, then in a window too low for it, the card stays inside the page and the window, its command scrolls
             * in it (the buttons stay seen) */
            static const int sizes[][2] = { { 1400, 800 }, { 1400, 600 }, { 1400, 600 }, { 1100, 600 }, { 900, 700 } };   /* the third: the page at its least; the last two: no panel */
            static int phase, k, inside = 1, scrolls = 1;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                M.panel_open = true; M.panel_view = false; M.page_width = 560;
                int64_t was = t->id;
                ui_create_thread(t->project, false);
                th = -was;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                if (th) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = th; m->s1 = yc_strdup(getenv("YCODE_SELFTEST_ASKLONG")[0] == '2' ? "long ask unmatched /private" : "long ask /private/tmp/claude-501/-Volumes-WorkSpace-Projects-Idea-ycode--worktrees-t19-Volumes-WorkSpace-Projects-Idea-ycode--worktrees-t19-Volumes-WorkSpace-Projects-Idea-ycode--worktrees-t19/scratchpad/editing_fix.py"); yc_core_send(m); }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING((!w || !w->ask_seq), at, 15)) break;
                k = 0; cui_app_set_size(app, sizes[0][0], sizes[0][1]); at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (yc_now() - at < 1.0) break;
                cui_rect card, area, body, page = ui_threadpage_test_page();
                ui_chat_test_card_fit(&card, &area, &body);
                cui_vec2 vp = cui_viewport_size(ui);
                bool clamped = window_clamped(ui, sizes[k][0], sizes[k][1]);   /* (a screen smaller than the size: not judged) */
                bool beside = page.w > 0 && page.x + page.w < vp.x - 50;   /* the panel beside the page, not over it */
                float right = beside ? page.x + page.w : vp.x;
                bool ok = card.w > 0 && card.x + card.w <= right + 0.5f && area.x + area.w <= right + 0.5f && card.y >= 0 && card.y + card.h <= vp.y + 0.5f
                          && card.h <= area.h * 0.6f;
                bool sc = body.h > 0 && body.h < 40 * 14;   /* the command's forty lines did not fit: it scrolls */
                fprintf(stderr, "selftest: asklong %dx%d page %.0f+%.0f card %.0f,%.0f %.0fx%.0f area %.0fx%.0f body %.0f%s%s%s\n", sizes[k][0], sizes[k][1],
                        page.x, page.w, card.x, card.y, card.w, card.h, area.w, area.h, body.h, ok ? "" : " OUT", sc ? "" : " NOSCROLL", clamped ? " CLAMPED" : "");
                if (clamped) fprintf(stderr, "selftest: window clamped: %dx%d asked, %.0fx%.0f given (asklong)\n", sizes[k][0], sizes[k][1], vp.x, vp.y);
                else {
                    if (!ok) inside = 0;
                    if (!sc) scrolls = 0;
                }
                char name[32];
                yc_snprintf(name, sizeof name, "ask-long-%d", k);
                if (k == 0 || k == 2 || k == 4) shot(name);
                if (++k < (int)(sizeof sizes / sizeof sizes[0])) {
                    if (k == 2) M.page_width = 440;
                    if (k == 3) M.panel_open = false;   /* narrower: the panel would cover the page; the page alone */
                    cui_app_set_size(app, sizes[k][0], sizes[k][1]); at = yc_now(); break;
                }
                phase = 4; break;
            }
            if (phase == 4) { cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); cui_input_key(ui, CUI_KEY_ESCAPE, false, 0); at = yc_now(); phase = 5; break; }
            if (phase == 5 && STILL_WAITING(w && (w->pending || ui_thread_busy(w)), at, 15)) break;
            ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
            M.panel_open = false;
            fprintf(stderr, "selftest: asklong inside=%d scrolls=%d\n", inside, scrolls);
            clear_env("YCODE_SELFTEST_ASKLONG");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_QUESTION") && yc_now() - S.step_t > 1.5) {
            /* the agent's questions (mock-claude's AskUserQuestion: one answer, then any) as a form in the composer's place:
             * "1" chooses the first and goes on, "1" and "3" two of the second, one's own typed beside them, Return answers;
             * the answers come back as the agent's reply. Then long descriptions: the card stays in the pane, Esc skips */
            static int phase, form, went_on, back_ok, skipped, fits, hidden;
            static int64_t th;
            static double at;
            static char reply[512], reply2[256];
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                int64_t was = t->id;
                ui_create_thread(t->project, false);
                th = -was;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                if (th) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = th; m->s1 = yc_strdup("questions please"); yc_core_send(m); }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2 || phase == 8) {
                if (STILL_WAITING((!w || !w->ask_seq || !ui_ask_is_form(w)), at, 15)) break;
                at = yc_now(); phase++; S.step_t = yc_now() - 1.2; break;
            }
            if (phase == 3) {
                form = ui_question_test_at(NULL) == 0;
                shot("question-1");
                phase = 31; break;
            }
            bool codex = getenv("YCODE_SELFTEST_QUESTION")[0] == '2';   /* mock-codex: "2" chooses, the second is a secret typed */
            if (phase == 31) {
                cui_key k = codex ? CUI_KEY_2 : CUI_KEY_1;
                cui_input_key(ui, k, true, 0); cui_input_key(ui, k, false, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* a one-answer question: on to the next a moment after */
                if (yc_now() - at < 0.6) break;
                went_on = ui_question_test_at(NULL) == 1;
                if (!codex) {
                    cui_input_key(ui, CUI_KEY_1, true, 0); cui_input_key(ui, CUI_KEY_1, false, 0);
                    cui_input_key(ui, CUI_KEY_3, true, 0); cui_input_key(ui, CUI_KEY_3, false, 0);
                }
                phase = 41; break;
            }
            if (phase == 41) { ui_question_test_type(w, codex ? "s3cret" : "my own"); phase = 5; S.step_t = yc_now() - 1.2; break; }
            if (phase == 5) { shot(codex ? "question-codex" : "question-2"); phase = 51; break; }
            if (phase == 51) { cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0); at = yc_now(); phase = 6; break; }
            if (phase == 6) {   /* answered: the agent says what it got */
                if (STILL_WAITING(w && (w->pending || ui_thread_busy(w)), at, 15)) break;
                for (int i = w ? w->nitems - 1 : -1; i >= 0 && !reply[0]; i--)
                    if (w->items[i].kind == IT_TEXT && w->items[i].text.len) yc_snprintf(reply, sizeof reply, "%.*s", (int)w->items[i].text.len, w->items[i].text.p);
                if (codex) {   /* (the long form is Claude's); the secret typed is nowhere in the conversation */
                    hidden = 1;
                    for (int i = 0; w && i < w->nitems; i++) if (w->items[i].output && strstr(w->items[i].output, "s3cret")) hidden = 0;
                    phase = 11; break;
                }
                yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = th; m->s1 = yc_strdup("long questions please"); yc_core_send(m);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 9) {   /* long: the card in the pane, its body scrolling; Next is not taken before an answer */
                cui_rect card;
                ui_question_test_at(&card);
                cui_vec2 vp = cui_viewport_size(ui);
                fits = card.h > 0 && card.y + card.h <= vp.y + 0.5f && card.h <= (w->pane_h > 0 ? w->pane_h : vp.y) * 0.6f;
                cui_input_key(ui, CUI_KEY_ENTER, true, 0); cui_input_key(ui, CUI_KEY_ENTER, false, 0);
                shot("question-long");
                phase = 91; S.step_t = yc_now() - 1.2; break;
            }
            if (phase == 91) {
                back_ok = ui_question_test_at(NULL) == 0 && w && w->ask_seq;   /* still the first, still waiting */
                cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); cui_input_key(ui, CUI_KEY_ESCAPE, false, 0);
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {
                if (STILL_WAITING(w && (w->pending || ui_thread_busy(w)), at, 15)) break;
                for (int i = w ? w->nitems - 1 : -1; i >= 0 && !reply2[0]; i--)
                    if (w->items[i].kind == IT_TEXT && w->items[i].text.len) yc_snprintf(reply2, sizeof reply2, "%.*s", (int)w->items[i].text.len, w->items[i].text.p);
                skipped = strstr(reply2, "declined") != NULL;
            }
            fprintf(stderr, "selftest: question form=%d went_on=%d fits=%d held=%d skipped=%d hidden=%d\n", form, went_on, fits, back_ok, skipped, hidden);
            fprintf(stderr, "selftest: question reply=%s\n", reply);
            clear_env("YCODE_SELFTEST_QUESTION");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_WIDECODE") && yc_now() - S.step_t > 1.5) {   /* a tool's output wider than the conversation */
            /* its lines were cut at the block's edge: now the block scrolls sideways, with Shift and the wheel; the plain wheel
             * does not. Shot code-wide (scrolled) */
            static int phase, wide, waited;
            static int64_t th;
            static double at;
            static cui_rect view;
            static float x0, x1, x2;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "wide output", 0, 0);
                th = -t->id;
                ui_chat_test_open_tools(true);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != -th) th = t->id;
                for (int i = 0; w && i < w->nitems; i++)   /* the write: allowed */
                    if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                        yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                        yc_core_send(m);
                        w->items[i].resolved = 1;
                    }
                if (STILL_WAITING(!(w && w->turn_count >= 1 && !ui_thread_busy(w)), at, 20)) break;
                ui_chat_test_toggle_group(th);   /* the run of tool calls (the command, the write) opened */
                ui_chat_test_scroll(0);          /* the conversation's top: the block in view */
                ui_code_test_wide(&view, &x0);   /* (counted afresh from here) */
                phase = 2; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 2) {   /* the output block, wide: the pointer on it, ⌘ and the wheel */
                wide = ui_code_test_wide(&view, &x0);
                if (!wide && ++waited < 30) break;
                cui_input_mouse_move(ui, view.x + view.w / 2, view.y + view.h / 2);
                phase = 3; break;
            }
            if (phase == 3) {   /* the plain wheel over the block: not sideways (where it goes from there: cui's tests, a self test's
                                 * wheel comes in the middle of a frame and only reaches what the frame aimed at) */
                cui_input_scroll(ui, 0, -2);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (yc_now() - at < 0.6) break;
                ui_code_test_wide(&view, &x1);
                cui_input_mouse_move(ui, view.x + view.w / 2, view.y + view.h / 2);
                phase = 5; break;
            }
            if (phase == 5) {   /* Shift and the wheel: sideways */
                cui_input_key(ui, CUI_KEY_NONE, false, CUI_MOD_SHIFT);
                cui_input_scroll(ui, 0, -3);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (yc_now() - at < 0.6) break;
                cui_input_key(ui, CUI_KEY_NONE, false, 0);
                ui_code_test_wide(&view, &x2);
                shot("code-wide");   /* (taken as this frame ends: the rows still open) */
                phase = 7; break;
            }
            ui_chat_test_open_tools(false);
            fprintf(stderr, "selftest: widecode wide=%d plain_kept=%d sideways=%d (%.0f %.0f %.0f)\n", wide > 0, fabsf(x1 - x0) < 0.5f, x2 > x1 + 10, x0, x1, x2);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_WIDECODE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SESSIONAUTO") && yc_now() - S.step_t > 1.5) {
            /* batch 15 AA ("allowed by YCode", docs/design/agent/auto-approve.md) on mock ACP: a thread made with the draft's "_auto"
             * has its write answered by YCode (the card says so, the count is 1, the agent never saw "_auto"); another thread's
             * request waiting is answered the moment the switch goes on, after its confirmation (the mode menu's YCode part shot);
             * a request on the "still ask about" list is not answered; mock Claude's thread is not offered the switch */
            static int phase, drafted, counted, kept_from_agent, menu, asked, at_once, still, claude_off, reviewed;
            static int64_t th, first;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0 || phase == 3) {   /* a thread of mock ACP: "_auto" in its choices (0), none (3) */
                if (!t) break;
                first = t->id;
                M.select_next_new = t->project;
                yc_msg *nm = yc_msg_new(CMD_NEW_THREAD);
                nm->project = t->project;
                nm->s1 = yc_strdup("mock");
                nm->s2 = yc_strdup(phase == 0 ? "write it please" : "write it please, reviewed");   /* (3: agy's review on its request) */
                if (phase == 0) nm->s4 = yc_strdup("{\"" YC_AUTO_OPTION "\":\"1\"}");
                yc_core_send(nm);
                th = -1;
                at = yc_now(); phase++; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != first) th = t->id;
                if (STILL_WAITING(!(w && w->turn_count >= 1 && !ui_thread_busy(w) && pi_said(w, "I wrote")), at, 20)) break;
                bool card = false;
                for (int i = 0; i < w->nitems; i++)
                    card |= w->items[i].kind == IT_PERMISSION && w->items[i].output && strstr(w->items[i].output, "core-session-approved");
                drafted = w->auto_approve && card;
                counted = w->auto_count == 1;
                char *dir = yc_data_dir(), *got = yc_printf("%s/mock-acp-got-auto", dir);
                kept_from_agent = !yc_fs_exists(got);
                free(got); free(dir);
                phase = 3; break;
            }
            if (phase == 4) {   /* the second: its request waits; switched on from its card's ▾ (the composer is not there now) */
                if (th < 0 && t && t->id != first) th = t->id;
                if (STILL_WAITING(!(w && w->ask_seq), at, 20)) break;
                reviewed = w->ask_detail && !strncmp(w->ask_detail, "\x01" "core-acp-review-fallback\n\n", 27);   /* batch 15 AM4: the card's reason */
                at = yc_now(); phase = 41; break;
            }
            if (phase == 41) {   /* the card, faded in */
                if (yc_now() - at < 0.5) break;
                shot("acp-review-ask");
                phase = 42; break;
            }
            if (phase == 42) {
                menu = !w->auto_approve && ui_auto_offered(w);
                ui_auto_click(w);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* its confirmation, faded in */
                if (yc_now() - at < 0.5) break;
                asked = ui_auto_test_asked();
                shot("session-auto-confirm");
                phase = 6; break;
            }
            if (phase == 6) { ui_auto_test_agree(); at = yc_now(); phase = 7; break; }
            if (phase == 7) {   /* answered at once, the turn goes on; then the mode chip's menu with YCode's part */
                if (STILL_WAITING(!(pi_said(w, "I wrote") && !ui_thread_busy(w)), at, 20)) break;
                at_once = w->auto_approve && w->auto_count == 1;
                ui_auto_test_menu(true);
                at = yc_now(); phase = 71; break;
            }
            if (phase == 71) {
                if (yc_now() - at < 0.5) break;
                shot("session-auto-menu");
                phase = 72; break;
            }
            if (phase == 72) {
                cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); cui_input_key(ui, CUI_KEY_ESCAPE, false, 0);
                ui_pref_set_text(PREF_TEXT_STILL_ASK, "Bash, mock-output");   /* the write's title has it: asked again */
                ui_cmd(CMD_PROMPT, 0, w->id, "write it again", NULL, 0, 0);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(!w->ask_seq, at, 20)) break;
                still = w->auto_count == 1;
                yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->ask_seq; m->s1 = pick_allow(w->ask_options); yc_core_send(m);
                ui_pref_set_text(PREF_TEXT_STILL_ASK, NULL);
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {
                if (STILL_WAITING(ui_thread_busy(w), at, 20)) break;
                ui_thread *c = NULL;   /* mock Claude's: not offered */
                for (int i = 0; i < M.nthreads && !c; i++) { const ui_agent *a = model_agent(M.threads[i]->agent); if (a && a->driver && !strcmp(a->driver, "claude")) c = M.threads[i]; }
                ui_thread probe = { .agent = (char *)"mock-claude" };
                claude_off = !ui_auto_offered(c ? c : &probe);
                phase = 10; break;
            }
            fprintf(stderr, "selftest: sessionauto drafted=%d counted=%d kept=%d menu=%d asked=%d at_once=%d still=%d claude_off=%d reviewed=%d\n",
                    drafted, counted, kept_from_agent, menu, asked, at_once, still, claude_off, reviewed);
            clear_env("YCODE_SELFTEST_SESSIONAUTO");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_PIAGENT") && yc_now() - S.step_t > 1.5) {
            /* pi's driver (core/agent/drv_pi.c) on tests/mock_pi.py: a command's output as it prints (each update all of it so
             * far), the model and level pickers; an extension's select as a form ("2" picks Blue); a message steered into a
             * running turn; an extension's confirm left unanswered expires on its own; the model's error ends the turn */
            static int phase, changes, whole, configs, form, picked, steered, expired, failed;
            static size_t last_len;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            const ui_item *cmd = NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_TOOL && w->items[i].loaded && w->items[i].title && strstr(w->items[i].title, "make")) cmd = &w->items[i];
            #define PI_SAID(s) pi_said(w, s)
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-pi", "stream output", 0, 0);
                th = -t->id;
                ui_chat_test_open_tools(true);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (th < 0 && t && t->id != -th) th = t->id;
                if (cmd && cmd->status == CUI_TASK_RUNNING && cmd->output && strlen(cmd->output) != last_len) { last_len = strlen(cmd->output); changes++; }
                if (STILL_WAITING(!(w && w->turn_count >= 1 && !ui_thread_busy(w) && PI_SAID("All 30 steps passed.")), at, 20)) break;
                whole = cmd && cmd->output && strstr(cmd->output, "step 01 of 30") && strstr(cmd->output, "step 30 of 30");
                bool model = false, level = false;
                for (int c = 0; c < w->nconfigs; c++) {
                    const ui_config *cf = &w->configs[c];
                    model |= cf->category && !strcmp(cf->category, "model") && cf->nchoices == 2 && cf->current && !strcmp(cf->current, "mockai/mock-big");
                    level |= cf->category && !strcmp(cf->category, "thought_level") && cf->nchoices == 4;
                }
                configs = model && level;
                shot("pi-live-out");
                ui_cmd(CMD_PROMPT, 0, w->id, "ask me", NULL, 0, 0);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING((!w->ask_seq || !ui_ask_is_form(w)), at, 15)) break;
                if (!form) { form = 1; at = yc_now(); break; }
                if (yc_now() - at < 0.5) break;   /* (faded in) */
                shot("pi-ask");
                cui_input_key(ui, CUI_KEY_2, true, 0); cui_input_key(ui, CUI_KEY_2, false, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(!(PI_SAID("you picked Blue") && !ui_thread_busy(w)), at, 15)) break;
                picked = 1;
                ui_cmd(CMD_PROMPT, 0, w->id, "steady", NULL, 0, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* its turn under way: the message into it */
                if (STILL_WAITING((w->status != TH_RUNNING || yc_now() - at < 0.8), at, 10)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "BANANA", NULL, 1, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                bool row = false;
                for (int i = 0; i < w->nitems; i++) row |= w->items[i].kind == IT_STEER && w->items[i].text.p && !strcmp(w->items[i].text.p, "BANANA");
                if (STILL_WAITING(!(row && PI_SAID("steered: BANANA") && !ui_thread_busy(w)), at, 15)) break;
                steered = !w->nqueue;
                ui_cmd(CMD_PROMPT, 0, w->id, "confirm me", NULL, 0, 0);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {   /* not answered: pi gives up at its timeout, the card expires, the turn goes on */
                if (STILL_WAITING(!(PI_SAID("confirmed=False") && !ui_thread_busy(w)), at, 15)) break;
                expired = !w->ask_seq;
                ui_cmd(CMD_PROMPT, 0, w->id, "fail", NULL, 0, 0);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                bool said = false;
                for (int i = 0; i < w->nitems; i++) said |= w->items[i].kind == IT_ERROR && w->items[i].text.p && strstr(w->items[i].text.p, "mock model refused");
                if (STILL_WAITING(!(said && !ui_thread_busy(w)), at, 15)) break;
                failed = 1;
                phase = 8; break;
            }
            #undef PI_SAID
            ui_chat_test_open_tools(false);
            fprintf(stderr, "selftest: pi grew=%d whole=%d configs=%d form=%d picked=%d steered=%d expired=%d failed=%d (%d changes)\n",
                    changes >= 3, whole, configs, form, picked, steered, expired, failed, changes);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);   /* (its last turn failed on purpose) */
            clear_env("YCODE_SELFTEST_PIAGENT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LIVEOUT") && yc_now() - S.step_t > 1.5) {   /* a Codex command's output as it prints, its last lines */
            static int phase, changes, tails, whole;
            static size_t last_len;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            const ui_item *cmd = NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_TOOL && w->items[i].loaded && w->items[i].title && strstr(w->items[i].title, "make")) cmd = &w->items[i];
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-codex", "stream output", 0, 0);
                th = -t->id;
                ui_chat_test_open_tools(true);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* while it runs: the output grows a few times, the last lines drawn */
                if (th < 0 && t && t->id != -th) th = t->id;
                if (cmd && cmd->status == CUI_TASK_RUNNING && cmd->output && strlen(cmd->output) != last_len) { last_len = strlen(cmd->output); changes++; }
                if (STILL_WAITING(!(w && w->turn_count >= 1 && !ui_thread_busy(w)), at, 20)) break;
                tails = ui_chat_test_live_tails();
                whole = cmd && cmd->output && strstr(cmd->output, "step 01 of 30") && strstr(cmd->output, "step 30 of 30");
                shot("live-out");
                phase = 2; break;
            }
            ui_chat_test_open_tools(false);
            fprintf(stderr, "selftest: liveout grew=%d tail=%d whole=%d (%d changes)\n", changes >= 3, tails > 0, whole, changes);
            clear_env("YCODE_SELFTEST_LIVEOUT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_TOOLVIEW") && yc_now() - S.step_t > 1.5) {   /* tools drawn from their detail: the card's diff, a command whole */
            static int phase, ask, cmds, diffs, stored, about, narrow, reads, fetches, inputs;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {   /* the ACP mock named (a scenario before may have left another agent the last one used) */
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "tools with detail", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the request: its card shows the write's diff */
                if (STILL_WAITING((!w || !w->ask_seq), at, 15)) break;
                phase = 3; S.step_t = yc_now() - 1.2; break;
            }
            if (phase == 3) {
                int c, d;
                ui_tool_test_counts(&c, &d, &ask);
                shot("tool-ask");
                ui_ask_option o[UI_ASK_OPTIONS];
                if (w && ui_ask_options(w, o, UI_ASK_OPTIONS) && o[0].role == UI_ASK_ALLOW) ui_ask_answer(w, o[0].id);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* done: every tool row opened, the run of them too */
                if (STILL_WAITING(w && (w->pending || ui_thread_busy(w)), at, 15)) break;
                for (int i = 0; w && i < w->nitems; i++)
                    if (w->items[i].kind == IT_TOOL && w->items[i].detail && strstr(w->items[i].detail, "+hello from the mock agent")) stored = 1;
                ui_chat_test_open_tools(true);
                ui_chat_test_toggle_group(th);
                phase = 5; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 5) {
                int a, se;
                ui_tool_test_counts(&cmds, &diffs, &a);
                ui_tool_test_more(&reads, &se, &fetches, &inputs);
                about = strstr(ui_chat_test_detail_row(), "Look at ") != NULL;
                narrow = ui_tool_test_cmd_width() > 0 && ui_tool_test_cmd_width() <= UI_CONTENT_WIDTH;   /* a long word wraps in the block */
                shot("tool-view");
                phase = 6; break;
            }
            ui_chat_test_open_tools(false);
            fprintf(stderr, "selftest: toolview ask=%d cmds=%d diffs=%d stored=%d about=%d narrow=%d (%.0f)\n", ask > 0, cmds > 0, diffs > 0, stored, about,
                    narrow, ui_tool_test_cmd_width());
            fprintf(stderr, "selftest: toolview reads=%d fetches=%d inputs=%d\n", reads > 0, fetches > 0, inputs > 0);
            clear_env("YCODE_SELFTEST_TOOLVIEW");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_CONFIG") && yc_now() - S.step_t > 1.5) {   /* the agent's options: model and level one button, the speed a bolt */
            static int phase, listed, label_ok, level_set, fast_set;
            static int64_t th;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                int64_t was = t->id;
                M.select_next_new = t->project;   /* with the agent asked for (a real one: its options for real) */
                ui_cmd(CMD_NEW_THREAD, t->project, 0, getenv("YCODE_AGENT"), NULL, 0, 0);
                th = -was;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* the new one selected: a message, so the agent starts and reports its options */
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                if (th) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = th; m->s1 = yc_strdup("config"); yc_core_send(m); }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its write allowed as it comes; the options in once the session is open */
                for (int i = 0; w && i < w->nitems; i++)
                    if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                        yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                        yc_core_send(m);
                        w->items[i].resolved = 1;
                    }
                if (STILL_WAITING((!w || w->nconfigs < 4 || ui_thread_busy(w)), at, 20)) break;
                int found = 0;
                for (int c = 0; w && c < w->nconfigs; c++)
                    found += w->configs[c].category && (!strcmp(w->configs[c].category, "model") || !strcmp(w->configs[c].category, "thought_level") ||
                                                       !strcmp(w->configs[c].category, "_speed"));
                listed = found == 3;
                S.step_t = yc_now() - 1.0; phase = 3; break;
            }
            if (phase == 3) {   /* built once with them: "Mock Small | Low" */
                label_ok = !strcmp(ui_composer_test_model_label(), "Mock Small | Low");
                shot("config-composer");   /* taken as this frame ends: the choices in the next */
                phase = 31; break;
            }
            if (phase == 31) {
                ui_composer_test_pick(w, "thought_level", 1);
                ui_composer_test_pick(w, "_speed", 1);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* the agent's answer says so */
                bool lv = false, sp = false;
                for (int c = 0; w && c < w->nconfigs; c++) {
                    ui_config *cf = &w->configs[c];
                    if (cf->category && !strcmp(cf->category, "thought_level")) lv = cf->current && !strcmp(cf->current, "medium");
                    if (cf->category && !strcmp(cf->category, "_speed")) sp = cf->current && !strcmp(cf->current, "fast");
                }
                if (STILL_WAITING((!lv || !sp), at, 10)) break;
                level_set = lv; fast_set = sp;
                S.step_t = yc_now() - 1.0; phase = 5; break;
            }
            shot("config-set");
            for (int c = 0; w && c < w->nconfigs; c++)   /* what the agent reported, for a run against a real one */
                fprintf(stderr, "selftest: config option %s (%s) = %s, %d choices\n", w->configs[c].id ? w->configs[c].id : "-",
                        w->configs[c].category ? w->configs[c].category : "-", w->configs[c].current ? w->configs[c].current : "-", w->configs[c].nchoices);
            fprintf(stderr, "selftest: config listed=%d label=%d level=%d fast=%d now=%s\n", listed, label_ok, level_set, fast_set, ui_composer_test_model_label());
            clear_env("YCODE_SELFTEST_CONFIG");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_BACKGROUND") && yc_now() - S.step_t > 1.5) {   /* a shell left running past the turn: listed, then gone */
            static int phase, listed, running_mark, gone, timed;
            static int64_t th;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "run it in the background", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the turn over, the shell still running: one task, the thread not idle in the list */
                if (STILL_WAITING((!w || ui_thread_busy(w) || !w->nbg), at, 10)) break;
                listed = w && w->nbg == 1 && w->bg && strstr(w->bg, "wait a little");
                running_mark = w && !ui_thread_busy(w) && w->nbg > 0;
                if (w) w->tray_open = true;   /* the list open: the task's row says how long it has run */
                phase = 21; S.step_t = yc_now() - 1.0; break;
            }
            if (phase == 21) {
                timed = ui_chat_test_background_timed() > 0;
                shot("background");   /* taken as this frame ends: the list closed in the next step */
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* it ended: none */
                if (w) w->tray_open = false;
                if (STILL_WAITING(w && w->nbg, at, 10)) break;
                gone = w && !w->nbg;
                phase = 4; break;
            }
            fprintf(stderr, "selftest: background listed=%d running=%d gone=%d timed=%d\n", listed, running_mark, gone, timed);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);   /* the scenarios after this one are the mock's */
            clear_env("YCODE_SELFTEST_BACKGROUND");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_BGLIMIT") && yc_now() - S.step_t > 1.5) {   /* a background task's limit, its stop asked twice, how it ended */
            static int phase, limited = -1, asking = -1, ended = -1, timeout_row = -1, timeout_note = -1, gone_row = -1, gone_note = -1;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            #define HAS_NOTE(w, id) has_info_note(w, id)
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "run it in the background with a timeout", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the turn over, the task listed with its limit: the list open */
                if (STILL_WAITING((!w || ui_thread_busy(w) || !w->nbg), at, 10)) break;
                w->tray_open = true;
                phase = 3; S.step_t = yc_now() - 1.3; break;
            }
            if (phase == 3) {
                limited = ui_chat_test_background_limited() > 0;
                ui_chat_test_bg_stop_click(th, "bg1");   /* its stop clicked once: it asks again, nothing stopped */
                shot("bg-limit");
                phase = 4; S.step_t = yc_now() - 1.3; break;
            }
            if (phase == 4) {
                asking = ui_chat_test_bg_stop_asking() && w && w->nbg == 1;
                shot("bg-stop-confirm");
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* killed at its limit (3 s): a row saying so, fading; a note in the conversation */
                if (STILL_WAITING(!w || w->nbg || !w->bg_ended, at, 10)) break;
                phase = 6; S.step_t = yc_now() - 1.3; break;
            }
            if (phase == 6) {
                ended = ui_chat_test_background_ended() > 0;
                timeout_row = w && w->bg_ended && strstr(w->bg_ended, "\t3\t") != NULL;   /* (YC_BG_END_TIMEOUT) */
                timeout_note = HAS_NOTE(w, "core-bg-timeout");
                shot("bg-ended");
                ui_cmd(CMD_PROMPT, 0, th, "run it in the background long", NULL, 0, 0);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {   /* a long one running; going back to the first turn ends the agent's process */
                if (STILL_WAITING(!w || ui_thread_busy(w) || !w->nbg, at, 15)) break;
                ui_revert(w, 1, true);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(!w || w->nbg || !w->bg_ended || !strstr(w->bg_ended, "\t7\t"), at, 10)) break;
                gone_row = w && w->bg_ended && strstr(w->bg_ended, "\t7\t") != NULL;   /* (YC_BG_END_GONE) */
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {   /* its note after the turns the rewind cut, not among them */
                if (STILL_WAITING(!HAS_NOTE(w, "core-bg-gone"), at, 5)) break;
                gone_note = HAS_NOTE(w, "core-bg-gone");
                phase = 10; break;
            }
            #undef HAS_NOTE
            fprintf(stderr, "selftest: bglimit limited=%d asking=%d ended=%d timeout_row=%d timeout_note=%d gone_row=%d gone_note=%d\n",
                    limited, asking, ended, timeout_row, timeout_note, gone_row, gone_note);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);   /* the scenarios after this one are the mock's */
            clear_env("YCODE_SELFTEST_BGLIMIT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SUBAGENT") && yc_now() - S.step_t > 1.5) {   /* a sub-agent (Claude's Agent tool): one row, its steps under it */
            static int phase, one_row, steps_ok, listed, kept, tray_rows, revealed, card_seq, conversation, closed;
            static int64_t th;
            static double at;
            static char said[256];
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {   /* a thread of the scripted Claude Code (tests/mock_claude.py) */
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "look around with a subagent, then answer long", 0, 0);   /* s2: its first message */
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its turn done: the Agent row and nothing of the sub-agent's own as rows */
                if (STILL_WAITING((!w || w->turn_count < 1 || ui_thread_busy(w) || !w->nitems || !w->items[w->nitems - 1].loaded), at, 15)) break;
                int tools = 0;
                const ui_item *agent = NULL;
                for (int i = 0; w && i < w->nitems; i++)
                    if (w->items[i].kind == IT_TOOL) { tools++; if (w->items[i].text.p && !strncmp(w->items[i].text.p, "agent", 5)) agent = &w->items[i]; }
                one_row = tools == 1 && agent;
                if (agent) yc_snprintf(said, sizeof said, "%s", ui_chat_test_phrase(agent));
                steps_ok = agent && strstr(agent->text.p, "Read: README.md") && strstr(agent->text.p, "Bash: ls src")
                        && agent->status == CUI_TASK_DONE;   /* done at its task's end, not at the result that it started */
                /* the list over the composer: it, its 2 steps, its tokens (task_notification's), ended; the row kept them */
                int secs = -1, tok = -1;
                listed = w->nagents == 1 && w->agents[0].steps == 2 && w->agents[0].tokens == 100 && w->agents[0].ended > 0 && agent && w->agents[0].seq == agent->seq;
                kept = agent && sscanf(agent->text.p, "agent\t%d\t%d", &secs, &tok) == 2 && secs >= 0 && tok == 100;
                card_seq = agent ? agent->seq : 0;
                w->tray_open = true;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* open: its row; then to its card, far above the long answer */
                int rows, in_view, open;
                ui_chat_test_agents(&rows, &in_view, &open);
                if (STILL_WAITING(rows < 1, at, 5)) break;
                tray_rows = rows;
                shot("agents-tray");
                ui_chat_open_agent(w, card_seq);   /* as a click on its row: its own conversation beside, its card gone to */
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* the panel open, the card not opened in place (one level, not folded in the conversation) */
                int rows, in_view, open;
                ui_chat_test_agents(&rows, &in_view, &open);
                ui_thread *x = model_sub_thread(w->id, card_seq);
                bool beside = x && w->sub_view == x->id;
                if (STILL_WAITING((!in_view || !beside), at, 5)) break;
                revealed = in_view && beside && !open;
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* its task, its words, its tools with their output */
                ui_thread *x = model_sub_thread(w->id, card_seq);
                bool task = false, words = false;
                int outs = 0;
                for (int i = 0; x && i < x->nitems; i++) {
                    const ui_item *it = &x->items[i];
                    if (!it->loaded) continue;
                    task |= it->kind == IT_USER && it->text.p && strstr(it->text.p, "Read README.md and list src.");
                    words |= it->kind == IT_TEXT && it->text.p && strstr(it->text.p, "Let me look.");
                    outs += it->kind == IT_TOOL && it->status == CUI_TASK_DONE && it->output && (strstr(it->output, "# demo") || strstr(it->output, "main.c"));
                }
                conversation = x && task && words && outs == 2 && x->status == TH_IDLE && ui_chat_test_sub_items() > 0;
                static double ok_at;   /* its fade in over before the shot */
                if (conversation && !ok_at) ok_at = yc_now();
                if (STILL_WAITING((!conversation || yc_now() - ok_at < 0.4), at, 5)) break;
                shot("subagent-conversation");
                phase = 6; break;
            }
            if (phase == 6) {   /* a click on its card again: the panel closes (160 ms), the conversation whole again */
                w->sub_view = 0;
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                if (yc_now() - at < 0.4) break;
                closed = ui_chat_test_sub_items() == 0;
                phase = 8; break;
            }
            fprintf(stderr, "selftest: subagent one_row=%d steps=%d said=%s\n", one_row, steps_ok, said);
            fprintf(stderr, "selftest: subagent listed=%d kept=%d tray=%d revealed=%d conversation=%d closed=%d\n", listed, kept, tray_rows, revealed, conversation, closed);
            /* its thread goes: a new thread takes the newest one's agent, and the scenarios after this one are the mock's */
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_SUBAGENT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_BGAGENT") && yc_now() - S.step_t > 1.5) {   /* G11: a sub-agent left in the background, then a
                                                                                  * turn the agent begins itself; Claude's and Codex's */
            static int round, phase, ran_on, listed, unasked, done, secs, said;
            static int64_t th, project;
            static double at;
            static const char *const who[] = { "mock-claude", "mock-codex" };
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            const ui_item *agent = NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_TOOL && w->items[i].text.p && !strncmp(w->items[i].text.p, "agent", 5)) agent = &w->items[i];
            if (phase == 0) {   /* (the second round: the first one's thread gone, none selected) */
                if (!project && t) project = t->project;
                if (!project) break;
                M.select_next_new = project;
                ui_cmd(CMD_NEW_THREAD, project, 0, who[round], "bgagent: write the docs", 0, 0);
                th = t ? -t->id : 0;
                ran_on = listed = unasked = done = said = 0; secs = -1;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id <= 0 || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its turn over, its sub-agent still working: the row running, listed as running */
                if (STILL_WAITING((!w || w->turn_count < 1 || ui_thread_busy(w) || !agent), at, 10)) break;
                ran_on = agent->status == CUI_TASK_RUNNING;
                listed = w->agents_running == 1;
                shot(round ? "bgagent-codex-after-turn" : "bgagent-after-turn");
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* it ended; the agent went on by itself: running while it speaks, then done */
                if (ui_thread_busy(w)) unasked = 1;
                bool spoke = false;
                for (int i = 0; w && i < w->nitems; i++)
                    if (w->items[i].kind == IT_TEXT && w->items[i].text.p && strstr(w->items[i].text.p, "The sub-agent finished.")) spoke = true;
                if (STILL_WAITING((!w || !spoke || ui_thread_busy(w) || !agent || agent->status == CUI_TASK_RUNNING), at, 15)) break;
                done = agent->status == CUI_TASK_DONE && w->agents_running == 0;
                int tok = -1;
                if (sscanf(agent->text.p, "agent\t%d\t%d", &secs, &tok) < 1) secs = -1;
                said = spoke;
                shot(round ? "bgagent-codex-done" : "bgagent-done");
                phase = 4; break;
            }
            fprintf(stderr, "selftest: bgagent %s ran_on=%d listed=%d unasked=%d done=%d said=%d secs_ok=%d\n", who[round] + 5, ran_on, listed,
                    unasked, done, said, secs >= 2);   /* its time its own (2.5 s), not up to the turn's end */
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            th = 0; phase = 0;
            S.step_t = yc_now() - 1.0;
            if (++round == 2) clear_env("YCODE_SELFTEST_BGAGENT");
            break;
        }
        if (getenv("YCODE_SELFTEST_DRAFTOPTS") && yc_now() - S.step_t > 1.5) {   /* a draft's options: its agent's last ones, chosen, in effect at once */
            static int phase, offered, level, model;
            static int64_t project;
            static int n0;
            static double at;
            if (phase == 0) {
                if (!t) break;
                project = t->project; n0 = M.nthreads;
                ui_new_thread(project, false);
                at = yc_now(); phase = 1; break;
            }
            ui_thread *d = model_draft(project, false);
            if (phase == 1) {   /* the agent's options came (RK_AGENTOPTS): chosen in the draft */
                if (STILL_WAITING((!d || d->nconfigs < 4), at, 10)) break;
                offered = d && d->nconfigs >= 4;
                shot("draft-options");
                phase = 11; break;
            }
            if (phase == 11) {
                if (d) {
                    ui_composer_test_pick(d, "thought_level", 1);
                    if (!getenv("YCODE_DRAFTOPTS_KEEP_MODEL")) ui_composer_test_pick(d, "model", 1);   /* kept: a real agent's second model may cost more */
                    yc_snprintf(ui_draft(d), UI_DRAFT_CAP, "write the file");
                    ui_send_draft(d, NULL);
                }
                at = yc_now(); phase = 2; break;
            }
            ui_thread *w = M.nthreads > n0 ? model_thread(M.selected) : NULL;
            for (int i = 0; w && i < w->nitems; i++)   /* its request answered, so the turn ends */
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            bool lv = false, md = false;
            for (int c = 0; w && c < w->nconfigs; c++) {
                ui_config *cf = &w->configs[c];
                if (cf->id && !strcmp(cf->id, "thought_level")) lv = cf->current && !strcmp(cf->current, "medium");
                if (cf->id && !strcmp(cf->id, "model")) md = cf->current && !strcmp(cf->current, "mock-large");
            }
            if (STILL_WAITING((!lv || !md || ui_thread_busy(w)), at, 20)) break;
            level = lv; model = md;
            for (int c = 0; w && c < w->nconfigs; c++)   /* what the session took (a run against a real agent reads these) */
                fprintf(stderr, "selftest: draftopts option %s = %s\n", w->configs[c].id ? w->configs[c].id : "-", w->configs[c].current ? w->configs[c].current : "-");
            fprintf(stderr, "selftest: draftopts offered=%d level=%d model=%d\n", offered, level, model);
            clear_env("YCODE_SELFTEST_DRAFTOPTS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REALPROBE") && yc_now() - S.step_t > 1.5) {
            /* by hand (docs/testing.md), real agents, no turn and no model called: the agents of YCODE_PROBE (default
             * claude-code,codex-cli; a profile's id too); a draft of each has its models and the thinking levels the probe
             * found (a data dir where they never ran). A profile with its own models is not probed (catalog.c): its list is
             * what shows, its levels models.dev's if it knows them, so its levels are waited for a little, not required */
            static char who[4][64];
            static int nwho, round, phase, models[4], levels[4];
            static int64_t project;
            static double at, md_at;
            if (phase == 0) {
                if (!t) break;
                const char *list = getenv("YCODE_PROBE") && *getenv("YCODE_PROBE") ? getenv("YCODE_PROBE") : "claude-code,codex-cli";
                for (const char *p = list; *p && nwho < 4;) {
                    size_t n = strcspn(p, ",");
                    if (n && n < sizeof who[0]) { memcpy(who[nwho], p, n); who[nwho][n] = 0; nwho++; }
                    p += n + (p[n] == ',');
                }
                project = t->project;
                ui_new_thread(project, false);
                at = yc_now(); md_at = 0; phase = 1; break;
            }
            ui_thread *d = model_draft(project, false);
            const ui_config *md = d ? ui_test_config(d, "model") : NULL, *lv = d ? ui_test_config(d, "thought_level") : NULL;
            if (phase == 1 && round < nwho) {
                if (d) yc_replace(&d->agent, who[round]);
                bool mine = d && d->opts_agent && !strcmp(d->opts_agent, who[round]) && md && md->nchoices >= 1;
                if (mine && !md_at) md_at = yc_now();
                if (STILL_WAITING(!mine || (!lv && yc_now() - md_at < 5), at, 60)) break;
                models[round] = mine ? md->nchoices : 0;
                levels[round] = mine && lv ? lv->nchoices : 0;
                fprintf(stderr, "selftest: realprobe %s model=%s level=%s models=%d levels=%d\n", who[round], mine && md->current ? md->current : "-",
                        mine && lv && lv->current ? lv->current : "-", models[round], levels[round]);
                char name[96];
                yc_snprintf(name, sizeof name, "real-probe-%s", who[round]);
                shot(name);
                if (++round < nwho) { at = yc_now(); md_at = 0; break; }
                phase = 2; break;
            }
            for (int i = 0; i < nwho; i++) fprintf(stderr, "selftest: realprobe %s models=%d levels=%d\n", who[i], models[i], levels[i]);
            clear_env("YCODE_SELFTEST_REALPROBE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_AGENTPICK") && yc_now() - S.step_t > 1.5) {
            /* research/ycode-agent选择与能力探测.html: =1 a never used agent's draft has its models and levels (the catalog's
             * probe, YCODE_PROBE), a model's levels follow it, the person's picks kept, a switch shows the next agent's
             * options and its start takes them; =2 (a restart after =1) a new draft starts from the picks kept */
            static int phase, probed, codex_opts, small_none, back, kept_agent, kept_level, next_opts, next_took, restart_agent, restart_level;
            static int64_t project, th;
            static double at;
            bool second = !strcmp(getenv("YCODE_SELFTEST_AGENTPICK"), "2");
            if (phase == 0) {
                if (!t) break;
                project = t->project;
                ui_new_thread(project, false);
                at = yc_now(); phase = second ? 20 : 1; break;
            }
            ui_thread *d = model_draft(project, false);
            const ui_config *lv = d ? ui_test_config(d, "thought_level") : NULL, *md = d ? ui_test_config(d, "model") : NULL;
            if (phase == 1) {   /* mock-codex never ran here: its catalog from the probe */
                if (d) yc_replace(&d->agent, "mock-codex");
                if (STILL_WAITING(!(md && lv && md->current && !strcmp(md->current, "mock-codex")), at, 20)) break;
                codex_opts = md && lv;
                char path[1024];
                yc_snprintf(path, sizeof path, "%s/mock-claude-probes", getenv("YCODE_DATA_DIR"));
                FILE *f = fopen(path, "r");   /* (a test's own data dir) */
                char line[128] = "";
                if (f) { if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); }
                yc_snprintf(path, sizeof path, "%s/mock-codex-probes", getenv("YCODE_DATA_DIR"));
                FILE *g = fopen(path, "r");
                probed = strstr(line, "settings=none") && g;   /* no settings of the person's read */
                if (g) fclose(g);
                yc_replace(&d->agent, "mock-claude");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* mock-claude: "default" has levels, "small" none */
                if (STILL_WAITING(!(md && md->current && lv && d->opts_agent && !strcmp(d->opts_agent, "mock-claude")), at, 10)) break;
                for (int k = 0; k < md->nchoices; k++) if (!strcmp(md->choices[k].value, "small")) ui_composer_test_pick(d, "model", k);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(lv != NULL, at, 10)) break;
                small_none = !lv;
                for (int k = 0; md && k < md->nchoices; k++) if (!strcmp(md->choices[k].value, "default")) ui_composer_test_pick(d, "model", k);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* back: its levels again; "high" picked, the draft sent */
                if (STILL_WAITING(lv == NULL, at, 10)) break;
                back = lv != NULL;
                for (int k = 0; lv && k < lv->nchoices; k++) if (!strcmp(lv->choices[k].value, "high")) ui_composer_test_pick(d, "thought_level", k);
                yc_snprintf(ui_draft(d), UI_DRAFT_CAP, "remember my picks");
                th = -1;
                ui_send_draft(d, NULL);
                at = yc_now(); phase = 5; break;
            }
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 5) {   /* its turn over (the picks taken), then a new draft */
                if (th < 0 && M.selected > 0) { ui_thread *x = model_thread(M.selected); if (x && x->agent && !strcmp(x->agent, "mock-claude")) th = x->id; }
                if (STILL_WAITING(!(w && w->turn_count >= 1 && !ui_thread_busy(w)), at, 20)) break;
                ui_new_thread(project, false);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (STILL_WAITING(!(d && lv && lv->current && !strcmp(lv->current, "high")), at, 10)) break;
                kept_agent = d && d->agent && !strcmp(d->agent, "mock-claude");
                kept_level = lv && lv->current && !strcmp(lv->current, "high");
                ui_select_thread(th);
                ui_cmd(CMD_SET_AGENT, 0, th, "mock-codex", NULL, 0, 0);   /* it has talked: from its next message */
                at = yc_now(); phase = 7; break;
            }
            const ui_config *wl = w ? ui_test_config(w, "thought_level") : NULL, *wm = w ? ui_test_config(w, "model") : NULL;
            if (phase == 7) {   /* the next agent's options shown before it starts; its level picked */
                if (STILL_WAITING(!(w && w->agent_next && wm && wm->current && !strcmp(wm->current, "mock-codex") && wl), at, 10)) break;
                next_opts = 1;
                shot("agentpick-switch");
                for (int k = 0; k < wl->nchoices; k++) if (!strcmp(wl->choices[k].value, "medium")) ui_composer_test_pick(w, "thought_level", k);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(!(wl && wl->current && !strcmp(wl->current, "medium")), at, 5)) break;
                ui_cmd(CMD_PROMPT, 0, th, "go on", NULL, 0, 0);
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {   /* switched; its session took the level chosen for it */
                if (STILL_WAITING(!(w && w->agent && !strcmp(w->agent, "mock-codex") && w->configs_live && wl && wl->current && !strcmp(wl->current, "medium") && !ui_thread_busy(w)), at, 20)) break;
                next_took = w && w->agent && !strcmp(w->agent, "mock-codex") && wl && wl->current && !strcmp(wl->current, "medium");
                if (!next_took) fprintf(stderr, "selftest: agentpick switch agent=%s live=%d level=%s next=%s busy=%d turns=%d\n", w && w->agent ? w->agent : "-",
                                        w ? w->configs_live : -1, wl && wl->current ? wl->current : "-", w && w->agent_next ? w->agent_next : "-", ui_thread_busy(w), w ? w->turn_count : -1);
                phase = 10; break;
            }
            if (phase == 20) {   /* after a restart: the agent last used (the switch's), mock-claude's level for its model */
                if (STILL_WAITING(!(d && d->agent && md), at, 10)) break;
                restart_agent = !strcmp(d->agent, "mock-codex");
                yc_replace(&d->agent, "mock-claude");
                at = yc_now(); phase = 21; break;
            }
            if (phase == 21) {
                if (STILL_WAITING(!(d && d->opts_agent && !strcmp(d->opts_agent, "mock-claude") && lv && lv->current && !strcmp(lv->current, "high")), at, 10)) break;
                restart_level = 1;
                phase = 22; break;
            }
            if (second) fprintf(stderr, "selftest: agentpick restart agent=%d level=%d\n", restart_agent, restart_level);
            else fprintf(stderr, "selftest: agentpick probed=%d codex=%d small_none=%d back=%d kept_agent=%d kept_level=%d next=%d took=%d\n",
                         probed, codex_opts, small_none, back, kept_agent, kept_level, next_opts, next_took);
            clear_env("YCODE_SELFTEST_AGENTPICK");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_CODEXSUB") && yc_now() - S.step_t > 1.5) {   /* Codex's sub-agents (tests/mock_codex.py): theirs on their rows */
            static int phase, one_text, rows_ok, usage_ok, worked, children, sub_ok, listed;
            static int64_t th;
            static double at;
            static char said[256];
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-codex", "split it with subagents", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the turn over: one reply, whole; a row each sub-agent, its step under it, done */
                bool loaded = w && w->nitems && w->items[w->nitems - 1].loaded;
                if (STILL_WAITING((!w || w->turn_count < 1 || ui_thread_busy(w) || !loaded), at, 15)) break;
                int texts = 0, agents = 0, others = 0, good = 0;
                for (int i = 0; w && i < w->nitems; i++) {
                    const ui_item *it = &w->items[i];
                    if (it->kind == IT_TEXT) { texts++; yc_snprintf(said, sizeof said, "%.*s", (int)it->text.len, it->text.p ? it->text.p : ""); }
                    if (it->kind == IT_USER) worked = it->status > 0;   /* how long the turn worked, on its message */
                    if (it->kind != IT_TOOL) continue;
                    if (it->text.p && !strncmp(it->text.p, "agent", 5)) {
                        agents++;
                        good += strstr(it->text.p, "Read: README.md") && it->status == CUI_TASK_DONE && it->output && strstr(it->output, ": fine.");
                    } else others++;
                }
                one_text = texts == 1 && !strcmp(said, "I split it into two lines. Done.");
                rows_ok = agents == 2 && good == 2 && others == 0;
                usage_ok = w && w->used == 2000 && w->size == 100000;   /* the main thread's, not a sub-agent's */
                shot("codex-subagents");
                int seq = 0;
                for (int i = 0; i < M.nsubs; i++) if (M.subs[i]->parent == w->id) { children++; if (!seq) { seq = M.subs[i]->parent_seq; w->sub_view = M.subs[i]->id; } }
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* a sub-agent's own conversation: its task, its words, its command with output */
                ui_thread *x = w ? model_thread(w->sub_view) : NULL;
                bool task = false, words = false, cmd = false;
                for (int i = 0; x && i < x->nitems; i++) {
                    const ui_item *it = &x->items[i];
                    if (!it->loaded) continue;
                    task |= it->kind == IT_USER && it->text.p && !strncmp(it->text.p, "Check the", 9);
                    words |= it->kind == IT_TEXT && it->text.p && !strncmp(it->text.p, "I own the", 9);
                    cmd |= it->kind == IT_TOOL && it->output && strstr(it->output, "# demo");
                }
                sub_ok = x && task && words && cmd;
                listed = ui_chat_test_sub_list();   /* J19: both above the panel */
                static double ok_at;
                if (sub_ok && !ok_at) ok_at = yc_now();
                if (STILL_WAITING((!sub_ok || yc_now() - ok_at < 0.4), at, 5)) break;
                shot("codex-subagent-conversation");
                phase = 4; break;
            }
            fprintf(stderr, "selftest: codexsub one_text=%d rows=%d usage=%d worked=%d said=%s\n", one_text, rows_ok, usage_ok, worked, said);
            fprintf(stderr, "selftest: codexsub children=%d conversation=%d listed=%d\n", children, sub_ok, listed);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);   /* the scenarios after this one are the mock's */
            clear_env("YCODE_SELFTEST_CODEXSUB");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_MCP_REAL") && yc_now() - S.step_t > 1.5) {   /* a real agent calls list_threads (cheapest settings; costs a turn) */
            static int phase;
            static int64_t th;
            static double at;
            static int answered_seq;
            const char *agent = getenv("YCODE_SELFTEST_MCP_REAL");
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (w && w->ask_seq && w->ask_options && w->ask_seq != answered_seq) {   /* its MCP call's permission, allowed once */
                yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->ask_seq; m->s1 = pick_allow(w->ask_options);
                yc_core_send(m);
                answered_seq = w->ask_seq;
            }
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                const char *choices = !strcmp(agent, "claude-code") ? "{\"model\":\"haiku\",\"thought_level\":\"low\"}" : "{\"thought_level\":\"low\"}";
                yc_msg *m = yc_msg_new(CMD_NEW_THREAD);
                m->project = t->project;
                m->s1 = yc_strdup(agent);
                m->s2 = yc_strdup("Call the list_threads tool of the ycode MCP server once, then reply with only the number of threads it listed.");
                m->s4 = yc_strdup(choices);
                yc_core_send(m);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, 120)) break;
                for (int i = 0; w && i < w->nitems; i++)
                    fprintf(stderr, "  real item kind=%d st=%d [%.120s] [%.80s] out=[%.400s]\n", w->items[i].kind, w->items[i].status, w->items[i].title ? w->items[i].title : "",
                            w->items[i].text.p ? w->items[i].text.p : "", w->items[i].output ? w->items[i].output : "");
                shot("mcp-real");
                phase = 3; break;
            }
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_MCP_REAL");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_MCP") && yc_now() - S.step_t > 1.5) {   /* ycode's MCP service: an agent starts a thread, waits for it, reads it */
            static int phase, used;
            static int64_t th;
            static double at;
            static char said[400];
            static int answered[16][2];   /* the child's requests answered as the person would, from the list's summary */
            for (int k = 0; k < M.nthreads; k++) {
                ui_thread *x = M.threads[k];
                bool done = false;
                for (int a = 0; a < 16; a++) done |= answered[a][0] == (int)x->id && answered[a][1] == x->ask_seq;
                if (!x->ask_seq || !x->ask_options || done) continue;
                yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = x->id; m->seq = x->ask_seq; m->s1 = pick_allow(x->ask_options);
                yc_core_send(m);
                for (int a = 0; a < 16; a++) if (!answered[a][0]) { answered[a][0] = (int)x->id; answered[a][1] = x->ask_seq; break; }
            }
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "use ycode tools", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                const char *reply = NULL;
                for (int i = w ? w->nitems - 1 : -1; i >= 0 && !reply; i--)
                    if (w->items[i].kind == IT_TEXT && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "mcp:")) reply = w->items[i].text.p;
                if (STILL_WAITING(!reply, at, 60)) break;
                yc_snprintf(said, sizeof said, "%s", reply ? reply : "");
                used = strstr(said, "unauth=401 tools=7 listed=1") && !strstr(said, "child=0") && strstr(said, "waited=1 read=1");
                shot("mcp");
                phase = 3; break;
            }
            fprintf(stderr, "selftest: mcp used=%d (%s)\n", used, said);
            for (int k = M.nthreads - 1; k >= 0; k--)   /* the parent and the child it started */
                if (M.threads[k]->id == th || (M.threads[k]->title && strstr(M.threads[k]->title, "child task"))) ui_cmd(CMD_DELETE_THREAD, 0, M.threads[k]->id, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_MCP");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REPORT") && yc_now() - S.step_t > 1.5) {
            /* G41: an agent starts a thread and ends its turn; the thread ends, and a report of it comes to the agent as a
             * message of ycode's (its item says so), which it answers in a turn of its own */
            static int phase, reported, answered_it, waited = -1;
            static int64_t th;
            static double at;
            static int answered[16][2];
            /* =cap (G46): one agent at once: the child waits in its queue while its starter works, and goes after */
            bool cap = !strcmp(getenv("YCODE_SELFTEST_REPORT"), "cap");
            if (cap && phase == 0) { ui_pref_set(PREF_STARTED_AT_ONCE, 1); waited = 0; }
            for (int k = 0; cap && k < M.nthreads; k++)
                if (th > 0 && M.threads[k]->origin == th && M.threads[k]->nqueue > 0 && !ui_thread_busy(M.threads[k])) waited = 1;
            for (int k = 0; k < M.nthreads; k++) {   /* the child's requests answered as the person would */
                ui_thread *x = M.threads[k];
                bool done = false;
                for (int a = 0; a < 16; a++) done |= answered[a][0] == (int)x->id && answered[a][1] == x->ask_seq;
                if (!x->ask_seq || !x->ask_options || done) continue;
                yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = x->id; m->seq = x->ask_seq; m->s1 = pick_allow(x->ask_options);
                yc_core_send(m);
                for (int a = 0; a < 16; a++) if (!answered[a][0]) { answered[a][0] = (int)x->id; answered[a][1] = x->ask_seq; break; }
            }
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", cap ? "start one and go slowly" : "start one and go", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                const ui_item *rep = NULL;
                bool got_it = false;
                for (int i = 0; w && i < w->nitems; i++) {
                    const ui_item *it = &w->items[i];
                    if (it->kind == IT_USER && it->loaded && it->title && !strcmp(it->title, "report")) rep = it;
                    if (rep && it->kind == IT_TEXT && it->loaded && it->text.p && strstr(it->text.p, "Got the report")) got_it = true;
                }
                if (STILL_WAITING((!rep || !got_it || ui_thread_busy(w)), at, 40)) break;
                reported = rep && rep->text.p && strstr(rep->text.p, "which you started, ended its turn") && strstr(rep->text.p, "finished its turn");
                answered_it = got_it && w->turns == 2;
                shot("report");
                phase = 3; break;
            }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: report reported=%d answered=%d waited=%d\n", reported, answered_it, waited);
            if (cap) ui_pref_set(PREF_STARTED_AT_ONCE, 6);
            for (int k = M.nthreads - 1; k >= 0; k--)
                if (M.threads[k]->id == th || (M.threads[k]->title && strstr(M.threads[k]->title, "child task"))) ui_cmd(CMD_DELETE_THREAD, 0, M.threads[k]->id, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_REPORT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_STOPKIDS") && yc_now() - S.step_t > 1.5) {
            /* G44: a thread whose started thread still works (waiting on a permission nobody answers): its stop is asked
             * first, the started one listed, and "stop them too" stops it */
            static int phase, asked, stopped;
            static int64_t th, kid;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL, *k = kid > 0 ? model_thread(kid) : NULL;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "start one and go", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                for (int i = 0; w && i < M.nthreads && !kid; i++) if (M.threads[i]->origin == w->id) kid = M.threads[i]->id;
                if (STILL_WAITING((!k || !ui_thread_busy(k) || ui_thread_busy(w)), at, 20)) break;
                ui_stop_thread(w);
                asked = ui_test_stop_dialog(true);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(ui_thread_busy(k), at, 10)) break;
                stopped = k && !ui_thread_busy(k);
                phase = 4; break;
            }
            fprintf(stderr, "selftest: stopkids asked=%d stopped=%d\n", asked, stopped);
            if (kid > 0) ui_cmd(CMD_DELETE_THREAD, 0, kid, NULL, NULL, 0, 0);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_STOPKIDS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_REVERTFRESH") && yc_now() - S.step_t > 1.5) {
            /* G28: an agent that cannot rewind (the ACP mock) goes back in a new session: the turn after is cut, a note says
             * so, and the next message goes to a new session with the conversation up to there, worded as a restart */
            static int phase, kind, cut, fresh, handed;
            static int64_t th;
            static double at;
            static char old_sid[64];
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            char path[1100], got[8192] = "";
            yc_snprintf(path, sizeof path, "%s/mock-acp-prompt.txt", getenv("YCODE_DATA_DIR"));
            FILE *pf = fopen(path, "r");
            if (pf) { size_t n = fread(got, 1, sizeof got - 1, pf); got[n] = 0; fclose(pf); }
            allow_all(w);
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "fresh one", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, 20)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "fresh two", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING((ui_thread_busy(w) || w->turns < 2 || !strstr(got, "fresh two")), at, 20)) break;
                kind = ui_revert_kind(w, 1);
                sscanf(got, "%*s %63s", old_sid);
                ui_draft(w)[0] = 0;
                ui_revert(w, 1, true);   /* to after the first turn, the files kept */
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                bool noted = false;
                for (int i = 0; i < w->nitems; i++)
                    noted |= w->items[i].kind == IT_INFO && w->items[i].loaded && w->items[i].text.p && strstr(w->items[i].text.p, "core-reverted-fresh");
                if (STILL_WAITING((w->turns != 1 || !noted), at, 10)) break;
                cut = strstr(ui_draft_text(w), "fresh two") != NULL;   /* the message back in the composer */
                ui_draft(w)[0] = 0;
                ui_cmd(CMD_PROMPT, 0, w->id, "fresh three", NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING((!strstr(got, "fresh three") || ui_thread_busy(w)), at, 20)) break;
                char sid[64] = "";
                sscanf(got, "%*s %63s", sid);
                fresh = !strncmp(got, "new ", 4) && strcmp(sid, old_sid);
                handed = strstr(got, "taken back to an earlier point") && strstr(got, "fresh one") && !strstr(got, "[user]\nfresh two");
                if (!fresh || !handed) fprintf(stderr, "selftest: revertfresh got [%.400s]\n", got);
                phase = 6; break;
            }
            fprintf(stderr, "selftest: revertfresh kind=%d cut=%d fresh=%d handed=%d\n", kind, cut, fresh, handed);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_REVERTFRESH");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SWITCHBACK") && yc_now() - S.step_t > 1.5) {
            /* G20/G21: a mock-claude thread switched to another agent and back with no message between: the next message
             * goes as it is (no handoff), to its own session, and its turns can still be rewound */
            static int phase, chosen, plain, revert;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            char path[1100], got[4096] = "";
            yc_snprintf(path, sizeof path, "%s/mock-claude-prompt.txt", getenv("YCODE_DATA_DIR"));
            FILE *pf = fopen(path, "rb");
            if (pf) { size_t n = fread(got, 1, sizeof got - 1, pf); got[n] = 0; fclose(pf); }
            if (!t && phase < 2) break;
            if (phase == 0) {
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "before the switch", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) { if (STILL_WAITING((!t || t->id == -th), at, 10)) break; th = t->id; at = yc_now(); phase = 2; break; }
            if (!w) break;
            if (phase == 2) {
                if (STILL_WAITING((ui_thread_busy(w) || w->turns < 1), at, 15)) break;
                ui_cmd(CMD_SET_AGENT, 0, w->id, "mock", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(!agent_will_be(w, "mock"), at, 10)) break;
                chosen = w->agent && !strcmp(w->agent, "mock-claude");   /* not switched yet */
                ui_cmd(CMD_SET_AGENT, 0, w->id, "mock-claude", NULL, 0, 0);   /* and back */
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(w->agent_next != NULL, at, 10)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "after switching back", NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING((!strstr(got, "after switching back") || ui_thread_busy(w)), at, 15)) break;
                plain = !strcmp(got, "after switching back");
                revert = w->can_revert;
                phase = 6;
            }
            fprintf(stderr, "selftest: switchback chosen=%d plain=%d revert=%d\n", chosen, plain, revert);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_SWITCHBACK");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SWITCH") && yc_now() - S.step_t > 1.5) {   /* a thread's agent switched: the conversation handed to the new one */
            static int phase, switched, handed, plain, sent;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            char path[1100], got[4096] = "";
            yc_snprintf(path, sizeof path, "%s/mock-claude-prompt.txt", getenv("YCODE_DATA_DIR"));
            FILE *pf = fopen(path, "r");
            if (pf) { size_t n = fread(got, 1, sizeof got - 1, pf); got[n] = 0; fclose(pf); }
            if (phase == 0) {
                if (!t) break;
                yc_fs_remove(path, NULL);
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "the first question", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, 15)) break;
                ui_cmd(CMD_SET_AGENT, 0, w->id, "mock-claude", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* G20: chosen, not done: the next message is the new agent's */
                if (STILL_WAITING(!agent_will_be(w, "mock-claude"), at, 10)) break;
                if (yc_now() - at < 0.5) break;
                shot("switch-agent");
                ui_cmd(CMD_PROMPT, 0, w->id, "the follow-up", NULL, 0, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING((!strstr(got, "the follow-up") || ui_thread_busy(w)), at, 15)) break;
                bool noted = false;
                for (int i = 0; i < w->nitems; i++) noted |= w->items[i].kind == IT_INFO && w->items[i].loaded;
                switched = w->agent && !strcmp(w->agent, "mock-claude") && !w->agent_next && noted && !w->can_revert;
                handed = strstr(got, "<<<<\n") && strstr(got, "the first question") && strstr(got, "Mock agent") && strstr(got, "the follow-up") &&
                         strstr(got, "not a new request");   /* G27: fenced, said to be context */
                if (!handed) fprintf(stderr, "selftest: switch got [%.300s]\n", got);
                for (int i = 0; i < w->nitems; i++)   /* G26: the switch's note has what was sent; opened for the shot */
                    if (w->items[i].kind == IT_INFO && w->items[i].input && strstr(w->items[i].input, "the first question")) { sent = 1; w->items[i].open = true; }
                ui_cmd(CMD_PROMPT, 0, w->id, "a third one", NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* only the first message after the switch carries it */
                if (STILL_WAITING((!strstr(got, "a third one") || ui_thread_busy(w)), at, 15)) break;
                plain = !strcmp(got, "a third one");
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) { if (yc_now() - at < 0.8) break; shot("switch-sent"); phase = 7; break; }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: switch switched=%d handed=%d plain=%d sent=%d\n", switched, handed, plain, sent);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_SWITCH");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LOGINS") && yc_now() - S.step_t > 1.5) {
            /* the CLIs' logins from the Accounts page (core/agent/login.c), on the mocks: an account of mock-claude ("la")
             * signed out, its login started (the page's link, the prompt for a code), the code given, signed in (email,
             * plan), logged out; one of mock-codex ("lc"): ChatGPT (it completes on its own), a device code (shown), an
             * API key */
            static int phase, c_out = -1, c_wait = -1, c_in = -1, c_bye = -1, x_in = -1, x_dev = -1, x_key = -1, added = -1, refused = -1, pasted = -1;
            static double at;
            ui_auth *la = model_auth("la", false), *lc = model_auth("lc", false);
            #define AUTH_IS(s, st) ((s) && (s)->state == (st))
            if (phase == 0) { ui_settings_open(SET_PAGE_ACCOUNTS); at = yc_now(); phase = 1; break; }
            if (phase == 1) {   /* the page asks each its state */
                if (STILL_WAITING(!(AUTH_IS(la, YC_AUTH_OUT) && AUTH_IS(lc, YC_AUTH_OUT)), at, 15)) break;
                c_out = AUTH_IS(la, YC_AUTH_OUT);
                ui_agent_auth("la", 1, "claudeai", NULL);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(!(AUTH_IS(la, YC_AUTH_WAITING) && la->url && la->needs_code), at, 15)) break;
                c_wait = AUTH_IS(la, YC_AUTH_WAITING) && la->url && strstr(la->url, "example.test") && la->needs_code;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) { if (yc_now() - at < 0.5) break; shot("login-claude-waiting"); phase = 4; break; }
            if (phase == 4) { ui_agent_auth("la", 2, "good-code", NULL); at = yc_now(); phase = 5; break; }
            if (phase == 5) {
                if (STILL_WAITING(!AUTH_IS(la, YC_AUTH_IN), at, 15)) break;
                c_in = AUTH_IS(la, YC_AUTH_IN) && la->email && !strcmp(la->email, "mock@example.com") && la->plan && !strcmp(la->plan, "max");
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) { if (yc_now() - at < 0.5) break; shot("login-claude-in"); ui_agent_auth("la", 4, NULL, NULL); at = yc_now(); phase = 7; break; }
            if (phase == 7) {
                if (STILL_WAITING(!AUTH_IS(la, YC_AUTH_OUT), at, 15)) break;
                c_bye = AUTH_IS(la, YC_AUTH_OUT);
                ui_agent_auth("lc", 1, "chatgpt", NULL);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(!AUTH_IS(lc, YC_AUTH_IN), at, 15)) break;
                x_in = AUTH_IS(lc, YC_AUTH_IN) && lc->email && !strcmp(lc->email, "mock@example.com") && lc->plan && !strcmp(lc->plan, "plus");
                ui_agent_auth("lc", 4, NULL, NULL);
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {
                if (STILL_WAITING(!AUTH_IS(lc, YC_AUTH_OUT), at, 15)) break;
                ui_agent_auth("lc", 1, "chatgptDeviceCode", NULL);
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {   /* the code to enter, shown while it waits */
                if (STILL_WAITING(!(AUTH_IS(lc, YC_AUTH_WAITING) && lc->user_code) && !AUTH_IS(lc, YC_AUTH_IN), at, 15)) break;
                x_dev = lc && lc->user_code && !strcmp(lc->user_code, "ABCD-1234");
                if (x_dev) shot("login-codex-device");
                at = yc_now(); phase = 11; break;
            }
            if (phase == 11) {
                if (STILL_WAITING(!AUTH_IS(lc, YC_AUTH_IN), at, 15)) break;
                ui_agent_auth("lc", 4, NULL, NULL);
                at = yc_now(); phase = 12; break;
            }
            if (phase == 12) {
                if (STILL_WAITING(!AUTH_IS(lc, YC_AUTH_OUT), at, 15)) break;
                ui_agent_auth("lc", 1, "apiKey", "sk-test");
                at = yc_now(); phase = 13; break;
            }
            if (phase == 13) {
                if (STILL_WAITING(!AUTH_IS(lc, YC_AUTH_IN), at, 15)) break;
                x_key = AUTH_IS(lc, YC_AUTH_IN) && lc->method && !strcmp(lc->method, "apiKey");
                /* an account added from the dialog logs in at once: its login under way, its page's link there */
                char folder[1100];
                yc_snprintf(folder, sizeof folder, "%s/lz", getenv("YCODE_DATA_DIR"));
                ui_account_test_add(ui, "mock-claude", "Login Z", folder, "claudeai");
                at = yc_now(); phase = 14; break;
            }
            if (phase == 14) {
                const ui_agent *z = NULL;
                for (int i = 0; i < M.nagents; i++) if (M.agents[i].name && !strcmp(M.agents[i].name, "Login Z")) z = &M.agents[i];
                ui_auth *za = z ? model_auth(z->id, false) : NULL;
                if (STILL_WAITING(!(AUTH_IS(za, YC_AUTH_WAITING) && za->url), at, 15)) break;
                added = AUTH_IS(za, YC_AUTH_WAITING) && za->url != NULL;
                if (z) { ui_agent_auth(z->id, 3, NULL, NULL); ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, z->id, NULL, 0, 0); }   /* cancelled, removed */
                ui_agent_auth("lm", 1, "chatgpt", NULL);   /* a Codex sign-in whose page cannot reach codex: its address pasted */
                at = yc_now(); phase = 15; break;
            }
            if (phase == 15 || phase == 16 || phase == 17) {
                ui_auth *lm = model_auth("lm", false);
                if (phase == 15) {
                    if (STILL_WAITING(!(AUTH_IS(lm, YC_AUTH_WAITING) && lm->url), at, 15)) break;
                    ui_agent_auth("lm", 2, "https://example.test/not-this-computer?code=x", NULL);   /* not this computer's: refused */
                    at = yc_now(); phase = 16; break;
                }
                if (phase == 16) {
                    if (STILL_WAITING(!(lm && lm->error), at, 10)) break;
                    refused = AUTH_IS(lm, YC_AUTH_WAITING) && lm->error != NULL;
                    shot("login-codex-callback");
                    const char *p = lm && lm->url ? strstr(lm->url, "localhost%3A") : NULL;
                    char cb[200];
                    yc_snprintf(cb, sizeof cb, "http://localhost:%d/auth/callback?code=good&state=s", p ? atoi(p + 12) : 0);
                    ui_agent_auth("lm", 2, cb, NULL);
                    at = yc_now(); phase = 17; break;
                }
                if (STILL_WAITING(!AUTH_IS(lm, YC_AUTH_IN), at, 15)) break;
                pasted = AUTH_IS(lm, YC_AUTH_IN) && lm->email && !strcmp(lm->email, "manual@example.com");
                if (!pasted) fprintf(stderr, "selftest: logins pasted: state=%d email=%s\n", lm ? lm->state : -1, lm && lm->email ? lm->email : "-");
                ui_settings_test_close();
                phase = 18; break;
            }
            #undef AUTH_IS
            fprintf(stderr, "selftest: logins claude_out=%d waiting=%d in=%d out=%d codex_in=%d device=%d key=%d added=%d refused=%d pasted=%d\n", c_out, c_wait,
                    c_in, c_bye, x_in, x_dev, x_key, added, refused, pasted);
            clear_env("YCODE_SELFTEST_LOGINS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_PROVIDERS") && yc_now() - S.step_t > 1.5) {
            /* providers (research/ycode-多账号与多供应商设计.html 7), against a fake API (tests/mock_api.py, key "test-key"): one
             * for Claude Code from an Anthropic face's URL (its list found at the API's /v1/models), two of its three models
             * ticked, saved (agents.json holds the key, 0600), a thread on it (the URL, the key, its first model, the aliases
             * to it); changed with the key left empty (kept), a model added; a wrong key said so; one for Codex (its own
             * model provider on the command line, the key in its environment, its model) */
            static int phase, listed = -1, saved = -1, ran = -1, kept = -1, refused = -1, codex = -1, quota = -1;
            static int64_t th, th2;
            static double at;
            static char id[96], id2[96];
            const char *port = getenv("YCODE_TEST_API_PORT"), *data = getenv("YCODE_DATA_DIR");
            char url[200], path[1100], starts[2000] = "";
            yc_snprintf(url, sizeof url, "http://127.0.0.1:%s/anthropic", port ? port : "1");
            yc_snprintf(path, sizeof path, "%s/mock-claude-starts", data);
            FILE *sf = fopen(path, "r");
            for (char line[500]; sf && fgets(line, sizeof line, sf);) yc_snprintf(starts, sizeof starts, "%s", line);
            if (sf) fclose(sf);
            const ui_agent *fa = NULL, *fc = NULL;
            for (int i = 0; i < M.nagents; i++) {
                if (M.agents[i].url && M.agents[i].name && !strcmp(M.agents[i].name, "Fake")) fa = &M.agents[i];
                if (M.agents[i].url && M.agents[i].name && !strcmp(M.agents[i].name, "FakeCodex")) fc = &M.agents[i];
            }
            ui_thread *w = th > 0 ? model_thread(th) : NULL, *w2 = th2 > 0 ? model_thread(th2) : NULL;
            if (phase == 0) {
                if (!t || !port) { phase = 30; break; }
                yc_fs_remove(path, NULL);
                ui_settings_open(SET_PAGE_ACCOUNTS);   /* the dialog is the Accounts page's: the page first */
                at = yc_now(); phase = 20; break;
            }
            if (phase == 20) {
                if (yc_now() - at < 0.6) break;
                ui_provider_test_fill("mock-claude", 0, "Fake", url, "test-key");
                ui_provider_test_fetch();
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(ui_provider_test_waiting(), at, 20)) break;
                static int pic;   /* 0 the list just in, 1 waiting, 2 taken */
                if (pic == 0) { pic = 1; at = yc_now(); break; }
                if (pic == 1) { if (yc_now() - at < 0.8) break; shot("providers-fetched"); ui_provider_test_presets(); at = yc_now(); pic = 2; break; }   /* taken as the frame ends */
                if (pic == 2) { if (yc_now() - at < 0.6) break; shot("providers-presets"); pic = 3; break; }   /* the presets' menu, scrolling where the window is short */
                ui_settings_test_close();   /* a frame after the picture */
                listed = ui_provider_test_rows() == 3;
                if (!listed) fprintf(stderr, "selftest: providers listed: %d [%s]\n", ui_provider_test_rows(), ui_provider_test_status());
                ui_provider_test_tick(2);
                ui_provider_test_save();
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING((!fa || fa->nmodels != 2), at, 10)) break;
                char ap[1100], *json = NULL;
                yc_snprintf(ap, sizeof ap, "%s/agents.json", data);
                size_t n = 0;
                json = yc_fs_read(ap, 1 << 20, &n);
                uv_fs_t st;
#ifndef _WIN32
                bool priv = uv_fs_stat(NULL, &st, ap, NULL) == 0 && (st.statbuf.st_mode & 0077) == 0;
#else   /* (no mode bits there: the data folder is in the profile, whose ACL is the person's own) */
                bool priv = uv_fs_stat(NULL, &st, ap, NULL) == 0;
#endif
                uv_fs_req_cleanup(&st);
                saved = fa && fa->nmodels == 2 && json && strstr(json, "\"test-key\"") && fa->key_hint && !strstr(fa->key_hint, "test") && priv;
                if (!saved) fprintf(stderr, "selftest: providers saved: agent=%d private=%d hint=%s\n", fa != NULL, priv, fa && fa->key_hint ? fa->key_hint : "-");
                free(json);
                if (fa) yc_snprintf(id, sizeof id, "%s", fa->id);
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, id, "hello provider", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1 || !strstr(starts, " url=")), at, 20)) break;
                char want[300];
                yc_snprintf(want, sizeof want, " url=%s key=1 haiku=fake-pro", url);
                ran = strstr(starts, want) && strstr(starts, " model=fake-pro ");
                if (!ran) fprintf(stderr, "selftest: providers ran: [%s]\n", starts);
                ui_provider_open(id);   /* changed: a model added, the key left empty */
                ui_provider_test_add("fake-max");
                ui_provider_test_save();
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING((!fa || fa->nmodels != 3), at, 10)) break;
                char ap[1100];
                yc_snprintf(ap, sizeof ap, "%s/agents.json", data);
                size_t n = 0;
                char *json = yc_fs_read(ap, 1 << 20, &n);
                kept = fa && fa->nmodels == 3 && json && strstr(json, "\"test-key\"");
                free(json);
                ui_provider_test_fill("mock-claude", 0, "Wrong", url, "not-the-key");
                ui_provider_test_fetch();
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (STILL_WAITING(ui_provider_test_waiting(), at, 20)) break;
                refused = ui_provider_test_rows() == 0 && strstr(ui_provider_test_status(), "401");
                if (!refused) fprintf(stderr, "selftest: providers refused: [%s]\n", ui_provider_test_status());
                char curl[200];
                yc_snprintf(curl, sizeof curl, "http://127.0.0.1:%s/v1", port);
                ui_provider_test_fill("mock-codex", 1, "FakeCodex", curl, "test-key");
                ui_provider_test_fetch();
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                if (STILL_WAITING(ui_provider_test_waiting(), at, 20)) break;
                ui_provider_test_tick(1);
                ui_provider_test_save();
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(!fc, at, 10)) break;
                if (fc) yc_snprintf(id2, sizeof id2, "%s", fc->id);
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, id2, "hello codex provider", 0, 0);
                th2 = -t->id;
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {
                if (STILL_WAITING((!t || t->id == -th2), at, 10)) break;
                th2 = t ? t->id : 0;
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {
                if (STILL_WAITING((!w2 || ui_thread_busy(w2) || w2->turns < 1), at, 20)) break;
                char cp[1100], *cs = NULL, want[300];
                yc_snprintf(cp, sizeof cp, "%s/mock-codex-starts", data);
                size_t n = 0;
                cs = yc_fs_read(cp, 1 << 16, &n);
                yc_snprintf(want, sizeof want, "model_providers.ycode.base_url=\"http://127.0.0.1:%s/v1\"", port);
                codex = cs && strstr(cs, want) && strstr(cs, "model_provider=\"ycode\"") && strstr(cs, "key=1") && strstr(cs, "model=fake-pro");
                if (!codex) {
                    fprintf(stderr, "selftest: providers codex: [%s] thread=%d turns=%d status=%d\n", cs ? cs : "-", w2 != NULL, w2 ? w2->turns : -1, w2 ? w2->status : -1);
                    for (int i = 0; w2 && i < w2->nitems; i++) fprintf(stderr, "  item %d kind=%d %.200s\n", i, w2->items[i].kind, w2->items[i].text.p ? w2->items[i].text.p : "");
                }
                free(cs);
                shot("providers");
                ui_settings_open(SET_PAGE_ACCOUNTS);
                at = yc_now(); phase = 11; break;
            }
            if (phase == 11) { if (yc_now() - at < 0.8) break; shot("providers-settings"); ui_provider_open(id); at = yc_now(); phase = 12; break; }
            if (phase == 12) { if (yc_now() - at < 1.2) break; shot("providers-dialog"); phase = 21; break; }
            if (phase == 21) { ui_provider_test_add_dialog("fake-new"); at = yc_now(); phase = 22; break; }   /* + : one model by its id */
            if (phase == 22) { if (yc_now() - at < 0.6) break; shot("providers-add"); ui_provider_test_add_dialog(NULL); phase = 23; break; }
            if (phase == 23) {   /* batch 13: its quota as new-api's (the token's and the user's wallet, another credential), "Test" */
                ui_provider_test_quota(10, "user-token", "7");
                at = yc_now(); phase = 24; break;
            }
            if (phase == 24) {
                char res[400];
                int r = ui_provider_test_quota_run(res, sizeof res);
                if (STILL_WAITING(r == 0, at, 30)) break;
                quota = r == 1 && res[0];
                if (!quota) fprintf(stderr, "selftest: providers quota: %d [%s]\n", r, res);
                at = yc_now(); phase = 25; break;
            }
            if (phase == 25) { if (yc_now() - at < 0.6) break; shot("providers-quota"); phase = 13; break; }
            if (phase == 13) {   /* closed, the two removed, the threads gone */
                ui_provider_test_save();   /* (unchanged) */
                ui_settings_test_close();
                if (fa) ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, fa->id, NULL, 0, 0);
                if (fc) ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, fc->id, NULL, 0, 0);
                if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
                if (th2 > 0) ui_cmd(CMD_DELETE_THREAD, 0, th2, NULL, NULL, 0, 0);
                phase = 30; break;
            }
            fprintf(stderr, "selftest: providers listed=%d saved=%d ran=%d kept=%d refused=%d codex=%d quota=%d\n", listed, saved, ran, kept, refused, codex, quota);
            clear_env("YCODE_SELFTEST_PROVIDERS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_PROFILES") && yc_now() - S.step_t > 1.5) {
            /* profiles of one CLI (research/ycode-多账号与多供应商设计.html 6): pa and pb keep their sessions in one folder,
             * pc in its own (with a variable from the shell and models of its own), pd lacks its variable. A thread on pa;
             * to pb the session goes on (no handoff, rewinding kept); to pc all of it is handed over; back to pa its own
             * session, and only pc's turn handed over; a model of pc's picked from the menu: to pc, its session, that model */
            static int phase, same = -1, same_revert = -1, full = -1, back = -1, model = -1, missing = -1, host = -1, added = -1, removed = -1;
            static int64_t th;
            static double at;
            static char first[64];
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            char path[1100], got[8192] = "", last[400] = "";
            yc_snprintf(path, sizeof path, "%s/mock-claude-prompt.txt", getenv("YCODE_DATA_DIR"));
            FILE *pf = fopen(path, "r");
            if (pf) { size_t n = fread(got, 1, sizeof got - 1, pf); got[n] = 0; fclose(pf); }
            char spath[1100];
            yc_snprintf(spath, sizeof spath, "%s/mock-claude-starts", getenv("YCODE_DATA_DIR"));
            FILE *sf = fopen(spath, "r");
            int starts = 0;
            for (char line[400]; sf && fgets(line, sizeof line, sf);) { starts++; yc_snprintf(last, sizeof last, "%s", line); }
            if (sf) fclose(sf);
            static int starts_at;
            /* the last start: session, resumed, home, model */
            char sess[64] = "", home[600] = "", mdl[64] = "";
            sscanf(last, "%63s", sess);
            const char *h = strstr(last, " home="), *mo = strstr(last, " model=");
            if (h) sscanf(h + 6, "%599s", home);
            if (mo) sscanf(mo + 7, "%63s", mdl);
            bool resumed = strstr(last, " resume ") != NULL, started = starts > starts_at;
            const char *work = getenv("YCODE_PROFILES_WORK");
            char want[700];
            #define TURN_DONE(w) ((w) && !ui_thread_busy(w) && started && strstr(got, msg))
            static const char *msg = "";
            if (phase == 0) {
                if (!t || !M.nagents) break;
                const ui_agent *pd = model_agent("pd");
                missing = pd && !pd->available && pd->missing && !strcmp(pd->missing, "YCODE_NO_SUCH_VAR");
                yc_fs_remove(path, NULL); yc_fs_remove(spath, NULL);
                M.select_next_new = t->project;
                msg = "first on a";
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "pa", msg, 0, 0);
                th = -t->id;
                starts_at = 0;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(!(TURN_DONE(w) && w->turns >= 1), at, 20)) break;
                yc_snprintf(first, sizeof first, "%s", sess);
                host = strstr(last, " host=0") != NULL;   /* a Claude Code session's variables (this test may run in one) not passed on */
                ui_cmd(CMD_SET_AGENT, 0, w->id, "pb", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(!agent_will_be(w, "pb"), at, 10)) break;
                msg = "second on b";
                starts_at = starts;
                ui_cmd(CMD_PROMPT, 0, w->id, msg, NULL, 0, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(!TURN_DONE(w), at, 20)) break;
                yc_snprintf(want, sizeof want, "%s/cb", work ? work : "");
                same = !strcmp(sess, first) && resumed && !strcmp(home, want) && !strcmp(got, "second on b");
                if (!same) fprintf(stderr, "selftest: profiles same: [%s] [%.200s]\n", last, got);
                same_revert = w->can_revert;
                ui_cmd(CMD_SET_AGENT, 0, w->id, "pc", NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(!agent_will_be(w, "pc"), at, 10)) break;
                msg = "third on c";
                starts_at = starts;
                ui_cmd(CMD_PROMPT, 0, w->id, msg, NULL, 0, 0);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (STILL_WAITING(!TURN_DONE(w), at, 20)) break;
                yc_snprintf(want, sizeof want, "%s/cc", work ? work : "");
                full = strcmp(sess, first) && !resumed && !strcmp(home, want) && strstr(last, " token=1") && strstr(got, "<<<<\n")
                       && strstr(got, "first on a") && strstr(got, "second on b") && !w->can_revert;
                if (!full) fprintf(stderr, "selftest: profiles full: [%s] [%.300s]\n", last, got);
                ui_cmd(CMD_SET_AGENT, 0, w->id, "pa", NULL, 0, 0);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                if (STILL_WAITING(!agent_will_be(w, "pa"), at, 10)) break;
                msg = "fourth on a";
                starts_at = starts;
                ui_cmd(CMD_PROMPT, 0, w->id, msg, NULL, 0, 0);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(!TURN_DONE(w), at, 20)) break;
                yc_snprintf(want, sizeof want, "%s/ca", work ? work : "");
                back = !strcmp(sess, first) && resumed && !strcmp(home, want) && strstr(got, "You are back") && strstr(got, "third on c")
                       && !strstr(got, "first on a") && !strstr(got, "second on b");
                if (!back) fprintf(stderr, "selftest: profiles back: [%s] [%.300s]\n", last, got);
                ui_composer_test_pick_other(w, "pc", "mock-y");   /* pc's second model, from the model menu */
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {
                if (STILL_WAITING(!agent_will_be(w, "pc"), at, 10)) break;
                msg = "fifth on c";
                starts_at = starts;
                ui_cmd(CMD_PROMPT, 0, w->id, msg, NULL, 0, 0);
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {
                if (STILL_WAITING(!TURN_DONE(w), at, 20)) break;
                model = resumed && strcmp(sess, first) && !strcmp(mdl, "mock-y") && strstr(got, "You are back") && strstr(got, "fourth on a")
                        && profile_model_is(w, "mock-y");   /* the thread's model option: the profile's own list, that one in effect */
                if (!model) fprintf(stderr, "selftest: profiles model: [%s] [%.300s]\n", last, got);
                shot("profiles");
                ui_composer_test_open_models("");   /* the menu: pc's own models, then the other profiles' */
                at = yc_now(); phase = 11; break;
            }
            if (phase == 11) {
                if (yc_now() - at < 0.6) break;
                shot("profiles-models");   /* taken as this frame ends: closed in the next */
                phase = 12; break;
            }
            if (phase == 12) { ui_composer_test_open_models(NULL); ui_settings_open(SET_PAGE_ACCOUNTS); at = yc_now(); phase = 13; break; }
            /* the Agent page: the profiles, then "Add an account" */
            if (phase == 13) { if (yc_now() - at < 0.8) break; shot("profiles-settings"); phase = 14; break; }
            if (phase == 14) { ui_settings_test_account(true); at = yc_now(); phase = 15; break; }
            if (phase == 15) { if (yc_now() - at < 0.6) break; shot("profiles-account"); phase = 16; break; }
            if (phase == 16) {   /* an account added from pa: its folder made, its sessions linked to pa's */
                ui_settings_test_account(false);
                ui_settings_test_close();
                char folder[700];
                yc_snprintf(folder, sizeof folder, "%s/ce", work ? work : "");
                ui_agent_account_add("pa", "Profile E", folder);
                at = yc_now(); phase = 17; break;
            }
            if (phase == 17) {
                const ui_agent *e = NULL;
                for (int i = 0; i < M.nagents; i++) if (M.agents[i].name && !strcmp(M.agents[i].name, "Profile E")) e = &M.agents[i];
                if (STILL_WAITING(!e, at, 10)) break;
                char link[700], sh[700], real[1200] = "";
                yc_snprintf(link, sizeof link, "%s/ce/projects", work ? work : "");
                yc_snprintf(sh, sizeof sh, "%s/shared", work ? work : "");
                uv_fs_t a, b;   /* both folders' real paths: the link leads to pa's sessions */
                bool ra = uv_fs_realpath(NULL, &a, link, NULL) == 0, rb = uv_fs_realpath(NULL, &b, sh, NULL) == 0;
                bool linked = ra && rb && !strcmp(a.ptr, b.ptr);
                if (ra) yc_snprintf(real, sizeof real, "%s", (const char *)a.ptr);
                uv_fs_req_cleanup(&a);
                uv_fs_req_cleanup(&b);
                added = e && e->user && e->home && strstr(e->home, "/ce") && linked && e->base && !strcmp(e->base, "mock-claude");
                if (!added) fprintf(stderr, "selftest: profiles added: agent=%d linked=%d [%s]\n", e != NULL, linked, real);
                if (e) ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, e->id, NULL, 0, 0);
                at = yc_now(); phase = 18; break;
            }
            if (phase == 18) {
                bool there = false;
                for (int i = 0; i < M.nagents; i++) there |= M.agents[i].name && !strcmp(M.agents[i].name, "Profile E");
                if (STILL_WAITING(there, at, 10)) break;
                removed = !there;
                phase = 19; break;
            }
            #undef TURN_DONE
            fprintf(stderr, "selftest: profiles same=%d revert=%d full=%d back=%d model=%d missing=%d host=%d added=%d removed=%d\n", same, same_revert, full,
                    back, model, missing, host, added, removed);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_PROFILES");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_PANELFIT") && yc_now() - S.step_t > 1.5) {
            /* C's panel with a Markdown file (its three preview buttons) while the window is made narrower and wider:
             * maximize and close always inside the card (they were cut off when the panel was wider than its room) */
            static const int widths[] = { 1400, 1300, 1250, 1200, 1150, 1100, 1050, 1000, 980, 950, 1250, 1500 };
            static int phase, k, inside = 1, seen = 0;
            static double at;
            if (phase == 0) {
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                M.panel_open = true; M.panel_view = false;
                M.page_width = 718;   /* a wide page: the panel gets what is left */
                for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && strstr(M.tabs[i].path, ".md")) ui_tab_activate(i);
                k = 0; cui_app_set_size(app, widths[0], 800); at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (yc_now() - at < 1.0) break;
                cui_rect close, card;
                ui_threadpage_test_fit(&close, &card);
                bool ok = close.w > 0 && card.w > 0 && close.x + close.w <= card.x + card.w + 0.5f && close.x >= card.x;
                /* (the bar takes the last frame's sizes: under load the second after a resize may not have been frames enough
                 * for it to settle; up to 3 s, then judged) */
                if (!ok && yc_now() - at < 3.0) break;
                if (close.w > 0) seen++;
                cui_vec2 vp = cui_viewport_size(ui);
                fprintf(stderr, "selftest: panelfit at %d viewport %.0f close %.0f+%.0f card %.0f+%.0f%s\n", widths[k], vp.x, close.x, close.w, card.x, card.w, ok ? "" : " OUT");
                if (!ok) inside = 0;
                if (k == 6) shot("panel-fit-narrow");   /* one shot: reading back right after a resize is not safe on Metal */
                if (++k < (int)(sizeof widths / sizeof widths[0])) { cui_app_set_size(app, widths[k], 800); at = yc_now(); break; }
                k = 0; phase = 2; at = yc_now(); break;
            }
            static const float pages[] = { 360, 600, 760, 820, 900, 1000 };   /* the page's divider dragged: the panel down to its least */
            if (phase == 2) {
                if (k == 0 && yc_now() - at < 0.05) { M.page_width = pages[0]; break; }
                if (yc_now() - at < 0.6) break;
                cui_rect close, card;
                ui_threadpage_test_fit(&close, &card);
                bool ok = close.w > 0 && close.x + close.w <= card.x + card.w + 0.5f && close.x >= card.x;
                fprintf(stderr, "selftest: panelfit page %.0f close %.0f+%.0f card %.0f+%.0f%s\n", pages[k], close.x, close.w, card.x, card.w, ok ? "" : " OUT");
                if (!ok) inside = 0;
                if (k == 5) shot("panel-fit-least");
                if (++k < (int)(sizeof pages / sizeof pages[0])) { M.page_width = pages[k]; at = yc_now(); break; }
                phase = 3; break;
            }
            ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
            M.panel_open = false;
            fprintf(stderr, "selftest: panelfit inside=%d seen=%d\n", inside, seen);
            clear_env("YCODE_SELFTEST_PANELFIT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_RELINK") && yc_now() - S.step_t > 1.5) {
            /* the core ended under the window (as "End the background process" does): the window reconnects to a new
             * one, which greets it with the saved state again; its tabs stay as they were (not the saved ones added) */
            static int phase, before = -1, after = -1;
            static double at;
            static uint64_t epoch0;
            if (phase == 0) { before = M.ntabs; epoch0 = ui_res_epoch(); yc_link_end_core(); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (STILL_WAITING(ui_res_epoch() == epoch0, at, 20)) break;   /* reconnected: a new core's epoch */
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) { if (yc_now() - at < 1.5) break; after = M.ntabs; }
            fprintf(stderr, "selftest: relink same=%d reconnected=%d (tabs %d, then %d)\n", before > 0 && after == before, ui_res_epoch() != epoch0, before, after);
            clear_env("YCODE_SELFTEST_RELINK");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_PANELTABS") && yc_now() - S.step_t > 1.5) {
            /* C's panel never shows a conversation: a draft's tab active in A (⌘N) with a file open beside it, then C
             * with its panel open: the panel shows the file (or its launcher), the draft is the page */
            static int phase, file = -1;
            static double at;
            ui_thread *t = model_thread(M.selected);
            if (phase == 0) { if (!t) break; ui_new_thread(t->project, false); at = yc_now(); phase = 1; break; }
            if (phase == 1) {
                if (yc_now() - at < 0.5) break;
                ui_tab *a = ui_tab_active();
                bool draft = a && a->kind == TAB_DRAFT;
                ui_pref_set(PREF_LAYOUT, LAYOUT_THREAD);
                M.panel_open = true; M.panel_view = false;
                if (!draft) fprintf(stderr, "selftest: paneltabs no draft tab\n");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (yc_now() - at < 0.6) break;
                ui_tab *a = ui_tab_active();
                file = !a ? 0 : a->kind == TAB_FILE ? 1 : a->kind == TAB_THREAD || a->kind == TAB_DRAFT ? -1 : 2;
                shot("c-panel-tabs");
                phase = 3; break;
            }
            ui_pref_set(PREF_LAYOUT, LAYOUT_IDE);
            M.panel_open = false;
            fprintf(stderr, "selftest: paneltabs file=%d\n", file);
            clear_env("YCODE_SELFTEST_PANELTABS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_AGENTS") && yc_now() - S.step_t > 1.5) {
            /* the Agents page: each CLI once (no ACP adapters of Claude Code and Codex, no Gemini, Antigravity there);
             * a built-in switched off and on again (agents.json's override, gone again at its defaults); an ACP agent
             * added, given a variable (a secret's value kept when the hint comes back), removed; one on Codex's protocol at
             * a command of its own (the mock's): Codex's driver and mark, its own settings, removed */
            static int phase, once = -1, off = -1, on = -1, added = -1, kept = -1, removed = -1, proto = -1;
            static double at;
            if (phase == 0) {
                int claudes = 0, gem = 0, agy = 0;
                for (int i = 0; i < M.nagents; i++) {
                    const ui_agent *a = &M.agents[i];
                    if (!a->builtin) continue;
                    claudes += a->driver && !strcmp(a->driver, "acp") && a->cmd && (strstr(a->cmd, "claude") || strstr(a->cmd, "codex"));
                    gem += !strcmp(a->id, "gemini");
                    agy += !strcmp(a->id, "antigravity");
                }
                once = !claudes && !gem && agy;
                ui_settings_open(SET_PAGE_AGENTS);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) { if (yc_now() - at < 0.8) break; shot("agents-page"); ui_agent_test_switch("goose"); at = yc_now(); phase = 2; break; }
            const ui_agent *g = model_agent("goose"), *k = NULL;
            for (int i = 0; i < M.nagents; i++) if (M.agents[i].name && !strcmp(M.agents[i].name, "Kimi Test")) k = &M.agents[i];
            if (phase == 2) {
                if (STILL_WAITING(!(g && g->disabled), at, 10)) break;
                off = g && g->disabled && !g->available;
                shot("agents-off");
                ui_agent_test_switch("goose"); at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(g && g->disabled, at, 10)) break;
                on = g && !g->disabled && !g->user;   /* its defaults: the override gone */
                ui_agent_test_new("Kimi Test", "kimi-test-cli", "acp", "acp --yolo");
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(!k, at, 10)) break;
                added = k && !k->builtin && k->user && k->args_text && !strcmp(k->args_text, "acp --yolo") && !k->available;
                if (k) {   /* a key in its variables: the window gets a hint, saving the hint back keeps the key */
                    char id[96]; yc_snprintf(id, sizeof id, "%s", k->id);
                    char *json = yc_printf("{\"id\":\"%s\",\"name\":\"Kimi Test\",\"command\":\"kimi-test-cli\",\"args\":[\"acp\"],\"env\":{\"KIMI_API_KEY\":\"sk-secret-123456\",\"KIMI_MODEL\":\"k2\"}}", id);
                    ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, json, NULL, 3, 0);
                    free(json);
                }
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(!(k && k->env_text && strstr(k->env_text, "KIMI_MODEL=k2")), at, 10)) break;
                if (k) { ui_agent_test_edit(k->id); }
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (yc_now() - at < 0.8) break;
                shot("agents-edit");
                bool hidden = k && k->env_text && !strstr(k->env_text, "sk-secret") && strstr(k->env_text, "KIMI_API_KEY=");
                if (k) ui_agent_test_switch(k->id);   /* sends the hint back: the key stays */
                kept = hidden;
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                if (STILL_WAITING(!(k && k->disabled), at, 10)) break;
                char path[1024]; yc_snprintf(path, sizeof path, "%s/agents.json", getenv("YCODE_DATA_DIR"));
                FILE *f = fopen(path, "rb");
                char buf[16384] = { 0 };
                if (f) { fread(buf, 1, sizeof buf - 1, f); fclose(f); }
                kept = kept && strstr(buf, "sk-secret-123456") && !strstr(buf, "\"goose\"");
                if (k) ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, k->id, NULL, 0, 0);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(k, at, 10)) break;
                removed = !k;
                const ui_agent *mc = model_agent("mock-codex");
                if (mc) ui_agent_test_new("My Codex", mc->cmd, "codex", mc->args_text);
                at = yc_now(); phase = 11; break;
            }
            const ui_agent *mine = NULL;
            for (int i = 0; i < M.nagents; i++) if (M.agents[i].name && !strcmp(M.agents[i].name, "My Codex")) mine = &M.agents[i];
            if (phase == 11) {
                if (STILL_WAITING(!(mine && mine->available), at, 10)) break;
                proto = mine && mine->driver && !strcmp(mine->driver, "codex") && mine->brand && !strcmp(mine->brand, "codex-cli")
                        && !mine->builtin && mine->user && mine->available;
                if (mine) ui_agent_test_edit(mine->id);   /* the dialog with Codex picked */
                at = yc_now(); phase = 12; break;
            }
            if (phase == 12) {
                if (yc_now() - at < 0.8) break;
                shot("agents-proto");
                cui_input_key(ui, CUI_KEY_ESCAPE, true, 0);
                if (mine) ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, mine->id, NULL, 0, 0);
                at = yc_now(); phase = 13; break;
            }
            if (phase == 13) {
                if (STILL_WAITING(mine, at, 10)) break;
                proto = proto && !mine;
                ui_settings_test_close();
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {
                if (yc_now() - at < 0.5) break;
                static int64_t was = -1;
                if (was < 0) { was = 0; for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->turn_count > 0) { ui_tab_open_thread(M.threads[i]->id); break; } at = yc_now(); break; }
                ui_composer_test_agent_menu(); at = yc_now(); phase = 10; break; }   /* each agent with its mark */
            if (phase == 10) { if (yc_now() - at < 0.6) break; shot("agents-menu"); cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); }
            fprintf(stderr, "selftest: agents once=%d off=%d on=%d added=%d kept=%d removed=%d proto=%d\n", once, off, on, added, kept, removed, proto);
            clear_env("YCODE_SELFTEST_AGENTS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_IMPORT") && yc_now() - S.step_t > 1.5) {   /* the agents' own sessions listed, one imported as a thread */
            static int phase, listed, made, marked;
            static double at;
            static int64_t th;
            const char *home = getenv("YCODE_IMPORT_HOME"), *proj = getenv("YCODE_SELFTEST");
            if (phase == 0) {
                if (!home || !proj) { phase = 9; break; }
                char dir[1200], path[1300];
                yc_snprintf(dir, sizeof dir, "%s/.codex/sessions/2026/11/27", home);
                yc_fs_mkdirs(dir, YC_FS_SHARED, NULL);
                yc_snprintf(path, sizeof path, "%s/rollout-test.jsonl", dir);
                FILE *f = fopen(path, "w");
                if (f) {
                    fprintf(f, "{\"type\":\"session_meta\",\"payload\":{\"id\":\"codex-imp-1\",\"cwd\":\"%s\"}}\n", proj);
                    fprintf(f, "{\"type\":\"response_item\",\"payload\":{\"type\":\"message\",\"role\":\"user\",\"content\":[{\"type\":\"input_text\",\"text\":\"older codex session\"}]}}\n");
                    fclose(f);
                    uv_fs_t ut;   /* a minute older: both written in the same second, the list's order would be a toss-up */
                    double old = (double)time(NULL) - 60;
                    uv_fs_utime(NULL, &ut, path, old, old, NULL);
                    uv_fs_req_cleanup(&ut);
                }
                yc_snprintf(dir, sizeof dir, "%s/.claude/projects/-proj", home);
                yc_fs_mkdirs(dir, YC_FS_SHARED, NULL);
                yc_snprintf(path, sizeof path, "%s/claude-imp-1.jsonl", dir);
                f = fopen(path, "w");
                if (f) {   /* written second: the newest */
                    fprintf(f, "{\"type\":\"user\",\"cwd\":\"%s\",\"sessionId\":\"claude-imp-1\",\"message\":{\"content\":\"fix the build\"}}\n", proj);
                    fprintf(f, "{\"type\":\"assistant\",\"sessionId\":\"claude-imp-1\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"Looking.\"},"
                               "{\"type\":\"tool_use\",\"id\":\"t1\",\"name\":\"Bash\",\"input\":{\"command\":\"make\"}}]}}\n");
                    fprintf(f, "{\"type\":\"user\",\"sessionId\":\"claude-imp-1\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"tool_use_id\":\"t1\",\"content\":\"ok\"}]}}\n");
                    fprintf(f, "{\"type\":\"ai-title\",\"aiTitle\":\"Imported build fix\",\"sessionId\":\"claude-imp-1\"}\n");
                    fprintf(f, "{\"type\":\"assistant\",\"sessionId\":\"claude-imp-1\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"Fixed.\"}]}}\n");
                    fclose(f);
                }
                ui_import_open();
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(ui_import_test(false) < 2, at, 10)) break;
                listed = ui_import_test(false);
                shot("import-list");
                phase = 2; break;
            }
            if (phase == 2) { ui_import_test(true); at = yc_now(); phase = 3; break; }
            if (phase == 3) {
                ui_thread *found = NULL;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->title && !strcmp(M.threads[i]->title, "Imported build fix")) found = M.threads[i];
                if (STILL_WAITING((!found || found->nitems < 4), at, 10)) break;
                made = found && found->nitems == 4 && found->turns == 1 && !strcmp(found->agent, "claude-code");
                if (found) th = found->id;
                if (!made && found) fprintf(stderr, "selftest: import n=%d turns=%d agent=%s\n", found->nitems, found->turns, found->agent);
                shot("import-thread");
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* listed again, marked as imported */
                ui_import_test(false);
                if (STILL_WAITING(!marked, at, 10)) { marked = ui_import_marked("claude-imp-1") == th && th; if (!marked) break; }
                phase = 9; break;
            }
            fprintf(stderr, "selftest: import listed=%d made=%d marked=%d\n", listed, made, marked);
            if (ui_import_is_open()) ui_import_open_set(false);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_IMPORT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_COMPOSE") && yc_now() - S.step_t > 1.5) {   /* Up / Down history, a quote, stashes, long text pasted to a file */
            static int phase, hist, quoted, stashed, big, dense;
            static int64_t th;
            static double at;
            static int had;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "first message", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, 15)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "second message", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                int loaded = 0;
                for (int i = 0; i < w->nitems; i++) loaded += w->items[i].kind == IT_USER && w->items[i].loaded;
                const ui_res *pr = ui_res_use(ui_rkey(RK_PROMPTS, w->project), YC_PRIO_VISIBLE);   /* the project's, for a new conversation */
                bool listed = pr->blob && strstr(pr->blob, "second message") && strstr(pr->blob, "first message");
                if (STILL_WAITING((loaded < 2 || ui_thread_busy(w) || w->turns < 2 || !listed), at, 15)) break;
                ui_draft(w)[0] = 0;
                ui_composer_test_history(w, -1); int a1 = !strcmp(ui_draft(w), "second message");
                ui_composer_test_history(w, -1); int a2 = !strcmp(ui_draft(w), "first message");
                /* past the thread's own: the project's other conversations' (earlier scenarios'), or it stays when there are none */
                ui_composer_test_history(w, -1); int a3 = ui_draft(w)[0] != 0;
                if (strcmp(ui_draft(w), "first message")) ui_composer_test_history(w, 1);
                a3 = a3 && !strcmp(ui_draft(w), "first message");
                ui_composer_test_history(w, 1);  int a4 = !strcmp(ui_draft(w), "second message");
                ui_composer_test_history(w, 1);  int a5 = !ui_draft(w)[0];                       /* past the newest: empty */
                yc_snprintf(ui_draft(w), UI_DRAFT_CAP, "typed");
                ui_composer_test_history(w, -1); int a6 = !strcmp(ui_draft(w), "typed");           /* something typed: Up is the caret's */
                ui_draft(w)[0] = 0;
                /* a new conversation's draft: the other conversations' messages, newest first */
                ui_thread *d = model_draft(w->project, true);
                int a7 = 0;
                if (d) {
                    ui_draft(d)[0] = 0;
                    ui_composer_test_history(d, -1); a7 = !strcmp(ui_draft(d), "second message");
                    ui_composer_test_history(d, -1); a7 = a7 && !strcmp(ui_draft(d), "first message");
                    ui_composer_test_history(d, 1);  a7 = a7 && !strcmp(ui_draft(d), "second message");
                    ui_composer_test_history(d, 1);  a7 = a7 && !ui_draft(d)[0];
                    ui_draft(d)[0] = 0;
                }
                hist = a1 && a2 && a3 && a4 && a5 && a6 && a7;
                if (!hist) fprintf(stderr, "selftest: compose history %d%d%d%d%d%d%d\n", a1, a2, a3, a4, a5, a6, a7);
                ui_draft(w)[0] = 0;
                ui_chat_test_quote(w, "line a\nline b");   /* a chip, sent before the text under a header */
                yc_snprintf(ui_draft(w), UI_DRAFT_CAP, "why?");
                char *out = ui_composer_outgoing(w);
                quoted = w->nquotes == 1 && !ui_draft(w)[4] && !strcmp(out, "Quoting turn 1:\n> line a\n> line b\n\nwhy?");
                if (!quoted) fprintf(stderr, "selftest: compose quote %d [%s]\n", w->nquotes, out);
                free(out);
                ui_composer_sent(w);
                quoted = quoted && !w->nquotes;
                /* a sent one folds its quotes (the header and "> " lines, a blank line after each), not text that only looks alike */
                static const char two[] = "Quoting turn 1:\n> a\n> b\n\n\xe5\xbc\x95\xe7\x94\xa8\xef\xbc\x9a\n> c\n\nwhy?";
                size_t q1 = ui_chat_test_quoted_len(two), q2 = ui_chat_test_quoted_len("Note:\nnot a quote"), q3 = ui_chat_test_quoted_len("> plain\n");
                if (q1 != sizeof two - 1 - 4 || q2 || q3) { quoted = 0; fprintf(stderr, "selftest: compose quoted_len %zu %zu %zu\n", q1, q2, q3); }
                ui_draft(w)[0] = 0;
                at = yc_now(); phase = 30; break;
            }
            if (phase >= 30 && phase < 40) {   /* a real selection: dragged over the reply, the Quote under it, pressed */
                static float qx0, qx1, qy;
                cui_rect tx, bt;
                bool btn = ui_chat_test_quote_rects(&tx, &bt);
                if (phase == 30) {
                    if (STILL_WAITING(tx.h < 20, at, 5)) break;
                    qx0 = tx.x + 4; qx1 = tx.x + tx.w * 0.6f; qy = tx.y + tx.h - 120;   /* the reply's last words ("mode: ask"), not a tool row's button */
                    cui_input_mouse_move(ui, qx0, qy); phase = 31; break;
                }
                if (phase == 31) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 32; break; }
                if (phase == 32) { cui_input_mouse_move(ui, qx1, qy + 60); phase = 33; break; }
                if (phase == 33) {   /* still dragging: no button yet */
                    static int during;
                    during = btn;
                    if (during) fprintf(stderr, "selftest: compose quote shown while dragging\n");
                    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = yc_now(); phase = during ? 39 : 34; break;
                }
                if (phase == 34) {
                    if (STILL_WAITING(!btn, at, 3)) break;
                    if (!btn) { phase = 39; break; }
                    if (bt.y < qy) fprintf(stderr, "selftest: compose quote button above the selection (%.0f < %.0f)\n", bt.y, qy);
                    if (bt.y < qy) { phase = 39; break; }
                    shot("compose-quote");
                    cui_input_mouse_move(ui, bt.x + bt.w / 2, bt.y + bt.h / 2); phase = 35; break;
                }
                if (phase == 35) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 36; break; }
                if (phase == 36) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = yc_now(); phase = 37; break; }
                if (phase == 37) {
                    if (STILL_WAITING(!w->nquotes, at, 2)) break;
                    char *out = ui_composer_outgoing(w);
                    quoted = quoted && w->nquotes == 1 && !strncmp(w->quotes[0].text, "mode: ask", 9) && w->quotes[0].seq > 0 && w->quotes[0].turn == 2
                             && strstr(out, "Quoting turn 2:\n> mode: ask");
                    if (!quoted) fprintf(stderr, "selftest: compose quote by the button %d [%s] seq=%d turn=%d\n", w->nquotes, out, w->nquotes ? w->quotes[0].seq : -1, w->nquotes ? w->quotes[0].turn : -1);
                    free(out);
                    cui_input_mouse_move(ui, 2, 2);
                    at = yc_now(); phase = 38; break;
                }
                if (phase == 38) {   /* quoted: the button goes, the chip is over the text */
                    if (yc_now() - at < 0.5) break;
                    if (btn) { quoted = 0; fprintf(stderr, "selftest: compose quote button stayed\n"); }
                    shot("compose-quote-chip");   /* (taken after this frame: the chip cleared at 40) */
                    phase = 40; break;
                }
                quoted = 0;   /* 39: failed on the way */
                if (!btn) fprintf(stderr, "selftest: compose quote: no button after the drag (text %.0f,%.0f %.0fx%.0f)\n", tx.x, tx.y, tx.w, tx.h);
                cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
                phase = 40; break;
            }
            if (phase == 40) {
                ui_composer_sent(w);
                ui_draft(w)[0] = 0;
                yc_snprintf(ui_draft(w), UI_DRAFT_CAP, "Quoting turn 1:\n> line a\n> line b\n\n");
                char quote[64];
                yc_snprintf(quote, sizeof quote, "%s", ui_draft(w));
                ui_composer_test_stash(w, true);
                int s1 = !ui_draft(w)[0] && ui_composer_stashed(w) == 1;
                yc_snprintf(ui_draft(w), UI_DRAFT_CAP, "other draft");
                ui_composer_test_stash(w, false);   /* the quote back, "other draft" stashed in its place */
                stashed = s1 && !strcmp(ui_draft(w), quote) && ui_composer_stashed(w) == 1;
                ui_composer_test_stash(w, false);
                stashed = stashed && !strcmp(ui_draft(w), "other draft") && ui_composer_stashed(w) == 1;
                had = w->nattach;
                static char text[9001];
                memset(text, 'x', 9000);
                text[9000] = 0;
                ui_composer_test_paste_text(w, text);
                shot("compose-stash");
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(w->nattach <= had, at, 10)) break;
                const char *p = w->nattach > had ? w->attach[w->nattach - 1] : "";
                FILE *f = fopen(p, "rb");
                long size = -1;
                if (f) { fseek(f, 0, SEEK_END); size = ftell(f); fclose(f); }
                big = strstr(p, "pasted-") && strstr(p, ".txt") && size == 9000;
                ui_pref_set(PREF_TOOL_DENSITY, 1);
                at = yc_now(); phase = 5; break;
            }
            if (phase >= 5 && phase <= 7) {   /* the density: the finished tool calls go, then the thoughts, then all back */
                if (yc_now() - at < 0.3) break;
                int tools = 0, tools_gone = 0, thoughts = 0, thoughts_gone = 0;
                for (int i = 0; i < w->nitems; i++) {
                    const ui_item *it = &w->items[i];
                    if (it->kind == IT_TOOL) { tools++; tools_gone += it->gone && it->fold == FOLD_HIDDEN_TEST; }
                    if (it->kind == IT_THOUGHT) { thoughts++; thoughts_gone += it->gone; }
                }
                static int ok5, ok6;
                if (phase == 5) { ok5 = tools && tools_gone == tools && thoughts && !thoughts_gone; shot("compose-density"); ui_pref_set(PREF_TOOL_DENSITY, 2); }
                if (phase == 6) { ok6 = tools_gone == tools && thoughts_gone == thoughts; ui_pref_set(PREF_TOOL_DENSITY, 0); }
                if (phase == 7) { dense = ok5 && ok6 && !tools_gone && !thoughts_gone; if (!dense) fprintf(stderr, "selftest: compose density %d %d %d/%d %d/%d\n", ok5, ok6, tools_gone, tools, thoughts_gone, thoughts); }
                at = yc_now(); phase++; break;
            }
            fprintf(stderr, "selftest: compose history=%d quote=%d stash=%d big=%d density=%d\n", hist, quoted, stashed, big, dense);
            if (w) { ui_draft(w)[0] = 0; while (w->nattach) { free(w->attach[w->nattach - 1]); w->nattach--; } ui_composer_test_stash(w, false); ui_draft(w)[0] = 0; }
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_COMPOSE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_MDSELECT") && yc_now() - S.step_t > 1.5) {   /* a reply with every markdown block, selected from top to bottom */
            static int phase;
            static int64_t th;
            static double at;
            static float x0, y0, x1, y1;
            static bool ok_all;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "rich markdown", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) { if (STILL_WAITING((!t || t->id == -th), at, 10)) break; th = t ? t->id : 0; at = yc_now(); phase = 2; break; }
            if (phase == 2) {
                cui_rect tx, bt;
                ui_chat_test_quote_rects(&tx, &bt);
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1 || tx.h < 100), at, 15)) break;
                if (yc_now() - at < 1.0) break;   /* settled, scrolled to the end */
                /* from the reply's top line ("Heading two") to its bottom: the reply ends the text in view. Its top is the reply
                 * item's, not the view's: in a low window a tool row above it is in view, and a press there is that row's */
                int reply = 0;
                for (int i = 0; w && i < w->nitems; i++) if (w->items[i].kind == IT_TEXT) reply = w->items[i].seq;
                float iy = 0, ih = 0;
                bool placed = reply && ui_chat_test_item_y(w->id, reply, &iy, &ih);
                x0 = tx.x + 1; y0 = (placed && iy > tx.y ? iy : tx.y) + 2; x1 = tx.x + tx.w - 2; y1 = tx.y + tx.h - 2;
                shot("mdselect-before");
                cui_input_mouse_move(ui, x0, y0); phase = 3; break;
            }
            if (phase == 3) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 4; break; }
            if (phase >= 4 && phase < 12) { float k = (float)(phase - 3) / 8; cui_input_mouse_move(ui, x0 + (x1 - x0) * k, y0 + (y1 - y0) * k); phase++; break; }
            if (phase == 12) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = yc_now(); phase = 13; break; }
            if (phase == 13) {
                if (yc_now() - at < 0.4) break;
                shot("mdselect");
                const char *sel = ui_chat_test_selection();
                static const char *const want[] = { "Heading two", "inline code", "link", "Name", "alpha", "beta", "quoted line", "first item", "second item", "done task", "int rich", "Last paragraph" };
                int got = 0, n = (int)(sizeof want / sizeof *want);
                for (int i = 0; i < n; i++) { if (strstr(sel, want[i])) got++; else fprintf(stderr, "selftest: mdselect missing [%s]\n", want[i]); }
                fprintf(stderr, "selftest: mdselect %d/%d\n", got, n);
                if (got < n) fprintf(stderr, "selftest: mdselect text <<%s>>\n", sel);
                ok_all = got == n;
                at = yc_now(); phase = 20; break;
            }
            /* drags that start inside: a table cell (alpha) to the next row, then in the code block. The mock's
             * reply is fixed, so its parts are where they are from the text's bottom (the turn's footer) */
            if (phase >= 20 && phase < 40) {
                static const float leg[2][4] = { { 12, -338, 200, -300 }, { 40, -130, 180, -130 } };
                static const char *const want[2][2] = { { "alpha", "beta" }, { "rich", "return" } };
                cui_rect tx, bt;
                ui_chat_test_quote_rects(&tx, &bt);
                int g = (phase - 20) / 10, sub = (phase - 20) % 10;
                float bot = tx.y + tx.h;
                if (sub == 0) { cui_input_mouse_move(ui, tx.x + leg[g][0], bot + leg[g][1]); phase++; break; }
                if (sub == 1) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase++; break; }
                if (sub >= 2 && sub < 6) { float k = (float)(sub - 1) / 4; cui_input_mouse_move(ui, tx.x + leg[g][0] + (leg[g][2] - leg[g][0]) * k, bot + leg[g][1] + (leg[g][3] - leg[g][1]) * k); phase++; break; }
                if (sub == 6) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = yc_now(); phase++; break; }
                if (yc_now() - at < 0.3) break;
                const char *sel = ui_chat_test_selection();
                bool ok = strstr(sel, want[g][0]) && strstr(sel, want[g][1]) && !strstr(sel, "Last paragraph");
                if (!ok) fprintf(stderr, "selftest: mdselect drag in %s <<%s>>\n", g ? "code" : "table", sel);
                if (g == 0) shot("mdselect-table");
                ok_all = ok_all && ok;
                phase = g ? 40 : 30; break;
            }
            if (phase == 40) {
                fprintf(stderr, "selftest: mdselect ok=%d\n", ok_all);
                cui_input_mouse_move(ui, 2, 2);
            }
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_MDSELECT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_TRAYLOOP") && yc_now() - S.step_t > 1.5) {   /* the composer at its tallest, the tray of background tasks opened: nothing flips */
            static int phase, frames, composer_moves, view_moves;
            static int64_t th;
            static double at;
            static float ch0, vh0;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            if (w && phase >= 3 && phase < 6) {   /* (a dozen tasks, the core's summary's shape, kept here each frame: the mock runs none) */
                if (!w->bg || !strstr(w->bg, "fake-")) {
                    yc_buf b = { 0 };
                    for (int k = 0; k < 12; k++) { char l[96]; yc_snprintf(l, sizeof l, "fake-%d\tshell\tnpm run watch %d\t\t\n", k, k); yc_buf_puts(&b, l); }
                    free(w->bg);
                    w->bg = yc_buf_take(&b);
                }
                w->nbg = 12;
                w->tray_open = true;
            }
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "first message", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) { if (STILL_WAITING((!t || t->id == -th), at, 10)) break; th = t ? t->id : 0; at = yc_now(); phase = 2; break; }
            if (phase == 2) {   /* its turn over; a draft of many lines: the composer at its tallest */
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, 15)) break;
                char *d = ui_draft(w);
                d[0] = 0;
                for (int k = 0; k < 60; k++) { size_t l = strlen(d); yc_snprintf(d + l, UI_DRAFT_CAP - l, "line %d of a long draft\n", k); }
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) { if (yc_now() - at < 1.0) break; phase = 4; break; }   /* the tray opened (above), settled */
            cui_rect cr = ui_composer_test_rect();
            float vh = w ? w->view_h : 0;
            if (phase == 4) { ch0 = cr.h; vh0 = vh; frames = 0; phase = 5; break; }
            if (phase == 5) {   /* 60 frames: the composer and the conversation keep their heights */
                if (fabsf(cr.h - ch0) > 0.5f) composer_moves++;
                if (fabsf(vh - vh0) > 0.5f) view_moves++;
                ch0 = cr.h; vh0 = vh;
                cui_request_redraw(ui);
                if (++frames < 60) break;
                shot("tray-loop");
                fprintf(stderr, "selftest: trayloop composer_moves=%d view_moves=%d roomy=%d composer=%.0f view=%.0f pane=%.0f\n", composer_moves, view_moves, vh >= 150, cr.h, vh, w ? w->pane_h : 0);
                phase = 6; break;   /* (the shot is taken after this frame: cleared the next) */
            }
            if (w) { ui_draft(w)[0] = 0; free(w->bg); w->bg = NULL; w->nbg = 0; w->tray_open = false; }
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_TRAYLOOP");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SCROLLHOLD") && yc_now() - S.step_t > 1.5) {   /* a turn with tool calls, followed: the view never moves back down */
            static int phase, frames, downs;
            static int64_t th;
            static double at;
            static float py, pv, worst;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            cui_scroll_info si = ui_chat_test_scroll_info();
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, getenv("YCODE_AGENT") ? getenv("YCODE_AGENT") : "mock", (getenv("YCODE_AGENT") && strcmp(getenv("YCODE_AGENT"), "mock")) ? "Say hi in one short sentence." : "first message", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) { if (STILL_WAITING((!t || t->id == -th), at, 10)) break; th = t ? t->id : 0; at = yc_now(); phase = 2; break; }
            if (phase == 2) {
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, (getenv("YCODE_AGENT") && strcmp(getenv("YCODE_AGENT"), "mock")) ? 120 : 15)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, (getenv("YCODE_AGENT") && strcmp(getenv("YCODE_AGENT"), "mock")) ? "Think it through first. Then read README.md, then src/main.c, then list the files with ls, one tool call at a time, and after each one say in a sentence what you saw. Finish with a short markdown summary that has a small table and a code block." : "now some tools, paced and steady", NULL, 0, 0);
                at = yc_now(); py = -1; phase = 3; break;
            }
            if (phase == 3) {   /* each frame of the turn: followed at the end, the offset only goes up (the view as tall as before) */
                if (w && ui_thread_busy(w) && w->at_bottom && si.view_h > 0) {
                    if (py >= 0 && fabsf(si.view_h - pv) < 0.5f && si.y < py - 0.5f) { downs++; if (py - si.y > worst) worst = py - si.y; }
                    py = si.y; pv = si.view_h; frames++;
                }
                if (STILL_WAITING(!w || w->turns < 2 || ui_thread_busy(w), at, (getenv("YCODE_AGENT") && strcmp(getenv("YCODE_AGENT"), "mock")) ? 240 : 30)) break;
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* over: the room eases away, the view at the content's real end */
                if (yc_now() - at < 1.0) break;
                fprintf(stderr, "selftest: scrollhold frames=%d downs=%d worst=%.0f end=%d\n", frames, downs, worst, si.y + si.view_h >= si.content_h - 1);
            }
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_SCROLLHOLD");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SCROLLFOLLOW") && yc_now() - S.step_t > 1.5) {   /* while a reply streams: the wheel and a trackpad leave the end at once */
            static int phase, tick, small_step, back, held;
            static int64_t th;
            static double at;
            static float y0;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            cui_scroll_info si = ui_chat_test_scroll_info();
            float end = si.content_h - si.view_h;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "first message", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) { if (STILL_WAITING((!t || t->id == -th), at, 10)) break; th = t ? t->id : 0; at = yc_now(); phase = 2; break; }
            if (phase >= 2 && phase <= 3) {   /* two turns done: taller than the view */
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < phase - 1), at, 15)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, phase == 2 ? "second message" : "third message slow", NULL, 0, 0);
                at = yc_now(); phase++; break;
            }
            if (phase == 4) {   /* the slow one streaming, followed, the content past the view */
                bool streaming = w && ui_thread_busy(w) && w->nitems && w->items[w->nitems - 1].kind == IT_TEXT;
                if (STILL_WAITING(!(streaming && w->at_bottom && end > 200 && si.y >= end - 1), at, 20)) break;
                cui_input_mouse_move(ui, 600, 300);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) { y0 = si.y; cui_input_scroll(ui, 0, 1); at = yc_now(); phase = 6; break; }   /* one wheel step up */
            if (phase == 6) {   /* it took, and holds while the reply goes on growing */
                if (yc_now() - at < 0.6) break;
                tick = !w->at_bottom && si.target_y <= y0 - 40 && si.y < si.content_h - si.view_h - 30;
                if (!tick) fprintf(stderr, "selftest: scrollfollow tick y0=%.0f y=%.0f ty=%.0f end=%.0f bottom=%d\n", y0, si.y, si.target_y, end, w->at_bottom);
                held = ui_thread_busy(w);   /* (still streaming: the end moved meanwhile) */
                w->at_bottom = true;   /* back at the end, as "To the latest" does */
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) { if (yc_now() - at < 0.4) break; y0 = si.y; phase = 8; break; }
            if (phase >= 8 && phase < 13) {   /* a trackpad: a tenth of a line a frame; the first already moves it */
                static int first;
                if (phase == 10) first = si.target_y < y0 - 1 && !w->at_bottom;   /* (the step of phase 8, laid out by now) */
                if (phase == 12 && !first) { fprintf(stderr, "selftest: scrollfollow first small step eaten y0=%.0f ty=%.0f\n", y0, si.target_y); small_step = -1; }
                cui_input_scroll(ui, 0, 0.1f); phase++; break;
            }
            if (phase == 13) {
                if (yc_now() - at < 0.3) break;
                small_step = small_step >= 0 && !w->at_bottom && si.target_y < si.content_h - si.view_h - 10;
                if (!small_step) fprintf(stderr, "selftest: scrollfollow small y0=%.0f y=%.0f ty=%.0f end=%.0f bottom=%d\n", y0, si.y, si.target_y, end, w->at_bottom);
                cui_input_scroll(ui, 0, -40);   /* down past the end: following again */
                at = yc_now(); phase = 14; break;
            }
            if (phase == 14) {
                if (yc_now() - at < 0.5) break;
                back = w->at_bottom;
                cui_input_mouse_move(ui, 2, 2);
                phase = 15; break;
            }
            if (STILL_WAITING(w && ui_thread_busy(w), at, 30)) break;
            fprintf(stderr, "selftest: scrollfollow tick=%d small=%d back=%d streaming=%d\n", tick, small_step, back, held);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_SCROLLFOLLOW");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_HIBERNATE") && yc_now() - S.step_t > 1.5) {   /* an idle agent ended (YCODE_HIBERNATE_SECONDS), the next message resumes it */
            static int phase, starts_idle, starts_after, resumed, turns;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            char path[1100];
            yc_snprintf(path, sizeof path, "%s/mock-claude-starts", getenv("YCODE_DATA_DIR"));
            if (phase == 0) {
                if (!t) break;
                yc_fs_remove(path, NULL);
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "say hi", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            int lines = 0, res = 0;
            FILE *f = fopen(path, "r");
            char line[200];
            while (f && fgets(line, sizeof line, f)) { lines++; res = strstr(line, " resume") != NULL; }
            if (f) fclose(f);
            if (phase == 2) {   /* its turn over, then idle past the hibernation time */
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, 15)) break;
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (yc_now() - at < 4) break;
                starts_idle = lines;
                ui_cmd(CMD_PROMPT, 0, w->id, "and again", NULL, 0, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING((w->turns < 2 || ui_thread_busy(w)), at, 15)) break;
                starts_after = lines; resumed = res; turns = w->turns;
                phase = 5; break;
            }
            fprintf(stderr, "selftest: hibernate starts=%d,%d resumed=%d turns=%d\n", starts_idle, starts_after, resumed, turns);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_HIBERNATE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_EDITFROM") && yc_now() - S.step_t > 1.5) {   /* back to before a message, its files kept, the message in the composer */
            static int phase, back, in_composer, kept;
            static int64_t th;
            static double at;
            static long size_before;
            ui_thread *w = th ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            int users = 0;
            for (int i = 0; w && i < w->nitems; i++) users += w->items[i].kind == IT_USER;
            char out[1100];
            yc_snprintf(out, sizeof out, "%s/mock-output.txt", getenv("YCODE_SELFTEST"));
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "say hi", 0, 0);   /* Claude rewinds (--resume-session-at) */
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its first turn over: a second one */
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, 15)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "write it once more", NULL, 0, 0);
                FILE *g = fopen(out, "ab");   /* the files after turn 2: what "keep the files" keeps */
                if (g) { fputs("written in turn 2\n", g); fclose(g); }
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING((users < 2 || ui_thread_busy(w) || w->turns < 2), at, 15)) break;
                FILE *f = fopen(out, "rb");
                if (f) { fseek(f, 0, SEEK_END); size_before = ftell(f); fclose(f); }
                ui_draft(w)[0] = 0;
                ui_revert(w, 1, true);   /* before "write it once more", the files kept */
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING((users > 1 || w->turns != 1), at, 10)) break;
                back = users == 1 && w->turns == 1;
                if (!back) fprintf(stderr, "selftest: editfrom users=%d turns=%d\n", users, w->turns);
                in_composer = !strcmp(ui_draft(w), "write it once more");
                long size = -1;
                FILE *f = fopen(out, "rb");
                if (f) { fseek(f, 0, SEEK_END); size = ftell(f); fclose(f); }
                kept = size == size_before && size > 0;
                phase = 5; break;
            }
            fprintf(stderr, "selftest: editfrom back=%d composer=%d kept=%d\n", back, in_composer, kept);
            if (w) ui_draft(w)[0] = 0;
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_EDITFROM");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_GITGEN") && yc_now() - S.step_t > 1.5) {   /* a commit message written by an agent (YCODE_TEXT_CMD); a failed commit kept for the agent */
            static int phase, written, failed;
            static int64_t root;
            static double at;
            static char hook[1200];
            if (phase == 0) {
                if (!t) break;
                root = t->root;
                char path[1100];   /* the working tree has a change: the mock agent's file */
                yc_snprintf(path, sizeof path, "%s/gitgen.txt", getenv("YCODE_SELFTEST"));
                FILE *f = fopen(path, "w");
                if (f) { fputs("a change to commit\n", f); fclose(f); }
                ui_load_root_changes(root);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(M.ndiff < 1, at, 10)) break;
                ui_git_test_write_message(root);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(M.git_writing, at, 20)) break;
                written = !strncmp(M.commit_msg, "Add a greeting line", 19) && strstr(M.commit_msg, "The mock agent wrote it.");
                yc_snprintf(hook, sizeof hook, "%s/.git/hooks/pre-commit", getenv("YCODE_SELFTEST"));   /* a hook that says no */
                FILE *f = fopen(hook, "w");
                if (f) { fputs("#!/bin/sh\necho hook says no\nexit 1\n", f); fclose(f); }
#ifndef _WIN32
                chmod(hook, 0755);
#endif
                ui_cmd(CMD_GIT_COMMIT, 0, root, "will fail", "gitgen.txt\n", 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING((!M.git_fail || !strstr(M.git_fail, "hook says no")), at, 15)) break;
                failed = M.git_fail && strstr(M.git_fail, "hook says no") && M.git_fail_root == root;
                yc_fs_remove(hook, NULL);
                phase = 4; break;
            }
            fprintf(stderr, "selftest: gitgen written=%d failed=%d\n", written, failed);
            clear_env("YCODE_SELFTEST_GITGEN");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_DIRECTREAL") && yc_now() - S.step_t > 1.5) {
            /* by hand (a real endpoint, the person's key, docs/testing.md): YCODE_SELFTEST_DIRECTREAL=<profile id> tested
             * directly, then a reply translated by it (its first model, reasoning off); what it said printed */
            static int phase, seq;
            static int64_t th;
            static double at;
            const char *id = getenv("YCODE_SELFTEST_DIRECTREAL");
            const ui_agent *a = NULL;
            for (int i = 0; i < M.ndirect; i++) if (!strcmp(M.direct[i].id, id)) a = &M.direct[i];
            for (int i = 0; !a && i < M.nagents; i++) if (!strcmp(M.agents[i].id, id)) a = &M.agents[i];
            if (phase == 0) {
                if (!t || STILL_WAITING(!a, at ? at : (at = yc_now()), 10)) break;
                ui_cmd(CMD_DIRECT_TEST, 0, 0, id, NULL, 0, 0);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(!a || a->direct <= YC_DIRECT_TESTING + 1, at, 40)) break;
                fprintf(stderr, "selftest: directreal test=%d why=%s\n", a ? a->direct - 1 : -1, a && a->direct_why ? a->direct_why : "");
                char spec[160];
                yc_snprintf(spec, sizeof spec, "api:%s", id);
                ui_pref_set_text(PREF_TEXT_TR_AGENT, spec);
                ui_pref_set_text(PREF_TEXT_TR_LANG, "zh-CN");
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "echo: The network layer is done; next comes the API client.", 0, 0);
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                th = 0; seq = 0;
                for (int i = 0; i < M.nthreads && !th; i++) if (M.threads[i]->title && strstr(M.threads[i]->title, "The network layer is done")) th = M.threads[i]->id;
                ui_thread *x = th ? model_thread(th) : NULL;
                if (x && M.selected != th) ui_select_thread(th);
                for (int i = 0; x && !ui_thread_busy(x) && i < x->nitems; i++)
                    if (x->items[i].kind == IT_TEXT && x->items[i].loaded && x->items[i].text.len) seq = x->items[i].seq;
                if (STILL_WAITING(!seq, at, 20)) break;
                ui_translate_test_open(th, seq, true);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                const char *text = NULL;
                int st = ui_translate_test_state(th, seq, &text);
                if (STILL_WAITING(st != KIT_TR_OPEN || !text, at, 60)) break;
                fprintf(stderr, "selftest: directreal text=%s ms=%.0f\n", text ? text : "-", (yc_now() - at) * 1000);
                if (yc_now() - at < 0.5) break;
                shot("direct-real");
                phase = 4; break;
            }
            if (S.shot_pending) break;
            clear_env("YCODE_SELFTEST_DIRECTREAL");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_DIRECT") && yc_now() - S.step_t > 1.5) {
            /* docs/design/agent/api-client.md: an endpoint asked directly only (tests/mock_net.py's Chat Completions,
             * YCODE_TEST_NET_HOST), added in the provider dialog (shot direct-dialog), tested ("echo": works; a second one whose
             * model is "auth": refused, the server's words kept; shot direct-accounts); the reply translation asked of it (no
             * CLI: the mock's "Hello, " before the prompt); a commit message written by it (no YCODE_TEXT_CMD) */
            static int phase, added, tested, refused, translated, written;
            static int64_t th, root;
            static int seq;
            static double at;
            const char *host = getenv("YCODE_TEST_NET_HOST");
            const ui_agent *good = NULL, *bad = NULL;
            for (int i = 0; i < M.ndirect; i++) {
                if (M.direct[i].name && !strcmp(M.direct[i].name, "Direct Mock")) good = &M.direct[i];
                if (M.direct[i].name && !strcmp(M.direct[i].name, "Direct Bad")) bad = &M.direct[i];
            }
            if (phase == 0) {
                if (!t || !host) { phase = 40; break; }
                ui_settings_open(SET_PAGE_ACCOUNTS);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (yc_now() - at < 0.6) break;
                char url[300];
                yc_snprintf(url, sizeof url, "%s/v1", host);
                ui_provider_test_fill("", 2, "Direct Mock", url, "sk-direct");
                ui_provider_test_add("echo");
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (yc_now() - at < 0.8) break;
                shot("direct-dialog");
                at = yc_now(); phase = 3; break;
            }
            if (S.shot_pending) break;
            if (phase == 3) {
                ui_provider_test_save();
                char url[300];
                yc_snprintf(url, sizeof url, "%s/v1", host);
                ui_provider_test_fill("", 2, "Direct Bad", url, "sk-bad");
                ui_provider_test_add("auth");
                ui_provider_test_save();
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(!good || !bad, at, 10)) break;
                added = good->api && !strcmp(good->api, "chat") && good->nmodels == 1 && good->direct == YC_DIRECT_UNTESTED + 1;
                for (int i = 0; i < M.nagents; i++) added &= !M.agents[i].name || strcmp(M.agents[i].name, "Direct Mock");   /* (never an agent) */
                ui_cmd(CMD_DIRECT_TEST, 0, 0, good->id, NULL, 0, 0);
                ui_cmd(CMD_DIRECT_TEST, 0, 0, bad->id, NULL, 0, 0);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {
                if (STILL_WAITING(!good || !bad || good->direct <= YC_DIRECT_TESTING + 1 || bad->direct <= YC_DIRECT_TESTING + 1, at, 20)) break;
                tested = good->direct == YC_DIRECT_OK + 1;
                refused = bad->direct == YC_DIRECT_REFUSED + 1 && bad->direct_why && strstr(bad->direct_why, "Invalid API key");
                if (yc_now() - at < 0.6) break;
                shot("direct-accounts");
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {   /* the reply translation asked of it */
                char spec[160];
                yc_snprintf(spec, sizeof spec, "api:%s", good->id);
                ui_pref_set_text(PREF_TEXT_TR_AGENT, spec);
                ui_pref_set_text(PREF_TEXT_TR_MODEL, NULL);
                ui_settings_test_close();
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "echo: Hello direct translation", 0, 0);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                th = 0; seq = 0;
                for (int i = 0; i < M.nthreads && !th; i++) if (M.threads[i]->title && strstr(M.threads[i]->title, "Hello direct translation")) th = M.threads[i]->id;
                ui_thread *x = th ? model_thread(th) : NULL;
                if (x && M.selected != th) ui_select_thread(th);
                for (int i = 0; x && !ui_thread_busy(x) && i < x->nitems; i++)
                    if (x->items[i].kind == IT_TEXT && x->items[i].loaded && x->items[i].text.len) seq = x->items[i].seq;
                if (STILL_WAITING(!seq, at, 20)) break;
                ui_translate_test_open(th, seq, true);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                const char *text = NULL;
                int st = ui_translate_test_state(th, seq, &text);
                if (STILL_WAITING(st != KIT_TR_OPEN || !text, at, 20)) break;
                translated = text && !strncmp(text, "Hello, ", 7) && strstr(text, "Hello direct translation");
                if (!translated) fprintf(stderr, "selftest: direct translation [%s]\n", text ? text : "-");
                root = t->root;
                char path[1100];   /* a change for the commit message */
                yc_snprintf(path, sizeof path, "%s/direct.txt", getenv("YCODE_SELFTEST"));
                FILE *f = fopen(path, "w");
                if (f) { fputs("a change written up by the direct endpoint\n", f); fclose(f); }
                ui_load_root_changes(root);
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {
                if (STILL_WAITING(M.ndiff < 1, at, 10)) break;
                ui_git_test_write_message(root);
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {
                if (STILL_WAITING(M.git_writing, at, 20)) break;
                written = !strncmp(M.commit_msg, "Hello, ", 7) && strstr(M.commit_msg, "commit message");
                if (!written) fprintf(stderr, "selftest: direct commit message [%.80s]\n", M.commit_msg);
                phase = 40; break;
            }
            fprintf(stderr, "selftest: direct added=%d tested=%d refused=%d translated=%d written=%d\n", added, tested, refused, translated, written);
            clear_env("YCODE_SELFTEST_DIRECT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_MORE") && yc_now() - S.step_t > 1.5) {   /* a project's "N more…": a popover with a search, not the list grown; a thread that works goes on top */
            static int phase, listed, built, found, none, closed, on_top, hidden;
            static int64_t project, oldest;
            static double at;
            if (phase == 0) {   /* 14 threads in the project (of the earlier runs, else made now) */
                static double asked;
                if (!t) break;
                project = t->project;
                int n = 0;
                for (int i = 0; i < M.nthreads; i++) n += M.threads[i]->project == project && !M.threads[i]->driven;
                if (n < 14) {
                    if (!asked || yc_now() - asked > 0.4) { asked = yc_now(); ui_create_thread(project, false); }
                    break;
                }
                ui_thread_list_test_more(project, NULL);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING(ui_thread_list_test_more_listed() < 0, at, 5)) break;
                int n = 0;
                for (int i = 0; i < M.nthreads; i++) n += M.threads[i]->project == project && !M.threads[i]->driven && !M.threads[i]->pinned && !M.threads[i]->archived && !M.threads[i]->snooze_until;
                hidden = n - 5;
                listed = ui_thread_list_test_more_listed() == hidden;   /* all but the 5 shown */
                built = ui_thread_list_test_more_built() > 0 && ui_thread_list_test_more_built() <= 14;   /* those in view (12 rows), not every one */
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {   /* faded in: the shot */
                if (yc_now() - at < 0.4) break;
                shot("threads-more");
                at = yc_now(); phase = 11; break;
            }
            if (phase == 11) {
                if (yc_now() - at < 0.3) break;
                ui_thread_list_test_more(project, "zq-no-such-thread");
                phase = 2; break;
            }
            if (phase == 2) { phase = 3; break; }   /* built once with it */
            if (phase == 3) {
                none = ui_thread_list_test_more_listed() == 0;
                ui_thread_list_test_more(project, TR(common_thread));   /* the project's made here: "New thread" */
                phase = 4; break;
            }
            if (phase == 4) { phase = 5; break; }
            if (phase == 5) {
                found = ui_thread_list_test_more_listed() > hidden;   /* the shown ones too: the search is over the whole group */
                ui_thread_list_test_more(-1, NULL);   /* closed */
                for (int i = M.nthreads - 1; i >= 0 && !oldest; i--) if (M.threads[i]->project == project && !M.threads[i]->driven) oldest = M.threads[i]->id;
                ui_cmd(CMD_PROMPT, 0, oldest, "hello", NULL, 0, 0);   /* the oldest works: first in the list */
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                closed = ui_thread_list_test_more_listed() < 0;
                if (STILL_WAITING(M.threads[0]->id != oldest, at, 10)) break;
                on_top = M.threads[0]->id == oldest;
                phase = 7; break;
            }
            fprintf(stderr, "selftest: more listed=%d built=%d none=%d found=%d closed=%d on_top=%d\n", listed, built, none, found, closed, on_top);
            clear_env("YCODE_SELFTEST_MORE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_MARKS") && yc_now() - S.step_t > 1.5) {   /* the list: pin, archive, undo, snooze (back by itself), search */
            static int phase, pinned, archived, undone, snoozed, back, found, none;
            static int64_t a, b;
            static double at;
            ui_thread *ta = a ? model_thread(a) : NULL, *tb = b ? model_thread(b) : NULL;
            if (phase == 0) {   /* two threads (of the earlier runs, else made now) */
                static double asked;
                if (M.nthreads < 2) {
                    if (t && (!asked || yc_now() - asked > 2)) { asked = yc_now(); ui_create_thread(t->project, false); }
                    break;
                }
                a = M.threads[0]->id;
                b = M.threads[1]->id;
                ui_thread_list_test_mark(a, YC_MARK_PIN, 1);
                ui_thread_list_test_mark(b, YC_MARK_ARCHIVE, 1);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!ta->pinned || !tb->archived), at, 5)) break;
                pinned = ta->pinned;
                archived = tb->archived;
                shot("thread-marks");
                ui_thread_list_test_undo();   /* the archive undone */
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING(tb->archived, at, 5)) break;
                undone = !tb->archived;
                ui_thread_list_test_mark(b, YC_MARK_SNOOZE, (int64_t)time(NULL) + 2);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(!tb->snooze_until, at, 5)) break;
                snoozed = tb->snooze_until > 0;
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* its time passed: the core puts it back */
                if (STILL_WAITING(tb->snooze_until, at, 6)) break;
                back = !tb->snooze_until;
                char q[8];
                yc_snprintf(q, sizeof q, "%.4s", ta->title ? ta->title : "");
                ui_thread_list_test_search(q);
                phase = 5; break;
            }
            if (phase == 5) { phase = 6; break; }   /* built once with it */
            if (phase == 6) {
                found = ui_thread_list_test_found() >= 1;
                ui_thread_list_test_search("zq-no-such-thread");
                phase = 7; break;
            }
            if (phase == 7) { phase = 8; break; }
            if (phase == 8) {
                none = ui_thread_list_test_found() == 0;
                ui_thread_list_test_search("");
                ui_thread_list_test_mark(a, YC_MARK_PIN, 0);
                phase = 9; break;
            }
            fprintf(stderr, "selftest: marks pinned=%d archived=%d undone=%d snoozed=%d back=%d found=%d none=%d\n", pinned, archived, undone, snoozed, back, found, none);
            clear_env("YCODE_SELFTEST_MARKS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_NOTES") && yc_now() - S.step_t > 1.5) {   /* review notes on a turn's diff, sent as one message */
            static int phase, noted, sent, cleared;
            static int64_t th;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "write the file", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its turn wrote a file: that turn's changes in the diff tab */
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, 15)) break;
                ui_show_changes(w, 1);
                ui_tab_open_diff(w->id, w->root);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* the file's diff shown (a change selected): a note on it */
                if (STILL_WAITING((M.ndiff < 1 || M.diff_selected < 0 || yc_now() - at < 1.0), at, 10)) break;
                ui_notes_test_add("Use a constant for this greeting.");
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING(!ui_notes_count(w->id, w->root), at, 10)) break;   /* (the diff's text first: a socket's core is slower on Windows) */
                noted = ui_notes_count(w->id, w->root) == 1;
                phase = 41; break;
            }
            if (phase == 41) { shot("notes"); phase = 42; break; }
            if (phase == 42) { ui_notes_test_send(); at = yc_now(); phase = 5; break; }
            if (phase == 5) {   /* one message: the file and line, the note */
                bool got = false;
                for (int i = 0; w && i < w->nitems; i++)
                    got |= w->items[i].kind == IT_USER && w->items[i].text.p && strstr(w->items[i].text.p, "mock-output.txt:") &&
                           strstr(w->items[i].text.p, "Use a constant for this greeting.");
                if (STILL_WAITING(!got, at, 10)) break;
                int total, nsent, res;
                ui_notes_test(w->id, w->root, &total, &nsent, &res);
                sent = got && total == 1 && nsent == 1;   /* F8: kept, marked sent */
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {   /* F8: the turn on it ended: resolvable, then resolved (gone) */
                int total, nsent, res;
                ui_notes_test(w->id, w->root, &total, &nsent, &res);
                if (STILL_WAITING(res < 1, at, 15)) break;
                ui_notes_test_resolve(w->id, w->root);
                cleared = !ui_notes_count(w->id, w->root);
                phase = 7; break;
            }
            fprintf(stderr, "selftest: notes noted=%d sent=%d cleared=%d\n", noted, sent, cleared);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_NOTES");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_NOTIFY") && yc_now() - S.step_t > 1.5) {   /* notifications: a request (answered on it), a turn's end */
            static int phase, asked, answered, ended;
            static int64_t th;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                ui_notify_test(note_sink);   /* the window is hidden: the person is not looking */
                nnotes = 0;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "write the file", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its write waits: a notification with the buttons; allowed from it */
                int k = -1;
                for (int i = 0; i < nnotes; i++) if (!strncmp(notes[i].id, "ask-", 4)) k = i;
                if (STILL_WAITING(k < 0, at, 10)) break;
                asked = k >= 0 && notes[k].ask;
                if (k >= 0) ui_notify_test_answer(notes[k].id, YC_NOTIFY_ALLOW);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* answered as the card would: the turn goes on and ends; its end notified */
                int k = -1;
                for (int i = 0; i < nnotes; i++) if (!strncmp(notes[i].id, "end-", 4)) k = i;
                bool allowed = false;
                for (int i = 0; w && i < w->nitems; i++) allowed |= w->items[i].kind == IT_PERMISSION && w->items[i].resolved == 1;
                if (STILL_WAITING((k < 0 || !allowed), at, 15)) break;
                answered = allowed;
                ended = k >= 0 && strstr(notes[k].title, "done") != NULL;
                phase = 4; break;
            }
            fprintf(stderr, "selftest: notify asked=%d answered=%d ended=%d posts=%d\n", asked, answered, ended, nnotes);
            ui_notify_test(NULL);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_NOTIFY");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_LIMITS") && yc_now() - S.step_t > 1.5) {   /* usage limits shown; a turn that hit one goes on at the reset */
            static int phase, k, shown[2], marked[2], went_on, called_off;
            static int64_t th[2];
            static double at;
            ui_thread *w = th[k] ? model_thread(th[k]) : NULL;
            int users = 0;
            const ui_item *err = NULL;
            for (int i = 0; w && i < w->nitems; i++) {
                users += w->items[i].kind == IT_USER;
                if (w->items[i].kind == IT_ERROR) err = &w->items[i];
            }
            bool idle = w && !ui_thread_busy(w) && w->nitems && w->items[w->nitems - 1].loaded;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, k ? "mock-codex" : "mock-claude", "hi", 0, 0);
                th[k] = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th[k]), at, 10)) break;
                th[k] = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the status bar: the account's windows */
                const char *want = k ? "5h 42% \xc2\xb7 W 81%" : "5h 34% \xc2\xb7 W 77%";
                if (STILL_WAITING((!idle || strcmp(ui_status_test_limits(), want)), at, 10)) break;
                shown[k] = !strcmp(ui_status_test_limits(), want) && ui_status_test_limits_high() == (k == 1)   /* F11: 81% warns, 77% not */
                           && strchr(ui_status_test_limits_detail(), '\n') && strstr(ui_status_test_limits_detail(), k ? "81%" : "77%");   /* every window in the tooltip */
                if (!shown[k]) fprintf(stderr, "selftest: limits said %s; tooltip %s\n", ui_status_test_limits(), ui_status_test_limits_detail());
                ui_cmd(CMD_PROMPT, 0, w->id, "limit please", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* the limit: the error says when it goes on */
                bool mark = err && err->input && strstr(err->input, "\"continue_at\":") && !strstr(err->input, "\"continue_at\":0");
                if (STILL_WAITING((!mark || !idle), at, 10)) break;
                marked[k] = mark;
                shot(k ? "limit-codex" : "limit-claude");
                if (k) ui_cmd(CMD_NO_AUTO_CONTINUE, 0, w->id, NULL, NULL, 0, 0);   /* Codex: called off */
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (k == 0) {   /* reset (2 s, no margin here): its message again, answered this time */
                    if (STILL_WAITING((users < 3 || !idle), at, 12)) break;
                    went_on = users == 3 && w->items[w->nitems - 1].kind != IT_ERROR;
                    k = 1; phase = 0; break;
                }
                if (yc_now() - at < 4) break;   /* past the reset: nothing more */
                called_off = users == 2 && err && err->input && strstr(err->input, "\"continue_at\":0");
                phase = 5; break;
            }
            fprintf(stderr, "selftest: limits shown=%d,%d marked=%d,%d went_on=%d called_off=%d\n", shown[0], shown[1], marked[0], marked[1], went_on, called_off);
            for (int i = 0; i < 2; i++) if (th[i] > 0) ui_cmd(CMD_DELETE_THREAD, 0, th[i], NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_LIMITS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_QUEUE") && yc_now() - S.step_t > 1.5) {   /* messages while a turn runs: queued, sent after it; held after a stop */
            static int phase, queued, rows, removed, autosent, held, resumed, glowed;
            static int64_t th;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)   /* its writes allowed as they come */
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            int users = 0;
            for (int i = 0; w && i < w->nitems; i++) users += w->items[i].kind == IT_USER;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "steady please", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* running: two more, queued */
                if (STILL_WAITING((!w || !ui_thread_busy(w)), at, 10)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "second", NULL, 0, 0);
                ui_cmd(CMD_PROMPT, 0, w->id, "third", NULL, 1, 0);   /* asked to steer: the ACP agent cannot, so queued */
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(w->nqueue < 2 || kit_glow_test_full() < 2, at, 5)) break;   /* the composer's running glow faded in */
                queued = w->nqueue == 2 && !strcmp(w->queue[0].text, "second") && !strcmp(w->queue[1].text, "third");
                glowed = kit_glow_test_full() >= 2;
                phase = 4; break;
            }
            if (phase == 4) {   /* built once: two outlined messages after the conversation */
                rows = ui_chat_test_queued();
                shot("queue");
                if (w->nqueue == 2) ui_cmd(CMD_QUEUE, 0, w->id, NULL, NULL, YC_QUEUE_REMOVE, w->queue[1].id);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* the first turn over: "second" goes by itself */
                if (STILL_WAITING(w->nqueue == 2, at, 5)) break;
                removed = w->nqueue == 1;
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (STILL_WAITING((users < 2 || ui_thread_busy(w) || w->nqueue), at, 20)) break;
                autosent = users == 2 && !w->nqueue;
                ui_cmd(CMD_PROMPT, 0, w->id, "steady three", NULL, 0, 0);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {   /* running: one queued, then stopped: it stays, held. ("steady three" running, not queued: sent
                                 * while the core still ended the turn before, it is queued and goes out at that end) */
                if (STILL_WAITING(!ui_thread_busy(w) || w->nqueue, at, 10)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "fourth", NULL, 0, 0);
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                if (STILL_WAITING(!w->nqueue, at, 5)) break;
                ui_cmd(CMD_CANCEL, 0, w->id, NULL, NULL, 0, 0);
                at = yc_now(); phase = 9; break;
            }
            if (phase == 9) {
                if (STILL_WAITING((ui_thread_busy(w) || !w->queue_held), at, 10)) break;
                held = !ui_thread_busy(w) && w->queue_held && w->nqueue == 1;
                if (!held) fprintf(stderr, "selftest: queue held: busy=%d queue_held=%d nqueue=%d\n", ui_thread_busy(w), w->queue_held, w->nqueue);
                shot("queue-held");
                ui_cmd(CMD_QUEUE, 0, w->id, NULL, NULL, YC_QUEUE_RESUME, 0);
                at = yc_now(); phase = 10; break;
            }
            if (phase == 10) {
                if (STILL_WAITING((users < 4 || w->nqueue || ui_thread_busy(w)), at, 20)) break;
                resumed = users == 4 && !w->nqueue && !w->queue_held;
                phase = 11; break;
            }
            fprintf(stderr, "selftest: queue queued=%d rows=%d removed=%d auto=%d held=%d resumed=%d glow=%d\n", queued, rows, removed, autosent, held, resumed, glowed);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_QUEUE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_STEER") && yc_now() - S.step_t > 1.5) {   /* a message steered into a running turn (Claude, Codex, an ACP agent that says it takes one: batch 15 AM5) */
            static int phase, k, steered[3];
            static int64_t th[3];
            static double at;
            ui_thread *w = th[k] ? model_thread(th[k]) : NULL;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                if (k == 2) {   /* mock ACP says it takes a prompt while a turn runs (as omp does) */
                    char *dir = yc_data_dir(), *f = yc_printf("%s/mock-acp-steer", dir);
                    FILE *fp = fopen(f, "w");
                    if (fp) fclose(fp);
                    free(f); free(dir);
                }
                ui_cmd(CMD_NEW_THREAD, t->project, 0, k == 2 ? "mock" : k ? "mock-codex" : "mock-claude", "steady please", 0, 0);
                th[k] = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th[k]), at, 10)) break;
                th[k] = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its turn under way: the message into it */
                if (STILL_WAITING((!w || w->status != TH_RUNNING || yc_now() - at < 0.8), at, 10)) break;
                ui_cmd(CMD_PROMPT, 0, w->id, "BANANA", NULL, 1, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* one turn: the steered row, the reply after both */
                bool row = false, reply = false;
                int users = 0;
                for (int i = 0; w && i < w->nitems; i++) {
                    const ui_item *it = &w->items[i];
                    users += it->kind == IT_USER;
                    row |= it->kind == IT_STEER && it->status == 0 && it->text.p && !strcmp(it->text.p, "BANANA");
                    reply |= it->kind == IT_TEXT && it->text.p && strstr(it->text.p, k == 2 ? "steered: BANANA" : "first / BANANA");
                }
                bool done = w && !ui_thread_busy(w) && row && reply;
                if (STILL_WAITING(!done, at, 10)) break;
                steered[k] = done && users == 1 && !w->nqueue;
                shot(k == 2 ? "steer-acp" : k ? "steer-codex" : "steer-claude");
                if (k < 2) { k++; phase = 0; break; }
                phase = 4; break;
            }
            {
                char *dir = yc_data_dir(), *f = yc_printf("%s/mock-acp-steer", dir);
                yc_fs_remove(f, NULL);
                free(f); free(dir);
            }
            fprintf(stderr, "selftest: steer claude=%d codex=%d acp=%d\n", steered[0], steered[1], steered[2]);
            for (int i = 0; i < 3; i++) if (th[i] > 0) ui_cmd(CMD_DELETE_THREAD, 0, th[i], NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_STEER");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_THREADNAME") && yc_now() - S.step_t > 1.5) {
            /* a thread's name both ways with its agent (Claude, Codex; mock agents keep what they were told): renamed in ycode
             * while it runs, told at once (rename_session, thread/name/set); renamed by the agent itself (its /rename), taken;
             * renamed while it sleeps (YCODE_HIBERNATE_SECONDS), told when it starts again, the old name it says then not taken */
            static int phase, k, live[2], from_agent[2], idle[2], deferred;
            static int64_t th[2];
            static double at;
            ui_thread *w = th[k] > 0 ? model_thread(th[k]) : NULL;
            char path[1100], got[256] = "", line[256];
            yc_snprintf(path, sizeof path, "%s/mock-%s-renames", getenv("YCODE_DATA_DIR"), k ? "codex" : "claude");
            FILE *f = phase ? fopen(path, "r") : NULL;   /* the last name the agent was told */
            while (f && fgets(line, sizeof line, f)) { line[strcspn(line, "\n")] = 0; yc_snprintf(got, sizeof got, "%s", line); }
            if (f) fclose(f);
            const char *title = w && w->title ? w->title : "";
            if (phase == 0) {
                if (!t) break;
                yc_fs_remove(path, NULL);
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, k ? "mock-codex" : "mock-claude", "say hi", 0, 0);
                th[k] = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th[k]), at, 10)) break;
                th[k] = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its turn over, the agent still there: renamed */
                if (STILL_WAITING((!w || ui_thread_busy(w) || w->turns < 1), at, 15)) break;
                ui_cmd(CMD_RENAME_THREAD, 0, w->id, "Live name", NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING((strcmp(got, "Live name") || strcmp(title, "Live name")), at, 10)) break;
                live[k] = !strcmp(got, "Live name") && !strcmp(title, "Live name");
                ui_cmd(CMD_PROMPT, 0, w->id, "name yourself Agent title", NULL, 0, 0);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                if (STILL_WAITING((strcmp(title, "Agent title") || ui_thread_busy(w) || w->turns < 2), at, 15)) break;
                from_agent[k] = !strcmp(title, "Agent title");
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* asleep (past the hibernation's 2 s): renamed, not told yet */
                if (yc_now() - at < 4) break;
                ui_cmd(CMD_RENAME_THREAD, 0, w->id, "Idle name", NULL, 0, 0);
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                if (yc_now() - at < 1) break;
                deferred = strcmp(got, "Idle name") != 0 && !strcmp(title, "Idle name");
                ui_cmd(CMD_PROMPT, 0, w->id, "and again", NULL, 0, 0);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {   /* started again: told the new name; its old one ("Agent title") said at start not taken */
                if (STILL_WAITING((strcmp(got, "Idle name") || ui_thread_busy(w) || w->turns < 3), at, 15)) break;
                if (yc_now() - at < 0.5) break;   /* (a late name would show by now) */
                idle[k] = deferred && !strcmp(got, "Idle name") && !strcmp(title, "Idle name");
                shot(k ? "threadname-codex" : "threadname-claude");
                if (k == 0) { k = 1; phase = 0; break; }
                phase = 8; break;
            }
            fprintf(stderr, "selftest: threadname claude=%d,%d,%d codex=%d,%d,%d\n", live[0], from_agent[0], idle[0], live[1], from_agent[1], idle[1]);
            for (int i = 0; i < 2; i++) if (th[i] > 0) ui_cmd(CMD_DELETE_THREAD, 0, th[i], NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_THREADNAME");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_CLSTOP") && yc_now() - S.step_t > 1.5) {   /* Claude Code: a stop is not an error; a refused switch put back */
            static int phase, stopped, bypass, refused;
            static int64_t th;
            static double at;
            ui_thread *w = th > 0 ? model_thread(th) : NULL;
            const ui_config *mode = NULL, *model = NULL;
            for (int c = 0; w && c < w->nconfigs; c++) {
                if (w->configs[c].id && !strcmp(w->configs[c].id, "mode")) mode = &w->configs[c];
                if (w->configs[c].id && !strcmp(w->configs[c].id, "model")) model = &w->configs[c];
            }
            int errors = 0, refused_notes = 0;
            for (int i = 0; w && i < w->nitems; i++) {
                errors += w->items[i].kind == IT_ERROR;
                refused_notes += w->items[i].kind == IT_INFO && w->items[i].text.p && strstr(w->items[i].text.p, "core-model-refused");
            }
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock-claude", "steady please", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* in its tool: stopped (mock_claude ends it as 2.1.319 does: is_error, an [ede_diagnostic] line) */
                if (STILL_WAITING((!w || w->status != TH_RUNNING || yc_now() - at < 0.8), at, 10)) break;
                ui_cmd(CMD_CANCEL, 0, w->id, NULL, NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                if (STILL_WAITING(ui_thread_busy(w), at, 10)) break;
                stopped = !ui_thread_busy(w) && w->status != TH_ERROR && !errors;
                shot("clstop");
                ui_cmd(CMD_SET_CONFIG, 0, w->id, "mode", "bypassPermissions", 0, 0);   /* full access, the session running */
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* taken: started with --allow-dangerously-skip-permissions */
                if (yc_now() - at < 1.0) break;
                bypass = mode && mode->current && !strcmp(mode->current, "bypassPermissions") && !errors;
                ui_cmd(CMD_SET_CONFIG, 0, w->id, "model", "mock-refused", 0, 0);   /* one mock_claude refuses */
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* refused: the model before back in the menu, the reason in the conversation */
                bool back = model && model->current && strcmp(model->current, "mock-refused");
                if (STILL_WAITING(!(back && refused_notes), at, 5)) break;
                refused = back && refused_notes == 1;
                shot("clstop-refused");
                phase = 6; break;
            }
            fprintf(stderr, "selftest: clstop stopped=%d bypass=%d refused=%d\n", stopped, bypass, refused);
            if (th > 0) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_CLSTOP");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_FORCESTOP") && yc_now() - S.step_t > 1.5) {   /* a stop the agent never takes: unresponsive, stopped by force */
            static int phase, unresp, stopped, again;
            static int64_t th;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            for (int i = 0; w && i < w->nitems; i++)
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "hang please", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                if (STILL_WAITING((!w || w->status != TH_RUNNING || yc_now() - at < 0.5), at, 10)) break;
                ui_cmd(CMD_CANCEL, 0, w->id, NULL, NULL, 0, 0);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {   /* YCODE_STOP_GRACE (1 s here): unresponsive, the force stop offered */
                if (STILL_WAITING(!w->unresponsive, at, 8)) break;
                unresp = w->unresponsive && ui_thread_busy(w);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) { shot("force-stop"); ui_cmd(CMD_FORCE_STOP, 0, w->id, NULL, NULL, 0, 0); at = yc_now(); phase = 5; break; }
            if (phase == 5) {
                if (STILL_WAITING(ui_thread_busy(w), at, 8)) break;
                stopped = !ui_thread_busy(w) && !w->unresponsive;
                ui_cmd(CMD_PROMPT, 0, w->id, "hello again", NULL, 0, 0);   /* the agent again, on the same session */
                at = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                int users = 0;
                bool replied = false;
                for (int i = 0; w && i < w->nitems; i++) {
                    users += w->items[i].kind == IT_USER;
                    if (users == 2 && w->items[i].kind == IT_TEXT) replied = true;
                }
                if (STILL_WAITING((!replied || ui_thread_busy(w)), at, 15)) break;
                again = replied && !ui_thread_busy(w);
                phase = 7; break;
            }
            fprintf(stderr, "selftest: forcestop unresponsive=%d stopped=%d again=%d\n", unresp, stopped, again);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_FORCESTOP");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_COMPOSER_IME") && yc_now() - S.step_t > 1.5) {   /* a composition at the end of the line wraps */
            /* a short draft, then a composition longer than the composer is wide at its end: the composer grows (it stayed
             * one line, the composition drawn past the edge and cut off), and goes back when the composition is over.
             * Shot composer-ime */
            static int phase, waited, grew = -1, back = -1;
            static float one_h, with_h;
            if (!t) break;
            cui_rect cr = ui_composer_test_rect();
            if (phase == 0) { ui_select_thread(t->id); yc_snprintf(ui_draft(t), UI_DRAFT_CAP, "%s", "a short line,"); t->want_focus = true; t->caret_end = true; phase = 1; break; }
            if (phase == 1) { if (++waited < 3) break; one_h = cr.h; phase = 2; break; }   /* (its height is last frame's) */
            if (phase == 2) {
                cui_input_preedit(ui, "中文输入法的预编辑文字比输入框还要宽得多，一直写到右边以外，过去会被裁掉看不到", -1);
                waited = 0; phase = 3; break;
            }
            if (phase == 3) { if (++waited < 3) break; with_h = cr.h; grew = with_h > one_h + 1; shot("composer-ime"); phase = 4; break; }
            if (phase == 4) { cui_input_preedit(ui, NULL, 0); waited = 0; phase = 5; break; }
            if (phase == 5 && ++waited < 3) break;
            back = fabsf(cr.h - one_h) < 1;
            fprintf(stderr, "selftest: composer_ime grew=%d back=%d (%.0f %.0f %.0f) draft=[%s]\n", grew, back, one_h, with_h, cr.h, ui_draft(t));
            ui_draft(t)[0] = 0;
            clear_env("YCODE_SELFTEST_COMPOSER_IME");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_SLASH") && yc_now() - S.step_t > 1.5) {   /* "/" commands: the agent's list, filtered, filled in, ycode's own */
            static int phase, listed, rows_all, rows_rev, filled, renamed, cached;
            static int64_t th, project;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                project = t->project;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", "hello", 0, 0);
                th = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th), at, 10)) break;
                th = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* its session's list (mock_acp: review, plan, compact) */
                for (int i = 0; w && i < w->nitems; i++)
                    if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                        yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                        yc_core_send(m);
                        w->items[i].resolved = 1;
                    }
                if (STILL_WAITING((!w || !w->cmds_live || w->ncmds < 3 || ui_thread_busy(w)), at, 15)) break;
                listed = w && w->ncmds == 3 && model_command(w, "review", 6) && !strcmp(model_command(w, "plan", 4)->description, "Write a plan first");
                if (w) yc_snprintf(ui_draft(w), UI_DRAFT_CAP, "/");
                phase = 3; break;
            }
            if (phase == 3) { phase = 4; break; }   /* built once with it */
            if (phase == 4) {
                rows_all = ui_composer_test_slash();   /* 3 of the agent's, ycode's model, effort, fast, rename, clear */
                shot("slash-menu");
                yc_snprintf(ui_draft(w), UI_DRAFT_CAP, "/rev");
                phase = 5; break;
            }
            if (phase == 5) { phase = 6; break; }
            if (phase == 6) {
                rows_rev = ui_composer_test_slash();
                ui_composer_test_send(w);   /* Return: filled in, not sent */
                filled = !strcmp(ui_draft(w), "/review ") && w->caret_end;   /* and the caret to its end (next frame), not left after "/rev" */
                yc_snprintf(ui_draft(w), UI_DRAFT_CAP, "/rename Renamed by a command");
                ui_composer_test_send(w);
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) {
                if (STILL_WAITING((!w->title || strcmp(w->title, "Renamed by a command")), at, 5)) break;
                renamed = w->title && !strcmp(w->title, "Renamed by a command") && !ui_draft(w)[0];
                ui_new_thread(project, false);   /* a draft of the agent: its list kept from the session (RK_AGENTOPTS "cmds:") */
                at = yc_now(); phase = 8; break;
            }
            if (phase == 8) {
                ui_thread *d = model_draft(project, false);
                if (STILL_WAITING((!d || d->ncmds < 3), at, 5)) break;
                cached = d && d->ncmds == 3;
                phase = 9; break;
            }
            fprintf(stderr, "selftest: slash listed=%d all=%d rev=%d filled=%d renamed=%d cached=%d\n", listed, rows_all, rows_rev, filled, renamed, cached);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_SLASH");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_COMPACT") && yc_now() - S.step_t > 1.5) {   /* compaction lines (Claude, Codex), a local command's answer, a Codex skill */
            static int phase, local, claude_line, codex_line, skill, window;
            static int64_t th[2];
            static double at;
            static int k;   /* 0 Claude, 1 Codex */
            ui_thread *w = th[k] ? model_thread(th[k]) : NULL;
            if (phase == 0) {
                if (!t) break;
                M.select_next_new = t->project;
                ui_cmd(CMD_NEW_THREAD, t->project, 0, k ? "mock-codex" : "mock-claude", "hi", 0, 0);
                th[k] = -t->id;
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                if (STILL_WAITING((!t || t->id == -th[k]), at, 10)) break;
                th[k] = t ? t->id : 0;
                at = yc_now(); phase = 2; break;
            }
            bool idle = w && !ui_thread_busy(w) && w->nitems && w->items[w->nitems - 1].loaded;
            if (phase == 2) {   /* its first turn over: a local command (Claude) or a skill (Codex) */
                if (STILL_WAITING(!idle, at, 10)) break;
                yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = w->id; m->s1 = yc_strdup(k ? "/mock-skill do it" : "/context"); yc_core_send(m);
                at = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                bool said = false;
                for (int i = 0; w && i < w->nitems; i++)
                    if (w->items[i].kind == IT_TEXT && w->items[i].text.p &&
                        strstr(w->items[i].text.p, k ? "Used the skill mock-skill: do it" : "Context Usage")) said = true;
                if (STILL_WAITING((!said || !idle), at, 10)) break;
                if (k) skill = said; else local = said;
                ui_compact(w);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {   /* the line: asked for, the tokens before and after */
                const ui_item *c = NULL;
                for (int i = 0; w && i < w->nitems; i++) if (w->items[i].kind == IT_COMPACT) c = &w->items[i];
                bool ok = c && c->status == CUI_TASK_DONE && c->text.p &&
                          !strcmp(c->text.p, k ? "manual\t2000\t500" : "manual\t43357\t9782");
                if (STILL_WAITING((!ok || !idle), at, 10)) break;
                if (k) codex_line = ok; else claude_line = ok;
                if (!k) window = w->used == 9782 && w->size == 1000000;   /* the window the result's modelUsage told (the session's model's, not Haiku's) */
                shot(k ? "compact-codex" : "compact-claude");
                if (c && !ok) fprintf(stderr, "selftest: compact line %s status=%d\n", c->text.p ? c->text.p : "-", c->status);
                if (k == 0) { k = 1; phase = 0; break; }
                phase = 5; break;
            }
            fprintf(stderr, "selftest: compact local=%d claude=%d codex=%d skill=%d window=%d\n", local, claude_line, codex_line, skill, window);
            for (int i = 0; i < 2; i++) if (th[i] > 0) ui_cmd(CMD_DELETE_THREAD, 0, th[i], NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_COMPACT");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_OLDOPTS") && yc_now() - S.step_t > 1.5) {   /* a thread with no session: its agent's last options, a choice kept for its start */
            static int phase, usage, offered, mode_set;
            static int64_t project, th;
            static int n0;
            static double at;
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                for (int i = 0; i < M.nthreads; i++)   /* an earlier run's context, from the database (mock_acp says 1234 of 100000) */
                    usage |= M.threads[i]->used == 1234 && M.threads[i]->size == 100000;
                project = t->project;
                for (int i = 0; i < M.nthreads; i++) if (M.threads[i]->id > n0) n0 = (int)M.threads[i]->id;   /* the newest id: the new one is past it */
                ui_create_thread(project, false);   /* made, no message: no session */
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                for (int i = 0; !th && i < M.nthreads; i++) if (M.threads[i]->id > n0) th = M.threads[i]->id;
                if (STILL_WAITING((!w || w->nconfigs < 4), at, 10)) break;
                offered = w && w->nconfigs >= 4 && !w->configs_live;
                shot("old-options");
                ui_composer_test_open_models("");   /* the models: a search field, a list that scrolls */
                at = yc_now(); phase = 11; break;
            }
            if (phase == 11) { if (yc_now() - at > 0.4) phase = 12; break; }   /* its motion over */
            if (phase == 12) { shot("model-menu"); phase = 13; break; }
            if (phase == 13) { ui_composer_test_open_models("1"); at = yc_now(); phase = 14; break; }   /* "1" typed */
            if (phase == 14) { if (yc_now() - at > 0.2) phase = 15; break; }
            if (phase == 15) { shot("model-menu-search"); phase = 16; break; }   /* taken as this frame ends: closed in the next */
            if (phase == 16) { ui_composer_test_open_models(NULL); phase = 2; break; }
            if (phase == 2) {
                for (int c = 0; w && c < w->nconfigs; c++)
                    if (w->configs[c].id && !strcmp(w->configs[c].id, "mode")) { w->configs[c].selected = -1; ui_composer_test_pick(w, "mode", 1); }   /* "auto": a session starts in "ask" */
                if (w) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = w->id; m->s1 = yc_strdup("hello"); yc_core_send(m); }
                at = yc_now(); phase = 3; break;
            }
            for (int i = 0; w && i < w->nitems; i++)   /* its request answered, so the turn ends */
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            bool md = false;
            for (int c = 0; w && c < w->nconfigs; c++)
                if (w->configs[c].id && !strcmp(w->configs[c].id, "mode")) md = w->configs_live && w->configs[c].current && !strcmp(w->configs[c].current, "auto");
            if (STILL_WAITING((!md || ui_thread_busy(w)), at, 20)) break;
            mode_set = md;
            if (phase == 3) { shot("old-options-set"); phase = 4; break; }   /* the header's state and context with it */
            fprintf(stderr, "selftest: oldopts usage=%d offered=%d mode=%d\n", usage, offered, mode_set);
            if (th) ui_cmd(CMD_DELETE_THREAD, 0, th, NULL, NULL, 0, 0);
            clear_env("YCODE_SELFTEST_OLDOPTS");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_PASTE") && yc_now() - S.step_t > 1.5) {   /* a pasted picture: kept by the core, attached, sent */
            static int phase, kept, attached, sent, thumbed, previewed, tokened, labelled;
            static long dot_n;
            static int64_t th;
            static double at;
            static char path[1024];
            ui_thread *w = th ? model_thread(th) : NULL;
            if (phase == 0) {
                if (!t) break;
                th = t->id;
#ifndef __APPLE__
                static const unsigned char dot[] = {   /* a 1 x 1 PNG */
                    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                    0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0,
                    0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99, 0x3d, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82 };
#endif
#ifdef __APPLE__   /* U19: a TIFF (what a screenshot puts there), made PNG off the UI thread */
                static const unsigned char tiff[] = {   /* a 1 x 1 baseline RGB TIFF */
                    0x49, 0x49, 0x2a, 0x00, 0x08, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x01,
                    0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x03, 0x01,
                    0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x06, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x11, 0x01,
                    0x04, 0x00, 0x01, 0x00, 0x00, 0x00, 0x7a, 0x00, 0x00, 0x00, 0x15, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x16, 0x01,
                    0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x17, 0x01, 0x04, 0x00, 0x01, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
                    0x00, 0x00, 0xff, 0x00, 0x00 };
                unsigned char *raw = malloc(sizeof tiff);
                memcpy(raw, tiff, sizeof tiff);
                dot_n = -1;   /* (its PNG's size: any, a PNG) */
                ui_composer_test_paste_raw(t, raw, sizeof tiff, CUI_CLIP_TIFF);
#else
                unsigned char *png = malloc(sizeof dot);
                memcpy(png, dot, sizeof dot);
                dot_n = (long)sizeof dot;
                ui_composer_test_paste_png(t, png, sizeof dot);
#endif
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* the core's answer: the path, attached to this composer */
                if (STILL_WAITING((!w || !w->nattach), at, 10)) break;
                attached = w && w->nattach == 1 && strstr(w->attach[0], "/attachments/") && strstr(w->attach[0], ".png");
                if (attached) yc_snprintf(path, sizeof path, "%s", w->attach[0]);
                thumbed = attached && ui_thumb(path) != 0;   /* its chip shows it */
                FILE *f = attached ? fopen(path, "rb") : NULL;   /* the test looks at the data folder (not the UI's way) */
                if (f) {
                    unsigned char sig[8] = { 0 };
                    bool png_sig = fread(sig, 1, 8, f) == 8 && !memcmp(sig, "\x89PNG\r\n\x1a\n", 8);
                    fseek(f, 0, SEEK_END);
                    kept = png_sig && (dot_n < 0 || ftell(f) == dot_n) && ui_paste_made() >= 1;   /* (made on the paste's thread) */
                    fclose(f);
                }
                shot("paste-attached");
                phase = 20; break;
            }
            if (phase == 29) {
                if (yc_now() - at < 0.8) break;
                static float cx0, cy0;
                ui_composer_test_chip_point(&cx0, &cy0); cui_input_mouse_move(ui, cx0, cy0); phase = 21; break;
            }
            if (phase >= 20 && phase < 29) {   /* its chip clicked: the picture in a dialog (the core decodes it), Esc closes it */
                if (phase == 20) { ui_select_thread(th); at = yc_now(); phase = 19 + 10; break; }   /* (its composer on screen) */
                if (phase == 21) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase++; break; }
                if (phase == 22) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); at = yc_now(); phase++; break; }
                const char *pv = NULL;
                bool open = ui_composer_test_preview(&pv);
                if (phase == 23) {
                    ui_picture pic = open && pv ? ui_picture_use(ui, 0, pv, 2048, YC_PRIO_VISIBLE) : (ui_picture){ 0 };
                    if (STILL_WAITING((!open || pic.state != UI_PIC_READY), at, 5)) break;
                    previewed = open && pv && !strcmp(pv, path) && pic.state == UI_PIC_READY;
                    shot("paste-preview");
                    cui_input_key(ui, CUI_KEY_ESCAPE, true, 0);
                    at = yc_now(); phase++; break;
                }
                if (phase == 24) { cui_input_key(ui, CUI_KEY_ESCAPE, false, 0); phase++; break; }
                if (STILL_WAITING(open, at, 2)) break;
                previewed = previewed && !open;
                tokened = w && w->nattach == 1 && w->attach_tok[0] && strstr(ui_draft(w), w->attach_tok[0]) && !strncmp(w->attach_tok[0], "[Image ", 7);
                if (!tokened) fprintf(stderr, "selftest: paste token [%s] [%s]\n", w ? ui_draft(w) : "", w && w->nattach && w->attach_tok[0] ? w->attach_tok[0] : "");
                cui_input_mouse_move(ui, 2, 2);
                phase = 11; break;
            }
            if (phase == 11) {   /* sent with a message: the user's item carries it */
                if (w) {   /* with a quote of four lines: the sent message shows it as a card, its picture as a thumbnail in the text and a card */
                    ui_chat_test_quote(w, "first quoted line\nsecond quoted line\nthird quoted line\nfourth quoted line");
                    size_t dl = strlen(ui_draft(w));
                    yc_snprintf(ui_draft(w) + dl, UI_DRAFT_CAP - dl, " what is in the picture");
                    ui_composer_test_send(w);
                }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {
                bool found = false;
                for (int i = w ? w->nitems - 1 : -1; i >= 0 && !found; i--)
                    if (w->items[i].kind == IT_USER && w->items[i].input && strstr(w->items[i].input, path)) found = true;
                if (STILL_WAITING(!found, at, 10)) break;
                sent = found && w->nattach == 0 && w->nquotes == 0;
                if (yc_now() - at < 1.0) break;   /* (its thumbnail decoded, the turn under way) */
                shot("paste-sent");
                for (int i = w->nitems - 1; i >= 0; i--)   /* the picture went as {path, label}, the label before it */
                    if (w->items[i].kind == IT_USER && w->items[i].input && strstr(w->items[i].input, path)) { labelled = strstr(w->items[i].input, "\"label\":\"[Image ") != NULL; break; }
                phase = 3; break;
            }
            for (int i = 0; w && i < w->nitems; i++)   /* the turn's request, answered so it ends */
                if (w->items[i].kind == IT_PERMISSION && !w->items[i].resolved) {
                    yc_msg *m = yc_msg_new(CMD_PERMISSION); m->thread = w->id; m->seq = w->items[i].seq; m->s1 = pick_allow(w->items[i].input);
                    yc_core_send(m);
                    w->items[i].resolved = 1;
                }
            if (STILL_WAITING(w && ui_thread_busy(w), at, 20)) break;
            {
                char bp[1024];   /* the agent got the label just before the picture (the mock writes the blocks' order) */
                yc_snprintf(bp, sizeof bp, "%s/mock-acp-blocks.txt", getenv("YCODE_DATA_DIR"));
                char blocks[512] = { 0 };
                FILE *bf = fopen(bp, "rb");
                if (bf) { size_t got = fread(blocks, 1, sizeof blocks - 1, bf); blocks[got] = 0; fclose(bf); }
                labelled = labelled && (strstr(blocks, "text:[Image 1],resource_link,text") || strstr(blocks, "text:[Image 1],image,text") || (strstr(blocks, "text:[Image ") && strstr(blocks, ",text") > strstr(blocks, "text:[Image ")));
                if (!labelled) fprintf(stderr, "selftest: paste blocks [%s]\n", blocks);
            }
            fprintf(stderr, "selftest: paste kept=%d attached=%d sent=%d thumb=%d preview=%d token=%d label=%d\n", kept, attached, sent, thumbed, previewed, tokened, labelled);
            clear_env("YCODE_SELFTEST_PASTE");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_ASKROW") && yc_now() - S.step_t > 1.5) {   /* a request answered from the thread list, in place */
            static int phase, asked, settled, same_thread, same_root;
            static int64_t first, root0, wt;
            static double at;
            ui_thread *w = wt ? model_thread(wt) : NULL;
            if (phase == 0) {
                if (!t) break;
                first = t->id; root0 = t->root;
                M.sidebar_shown = true; M.threads_open = true;
                M.select_next_new = t->project;   /* another folder's thread: a worktree; the mock that asks (not the person's last agent) */
                ui_cmd(CMD_NEW_THREAD, t->project, 0, "mock", NULL, 1, 0);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {
                for (int i = 0; i < M.nthreads && !wt; i++) if (M.threads[i]->root && M.threads[i]->root != root0 && M.threads[i]->item_count == 0) wt = M.threads[i]->id;
                if (STILL_WAITING(!wt, at, 15)) break;
                ui_select_thread(first);   /* back home: the request comes from elsewhere */
                if (wt) { yc_msg *m = yc_msg_new(CMD_PROMPT); m->thread = wt; m->s1 = yc_strdup("write the file"); yc_core_send(m); }
                at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* the request, in the thread's summary */
                if (STILL_WAITING((!w || !w->ask_seq), at, 15)) break;
                asked = w && w->ask_seq > 0 && w->pending == 1 && w->ask_title != NULL;
                ui_thread_list_test_hover(wt);
                phase = 3; S.step_t = yc_now() - 1.2; break;
            }
            if (phase == 3) { shot("threads-ask"); phase = 4; break; }
            if (phase == 4) { ui_thread_list_test_hover(0); ui_thread_list_test_answer(wt); at = yc_now(); phase = 5; break; }
            if (phase == 5) {
                if (STILL_WAITING(w && w->pending, at, 10)) break;
                settled = w && !w->pending && !w->ask_seq && ui_thread_list_test_answered() == 1;
                same_thread = M.selected == first;
                same_root = ui_session_root() == root0;
                at = yc_now(); phase = 6; break;
            }
            if (STILL_WAITING(phase == 6 && w && ui_thread_busy(w), at, 10)) break;   /* its turn goes on to its end */
            fprintf(stderr, "selftest: askrow asked=%d settled=%d same_thread=%d same_root=%d\n", asked, settled, same_thread, same_root);
            clear_env("YCODE_SELFTEST_ASKROW");
            S.step_t = yc_now() - 1.0;
            break;
        }
        if (getenv("YCODE_SELFTEST_KEPT") && yc_now() - S.step_t > 1.5) {
            /* V6: the core keeps a key's last result. The root's listing asked for, its copy dropped, asked again: answered
             * from what the core kept, not computed again. Dropped again, a file made in the root meanwhile (watched while it
             * lingers): the kept listing at once, shown as refreshing, then the new one with the file, computed once */
            static int phase;
            static double at, asked;
            static unsigned long c0, k0, olds0;
            static int fresh_took, fresh_computed, fresh_kept, stale_shown, stale_updated, stale_computed;
            ui_thread *t = model_thread(M.selected);
            if (!t) break;
            char spec[64];   /* RK_STATS for this key: its own computations (the root's watch computes other keys meanwhile: the folder made here) */
            yc_snprintf(spec, sizeof spec, "%d\t%lld\t0\tkept-dir", RK_DIR, (long long)t->root);
            yc_rkey dir = { RK_DIR, t->root, 0, "kept-dir" }, stk = { RK_STATS, 0, 0, spec };   /* (a folder no view lists: the tree's root would be asked again at once) */
            unsigned long computed_now = 0, kept_now = 0;
            bool stats = false;
            if (phase == 1 || phase == 4 || phase == 7) {   /* the core's counts, asked afresh */
                const ui_res *st = ui_res_use(stk, YC_PRIO_VISIBLE);
                const char *kl = st->state == RS_READY && st->blob ? strstr(st->blob, "kept\t") : NULL;
                const char *kc = st->state == RS_READY && st->blob ? strstr(st->blob, "\nkey\t") : NULL;
                if (kl && kc && sscanf(kl, "kept\t%*u\t%lu", &kept_now) == 1 && sscanf(kc, "\nkey\t%lu", &computed_now) == 1) stats = true;
                if (STILL_WAITING(!stats, at, 5)) break;
                ui_res_forget(stk);
            }
            if (phase == 0) {   /* the listing in */
                static bool made;
                if (!made) {   /* (written here, no shell: on Windows system() is cmd) */
                    char *kd = yc_printf("%s/kept-dir", getenv("YCODE_SELFTEST"));
                    if (!yc_fs_mkdirs(kd, YC_FS_SHARED, NULL) || !test_put(kd, "a.txt", "a\n")) fprintf(stderr, "selftest: kept setup failed\n");
                    free(kd);
                }
                made = true;
                const ui_res *r = ui_res_use(dir, YC_PRIO_VISIBLE);
                if (STILL_WAITING(r->state != RS_READY, S.step_t, 10)) break;
                ui_res_forget(stk);
                at = yc_now(); phase = 1; break;
            }
            if (phase == 1) {   /* settled first: the folder made above has the key computed again by its watch (the file in it,
                                 * 75 ms later, more under load) for a while; at most 10 s */
                static double settle_from, settled_at;
                static unsigned long seen = (unsigned long)-1;
                if (!settle_from) settle_from = yc_now();
                if (computed_now != seen) { seen = computed_now; settled_at = yc_now(); }
                if (yc_now() - settled_at < 1.2 && yc_now() - settle_from < 10) { at = yc_now(); break; }
                c0 = computed_now; k0 = kept_now; ui_res_forget(dir); at = yc_now(); phase = 2; break;
            }
            if (phase == 2) {   /* asked again, a moment later: from what is kept */
                if (yc_now() - at < 0.5) break;
                ui_res_use(dir, YC_PRIO_VISIBLE);
                asked = yc_now(); phase = 3; break;
            }
            if (phase == 3) {
                const ui_res *r = ui_res_use(dir, YC_PRIO_VISIBLE);
                if (STILL_WAITING(r->state != RS_READY, asked, 5)) break;
                fresh_took = (int)((yc_now() - asked) * 1000);
                at = yc_now(); phase = 4; break;
            }
            if (phase == 4) {
                fresh_computed = (int)(computed_now - c0);
                fresh_kept = (int)(kept_now - k0);
                c0 = computed_now;
                ui_res_forget(dir);
                char *kd = yc_printf("%s/kept-dir", getenv("YCODE_SELFTEST"));
                if (!test_put(kd, "kept-new.txt", "k\n")) fprintf(stderr, "selftest: kept write failed\n");
                free(kd);
                at = yc_now(); phase = 5; break;
            }
            if (phase == 5) {   /* the change seen while it lingers; asked again */
                if (yc_now() - at < 1.0) break;
                ui_res_stats rs;
                ui_res_get_stats(&rs);
                olds0 = rs.olds;
                ui_res_use(dir, YC_PRIO_VISIBLE);
                asked = yc_now(); phase = 6; break;
            }
            if (phase == 6) {
                const ui_res *r = ui_res_use(dir, YC_PRIO_VISIBLE);
                bool in = r->state == RS_READY && !r->refreshing && r->blob && strstr(r->blob, "kept-new.txt");
                if (STILL_WAITING(!in, asked, 10)) break;
                stale_updated = in;
                ui_res_stats rs;
                ui_res_get_stats(&rs);
                stale_shown = (int)(rs.olds - olds0);   /* the kept, old listing came first (maybe in the same frame as the new) */
                at = yc_now(); phase = 7; break;
            }
            if (phase == 7) stale_computed = (int)(computed_now - c0);
            fprintf(stderr, "selftest: kept fresh_computed=%d fresh_kept=%d fresh_ms=%d stale_shown=%d updated=%d stale_computed=%d\n",
                    fresh_computed, fresh_kept, fresh_took, stale_shown, stale_updated, stale_computed);
            { char *kd = yc_printf("%s/kept-dir", getenv("YCODE_SELFTEST")); if (!test_rm_tree(kd, 0)) fprintf(stderr, "selftest: kept cleanup failed\n"); free(kd); }
            clear_env("YCODE_SELFTEST_KEPT");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_LONG") && yc_now() - S.step_t > 1.5) {   /* a long thread: opened, in the middle, anchored */
            static int phase, seq0, frames, same, forgot;
            static double t0;
            static float y0, moved, off0;
            static ui_thread *lt;
            int seq, built, loaded, estimated;
            float ay;
            if (phase == 0) {
                for (int i = 0; i < M.nthreads; i++) if (!lt || M.threads[i]->item_count > lt->item_count) lt = M.threads[i];
                if (!lt) break;
                ui_tab_open_thread(lt->id);
                t0 = yc_now();
                phase = 1;
                break;
            }
            if (phase == 1) {   /* every entry in, and a moment for the pages */
                const ui_res *r = ui_res_peek(ui_rkey(RK_ITEMS, lt->id));
                if (STILL_WAITING((!r || r->state != RS_READY || lt->nitems < lt->item_count || yc_now() - t0 < 1.0), t0, 10)) break;
                ui_chat_test_view(&seq, &ay, &built, &loaded, &estimated);
                cui_scroll_info si = ui_chat_test_scroll_info();
                bool end = si.y + si.view_h >= si.content_h - 1;
                fprintf(stderr, "selftest: long open items=%d built=%d loaded=%d at_end=%d\n", lt->nitems, built, loaded, end && lt->at_bottom);
                shot("long-open");   /* taken at this frame's end: the next step waits a frame */
                phase = 11;
                break;
            }
            if (phase == 11) {
                ui_chat_test_scroll(ui_chat_test_scroll_info().content_h / 2);
                t0 = yc_now();
                phase = 2;
                break;
            }
            if (phase == 2) {   /* in the middle: what shows has its content */
                if (yc_now() - t0 < 1.0) break;
                ui_chat_test_view(&seq, &ay, &built, &loaded, &estimated);
                fprintf(stderr, "selftest: long middle built=%d loaded=%d estimated=%d\n", built, loaded, estimated);
                shot("long-middle");
                phase = 12;
                break;
            }
            if (phase == 12) {   /* the heights above the view forgotten: the space above changes, the first item in view must not move */
                ui_chat_test_view(&seq, &ay, &built, &loaded, &estimated);
                seq0 = seq;
                y0 = ay;
                off0 = ui_chat_test_scroll_info().y;
                /* (not built in the last frame either: one built then is measured again from its rectangle at once, as if
                 * nothing were forgotten). Each one's height made wrong by a known amount, not cleared: cleared, the estimate
                 * that takes its place can be what it measured (Windows' fonts: shift=0), and nothing above would change */
                for (int i = 0; i < lt->nitems && lt->items[i].seq < seq; i++)
                    if (lt->items[i].height > 0) { lt->items[i].height += 97; lt->items[i].built = 0; forgot++; }
                phase = 3;
                break;
            }
            if (phase == 3) {   /* the offset's largest move over the frames (once measured again it may come back) */
                static float shift;
                ui_chat_test_view(&seq, &ay, &built, &loaded, &estimated);
                if (seq == seq0) { same++; float d = ay - y0; if (d < 0) d = -d; if (d > moved) moved = d; }
                float sh = ui_chat_test_scroll_info().y - off0;
                if (sh < 0) sh = -sh;
                if (sh > shift) shift = sh;
                if (++frames < 20) break;
                fprintf(stderr, "selftest: long anchor forgot=%d same=%d/%d moved=%.1f shift=%.0f\n", forgot, same, frames, moved, shift);
                shot("long-anchored");
                t0 = yc_now();
                phase = 20;
                break;
            }
            if (phase >= 20 && phase < 30) {   /* scrolled up: the round button to the end shows; pressed, the view is at the end, it goes */
                static int shown, back;
                static cui_rect br;
                if (phase == 20) {
                    if (STILL_WAITING(!ui_chat_test_to_end(&br), t0, 3)) break;
                    shown = 1;
                    cui_input_mouse_move(ui, br.x + br.w / 2, br.y + br.h / 2);
                    phase = 21; break;
                }
                if (phase == 21) {   /* hovered first: its round hover in a shot (taken as this frame ends), then pressed */
                    static double hover_at;
                    if (!hover_at) hover_at = yc_now();
                    if (yc_now() - hover_at < 1.2) { cui_request_wakeup(ui, 1.0f / 30); break; }   /* (its tooltip's delay) */
                    if (hover_at > 0) { hover_at = -1; shot("to-end-hover"); break; }
                    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 22; break;
                }
                if (phase == 22) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); cui_input_mouse_move(ui, 2, 2); t0 = yc_now(); phase = 23; break; }
                cui_scroll_info si = ui_chat_test_scroll_info();
                bool end = lt->at_bottom && si.y + si.view_h >= si.content_h - 1 && !ui_chat_test_to_end(NULL);
                if (STILL_WAITING(!end, t0, 3)) break;
                back = end;
                fprintf(stderr, "selftest: long to_end shown=%d back=%d\n", shown, back);
                t0 = yc_now();
                phase = 30;
                break;
            }
            /* the index held newer than what the core serves its pages from (a thread the core let go of: the database's
             * versions are 0): the first page's entries made newer, its copy dropped, scrolled to: the page does not fit,
             * the index comes again, the page fills in (it used to be asked for again every frame, placeholders forever) */
            if (phase >= 30 && phase < 40) {
                static unsigned long resyncs0;
                if (phase == 30) {
                    int made = 0;
                    for (int i = 0; i < YC_PAGE_ITEMS && i < lt->nitems; i++) if (!lt->items[i].loaded) { lt->items[i].ver = 7; made++; }
                    ui_res_forget((yc_rkey){ RK_PAGE, lt->id, 0, NULL });
                    ui_res_stats rs;
                    ui_res_get_stats(&rs);
                    resyncs0 = rs.resyncs;
                    ui_chat_test_scroll(0);
                    if (!made) { fprintf(stderr, "selftest: long resync made=0\n"); phase = 4; break; }
                    t0 = yc_now();
                    phase = 31;
                    break;
                }
                ui_chat_test_view(&seq, &ay, &built, &loaded, &estimated);
                bool top = lt->nitems && lt->items[0].loaded;
                if (STILL_WAITING(!top || built != loaded, t0, 5)) break;
                ui_res_stats rs;
                ui_res_get_stats(&rs);
                fprintf(stderr, "selftest: long resync top=%d built=%d loaded=%d resyncs=%lu\n", top, built, loaded, rs.resyncs - resyncs0);
                t0 = yc_now();
                phase = 4;
                break;
            }
            /* a tool's long output came cut; opened, it is fetched whole (RK_TOOLOUT) */
            static int tool = -1;
            for (int i = 0; tool < 0 && i < lt->nitems; i++) if (lt->items[i].loaded && lt->items[i].kind == IT_TOOL && lt->items[i].out_full) tool = i;
            size_t n = 0;
            const char *whole = tool >= 0 ? model_tool_output(lt, &lt->items[tool], &n) : NULL;
            if (STILL_WAITING(!whole, t0, 5)) break;
            static bool told;
            if (!told) {
                fprintf(stderr, "selftest: long toolout cut=%zu whole=%zu want=%u\n", tool >= 0 && lt->items[tool].output ? strlen(lt->items[tool].output) : 0, n,
                        tool >= 0 ? lt->items[tool].out_full : 0);
                told = true;
                t0 = yc_now();
            }
            /* V3: the core's measures (RK_STATS): the pages came on the DB lane, and the subscriptions' answers were timed */
            const ui_res *st = ui_res_use((yc_rkey){ RK_STATS, 0, 0, NULL }, YC_PRIO_VISIBLE);
            if (STILL_WAITING(st->state != RS_READY, t0, 5)) break;
            unsigned db_tasks = 0, answers = 0;
            const char *db = st->blob ? strstr(st->blob, "lane\tdb\t") : NULL, *first = st->blob ? strstr(st->blob, "first\t") : NULL;
            if (db) sscanf(db, "lane\tdb\t%*d\t%*d\t%u", &db_tasks);
            if (first) sscanf(first, "first\t%u", &answers);
            ui_res_stats rs;
            ui_res_get_stats(&rs);
            fprintf(stderr, "selftest: long stats db_tasks=%u answers=%u ui_first=%u\n", db_tasks, answers, rs.first.count);
            clear_env("YCODE_SELFTEST_LONG");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_WATCH") && yc_now() - S.step_t > 1.5) {   /* two panes' files and a folder, changed by someone else */
            static int phase;
            static double t0;
            ui_thread *t = model_thread(M.selected);
            int a = -1, b = -1;
            for (int i = 0; i < M.ntabs; i++) {
                if (M.tabs[i].kind != TAB_FILE || !M.tabs[i].path) continue;
                if (!strcmp(M.tabs[i].path, "src/tab1.txt")) a = i;
                if (!strcmp(M.tabs[i].path, "src/tab2.txt")) b = i;
            }
            if (!t) break;
            if (phase == 0) {   /* tab 1 on the left, tab 2 on the right (focused); the tree shows src/ */
                ui_tab_open_file(t->root, "src/tab2.txt", false);
                for (int i = M.ntabs - 1; i >= 0; i--)
                    if (M.tabs[i].kind != TAB_FILE || !M.tabs[i].path || (strcmp(M.tabs[i].path, "src/tab1.txt") && strcmp(M.tabs[i].path, "src/tab2.txt"))) ui_tab_close(i);
                M.sidebar_view = VIEW_FILES;
                M.sidebar_shown = true;
                ui_files_expand(t->root, "src");
                phase = 1;
                S.step_t = yc_now() - 1.0;
                break;
            }
            if (phase == 1) {
                if (a < 0 || b < 0) break;
                ui_tab_activate(b);
                ui_split_active();
                phase = 2;
                break;
            }
            if (phase == 2) {   /* both shown a while: their files' states known. Then: one written in place, one renamed over */
                ui_project *pr = model_project(t->project);
                const char *dir = t->worktree && *t->worktree ? t->worktree : pr ? pr->path : ".";
                char *p1 = yc_printf("%s/src/tab1.txt", dir), *tmp = yc_printf("%s/src/tab1.tmp", dir), *p2 = yc_printf("%s/src/tab2.txt", dir),
                     *p3 = yc_printf("%s/src/fresh.txt", dir), *p4 = yc_printf("%s/README.md", dir);
                FILE *f = fopen(p4, "ab"); if (f) { fputs("changed outside\n", f); fclose(f); }   /* tracked: its letter becomes M */
                free(p4);
                f = fopen(tmp, "wb"); if (f) { fputs("tab 1 changed\n", f); fclose(f); }
                yc_fs_rename(tmp, p1, NULL);
                f = fopen(p2, "wb"); if (f) { fputs("tab 2 changed\n", f); fclose(f); }
                f = fopen(p3, "wb"); if (f) { fputs("new\n", f); fclose(f); }
                free(p1); free(tmp); free(p2); free(p3);
                t0 = yc_now();
                phase = 3;
                break;
            }
            char first1[256], first2[256];
            bool d1 = ui_editor_test_drew(ui, "src/tab1.txt", first1, sizeof first1), d2 = ui_editor_test_drew(ui, "src/tab2.txt", first2, sizeof first2);
            bool one = d1 && !strcmp(first1, "tab 1 changed"), two = d2 && !strcmp(first2, "tab 2 changed"), tree = ui_files_test_has("src/fresh.txt");
            /* the git letters follow without being polled (RK_GITSTATUS, the root's watch) */
            const ui_gitstatus *gs = model_git_status(t->root, YC_PRIO_VISIBLE);
            char readme = model_git_letter(gs, "README.md"), fresh = model_git_letter(gs, "src/fresh.txt");
            bool letters = readme == 'M' && fresh == 'U';
            if (STILL_WAITING(!(one && two && tree && letters), t0, 6)) break;
            fprintf(stderr, "selftest: watch other_pane=%d focused=%d tree=%d letters=%c%c seconds=%.1f\n", one, two, tree, readme ? readme : '-', fresh ? fresh : '-', yc_now() - t0);
            shot("watch");
            if (b >= 0) ui_tab_close(b);   /* its pane empties and goes: the next run starts with one pane, as it found it */
            clear_env("YCODE_SELFTEST_WATCH");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_PANES") && yc_now() - S.step_t > 1.5) {   /* split, focus by click, drag the divider, split by dropping a tab, close a pane */
            static int phase, step, split, focus, divider, dropped, pruned, lifted, moved_back;
            static float x0, y0, w0;
            ui_thread *t = model_thread(M.selected);
            int a = -1, b = -1, c = -1;
            for (int i = 0; i < M.ntabs; i++) {
                if (M.tabs[i].kind != TAB_FILE || !M.tabs[i].path) continue;
                if (!strcmp(M.tabs[i].path, "src/tab1.txt")) a = i;
                if (!strcmp(M.tabs[i].path, "src/tab2.txt")) b = i;
                if (!strcmp(M.tabs[i].path, "src/tab3.txt")) c = i;
            }
            switch (phase) {
            case 0:
                if (!t) break;
                ui_tab_open_file(t->root, "src/tab2.txt", false);
                ui_tab_open_file(t->root, "src/tab3.txt", false);
                for (int i = M.ntabs - 1; i >= 0; i--)   /* only the three, so their strip shows them all */
                    if (M.tabs[i].kind != TAB_FILE || !M.tabs[i].path || strncmp(M.tabs[i].path, "src/tab", 7)) ui_tab_close(i);
                phase = 1;
                S.step_t = yc_now() - 1.2;
                break;
            case 1:   /* tab 2 into a pane of its own, on the right */
                ui_tab_activate(b);
                ui_split_active();
                split = ui_panes_count() == 2 && M.tabs[b].pane != M.tabs[c].pane && ui_pane_focused() == M.tabs[b].pane;
                phase = 2;
                S.step_t = yc_now() - 1.2;
                break;
            case 2: {   /* a click in the left pane takes the focus there */
                cui_rect r = ui_pane_rect(M.tabs[c].pane);
                cui_input_mouse_move(ui, r.x + r.w / 2, r.y + r.h / 2);
                phase = 3;
                break;
            }
            case 3: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 4; break;
            case 4: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 5; S.step_t = yc_now() - 1.2; break;
            case 5: {
                focus = ui_pane_focused() == M.tabs[c].pane;
                shot("panes");
                cui_rect r = ui_pane_rect(M.tabs[c].pane);   /* its right edge is the divider */
                x0 = r.x + r.w + 0.5f;
                y0 = r.y + r.h / 2;
                w0 = r.w;
                cui_input_mouse_move(ui, x0, y0);
                phase = 6;
                break;
            }
            case 6: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 7; break;
            case 7: step++; cui_input_mouse_move(ui, x0 - 10 * (float)step, y0); if (step >= 10) phase = 8; break;
            case 8: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 9; S.step_t = yc_now() - 1.2; break;
            case 9: {
                cui_rect r = ui_pane_rect(M.tabs[c].pane);
                divider = fabsf(r.w - (w0 - 100)) < 3;
                /* drag tab 1 from the left strip onto the right pane's right edge */
                cui_rect ta = ui_tabs_rect(a), rp = ui_pane_rect(M.tabs[b].pane);
                x0 = ta.x + ta.w / 2;
                y0 = ta.y + ta.h / 2;
                w0 = rp.x + rp.w * 0.9f;
                cui_input_mouse_move(ui, x0, y0);
                step = 0;
                phase = 10;
                (void)rp;
                break;
            }
            case 10: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 11; break;
            case 11: {
                if (step == 9) {   /* most of the way: the tab drawn at the pointer, off its strip; the hint shot with it */
                    cui_rect l = ui_tabs_test_lift(), ta = ui_tabs_rect(a);
                    lifted = l.w > 0 && l.y > ta.y + ta.h;
                    shot("panes-lift");
                }
                step++;
                cui_rect rp = ui_pane_rect(M.tabs[b].pane);
                float ty = rp.y + rp.h / 2;
                cui_input_mouse_move(ui, x0 + (w0 - x0) * (float)step / 12, y0 + (ty - y0) * (float)step / 12);
                if (step >= 12) phase = 12;
                break;
            }
            case 12: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 13; S.step_t = yc_now() - 1.2; break;
            case 13:
                dropped = ui_panes_count() == 3 && M.tabs[a].pane != M.tabs[b].pane && M.tabs[a].pane != M.tabs[c].pane;
                shot("panes-3");
                ui_tab_close(a);   /* its pane had only it: the pane goes */
                pruned = ui_panes_count() == 2;
                phase = 14;
                S.step_t = yc_now() - 1.2;
                break;
            case 14: {   /* the right pane's tab into the left pane's middle: a strip drawn after another one handles its own drop */
                cui_rect tb = ui_tabs_rect(b), rc = ui_pane_rect(M.tabs[c].pane), rb = ui_pane_rect(M.tabs[b].pane);
                /* (its rectangle once drawn where it now is, inside its own pane: the frame after a's close may still have the
                 * old one; on Windows the shot before took the time of the frames between) */
                static int waited;   /* (30 frames at most: then on as before) */
                if (!(tb.w > 0 && tb.x >= rb.x && tb.x + tb.w <= rb.x + rb.w + 1) && waited++ < 30) break;
                waited = 0;
                x0 = tb.x + tb.w / 2;
                y0 = tb.y + tb.h / 2;
                w0 = rc.x + rc.w / 2;
                cui_input_mouse_move(ui, x0, y0);
                step = 0;
                phase = 15;
                break;
            }
            case 15: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 16; break;
            case 16: {
                step++;
                cui_rect rc = ui_pane_rect(M.tabs[c].pane);
                cui_input_mouse_move(ui, x0 + (w0 - x0) * (float)step / 12, y0 + (rc.y + rc.h / 2 - y0) * (float)step / 12);
                if (step >= 12) phase = 17;
                break;
            }
            case 17: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 18; S.step_t = yc_now() - 1.2; break;
            case 18:
                moved_back = M.tabs[b].pane == M.tabs[c].pane && ui_panes_count() == 1;
                fprintf(stderr, "selftest: panes split=%d focus=%d divider=%d dropped=%d pruned=%d lifted=%d moved_back=%d\n", split, focus, divider, dropped,
                        pruned, lifted, moved_back);
                for (int i = M.ntabs - 1; i >= 0; i--)   /* leave the window as the next scenarios expect: one pane, the thread's tab */
                    if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strncmp(M.tabs[i].path, "src/tab", 7)) ui_tab_close(i);
                if (t) ui_tab_open_thread(t->id);
                clear_env("YCODE_SELFTEST_PANES");
                S.step_t = yc_now() - 1.6;
                break;
            }
            break;
        }
        if (getenv("YCODE_SELFTEST_TABDRAG") && yc_now() - S.step_t > 1.5) {   /* a preview tab (its name lighter); a tab dragged past two others lands after them,
                                                                               * drawn at the pointer on the way; one dragged off and let go after Esc stays */
            static int phase, step, follows, slot, escaped;
            static float y, x0, x1;
            ui_thread *t = model_thread(M.selected);
            int a = -1, c = -1;
            for (int i = 0; i < M.ntabs; i++) {
                if (M.tabs[i].kind != TAB_FILE || !M.tabs[i].path) continue;
                if (!strcmp(M.tabs[i].path, "src/tab1.txt")) a = i;
                if (!strcmp(M.tabs[i].path, "src/tab3.txt")) c = i;
            }
            if (phase == 0 && t) {
                ui_tab_open_file(t->root, "src/tab2.txt", false);
                ui_tab_open_file(t->root, "src/tab3.txt", false);
                ui_tab_activate(a);
                phase = 1;
                S.step_t = yc_now() - 1.2;
                break;
            }
            if (phase == 1) {
                shot("tabs-preview");
                fprintf(stderr, "selftest: tabdrag before a=%d c=%d preview=%d\n", a, c, a >= 0 && M.tabs[a].preview);
                cui_rect ra = ui_tabs_rect(a), rc = ui_tabs_rect(c);
                y = ra.y + ra.h / 2;
                x0 = ra.x + ra.w / 2;
                x1 = a < c ? rc.x + rc.w * 0.9f : rc.x + rc.w * 0.1f;   /* to the far side of tab 3, whichever that is */
                cui_input_mouse_move(ui, x0, y);
                phase = 2;
                break;
            }
            if (phase == 2) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 3; break; }
            if (phase == 3) {   /* along the strip in steps, a frame each */
                if (step == 6) {   /* halfway: the tab at the pointer (pressed in its middle), on the strip's line */
                    cui_rect l = ui_tabs_test_lift(), ra = ui_tabs_rect(a);
                    float mx = x0 + (x1 - x0) * 6 / 12;
                    follows = l.w > 0 && fabsf(l.x + l.w / 2 - mx) < 2 && fabsf(l.y - ra.y) < 1;
                    slot = l.w > 0 && fabsf(ra.x - l.x) > 2;   /* its own place left behind as a slot */
                    shot("tabs-lift");
                }
                step++;
                cui_input_mouse_move(ui, x0 + (x1 - x0) * (float)step / 12, y);
                if (step >= 12) phase = 4;
                break;
            }
            if (phase == 4) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 5; break; }
            if (phase == 5) {   /* tab 1 again, down into its pane's right half */
                fprintf(stderr, "selftest: tabdrag after a=%d c=%d\n", a, c);
                cui_rect ra = ui_tabs_rect(a);
                x0 = ra.x + ra.w / 2;
                y = ra.y + ra.h / 2;
                cui_input_mouse_move(ui, x0, y);
                step = 0;
                phase = 6;
                break;
            }
            if (phase == 6) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); phase = 7; break; }
            if (phase == 7) {
                cui_rect rp = ui_pane_rect(M.tabs[a].pane);
                step++;
                cui_input_mouse_move(ui, x0 + (rp.x + rp.w * 0.9f - x0) * (float)step / 8, y + (rp.y + rp.h / 2 - y) * (float)step / 8);
                if (step >= 8) phase = 8;
                break;
            }
            if (phase == 8) { cui_input_key(ui, CUI_KEY_ESCAPE, true, 0); phase = 9; break; }
            if (phase == 9) { cui_input_key(ui, CUI_KEY_ESCAPE, false, 0); escaped = ui_tabs_test_lift().w == 0; phase = 10; break; }
            if (phase == 10) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); phase = 11; break; }
            escaped = escaped && ui_panes_count() == 1;
            fprintf(stderr, "selftest: tabdrag lift follows=%d slot=%d escaped=%d\n", follows, slot, escaped);
            for (int i = M.ntabs - 1; i >= 0; i--)   /* its tabs go: the files are removed after the run */
                if (M.tabs[i].kind == TAB_FILE && M.tabs[i].path && !strncmp(M.tabs[i].path, "src/tab", 7)) ui_tab_close(i);
            clear_env("YCODE_SELFTEST_TABDRAG");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_SLIDE") && yc_now() - S.step_t > 1.5) {   /* the caret slides to a new line, then rests on it */
            static int phase;
            static double moved;
            static float mid = -1;
            if (phase == 0) { ui_smooth_caret = 2; ui_editor_test_caret(0, 0); phase = 1; S.step_t = yc_now() - 1.3; break; }
            if (phase == 1) { ui_editor_test_caret(8, 0); moved = yc_now(); phase = 2; break; }
            float drawn, target;
            ui_editor_caret_drawn(&drawn, &target);
            double since = yc_now() - moved;
            if (phase == 2 && since > 0.02 && since < 0.1 && mid < 0) mid = drawn > 0.5f && drawn < target - 0.5f ? 1 : 0;
            static int paints0 = -1;
            if (since < 0.4) break;
            if (paints0 < 0) { paints0 = ui_editor_caret_paints(); break; }
            if (since < 1.6) break;   /* over a whole blink: the caret was painted in some of these frames */
            static int rests = -1, typed = -1;
            if (rests < 0) { rests = fabsf(drawn - target) < 0.01f && target > 0; cui_input_text(ui, "x"); break; }   /* an edit moves it a letter on */
            if (typed < 0) {   /* there in the frame of the edit: no slide after typing; then the edit undone */
                typed = fabsf(drawn - target) < 0.01f && target > 0;
                cui_input_key(ui, CUI_KEY_Z, true, CUI_MOD_PRIMARY); cui_input_key(ui, CUI_KEY_Z, false, CUI_MOD_PRIMARY);
                break;
            }
            fprintf(stderr, "selftest: slide between=%d rests=%d painted=%d typed=%d\n", mid > 0, rests, ui_editor_caret_paints() > paints0, typed);
            ui_smooth_caret = 0;
            clear_env("YCODE_SELFTEST_SLIDE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_FOLD") && yc_now() - S.step_t > 1.5) {   /* ⌥⌘[ folds the block around the caret; down steps over it; a caret inside opens it */
            static int phase, hidden, down;
            if (phase == 0) { ui_editor_test_caret(3, 0); ui_editor_test_fold(true); phase = 1; S.step_t = yc_now() - 1.3; break; }
            if (phase == 1) {
                hidden = ui_editor_lines() - ui_editor_rows();
                ui_editor_test_caret(1, 0);
                ui_editor_test_down(ui);
                down = ui_editor_caret_line();
                shot("fold");
                phase = 2;
                S.step_t = yc_now() - 1.3;
                break;
            }
            if (phase == 2) { ui_editor_test_caret(5, 0); phase = 3; S.step_t = yc_now() - 1.3; break; }
            /* the mouse: a click on line 1's arrow, held for some frames, folds it once; a second opens it */
            static int opened, held, clicked_fold = -1, clicked_open = -1;
            static float fx, fy;
            if (phase == 3) { opened = ui_editor_lines() == ui_editor_rows(); if (!ui_editor_test_fold_point(1, &fx, &fy)) break; phase = 4; held = 0; }
            if (phase == 4 || phase == 6) {
                if (held == 0) cui_input_mouse_move(ui, fx, fy);   /* over it first, as a hand would be */
                if (held == 1) cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
                if (++held < 10) break;   /* held over several frames: it must not toggle on each */
                cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
                phase++;
                S.step_t = yc_now() - 1.3;
                break;
            }
            if (phase == 5) { clicked_fold = ui_editor_lines() - ui_editor_rows(); phase = 6; held = 0; break; }
            if (phase == 7) {
                clicked_open = ui_editor_lines() - ui_editor_rows();
                /* scrolled to the bottom, folding a visible block keeps sy anchored (no drop); scrolling up ratchets slack down */
                cui_input_mouse_move(ui, fx + 200, fy + 100);
                phase = 8;
                break;
            }
            static int bottom_hold, ratchet;
            static double sy0, sy_up;
            double sy, sx;
            float tw, vh, cx;
            if (!ui_editor_test_view(&sy, &sx, &tw, &vh, &cx)) break;
            if (phase == 8) { cui_input_scroll(ui, 0, -10000); phase = 9; S.step_t = yc_now() - 1.3; break; }
            if (phase == 9) {
                sy0 = sy;
                ui_editor_test_caret(65, 0);   /* inside def h(self) (lines 63..83), visible while scrolled to the bottom */
                ui_editor_test_fold_moving(true);
                phase = 10;
                S.step_t = yc_now() - 1.1;   /* wait past 160 ms fold motion + extra frames */
                break;
            }
            if (phase == 10) {
                if (ui_editor_test_fold_motion()) break;
                bottom_hold = sy0 > 0 && ui_editor_lines() - ui_editor_rows() == 20 && fabs(sy - sy0) < 0.5;
                shot("fold-bottom");
                cui_input_scroll(ui, 0, 5);   /* scroll up: slack ratchets down */
                phase = 11;
                S.step_t = yc_now() - 1.3;
                break;
            }
            if (phase == 11) {
                sy_up = sy;
                cui_input_scroll(ui, 0, -10000);   /* scrolling down stops at sy_up, not re-entering reclaimed slack */
                phase = 12;
                S.step_t = yc_now() - 1.3;
                break;
            }
            ratchet = sy_up < sy0 - 1 && fabs(sy - sy_up) < 0.5;
            fprintf(stderr, "selftest: fold hidden=%d down=%d opened=%d clicked=%d,%d bottom_hold=%d ratchet=%d\n",
                    hidden, down, opened, clicked_fold, clicked_open, bottom_hold, ratchet);
            clear_env("YCODE_SELFTEST_FOLD");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_STICKYLINES") && yc_now() - S.step_t > 1.5) {   /* scrolled into a nested block: its headers pinned */
            static int phase;
            if (phase == 0) { ui_editor_test_scroll(5); phase = 1; S.step_t = yc_now() - 1.2; break; }
            fprintf(stderr, "selftest: sticky lines=%s\n", ui_editor_sticky());
            shot("sticky-lines");
            clear_env("YCODE_SELFTEST_STICKYLINES");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_HSCROLL") && yc_now() - S.step_t > 1.5) {   /* no scrolling past the end; sideways by the wheel and to the caret */
            static int phase;
            static int bottom, wheel, reveal, back;
            double sy, sx;
            float tw, vh, cx, fx, fy;
            int wide_line = ui_editor_lines() - 4;   /* the long line (the file ends with two short ones and a newline) */
            if (!ui_editor_test_view(&sy, &sx, &tw, &vh, &cx)) break;
            if (phase == 0) {   /* the pointer over the text first: the wheel goes where it was last frame */
                if (!ui_editor_test_fold_point(0, &fx, &fy)) break;
                cui_input_mouse_move(ui, fx + 200, fy + 100);
                phase = 1;
                break;
            }
            if (phase == 1) {
                cui_input_scroll(ui, 0, -10000);   /* far down */
                phase = 2;
                S.step_t = yc_now() - 1.2;
                break;
            }
            if (phase == 2) {   /* the last line at the bottom: scrolled no further */
                double want = (double)ui_editor_lines() * UI_CODE_LINE - vh;
                bottom = want > 0 && fabs(sy - want) < 0.5;
                cui_input_scroll(ui, -4, 0);   /* sideways, as a trackpad does */
                phase = 3;
                S.step_t = yc_now() - 1.2;
                break;
            }
            if (phase == 3) {
                wheel = sx > 0;
                shot("editor-hscroll");
                ui_editor_test_caret(wide_line, 600);   /* the end of the long line */
                ui_editor_test_reveal();
                phase = 4;
                S.step_t = yc_now() - 1.2;
                break;
            }
            if (phase == 4) {
                reveal = sx > 0 && cx >= sx && cx <= sx + tw;
                ui_editor_test_caret(wide_line, 0);
                ui_editor_test_reveal();
                phase = 5;
                S.step_t = yc_now() - 1.2;
                break;
            }
            back = sx == 0;
            fprintf(stderr, "selftest: hscroll bottom=%d wheel=%d reveal=%d back=%d\n", bottom, wheel, reveal, back);
            clear_env("YCODE_SELFTEST_HSCROLL");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_CARETS") && yc_now() - S.step_t > 1.5) {   /* many carets: typing at all, one undo, ⌘D */
            size_t n0 = 0;
            char *before = ui_editor_text(&n0);
            ui_editor_test_caret(0, 0);
            ui_editor_test_carets_below(ui, 2);
            int carets = ui_editor_carets();
            ui_editor_test_type(ui, "x");
            size_t n1 = 0;
            char *typed = ui_editor_text(&n1);
            ui_editor_test_undo_one();
            size_t n2 = 0;
            char *back = ui_editor_text(&n2);
            ui_editor_test_caret(3, 0);   /* "foo bar foo": ⌘D twice, then z */
            ui_editor_test_select_next(2);
            ui_editor_test_type(ui, "z");
            size_t n3 = 0;
            char *both = ui_editor_text(&n3);
            const char *l4 = both ? strstr(both, "z bar z") : NULL;
            fprintf(stderr, "selftest: carets n=%d typed=%d undone=%d selectnext=%d\n", carets, typed && !strncmp(typed, "xa\nxb\nxc\n", 9),
                    before && back && n0 == n2 && !memcmp(before, back, n0), l4 != NULL);
            free(before); free(typed); free(back); free(both);
            clear_env("YCODE_SELFTEST_CARETS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_EDITOPS") && yc_now() - S.step_t > 1.5) {   /* ⌘/ twice; the bracket at the caret */
            size_t n0 = 0;
            char *before = ui_editor_text(&n0);
            ui_editor_test_caret(0, 0);
            ui_editor_test_comment();
            size_t n1 = 0;
            char *commented = ui_editor_text(&n1);
            ui_editor_test_comment();
            size_t n2 = 0;
            char *back = ui_editor_text(&n2);
            ui_editor_test_caret(0, 9);   /* after "int main(" */
            long a = -1, b = -1;
            bool br = ui_editor_test_bracket(&a, &b);
            fprintf(stderr, "selftest: editops commented=%d restored=%d bracket=%ld,%ld\n", commented && !strncmp(commented, "// ", 3),
                    before && back && n0 == n2 && !memcmp(before, back, n0), br ? a : -1, br ? b : -1);
            free(before); free(commented); free(back);
            clear_env("YCODE_SELFTEST_EDITOPS");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_GOTODEF") && yc_now() - S.step_t > 1.5) {   /* F12 on a call: the definition in another file */
            if (S.frames == 0) { ui_editor_test_caret(2, 12); ui_nav_find(ui, false); S.frames = 7; S.step_t = yc_now(); break; }
            ui_tab *tab = ui_tab_active();
            bool there = tab && tab->kind == TAB_FILE && tab->path && !strcmp(tab->path, "src/defs.c") && ui_editor_selection_is("count");
            if (S.frames == 7) {
                if (STILL_WAITING(!there, S.step_t, 8)) break;
                fprintf(stderr, "selftest: gotodef opened=%s selected=%d\n", tab && tab->path ? tab->path : "-", ui_editor_selection_is("count"));
                ui_nav_find(ui, true);   /* from the definition: its usages, the call in use.c */
                S.frames = 8;
                S.step_t = yc_now();
                break;
            }
            if (STILL_WAITING(ui_nav_running(), S.step_t, 8)) break;
            ui_nav_hit h;
            bool use = false;
            for (int i = 0; i < ui_nav_count(); i++) if (ui_nav_hit_at(i, &h) && !strcmp(h.path, "src/use.c")) use = true;
            fprintf(stderr, "selftest: usages count=%d in_use=%d\n", ui_nav_count(), use);
            ui_nav_close();
            S.frames = 0;
            clear_env("YCODE_SELFTEST_GOTODEF");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_GOTOSYM") && yc_now() - S.step_t > 1.5) {   /* ⌘P "@name", Enter: the caret at the symbol */
            if (S.frames == 0) {
                int n = 0;
                ui_editor_symbols(&n);
                if (STILL_WAITING(!n, S.step_t, 5)) break;
                ui_picker_open(ui);
                ui_picker_test_query(getenv("YCODE_SELFTEST_GOTOSYM"));
                S.frames = 5;
                S.step_t = yc_now();
                break;
            }
            if (S.frames == 5) { if (yc_now() - S.step_t < 0.5) break; ui_picker_test_enter(); S.frames = 6; S.step_t = yc_now(); break; }
            if (yc_now() - S.step_t < 1.0) break;
            fprintf(stderr, "selftest: gotosym line=%d selected=%d\n", ui_editor_caret_line(), ui_editor_selection_is("count"));
            S.frames = 0;
            clear_env("YCODE_SELFTEST_GOTOSYM");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_OUTLINE") && yc_now() - S.step_t > 1.5) {   /* the outline of the file: its symbols listed */
            M.outline_open = true;
            int n = 0;
            const yc_symbol *s = ui_editor_symbols(&n);
            if (STILL_WAITING(!n, S.step_t, 5)) break;
            if (S.frames == 0) { shot("09-outline"); S.frames = 4; break; }
            if (S.shot_pending) break;
            fprintf(stderr, "selftest: outline symbols=%d first=%s\n", n, n ? s[0].name : "-");
            S.frames = 0;
            clear_env("YCODE_SELFTEST_OUTLINE");
            M.outline_open = false;
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (getenv("YCODE_SELFTEST_DISK") && yc_now() - S.step_t > 1.5 && S.frames == 0) {   /* the file changes on disk, as an agent would */
            char *full = yc_printf("%s/%s", getenv("YCODE_SELFTEST"), getenv("YCODE_SELFTEST_FILE"));
            FILE *f = fopen(full, "ab");
            if (f) { fputs(getenv("YCODE_SELFTEST_DISK"), f); fputs("\n", f); fclose(f); }
            free(full);
            S.frames = 2;
            S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_DISK") && S.frames == 2) {
            if (yc_now() - S.step_t < 2.5) break;
            fprintf(stderr, "selftest: disk_merged=%d\n", ui_editor_has_text(getenv("YCODE_SELFTEST_DISK")));
            S.frames = 0;
            clear_env("YCODE_SELFTEST_DISK");
            S.step_t = yc_now() - 1.6;
        }
        if (getenv("YCODE_SELFTEST_FIND") && yc_now() - S.step_t > 1.5 && S.frames == 0) {   /* "query=replacement": replace all, look, undo */
            char q[128];
            yc_snprintf(q, sizeof q, "%s", getenv("YCODE_SELFTEST_FIND"));
            char *eq = strchr(q, '=');
            if (eq) *eq++ = 0;
            int found = 0, left = 0;
            ui_editor_test_find(q, eq ? eq : "", &found, &left);
            /* a regular expression's: the text it makes and the text it took, given (FIND_MADE, FIND_TOOK) */
            const char *made = getenv("YCODE_SELFTEST_FIND_MADE") ? getenv("YCODE_SELFTEST_FIND_MADE") : eq;
            fprintf(stderr, "selftest: find found=%d left=%d replaced=%d\n", found, left, made && ui_editor_contains(made));
            S.frames = 3;
            S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_FIND") && S.frames == 3) {
            if (yc_now() - S.step_t < 1.0) break;
            if (!S.shot_pending && strcmp(S.shot_name, "09-find")) { shot("09-find"); break; }
            if (S.shot_pending) break;
            char q[128];
            yc_snprintf(q, sizeof q, "%s", getenv("YCODE_SELFTEST_FIND"));
            char *eq = strchr(q, '=');
            if (eq) *eq = 0;
            ui_editor_test_undo();   /* one step takes every replacement back */
            const char *took = getenv("YCODE_SELFTEST_FIND_TOOK") ? getenv("YCODE_SELFTEST_FIND_TOOK") : q;
            const char *made = getenv("YCODE_SELFTEST_FIND_MADE") ? getenv("YCODE_SELFTEST_FIND_MADE") : eq ? eq + 1 : "";
            fprintf(stderr, "selftest: find undone=%d\n", ui_editor_contains(took) && !ui_editor_contains(made));
            S.frames = 0;
            clear_env("YCODE_SELFTEST_FIND");
            S.step_t = yc_now() - 1.6;
        }
        if (getenv("YCODE_SELFTEST_EDIT") && yc_now() - S.step_t > 1.5 && S.frames == 0) {   /* type at the end of line 1 and save */
            ui_editor_test_edit(0, getenv("YCODE_SELFTEST_EDIT"));
            S.frames = 1;
            S.step_t = yc_now();
            break;
        }
        if (getenv("YCODE_SELFTEST_EDIT") && S.frames == 1) {
            if (yc_now() - S.step_t < 1.5) break;
            ui_tab *tab = ui_tab_active();
            char *full = yc_printf("%s/%s", getenv("YCODE_SELFTEST"), getenv("YCODE_SELFTEST_FILE"));
            FILE *f = fopen(full, "rb");
            char buf[512] = "";
            size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
            if (f) fclose(f);
            buf[n] = 0;
            fprintf(stderr, "selftest: saved=%d dirty=%d\n", strstr(buf, getenv("YCODE_SELFTEST_EDIT")) != NULL,
                    tab && ui_editor_dirty(tab->root, tab->path));
            free(full);
            S.frames = 0;
            clear_env("YCODE_SELFTEST_EDIT");
            S.step_t = yc_now() - 1.6;
        }
        if (getenv("YCODE_SELFTEST_REWRITE") && ui_editor_shows() && yc_now() - S.step_t > 1.5) {   /* the open large file written over in place */
            static int phase;
            if (phase == 0) {
                char first[64];
                ui_editor_first_line(first, sizeof first);
                fprintf(stderr, "selftest: rewrite before=%.40s\n", first);
                char *full = yc_printf("%s/%s", getenv("YCODE_SELFTEST"), getenv("YCODE_SELFTEST_FILE"));
                FILE *f = fopen(full, "w");   /* truncated, then shorter text: past the new end a mapping would fault */
                for (int i = 0; f && i < 60000; i++) fprintf(f, "rewritten %d\n", i + 1);
                if (f) fclose(f);
                free(full);
                phase = 1;
                S.step_t = yc_now();
                break;
            }
            if (yc_now() - S.step_t < 3) break;
            char first[64];
            ui_editor_first_line(first, sizeof first);
            fprintf(stderr, "selftest: rewrite after=%.40s lines=%d\n", first, ui_editor_lines() - 1);
            clear_env("YCODE_SELFTEST_REWRITE");
            S.step_t = yc_now() - 1.6;
            break;
        }
        if (yc_now() - S.step_t > 1.5) {
            shot("07-files");
            char first[64];
            ui_editor_first_line(first, sizeof first);   /* the editor shows text files of any size */
            /* the colors of its text as on disk (the editor's base): its language known, its tokens colored */
            const char *base = ui_editor_base(M.files.root, M.files.path);
            int nspans = 0;
            if (base) free(ui_syntax_spans(ui_syntax_for_path(M.files.path, base), base, strlen(base), &nspans));
            fprintf(stderr, "selftest: preview kind=%d lines=%d shown=%d spans=%d first=%.40s\n", model_file(M.files.root, M.files.path, YC_PRIO_VISIBLE).kind,
                    ui_editor_shows() ? ui_editor_lines() - 1 : 0, ui_editor_shows(), nspans, first[0] ? first : "-");
            clear_env("YCODE_SELFTEST_FILE");
            next(6);
        }
        break;
    case 13:   /* a large file: go to a line deep in it, then look */
        if (yc_now() - S.step_t > 1.5 && !S.frames) { M.files.goto_line = atoi(getenv("YCODE_SELFTEST_FILE_LINE")); S.frames = 1; }
        if (yc_now() - S.step_t > 3) { S.frames = 0; next(12); }
        break;
    case 50:   /* tests/pixel: the state of one of Winc's reference shots, then one shot */
        if (t && pixel_scene(ui, t, getenv("YCODE_SELFTEST_PIXEL"))) { next(51); }
        break;
    case 51:
        if (!S.shot_pending && yc_now() - S.step_t > 0.3) finish(0);
        break;
    case 99: if (yc_now() - S.step_t > 0.5) { next(100); finish(1); } break;
    }
}

void selftest_after(cui_ctx *ui, cui_app *app) {
    if (!S.shot_pending) return;
    S.shot_pending = false;
    if (getenv("YCODE_BENCH")) return;   /* the read back holds GPU memory the bench would count */
    const char *dir = getenv("YCODE_SHOT_DIR");
    if (!dir || !*dir) return;   /* no folder named: no screenshots (they used to land in the working folder) */
    const cui_draw_data *dd = cui_get_draw_data(ui);
    int w = dd->width_px, h = dd->height_px;
    unsigned char *px = malloc((size_t)w * (size_t)h * 4);
    if (cui_app_screenshot(app, px, w, h)) {
        char path[1024];
        yc_snprintf(path, sizeof path, "%s/%s.png", dir, S.shot_name);
        cui_write_png(path, px, w, h, w * 4);
        fprintf(stderr, "selftest: wrote %s\n", path);
    }
    free(px);
}
