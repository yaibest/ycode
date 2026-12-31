/* The tray of the resident process (docs/design/product/tray-resident.md, plan 11): `ycode --core` is the core and
 * this menu bar item together, the tray on the main thread (AppKit's status item needs its event loop), the core on a
 * thread of its own with its own loop (proto/link.h YC_LINK_RESIDENT), the windows other processes connecting to it.
 * The item shows that the core is there and what it does, opens the window, and stops everything ("Quit ycode").
 *
 * Client-side code in the core's process: base, proto, os, the interface's text (ui/lang); never CUI, never core's
 * headers (tools/check-deps.sh). It is a client in process (id 1): the core sends it only the kinds its menu shows
 * (proto/route.c yc_audience_tray): threads and their summaries, what of the lists of work waits, bots, settings, the windows' state (EV_CLIENTS). It
 * keeps the few fields its menu needs and builds the menu again when they change. It lives as long as the core: the
 * core ending (a complete quit, an update retiring it) ends it; its "Quit" quits the core (and the windows, EV_BYE).
 *
 * The windows: "Open ycode" starts `ycode` (this program; a window already there comes to the front instead, ui/main.c).
 * One that went without its goodbye while the core worked: the warning icon, a row saying so with "Reopen", a system
 * notification, and it is opened again once by itself (not a second time: no crash loop). One that does not answer:
 * a row with "Restart the window" (it is killed, then started).
 *
 * YCODE_TRAY_TEST=<file>: no menu bar item; the menu written to the file as text each time it changes, a click read
 * from <file>.click (a row's id or the start of its label), an alert answered by YCODE_TRAY_TEST_CONFIRM (yes/no), the
 * windows it would open, the notifications and the windows' states logged to <file>.log, <file>.stop quits (the self
 * tests TRAY, TRAYLOST). */
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include "proto/msg.h"
#include "os/autostart.h"
#include "os/daemon.h"
#include "os/locale.h"
#include "os/notify.h"
#include "ui/lang/tr.h"
#include "ui/tray/tray.h"
#include <ykit/tray.h>   /* (the tray part of ykit: no CUI) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <uv.h>
#include <yyjson.h>

extern const unsigned char yc_tray_template[], yc_tray_color[];   /* packaging/icons/tray, 36 x 36 RGBA (CMake makes them) */

#define TRAY_THREADS 4096   /* the threads it keeps (id, title, waiting, running); past it newer ones are not known */
#define TRAY_BOTS 64
#define TRAY_LISTS 64       /* projects whose list of work waits for the person; past them the others are not said here (the window has them) */
#define GROUP_ROWS 8        /* a group's rows in the menu; past it "N more…" */
#define MENU_MAX 64
#define TITLE_CHARS 40      /* a title longer: its middle left out */
#define DEAD_WAIT 2.0       /* seconds a window killed by "Restart the window" has to end before another starts */

enum { ID_OPEN = 1, ID_MORE, ID_PAUSE, ID_LOGIN, ID_SETTINGS, ID_QUIT, ID_REOPEN, ID_RESTART, ID_DESK_DROP, ID_THREAD = 100 };
static int desk_viewed;   /* plan 19: this machine's desktop viewed now by so many (EV_DESK_VIEWED) */

static struct { int64_t id; char title[160]; int waiting, status; bool archived, sub; } th[TRAY_THREADS];
static int nth;
static struct { int64_t id; char name[96]; bool paused; int next_min, bits; } bots[TRAY_BOTS];
static int nbots;
static struct { int64_t project, keeper; char title[160]; } lists[TRAY_LISTS];   /* plan 30: something of it waits for the person (EV_LEAD); title: of what came last, "" the list itself */
static int nlists;
static bool paused_all, hello, dirty = true, quitting, core_gone, icon_shown = true;
static int settings_seq;
static char *window_exe, *data_dir, *test_file;
static const yc_link_impl *lk = &YC_LINK_RESIDENT;
/* the windows (EV_CLIENTS): how many, one lost (and the work it left), one stuck (its process) */
static struct { int n, lost_work; bool lost, stuck, reopened; int64_t stuck_pid; } win;
/* a waiting thread's row is ID_THREAD + its slot here (a list's of work: its project's number below 0). A thread keeps its slot over rebuilds, and a slot is given to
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

static void test_log(const char *fmt, const char *text) {   /* YCODE_TRAY_TEST: what it did, for the self test */
    char *log = yb_printf("%s.log", test_file);
    FILE *f = fopen(log, "a");
    if (f) { fprintf(f, fmt, text ? text : ""); fputc('\n', f); fclose(f); }
    free(log);
}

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

static void list_waits(const yc_msg *m) {   /* EV_LEAD; what waits in its conversation that counts itself */
    int i = 0;
    while (i < nlists && lists[i].project != m->project) i++;
    if (m->i3 <= (int)(m->base >> YC_LEADF_ASKED)) { if (i < nlists) lists[i] = lists[--nlists]; return; }
    if (i == nlists && nlists++ == TRAY_LISTS) { nlists--; return; }
    lists[i].project = m->project;
    lists[i].keeper = m->thread;
    const char *t = m->s1;
    for (int k = 0; t && k < 3; k++) { t = strchr(t, '\t'); if (t) t++; }
    yb_snprintf(lists[i].title, sizeof lists[i].title, "%s", t ? t : "");
}

static void settings(const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d);
    const char *lang = yyjson_get_str(yyjson_obj_get(root, "ui.language"));
    int locale = -1;
    if (lang && strcmp(lang, "auto")) locale = yc_tr_match(lang);
    else if (getenv("YCODE_LANG")) locale = yc_tr_match(getenv("YCODE_LANG"));
    else { char tag[64]; yb_os_language(tag, sizeof tag); locale = yc_tr_match(tag); }
    yc_tr_set_locale(locale < 0 ? YC_TR_EN_US : locale);
    paused_all = yyjson_get_bool(yyjson_obj_get(root, "bots.paused"));
    yyjson_val *shown = yyjson_obj_get(root, "app.trayIcon");   /* (absent: its default, on) */
    bool show = !yyjson_is_bool(shown) || yyjson_get_bool(shown);
    if (show != icon_shown) { icon_shown = show; if (!test_file) kit_tray_show(show); }
    yyjson_doc_free(d);
}

static void open_window(const char *arg);
static void window_lost(int work);

static void apply(const yc_msg *m) {
    int i;
    switch (m->kind) {
    case EV_THREAD:
        if ((i = thread_at(m->thread, true)) < 0) return;
        yb_snprintf(th[i].title, sizeof th[i].title, "%s", m->s1 ? m->s1 : "");
        th[i].status = m->i1;
        th[i].sub = m->ver > 0;
        break;
    case EV_THREAD_GONE:
        if ((i = thread_at(m->thread, false)) >= 0) th[i] = th[--nth];
        break;
    case EV_STATUS: if ((i = thread_at(m->thread, false)) >= 0) th[i].status = m->i1; break;
    case EV_SUMMARY: if ((i = thread_at(m->thread, false)) >= 0) th[i].waiting = m->i1; break;
    case EV_MARKS: if ((i = thread_at(m->thread, false)) >= 0) th[i].archived = m->i2 != 0; break;
    case EV_LEAD: list_waits(m); break;
    case EV_PROJECT_GONE:
        for (i = 0; i < nlists; i++) if (lists[i].project == m->project) { lists[i] = lists[--nlists]; break; }
        break;
    case EV_BOT:
        if ((i = bot_at((int64_t)m->ver, true)) < 0) return;
        yb_snprintf(bots[i].name, sizeof bots[i].name, "%s", m->s1 ? m->s1 : "");
        bots[i].paused = m->i1 != 0;
        bots[i].next_min = m->i2;
        bots[i].bits = m->i3;
        break;
    case EV_BOT_GONE: if ((i = bot_at((int64_t)m->ver, false)) >= 0) bots[i] = bots[--nbots]; break;
    case EV_SETTINGS: settings(m->s1); break;
    case EV_HELLO: hello = true; break;
    case EV_CLIENTS: {
        bool was_lost = win.lost;
        win.n = m->i1;
        win.lost = m->i2 != 0;
        win.lost_work = m->seq;
        win.stuck = m->i3 != 0;
        win.stuck_pid = (int64_t)m->ver;
        if (test_file) {
            char t[96];
            yb_snprintf(t, sizeof t, "windows=%d lost=%d stuck=%d", win.n, win.lost, win.stuck);
            test_log("clients: %s", t);
        }
        if (win.lost && !was_lost) window_lost(win.lost_work);
        break;
    }
    case EV_DESK_VIEWED: desk_viewed = (int)m->i1; break;
    case EV_BYE: quitting = true; break;   /* a window quit everything: the core ends now, the tray after it */
    case EV_LINK: if (m->i1 == YC_LINK_DOWN) core_gone = true; break;   /* the core ended (resident_main) */
    default: return;
    }
    dirty = true;
}

/* ---- the menu ---- */
static void middle_cut(const char *s, char *out, size_t cap) {   /* TITLE_CHARS characters at most, the middle as "…" */
    size_t n = strlen(s), chars = 0;
    for (size_t i = 0; i < n; i++) chars += ((unsigned char)s[i] & 0xC0) != 0x80;
    if (chars <= TITLE_CHARS) { yb_snprintf(out, cap, "%s", s); return; }
    size_t keep = TITLE_CHARS / 2 - 1, head = 0, tail = n, c = 0;
    while (head < n && c < keep) { head++; while (head < n && ((unsigned char)s[head] & 0xC0) == 0x80) head++; c++; }
    c = 0;
    while (tail > head && c < keep) { tail--; while (tail > head && ((unsigned char)s[tail] & 0xC0) == 0x80) tail--; c++; }
    yb_snprintf(out, cap, "%.*s…%s", (int)head, s, s + tail);
}

static bool waits(int i) { return th[i].waiting > 0 && !th[i].sub && !th[i].archived; }
static bool list_apart(int i) {   /* a list's, and its main conversation does not wait by itself (that is one row) */
    const int k = lists[i].keeper ? thread_at(lists[i].keeper, false) : -1;
    return k < 0 || !waits(k);
}

static int waiting_count(void) {
    int n = 0;
    for (int i = 0; i < nth; i++) n += waits(i);
    for (int i = 0; i < nlists; i++) n += list_apart(i);
    return n;
}

static int running_count(void) {
    int n = 0;
    for (int i = 0; i < nth; i++) n += th[i].status == TH_RUNNING || th[i].status == TH_STARTING;
    return n;
}

static int resident_bots(void) {   /* bots with an automation on: what quitting stops, what the tray stays for */
    int n = 0;
    for (int i = 0; i < nbots; i++) n += (bots[i].bits & 6) == 6;   /* (one not shown as a bot runs nothing: 12-10) */
    return n;
}

typedef struct { char label[200], detail[64]; } row_text;

static void build(void) {
    static kit_tray_item rows[MENU_MAX];
    static row_text text[MENU_MAX];
    int n = 0;
#define ROW(...) do { if (n < MENU_MAX) { rows[n] = (kit_tray_item){ __VA_ARGS__ }; n++; } } while (0)
    ROW(.label = TR(tray_open), .id = ID_OPEN);
    int nw = waiting_count(), nr = running_count();
    ROW(.separator = true);   /* the core's state, always there: what goes on in the background */
    if (nr) yb_snprintf(text[n].label, sizeof text[n].label, "%s", TRS(tray_status_running, TN("n", nr)));
    else yb_snprintf(text[n].label, sizeof text[n].label, "%s", TR(tray_status_idle));
    if (nw) yb_snprintf(text[n].label + strlen(text[n].label), sizeof text[n].label - strlen(text[n].label), " · %s", TRS(tray_status_waiting, TN("n", nw)));
    ROW(.label = text[n].label, .disabled = true);
    if (desk_viewed > 0) {   /* plan 19: someone views this desktop: said first, and a way to end it */
        yb_snprintf(text[n].label, sizeof text[n].label, "● %s", TRS(desk_viewed, TN("n", desk_viewed)));
        ROW(.label = text[n].label, .disabled = true);
        ROW(.label = TR(desk_drop_all), .id = ID_DESK_DROP, .child = true);
    }
    if (win.lost) {
        yb_snprintf(text[n].label, sizeof text[n].label, "⚠ %s", TRS(tray_lost, TN("n", win.lost_work)));
        ROW(.label = text[n].label, .disabled = true);
        ROW(.label = TR(tray_reopen), .id = ID_REOPEN, .child = true);
    }
    if (win.stuck) {
        yb_snprintf(text[n].label, sizeof text[n].label, "⚠ %s", TR(tray_stuck));
        ROW(.label = text[n].label, .disabled = true);
        ROW(.label = TR(tray_restart), .id = ID_RESTART, .child = true);
    }
    if (nw) {
        ROW(.separator = true);
        yb_snprintf(text[n].label, sizeof text[n].label, "● %s", TRS(tray_waiting, TN("n", nw)));
        ROW(.label = text[n].label);
        int shown = 0;
        bool taken[THREAD_SLOTS] = { false };
        for (int at = 0; at < nth + nlists && n < MENU_MAX - 1; at++) {   /* the conversations, then the lists of work: the main one's name, or what waits */
            const int i = at < nth ? at : at - nth;
            if (at < nth ? !waits(i) : !list_apart(i)) continue;
            if (shown == GROUP_ROWS) { yb_snprintf(text[n].label, sizeof text[n].label, "%s", TRS(tray_more, TN("n", nw - GROUP_ROWS))); ROW(.label = text[n].label, .id = ID_MORE, .child = true); break; }
            const int keeper = at < nth ? -1 : thread_at(lists[i].keeper, false);
            middle_cut(at < nth ? th[i].title : keeper >= 0 ? th[keeper].title : lists[i].title[0] ? lists[i].title : TR(lead_title), text[n].label, sizeof text[n].label);
            int k = thread_slot(at < nth ? th[i].id : -lists[i].project, taken);
            taken[k] = true;
            ROW(.label = text[n].label, .id = ID_THREAD + k, .child = true);
            shown++;
        }
    }
    int shown_bots = 0;   /* (12-10: bots off, or a plain role's home, not in the menu) */
    for (int i = 0; i < nbots; i++) shown_bots += (bots[i].bits & 4) != 0;
    if (shown_bots) {
        ROW(.separator = true);
        ROW(.label = TR(tray_bots));
        for (int i = 0, listed = 0; i < nbots && listed < GROUP_ROWS; i++) {
            if (!(bots[i].bits & 4)) continue;
            listed++;
            yb_snprintf(text[n].label, sizeof text[n].label, "%s", bots[i].name);
            if (bots[i].bits & 1) yb_snprintf(text[n].detail, sizeof text[n].detail, "%s", TR(tray_bot_running));
            else if (bots[i].paused || paused_all) yb_snprintf(text[n].detail, sizeof text[n].detail, "%s", TR(tray_bot_paused));
            else if (bots[i].next_min > 0) {
                time_t t = (time_t)bots[i].next_min * 60;
                struct tm tm;
                yb_localtime((int64_t)t, &tm);
                char when[32];
                strftime(when, sizeof when, (int64_t)t - (int64_t)time(NULL) < 20 * 3600 ? "%H:%M" : "%m-%d %H:%M", &tm);
                yb_snprintf(text[n].detail, sizeof text[n].detail, "%s", TRS(tray_bot_next, TS("time", when)));
            } else text[n].detail[0] = 0;
            ROW(.label = text[n].label, .detail = text[n].detail[0] ? text[n].detail : NULL, .child = true);
        }
        ROW(.label = TR(tray_pause_all), .id = ID_PAUSE, .checked = paused_all);
    }
    ROW(.separator = true);
    ROW(.label = TR(tray_login), .id = ID_LOGIN, .checked = yb_autostart_get(NULL));
    ROW(.label = TR(tray_settings), .id = ID_SETTINGS);
    ROW(.separator = true);
    ROW(.label = TR(tray_quit), .id = ID_QUIT);
#undef ROW
    int state = win.lost || win.stuck ? KIT_TRAY_WARN : nw ? KIT_TRAY_DOT : KIT_TRAY_PLAIN;
    /* a window to answer or work going on: the system does not throttle the process (ykit/tray.h kit_tray_busy) */
    bool busy = win.n > 0 || nr > 0;
    for (int i = 0; i < nbots && !busy; i++) busy = (bots[i].bits & 1) != 0;
    static int was_busy = -1;
    if (was_busy != (int)busy) {
        was_busy = busy;
        if (test_file) test_log("busy: %s", busy ? "1" : "0");
        else kit_tray_busy(busy);
    }
    if (!test_file) { kit_tray_menu(rows, n); kit_tray_state(state); return; }
    yb_buf b = { 0 };   /* the self test's copy: a line a row */
    char *head = yb_printf("icon: %s%s\n", state == KIT_TRAY_WARN ? "warn" : state == KIT_TRAY_DOT ? "dot" : "plain", icon_shown ? "" : " (hidden)");
    yb_buf_puts(&b, head);
    free(head);
    for (int i = 0; i < n; i++) {
        char *line = rows[i].separator ? yb_strdup("----\n")
                   : yb_printf("%s#%d %s%s%s%s%s\n", rows[i].child ? "  " : "", rows[i].id, rows[i].checked ? "[x] " : "", rows[i].label,
                               rows[i].detail ? " · " : "", rows[i].detail ? rows[i].detail : "", "");
        yb_buf_puts(&b, line);
        free(line);
    }
    yb_fs_write_atomic(test_file, b.p ? b.p : "", b.len, YB_FS_FILE_SHARED, NULL);
    yb_buf_free(&b);
}

/* ---- what a click does ---- */
/* the window started (one already there comes to the front instead: its own single instance, ui/main.c) */
static void open_window(const char *arg) {
    if (test_file) { test_log("open: %s", arg ? arg : "-"); return; }
    char *err = NULL;
    if (!yb_spawn_detached(window_exe, arg, data_dir, NULL, &err)) fprintf(stderr, "ycode tray: the window not started: %s\n", err ? err : "?");
    free(err);
}

/* the app opened again (the Dock, the Finder) and the system came here instead of starting a window: one started (or
 * the open one to the front) */
static void reopened(void) { open_window(NULL); }

/* a window went without its goodbye while the core worked: said (the menu, the icon, a notification) and opened again,
 * once (a second time it is only said: a window that crashes as it starts would come back for ever) */
static void window_lost(int work) {
    const char *text = TRS(tray_lost, TN("n", work));
    if (test_file) test_log("notify: %s", text);
    else {
        static bool ready, tried;
        if (!tried) { tried = true; ready = yb_notify_init(TR(tray_reopen), TR(tray_cancel)); }
        if (ready) yb_notify_post("ycode-window-lost", "ycode", text, false);
    }
    if (!win.reopened && !getenv("YCODE_TRAY_NO_REOPEN")) { win.reopened = true; open_window(NULL); }
}

/* "Restart the window": the one that does not answer killed (when it is this program), then another started */
static void restart_window(void) {
    int64_t pid = win.stuck_pid;
    if (test_file) { char t[32]; yb_snprintf(t, sizeof t, "%lld", (long long)pid); test_log("restart: %s", t); }
    else if (pid > 0 && pid != yb_self_pid() && yb_pid_runs_self(pid) && yb_pid_kill(pid)) {
        double until = yb_now() + DEAD_WAIT;   /* (its window lock goes with it: the next one must not find it held) */
        while (yb_pid_alive(pid) && yb_now() < until) uv_sleep(20);
    }
    open_window(NULL);
}

static bool confirm(const char *title, const char *text) {
    if (!test_file) return kit_tray_confirm(title, text, TR(tray_quit_ok), TR(tray_cancel));
    char *log = yb_printf("%s.log", test_file);
    FILE *f = fopen(log, "a");
    if (f) { fprintf(f, "confirm: %s\n", text); fclose(f); }
    free(log);
    const char *a = getenv("YCODE_TRAY_TEST_CONFIRM");
    return a && !strcmp(a, "yes");
}

static void clicked(int id) {
    if (id == ID_OPEN || id == ID_MORE) open_window(NULL);
    else if (id >= ID_THREAD && id < ID_THREAD + THREAD_SLOTS && menu_threads[id - ID_THREAD]) {
        const int64_t of = menu_threads[id - ID_THREAD];
        char *arg = yb_printf(of > 0 ? "--open-thread=%lld" : "--open-list=%lld", (long long)(of > 0 ? of : -of));
        open_window(arg);
        free(arg);
    } else if (id == ID_SETTINGS) open_window("--open-settings");
    else if (id == ID_PAUSE) {
        yc_msg *m = yc_msg_new(CMD_SETTINGS_SET);
        m->s1 = yb_strdup("bots.paused");
        m->s2 = yb_strdup(paused_all ? "false" : "true");
        m->seq = ++settings_seq;
        lk->send(m);
    } else if (id == ID_REOPEN) open_window(NULL);
    else if (id == ID_RESTART) restart_window();
    else if (id == ID_DESK_DROP) { yc_msg *m = yc_msg_new(CMD_DESK); m->i1 = YC_DESK_DROP; lk->send(m); }
    else if (id == ID_LOGIN) {
        char *self = yb_self_exe();
        yb_autostart_set(!yb_autostart_get(NULL), self);
        free(self);
        dirty = true;
    } else if (id == ID_QUIT) {
        int nb = resident_bots(), nr = running_count();
        char text[600] = "";
        if (nb) yb_snprintf(text, sizeof text, "%s", TRS(tray_quit_bots, TN("n", nb)));
        if (nr) yb_snprintf(text + strlen(text), sizeof text - strlen(text), "%s%s", nb ? " " : "", TRS(tray_quit_running, TN("n", nr)));
        if ((nb || nr) && !confirm(TR(tray_quit_title), text)) return;
        lk->send(yc_msg_new(CMD_QUIT));   /* the core stops (its agents and its windows with it); the tray after it */
        quitting = true;
    }
    if (dirty) build(), dirty = false;
}

/* ---- the loop's turns ---- */
static void drain(void) {
    for (yc_msg *m = lk->take_events(), *n; m; m = n) {
        n = m->next;
        apply(m);
        yc_msg_free(m);
    }
    if (dirty && hello) { build(); dirty = false; }
}

static void woken(void) {
    drain();
    if (core_gone) kit_tray_stop();   /* (quitting: the core is ending; it says so when it has) */
}

static void ticker(void *u) {   /* a wake each 15 s: the times in the menu */
    (void)u;
    for (;;) { uv_sleep(15000); dirty = true; kit_tray_wake(); }
}

static void test_loop(void) {
    char *click = yb_printf("%s.click", test_file), *stop = yb_printf("%s.stop", test_file);
    double last_build = 0;
    while (!core_gone) {
        drain();
        if (yb_fs_exists(stop) && !quitting) { yb_fs_remove(stop, NULL); lk->send(yc_msg_new(CMD_QUIT)); quitting = true; }
        size_t n = 0;
        char *c = yb_fs_read(click, 256, &n);
        if (c) {
            yb_fs_remove(click, NULL);
            int id = atoi(c);
            if (!id) {   /* by the start of a label */
                if (!strncmp(c, "quit", 4)) id = ID_QUIT;
                else if (!strncmp(c, "pause", 5)) id = ID_PAUSE;
                else if (!strncmp(c, "login", 5)) id = ID_LOGIN;
                else if (!strncmp(c, "reopen", 6)) id = ID_REOPEN;
                else if (!strncmp(c, "restart", 7)) id = ID_RESTART;
                else if (!strncmp(c, "open", 4)) id = ID_OPEN;
            }
            if (id) clicked(id);
            free(c);
        }
        if (yb_now() - last_build > 2) { dirty = true; last_build = yb_now(); }
        uv_sleep(50);
    }
    free(click);
    free(stop);
}

bool ui_tray_wanted(void) {
    if (getenv("YCODE_TRAY_TEST") && *getenv("YCODE_TRAY_TEST")) return true;
    return kit_tray_available() && !getenv("YCODE_NO_TRAY") && !getenv("YCODE_HIDDEN");
}

int ui_tray_resident(void) {
    data_dir = getenv("YCODE_DATA_DIR") ? yb_strdup(getenv("YCODE_DATA_DIR")) : yb_data_dir();
    window_exe = yb_self_exe();   /* the window is this program without --core */
    if (!window_exe) return yc_core_serve();
    settings(NULL);   /* the system's language until the core says */
    test_file = getenv("YCODE_TRAY_TEST") && *getenv("YCODE_TRAY_TEST") ? getenv("YCODE_TRAY_TEST") : NULL;
#ifdef _WIN32   /* (no template images there: the colored one, on a light or a dark taskbar) */
    if (!test_file && !kit_tray_init(&(kit_tray_desc){ .rgba = yc_tray_color, .w = 36, .h = 36, .tip = "YCode", .clicked = clicked, .alone = true })) {
#else
    if (!test_file && !kit_tray_init(&(kit_tray_desc){ .rgba = yc_tray_template, .w = 36, .h = 36, .template_image = true, .clicked = clicked, .alone = true })) {
#endif
        fprintf(stderr, "ycode core: no tray on this system: the core alone\n");
        return yc_core_serve();
    }
    if (!lk->start(test_file ? NULL : kit_tray_wake)) return yc_core_resident_status();   /* another core has the data folder: 3 */
    if (!test_file) kit_tray_on_reopen(reopened);
    if (!test_file) yb_autostart_follow(window_exe);   /* the app moved since it was set: set again for here */
    yc_msg *h = yc_msg_new(CMD_HELLO);
    h->i1 = YC_PROTO_VERSION;
    h->i2 = (int)yb_self_pid();
    h->s2 = yb_strdup("tray");   /* a window's state is not kept for it (core/clients.c) */
    lk->send(h);
    if (test_file) test_loop();
    else {
        uv_thread_t t;
        uv_thread_create(&t, ticker, NULL);
        kit_tray_run(woken);
    }
    lk->stop();   /* the core asked to quit (when it has not), its thread waited for */
    return 0;
}
