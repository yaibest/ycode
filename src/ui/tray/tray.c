/* ycode-tray (docs/design/product/tray-resident.md): the menu bar item that shows a core working without a window is
 * there, what it does, and stops it. A small program of its own: base, proto, os, the interface's text (ui/lang) and
 * the socket link (ui/link_socket.c); never CUI, never a window (tools/check-deps.sh). It is one more client of the core:
 * it hears the events every client hears (projects, threads and their summaries, bots, settings), keeps the few fields
 * its menu needs, and builds the menu again when they change. It starts the core when none runs (the link does), and
 * the window (`ycode`, beside it) when asked to open something.
 *
 * One per data folder (<data>/run/tray.lock). It goes by itself when no bot has an automation on and start-at-login is
 * off (after TRAY_LINGER seconds of that). YCODE_TRAY_TEST=<file>: no menu bar item; the menu written to the file as
 * text each time it changes, a click read from <file>.click (a row's id or the start of its label), an alert answered by
 * YCODE_TRAY_TEST_CONFIRM (yes/no) and logged to <file>.log, <file>.stop ends it (the self test TRAY). */
#include "base/util.h"
#include "proto/link.h"
#include "proto/msg.h"
#include "os/autostart.h"
#include "os/daemon.h"
#include "os/locale.h"
#include "os/tray.h"
#include "ui/lang/tr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <uv.h>
#include <yyjson.h>

extern const unsigned char yc_tray_template[], yc_tray_color[];   /* packaging/icons/tray, 36 x 36 RGBA (CMake makes them) */

#define TRAY_THREADS 4096   /* the threads it keeps (id, title, waiting, running); past it newer ones are not known */
#define TRAY_BOTS 64
#define GROUP_ROWS 8        /* a group's rows in the menu; past it "N more…" */
#define MENU_MAX 64
#define TITLE_CHARS 40      /* a title longer: its middle left out */
#define TRAY_LINGER 30      /* seconds with nothing to stay for before it goes */

enum { ID_OPEN = 1, ID_MORE, ID_PAUSE, ID_LOGIN, ID_SETTINGS, ID_QUIT, ID_THREAD = 100 };

static struct { int64_t id; char title[160]; int waiting, status; bool archived, sub; } th[TRAY_THREADS];
static int nth;
static struct { int64_t id; char name[96]; bool paused; int next_min, bits; } bots[TRAY_BOTS];
static int nbots;
static bool paused_all, hello, dirty = true, quitting;
static int settings_seq;
static char *exe_dir, *window_exe, *data_dir, *test_file;
/* a waiting thread's row is ID_THREAD + its slot here. A thread keeps its slot over rebuilds, and a slot is given to
 * another thread only after the ring went round: a menu still open (rebuilt meanwhile, by the ticker or the core) opens
 * the thread it showed, not the one at that place now */
#define THREAD_SLOTS 64
static int64_t menu_threads[THREAD_SLOTS];
static int next_slot;

static int thread_slot(int64_t id, const bool *taken) {
    for (int k = 0; k < THREAD_SLOTS; k++) if (menu_threads[k] == id) return k;
    int k = next_slot;
    for (int tries = 0; tries < THREAD_SLOTS && taken[k]; tries++) k = (k + 1) % THREAD_SLOTS;   /* (not one in this menu) */
    next_slot = (k + 1) % THREAD_SLOTS;
    menu_threads[k] = id;
    return k;
}
static double idle_since;

/* ---- what the core says ---- */
static int thread_at(int64_t id, bool add) {
    for (int i = 0; i < nth; i++) if (th[i].id == id) return i;
    if (!add || nth >= TRAY_THREADS) return -1;
    memset(&th[nth], 0, sizeof th[nth]);
    th[nth].id = id;
    return nth++;
}

static int bot_at(int64_t id, bool add) {
    for (int i = 0; i < nbots; i++) if (bots[i].id == id) return i;
    if (!add || nbots >= TRAY_BOTS) return -1;
    memset(&bots[nbots], 0, sizeof bots[nbots]);
    bots[nbots].id = id;
    return nbots++;
}

static void settings(const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d);
    const char *lang = yyjson_get_str(yyjson_obj_get(root, "ui.language"));
    int locale = -1;
    if (lang && strcmp(lang, "auto")) locale = yc_tr_match(lang);
    else if (getenv("YCODE_LANG")) locale = yc_tr_match(getenv("YCODE_LANG"));
    else { char tag[64]; yc_os_language(tag, sizeof tag); locale = yc_tr_match(tag); }
    yc_tr_set_locale(locale < 0 ? YC_TR_EN_US : locale);
    paused_all = yyjson_get_bool(yyjson_obj_get(root, "bots.paused"));
    yyjson_doc_free(d);
}

static void apply(const yc_msg *m) {
    int i;
    switch (m->kind) {
    case EV_THREAD:
        if ((i = thread_at(m->thread, true)) < 0) return;
        snprintf(th[i].title, sizeof th[i].title, "%s", m->s1 ? m->s1 : "");
        th[i].status = m->i1;
        th[i].sub = m->ver > 0;
        break;
    case EV_THREAD_GONE:
        if ((i = thread_at(m->thread, false)) >= 0) th[i] = th[--nth];
        break;
    case EV_STATUS: if ((i = thread_at(m->thread, false)) >= 0) th[i].status = m->i1; break;
    case EV_SUMMARY: if ((i = thread_at(m->thread, false)) >= 0) th[i].waiting = m->i1; break;
    case EV_MARKS: if ((i = thread_at(m->thread, false)) >= 0) th[i].archived = m->i2 != 0; break;
    case EV_BOT:
        if ((i = bot_at((int64_t)m->ver, true)) < 0) return;
        snprintf(bots[i].name, sizeof bots[i].name, "%s", m->s1 ? m->s1 : "");
        bots[i].paused = m->i1 != 0;
        bots[i].next_min = m->i2;
        bots[i].bits = m->i3;
        break;
    case EV_BOT_GONE: if ((i = bot_at((int64_t)m->ver, false)) >= 0) bots[i] = bots[--nbots]; break;
    case EV_SETTINGS: settings(m->s1); break;
    case EV_HELLO: hello = true; break;
    default: return;
    }
    dirty = true;
}

/* ---- the menu ---- */
static void middle_cut(const char *s, char *out, size_t cap) {   /* TITLE_CHARS characters at most, the middle as "…" */
    size_t n = strlen(s), chars = 0;
    for (size_t i = 0; i < n; i++) chars += ((unsigned char)s[i] & 0xC0) != 0x80;
    if (chars <= TITLE_CHARS) { snprintf(out, cap, "%s", s); return; }
    size_t keep = TITLE_CHARS / 2 - 1, head = 0, tail = n, c = 0;
    while (head < n && c < keep) { head++; while (head < n && ((unsigned char)s[head] & 0xC0) == 0x80) head++; c++; }
    c = 0;
    while (tail > head && c < keep) { tail--; while (tail > head && ((unsigned char)s[tail] & 0xC0) == 0x80) tail--; c++; }
    snprintf(out, cap, "%.*s…%s", (int)head, s, s + tail);
}

static int waiting_count(void) {
    int n = 0;
    for (int i = 0; i < nth; i++) n += th[i].waiting > 0 && !th[i].sub && !th[i].archived;
    return n;
}

static int running_count(void) {
    int n = 0;
    for (int i = 0; i < nth; i++) n += th[i].status == TH_RUNNING || th[i].status == TH_STARTING;
    return n;
}

static int resident_bots(void) {   /* bots with an automation on: what quitting stops, what the tray stays for */
    int n = 0;
    for (int i = 0; i < nbots; i++) n += (bots[i].bits & 2) != 0;
    return n;
}

typedef struct { char label[200], detail[64]; } row_text;

static void build(void) {
    static yc_tray_item rows[MENU_MAX];
    static row_text text[MENU_MAX];
    int n = 0;
#define ROW(...) do { if (n < MENU_MAX) { rows[n] = (yc_tray_item){ __VA_ARGS__ }; n++; } } while (0)
    ROW(.label = TR(tray_open), .id = ID_OPEN);
    int nw = waiting_count();
    if (nw) {
        ROW(.separator = true);
        snprintf(text[n].label, sizeof text[n].label, "● %s", TRS(tray_waiting, TN("n", nw)));
        ROW(.label = text[n].label);
        int shown = 0;
        bool taken[THREAD_SLOTS] = { false };
        for (int i = 0; i < nth && n < MENU_MAX - 1; i++) {
            if (th[i].waiting <= 0 || th[i].sub || th[i].archived) continue;
            if (shown == GROUP_ROWS) { snprintf(text[n].label, sizeof text[n].label, "%s", TRS(tray_more, TN("n", nw - GROUP_ROWS))); ROW(.label = text[n].label, .id = ID_MORE, .child = true); break; }
            middle_cut(th[i].title, text[n].label, sizeof text[n].label);
            int k = thread_slot(th[i].id, taken);
            taken[k] = true;
            ROW(.label = text[n].label, .id = ID_THREAD + k, .child = true);
            shown++;
        }
    }
    if (nbots) {
        ROW(.separator = true);
        ROW(.label = TR(tray_bots));
        for (int i = 0; i < nbots && i < GROUP_ROWS; i++) {
            snprintf(text[n].label, sizeof text[n].label, "%s", bots[i].name);
            if (bots[i].bits & 1) snprintf(text[n].detail, sizeof text[n].detail, "%s", TR(tray_bot_running));
            else if (bots[i].paused || paused_all) snprintf(text[n].detail, sizeof text[n].detail, "%s", TR(tray_bot_paused));
            else if (bots[i].next_min > 0) {
                time_t t = (time_t)bots[i].next_min * 60;
                struct tm tm;
                yc_localtime((int64_t)t, &tm);
                char when[32];
                strftime(when, sizeof when, (int64_t)t - (int64_t)time(NULL) < 20 * 3600 ? "%H:%M" : "%m-%d %H:%M", &tm);
                snprintf(text[n].detail, sizeof text[n].detail, "%s", TRS(tray_bot_next, TS("time", when)));
            } else text[n].detail[0] = 0;
            ROW(.label = text[n].label, .detail = text[n].detail[0] ? text[n].detail : NULL, .child = true);
        }
        ROW(.label = TR(tray_pause_all), .id = ID_PAUSE, .checked = paused_all);
    }
    ROW(.separator = true);
    ROW(.label = TR(tray_login), .id = ID_LOGIN, .checked = yc_autostart_get(NULL));
    ROW(.label = TR(tray_settings), .id = ID_SETTINGS);
    ROW(.separator = true);
    ROW(.label = TR(tray_quit), .id = ID_QUIT);
#undef ROW
    int state = nw ? YC_TRAY_DOT : YC_TRAY_PLAIN;
    if (!test_file) { yc_tray_menu(rows, n); yc_tray_state(state); return; }
    yc_buf b = { 0 };   /* the self test's copy: a line a row */
    char *head = yc_printf("icon: %s\n", state == YC_TRAY_DOT ? "dot" : "plain");
    yc_buf_puts(&b, head);
    free(head);
    for (int i = 0; i < n; i++) {
        char *line = rows[i].separator ? yc_strdup("----\n")
                   : yc_printf("%s#%d %s%s%s%s%s\n", rows[i].child ? "  " : "", rows[i].id, rows[i].checked ? "[x] " : "", rows[i].label,
                               rows[i].detail ? " · " : "", rows[i].detail ? rows[i].detail : "", "");
        yc_buf_puts(&b, line);
        free(line);
    }
    yc_write_atomic(test_file, b.p ? b.p : "", b.len);
    yc_buf_free(&b);
}

/* ---- what a click does ---- */
static void open_window(const char *arg) {
    char *err = NULL;
    if (!yc_spawn_detached(window_exe, arg, data_dir, NULL, &err)) fprintf(stderr, "ycode-tray: the window not started: %s\n", err ? err : "?");
    free(err);
}

static bool confirm(const char *title, const char *text) {
    if (!test_file) return yc_tray_confirm(title, text, TR(tray_quit_ok), TR(tray_cancel));
    char *log = yc_printf("%s.log", test_file);
    FILE *f = fopen(log, "a");
    if (f) { fprintf(f, "confirm: %s\n", text); fclose(f); }
    free(log);
    const char *a = getenv("YCODE_TRAY_TEST_CONFIRM");
    return a && !strcmp(a, "yes");
}

static void clicked(int id) {
    if (id == ID_OPEN || id == ID_MORE) open_window(NULL);
    else if (id >= ID_THREAD && id < ID_THREAD + THREAD_SLOTS && menu_threads[id - ID_THREAD]) {
        char *arg = yc_printf("--open-thread=%lld", (long long)menu_threads[id - ID_THREAD]);
        open_window(arg);
        free(arg);
    } else if (id == ID_SETTINGS) open_window("--open-settings");
    else if (id == ID_PAUSE) {
        yc_msg *m = yc_msg_new(CMD_SETTINGS_SET);
        m->s1 = yc_strdup("bots.paused");
        m->s2 = yc_strdup(paused_all ? "false" : "true");
        m->seq = ++settings_seq;
        YC_LINK_SOCKET.send(m);
    } else if (id == ID_LOGIN) {
        char *self = yc_self_exe();
        yc_autostart_set(!yc_autostart_get(NULL), self);
        free(self);
        dirty = true;
    } else if (id == ID_QUIT) {
        int nb = resident_bots(), nr = running_count();
        char text[600] = "";
        if (nb) snprintf(text, sizeof text, "%s", TRS(tray_quit_bots, TN("n", nb)));
        if (nr) snprintf(text + strlen(text), sizeof text - strlen(text), "%s%s", nb ? " " : "", TRS(tray_quit_running, TN("n", nr)));
        if ((nb || nr) && !confirm(TR(tray_quit_title), text)) return;
        YC_LINK_SOCKET.send(yc_msg_new(CMD_QUIT));   /* the core stops (its agents with it); the tray after it */
        quitting = true;
    }
    if (dirty) build(), dirty = false;
}

/* ---- the loop's turns ---- */
static void drain(void) {
    for (yc_msg *m = YC_LINK_SOCKET.take_events(), *n; m; m = n) {
        n = m->next;
        apply(m);
        yc_msg_free(m);
    }
    if (dirty && hello) { build(); dirty = false; }
}

/* nothing to stay for (no bot with an automation on, no start at login) for TRAY_LINGER seconds: true */
static bool should_go(void) {
    if (!hello || resident_bots() || yc_autostart_get(NULL) || getenv("YCODE_TRAY_STAY")) { idle_since = 0; return false; }
    double now = yc_now();
    if (!idle_since) idle_since = now;
    double linger = getenv("YCODE_TRAY_LINGER") ? atof(getenv("YCODE_TRAY_LINGER")) : TRAY_LINGER;
    return now - idle_since >= linger;
}

static void woken(void) {
    drain();
    if (quitting || should_go()) { YC_LINK_SOCKET.stop(); yc_tray_stop(); }
}

static void ticker(void *u) {   /* a wake each 15 s: the times in the menu, whether it should go */
    (void)u;
    for (;;) { uv_sleep(15000); dirty = true; yc_tray_wake(); }
}

static void test_loop(void) {
    char *click = yc_printf("%s.click", test_file), *stop = yc_printf("%s.stop", test_file);
    double last_build = 0;
    while (!quitting && !yc_file_exists(stop) && !should_go()) {
        drain();
        size_t n = 0;
        char *c = yc_read_file(click, 256, &n);
        if (c) {
            remove(click);
            int id = atoi(c);
            if (!id) {   /* by the start of a label */
                if (!strncmp(c, "quit", 4)) id = ID_QUIT;
                else if (!strncmp(c, "pause", 5)) id = ID_PAUSE;
                else if (!strncmp(c, "login", 5)) id = ID_LOGIN;
            }
            if (id) clicked(id);
            free(c);
        }
        if (yc_now() - last_build > 2) { dirty = true; last_build = yc_now(); }
        uv_sleep(50);
    }
    remove(stop);
    free(click);
    free(stop);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    data_dir = getenv("YCODE_DATA_DIR") ? yc_strdup(getenv("YCODE_DATA_DIR")) : yc_data_dir();
    char *run = yc_printf("%s/run", data_dir), *lock = yc_printf("%s/run/tray.lock", data_dir);
    yc_mkdirs(run);
    if (!yc_lock_take(lock)) return 0;   /* one runs for this data folder already */
    free(run);
    free(lock);
    char *self = yc_self_exe();
    exe_dir = yc_strdup(self ? self : "./ycode-tray");
    char *slash = strrchr(exe_dir, '/');
#ifdef _WIN32
    char *bs = strrchr(exe_dir, '\\');
    if (!slash || (bs && bs > slash)) slash = bs;
#endif
    if (slash) *slash = 0; else exe_dir[0] = 0;
#ifdef _WIN32
    window_exe = yc_printf("%s\\ycode.exe", exe_dir);
#else
    window_exe = yc_printf("%s/ycode", exe_dir);
#endif
    if (!getenv("YCODE_CORE_EXE")) {   /* the link starts the core from this program's path: the window's program it is */
#ifdef _WIN32
        _putenv_s("YCODE_CORE_EXE", window_exe);
#else
        setenv("YCODE_CORE_EXE", window_exe, 1);
#endif
    }
    if (self) yc_autostart_follow(self);   /* the app moved since it was set: set again for here */
    free(self);
    settings(NULL);   /* the system's language until the core says */
    test_file = getenv("YCODE_TRAY_TEST") && *getenv("YCODE_TRAY_TEST") ? getenv("YCODE_TRAY_TEST") : NULL;
#ifdef _WIN32   /* (no template images there: the colored one, on a light or a dark taskbar) */
    if (!test_file && !yc_tray_init(yc_tray_color, 36, 36, false, clicked)) {
#else
    if (!test_file && !yc_tray_init(yc_tray_template, 36, 36, true, clicked)) {
#endif
        fprintf(stderr, "ycode-tray: no tray on this system\n");
        return 1;
    }
    if (!YC_LINK_SOCKET.start(test_file ? NULL : yc_tray_wake)) { fprintf(stderr, "ycode-tray: the core could not be reached\n"); return 1; }
    yc_msg *h = yc_msg_new(CMD_HELLO);
    h->i1 = YC_PROTO_VERSION;
    h->s2 = yc_strdup("tray");   /* a window's state is not kept for it (core/clients.c) */
    YC_LINK_SOCKET.send(h);
    if (test_file) test_loop();
    else {
        uv_thread_t t;
        uv_thread_create(&t, ticker, NULL);
        yc_tray_run(woken);
    }
    YC_LINK_SOCKET.stop();
    return 0;
}
