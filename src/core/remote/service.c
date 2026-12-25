/* `ycoded service` (plan 29 BR6, docs/remote.md "常驻的服务"): the core kept running on a machine nobody sits at.
 *
 *   ycoded service install     started now, again whenever it ends, and at the machine's start
 *   ycoded service status
 *   ycoded service uninstall
 *
 * Linux: a unit of the user's own systemd, ~/.config/systemd/user/ycode.service (no root). It runs when nobody is logged in
 * only with lingering on, which may need an administrator: then the line to run is printed. macOS: the LaunchAgent of
 * os/autostart.h, from the login on.
 *
 * Which build: an SSH window installs its own under ~/.ycode/bin/<build>/ and takes older ones away, so what runs for long is
 * named by a link, ~/.ycode/current. Not in bin/: windows of before it would take the link for an old build. The later version
 * is current whoever connects last: an older one could not open the later one's database. */
#include "core/remote/service.h"
#include "base/util.h"
#include "os/autostart.h"
#include "os/daemon.h"
#include "os/fs.h"
#include "proto/link.h"
#include "proto/route.h"
#include "proto/wire.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>

static int64_t mtime_of(const char *path) { struct stat st; return stat(path, &st) == 0 ? (int64_t)st.st_mtime : 0; }

static char *real_home(void) {   /* as this program's own path is told: links followed */
    const char *h = yb_home_dir();
    char *r = h ? realpath(h, NULL) : NULL;
    return r ? r : yb_strdup(h ? h : "");
}

/* the build ~/.ycode/current names, and there still is; false none */
static bool current_build(const char *home, char *build, size_t cap) {
    char *link = yb_printf("%s/.ycode/current", home), to[256];
    ssize_t n = readlink(link, to, sizeof to - 1);
    free(link);
    if (n <= 4) return false;
    to[n] = 0;
    if (strncmp(to, "bin/", 4) || strchr(to + 4, '/')) return false;
    char *exe = yb_printf("%s/.ycode/%s/ycoded", home, to);
    bool there = access(exe, X_OK) == 0;
    free(exe);
    if (there) yb_snprintf(build, cap, "%s", to + 4);
    return there;
}

void yc_bin_self(char *build, size_t cap) {
    char *exe = yb_self_exe(), *home = real_home();
    *build = 0;
    yc_bin_build_of(exe, home, build, cap);
    free(exe); free(home);
}

char *yc_bin_adopt(void) {
    char *exe = yb_self_exe(), *home = real_home(), mine[128], now[128] = "";
    char *got = NULL;
    if (yc_bin_build_of(exe, home, mine, sizeof mine)) {
        bool have = current_build(home, now, sizeof now);
        if (!have || strcmp(now, mine)) {
            int c = have ? yc_build_cmp(mine, now) : 1;
            if (!c) {   /* two builds of one version: the one that came here later */
                char *other = yb_printf("%s/.ycode/bin/%s/ycoded", home, now);
                c = mtime_of(exe) > mtime_of(other) ? 1 : -1;
                free(other);
            }
            if (c > 0) {
                char *link = yb_printf("%s/.ycode/current", home), *tmp = yb_printf("%s/.ycode/current.%lld", home, (long long)yb_self_pid()), *to = yb_printf("bin/%s", mine);
                yb_fs_remove(tmp, NULL);
                if (symlink(to, tmp) == 0 && yb_fs_rename(tmp, link, NULL)) yb_snprintf(now, sizeof now, "%s", mine);
                else yb_fs_remove(tmp, NULL);
                free(link); free(tmp); free(to);
            }
        }
        got = yb_strdup(*now ? now : mine);
    }
    free(exe); free(home);
    return got;
}

char *yc_core_exe(void) {
    char *cur = yc_bin_adopt();
    if (!cur) return yb_self_exe();
    char *home = real_home(), *exe = yb_printf("%s/.ycode/bin/%s/ycoded", home, cur);
    free(home); free(cur);
    return exe;
}
#else
void yc_bin_self(char *build, size_t cap) { (void)cap; *build = 0; }
char *yc_bin_adopt(void) { return NULL; }
char *yc_core_exe(void) { return yb_self_exe(); }
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
/* a command of the system's, its output thrown away, on a loop of its own: its exit status, -1 not run or longer than ms */
static void ran(uv_process_t *p, int64_t status, int sig) { *(int *)p->data = sig ? -1 : (int)status; uv_close((uv_handle_t *)p, NULL); }
static void too_long(uv_timer_t *t) { uv_process_kill(t->data, SIGKILL); uv_close((uv_handle_t *)t, NULL); }
static int sys(const char *const *argv, int ms) {
    uv_loop_t loop;
    uv_process_t p;
    uv_timer_t limit;
    int rc = -1;
    if (uv_loop_init(&loop)) return -1;
    uv_process_options_t o = { .file = argv[0], .args = (char **)argv, .exit_cb = ran };
    p.data = &rc;
    if (uv_spawn(&loop, &p, &o) == 0) {
        uv_timer_init(&loop, &limit);
        limit.data = &p;
        uv_timer_start(&limit, too_long, (uint64_t)ms, 0);
        while (!uv_is_closing((uv_handle_t *)&p)) uv_run(&loop, UV_RUN_ONCE);
        if (!uv_is_closing((uv_handle_t *)&limit)) uv_close((uv_handle_t *)&limit, NULL);
    } else uv_close((uv_handle_t *)&p, NULL);
    uv_run(&loop, UV_RUN_DEFAULT);
    uv_loop_close(&loop);
    return rc;
}
#define SYS(ms, ...) sys((const char *const[]){ __VA_ARGS__, NULL }, ms)
#define UNIT "ycode.service"

static char *unit_path(void) {
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = yb_home_dir();
    return xdg && *xdg ? yb_printf("%s/systemd/user/" UNIT, xdg) : yb_printf("%s/.config/systemd/user/" UNIT, home ? home : "");
}
static bool unit_here(const char *dir) {   /* one is installed, for this data folder */
    char *path = unit_path();
    size_t n = 0;
    char *text = yb_fs_read(path, 64 << 10, &n);
    bool is = text && yc_service_unit_is(text, dir);
    free(path); free(text);
    return is;
}

/* some distributions' logind ends a user's processes when the SSH session goes (KillUserProcesses=yes), the core and its
 * agents with it. As a unit of the user's manager it is outside the session's scope */
static bool by_systemd(const char *exe, const char *dir, int after) {
    if (!getenv("XDG_RUNTIME_DIR") || getenv("YCODE_NO_SYSTEMD_RUN")) return false;
    if (unit_here(dir) && SYS(5000, "systemctl", "--user", "--quiet", "--no-block", "start", UNIT) == 0) return true;
    char *d = yb_printf("--setenv=YCODE_DATA_DIR=%s", dir), *w = yb_printf("--setenv=YCODE_CORE_AFTER=%d", after);
    int rc = SYS(5000, "systemd-run", "--user", "--quiet", "--collect", d, w, exe, "--core");
    free(d); free(w);
    return rc == 0;
}
#endif

bool yc_core_launch(const char *data_dir, int after, char **err) {
    char *exe = yc_core_exe();
    if (!exe) return false;
#if !defined(_WIN32) && !defined(__APPLE__)
    if (by_systemd(exe, data_dir, after)) { free(exe); return true; }
#endif
    char *log = yb_printf("%s/core.log", data_dir), secs[16];
    yb_snprintf(secs, sizeof secs, "%d", after);
    if (after) uv_os_setenv("YCODE_CORE_AFTER", secs);
    bool ok = yb_spawn_core(exe, data_dir, log, err);
    if (after) uv_os_unsetenv("YCODE_CORE_AFTER");
    free(log); free(exe);
    return ok;
}

/* ---- the command ---- */
#if !defined(_WIN32) && !defined(__APPLE__)
/* the core running now is asked to end once it has nothing to do (CMD_BRIDGE with its token, no client after it) */
static struct { uv_pipe_t pipe; uv_connect_t conn; uv_write_t w; char *f; size_t n; bool sent; } T;
static void on_written(uv_write_t *w, int status) { (void)w; T.sent = status == 0; uv_close((uv_handle_t *)&T.pipe, NULL); }
static void on_connect(uv_connect_t *c, int status) {
    (void)c;
    uv_buf_t b = uv_buf_init(T.f, (unsigned)T.n);
    if (status || uv_write(&T.w, (uv_stream_t *)&T.pipe, &b, 1, on_written)) uv_close((uv_handle_t *)&T.pipe, NULL);
}
static bool ask_take_over(const char *dir) {
    char *token = yb_core_token(dir), *endpoint = yb_core_endpoint(dir);
    if (token) {
        yc_msg *m = yc_msg_new(CMD_BRIDGE);
        m->s1 = token;
        m->s2 = yb_strdup("ssh");
        m->i1 = YC_SCOPE_FULL;
        m->i3 = YC_BRIDGE_TAKE_OVER;
        T.f = yc_wire_encode(m, &T.n);
        yc_msg_free(m);
        uv_pipe_init(uv_default_loop(), &T.pipe, 0);
        uv_pipe_connect(&T.conn, &T.pipe, endpoint, on_connect);
        uv_run(uv_default_loop(), UV_RUN_DEFAULT);
        free(T.f);
    }
    free(endpoint);
    return T.sent;
}
#endif
#ifndef _WIN32
static bool core_runs(const char *dir) { char *t = yb_core_token(dir); bool r = t && yb_pid_alive(yb_core_pid(dir)); free(t); return r; }
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
static bool lingers(const char *user) {
    char *p = yb_printf("/var/lib/systemd/linger/%s", user);
    bool on = yb_fs_exists(p);
    free(p);
    return on;
}
static void say_linger(const char *user) {
    if (lingers(user)) printf("starts with the machine: yes\n");
    else printf("starts with the machine: no, only when %s logs in, and it ends when they log out. An administrator turns that on with:\n\n  sudo loginctl enable-linger %s\n\n", user, user);
}

static int install(const char *dir) {
    if (!getenv("XDG_RUNTIME_DIR") || SYS(5000, "systemctl", "--user", "--quiet", "daemon-reload") != 0) {
        fprintf(stderr, "ycoded service: this user has no systemd of its own here (log in as them by SSH, not by su or sudo; some containers have none)\n");
        return 1;
    }
    char *cur = yc_bin_adopt(), *exe = NULL, *path = unit_path(), *folder = yb_strdup(path);
    const char *home = yb_home_dir();
    if (cur) exe = yb_printf("%s/.ycode/current/ycoded", home);   /* the link: a later build is run by it without another install */
    else exe = yb_self_exe();
    *strrchr(folder, '/') = 0;
    char *unit = yc_service_unit(exe, dir);
    int rc = 1;
    if (!unit) fprintf(stderr, "ycoded service: a path with a line's end in it cannot be started by systemd\n");
    else if (!yb_fs_mkdirs(folder, YB_FS_SHARED, NULL) || !yb_fs_write_atomic(path, unit, strlen(unit), YB_FS_FILE_SHARED, NULL)) fprintf(stderr, "ycoded service: %s could not be written\n", path);
    else if (SYS(10000, "systemctl", "--user", "--quiet", "daemon-reload") != 0 || SYS(10000, "systemctl", "--user", "--quiet", "enable", UNIT) != 0) fprintf(stderr, "ycoded service: systemd did not take %s\n", path);
    else {
        bool was = SYS(5000, "systemctl", "--user", "--quiet", "is-active", UNIT) == 0, other = !was && core_runs(dir);
        const char *user = getenv("USER");
        uv_passwd_t pw;
        if ((!user || !*user) && uv_os_get_passwd(&pw) == 0) user = pw.username;
        if (user && !lingers(user)) SYS(10000, "loginctl", "--no-ask-password", "enable-linger", user);
        if (SYS(10000, "systemctl", "--user", "--quiet", "start", UNIT) != 0) fprintf(stderr, "ycoded service: installed, but it did not start: journalctl --user -u " UNIT "\n");
        else {
            printf("service: on (%s runs %s)\n", UNIT, exe);
            if (other) printf("a core started before runs still%s\n", ask_take_over(dir) ? ": the service takes over once it has nothing to do" : ": the service takes over when it ends");
            if (user) say_linger(user);
            rc = 0;
        }
    }
    free(unit); free(folder); free(path); free(exe); free(cur);
    return rc;
}

static int uninstall(void) {
    char *path = unit_path();
    if (!yb_fs_exists(path)) { printf("service: off\n"); free(path); return 0; }
    SYS(30000, "systemctl", "--user", "--quiet", "disable", "--now", UNIT);
    bool ok = yb_fs_remove(path, NULL);
    SYS(10000, "systemctl", "--user", "--quiet", "daemon-reload");
    if (ok) printf("service: off (what it ran has ended)\n"); else fprintf(stderr, "ycoded service: %s could not be removed\n", path);
    free(path);
    return ok ? 0 : 1;
}

static int status(const char *dir) {
    char *path = unit_path();
    const char *user = getenv("USER");
    if (!yb_fs_exists(path)) printf("service: off\n");
    else {
        printf("service: %s%s\n", SYS(5000, "systemctl", "--user", "--quiet", "is-active", UNIT) == 0 ? "on" : "installed, not running", unit_here(dir) ? "" : " (for another data folder)");
        if (user) say_linger(user);
    }
    printf("core: %s\n", core_runs(dir) ? "running" : "not running");
    free(path);
    return 0;
}
#elif defined(__APPLE__)
static int install(const char *dir) {
    char *cur = yc_bin_adopt(), *exe = cur ? yb_printf("%s/.ycode/current/ycoded", yb_home_dir()) : yb_self_exe(), *err = NULL;
    int rc = exe && yb_autostart_set(true, exe) ? 0 : 1;
    if (rc) fprintf(stderr, "ycoded service: the login item could not be written\n");
    else {
        printf("service: on, from the next login (%s)\n", exe);
        if (!core_runs(dir) && !yc_core_launch(dir, 0, &err)) { fprintf(stderr, "ycoded service: the core could not be started now: %s\n", err ? err : "?"); rc = 1; }
    }
    free(err); free(exe); free(cur);
    return rc;
}
static int uninstall(void) { bool ok = yb_autostart_set(false, NULL); printf("service: %s\n", ok ? "off (the core that runs goes on until it has nothing to do)" : "could not be removed"); return ok ? 0 : 1; }
static int status(const char *dir) {
    char *exe = NULL;
    bool on = yb_autostart_get(&exe);
    printf("service: %s%s%s\ncore: %s\n", on ? "on, at login" : "off", on && exe ? ": " : "", on && exe ? exe : "", core_runs(dir) ? "running" : "not running");
    free(exe);
    return 0;
}
#endif

int yc_service_cli(int argc, char **argv) {
#ifdef _WIN32
    (void)argc; (void)argv;
    fprintf(stderr, "ycoded service: not on Windows; YCode's settings start it at login\n");
    return 2;
#else
    const char *what = argc > 2 ? argv[2] : "status";
    char *dir = yb_data_dir();
    int rc = 2;
    if (!strcmp(what, "install")) rc = install(dir);
    else if (!strcmp(what, "uninstall")) rc = uninstall();
    else if (!strcmp(what, "status")) rc = status(dir);
    else fprintf(stderr, "usage: ycoded service [status | install | uninstall]\n");
    free(dir);
    return rc;
#endif
}
