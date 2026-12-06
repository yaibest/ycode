#include "os/env.h"
#include <uv.h>
#include "base/util.h"
#include "base/cmdshim.h"
#include "base/envfile.h"
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#else
#include <windows.h>
#include "os/win32.h"
#endif

#define ENV_OUT_MAX (1u << 20)   /* A10: the login shell's output read at most (env is a few KB); past it the start's environment */
#define ENV_EXIT_MS 5000          /* A10: its exit waited for this long after its output closed */

/* the environment being made (yc_env_init's thread, or yc_env_load_cache before it starts): published whole when done */
static char **g_env;
static int g_count;

/* V11: what everyone reads, published whole (publish) and never freed: a reader may hold its strings, and the cached one
 * is replaced by the shell's once (a few KB a run). Read and swapped under ready_lock */
typedef struct { char **list; int count; } env_snap;
static env_snap *g_pub;
static bool g_changed;    /* the last publish differed from what was there */
#ifndef _WIN32
static bool g_captured;   /* the shell's own (or the terminal's): worth keeping on disk; not the fallback's */
#endif

/* a variable's name (n bytes of a) is b's: not case-sensitive on Windows (the system's own is "Path") */
static bool name_eq(const char *a, const char *b, size_t n) {
#ifdef _WIN32
    return !_strnicmp(a, b, n);
#else
    return !strncmp(a, b, n);
#endif
}

static void env_set(const char *kv) {
    const char *eq = strchr(kv, '=');
    if (!eq || eq == kv) return;
    size_t nl = (size_t)(eq - kv);
    for (int i = 0; i < g_count; i++)
        if (name_eq(g_env[i], kv, nl) && g_env[i][nl] == '=') { free(g_env[i]); g_env[i] = yc_strdup(kv); return; }
    g_env = realloc(g_env, sizeof(char *) * (size_t)(g_count + 2));
    g_env[g_count++] = yc_strdup(kv);
    g_env[g_count] = NULL;
}

#ifndef _WIN32
/* Runs the login shell and reads its environment between two markers, so whatever an interactive
 * rc file prints does not get in the way. In a process group of its own, at most ENV_TIMEOUT_MS
 * (YCODE_ENV_TIMEOUT overrides, for tests): a profile that waits for input or hangs is killed, and
 * the environment the app was started with is used (with common install folders on PATH). */
#define ENV_TIMEOUT_MS 5000

static bool capture_login_env(void) {
    const char *shell = getenv("SHELL");
    if (!shell || !*shell) shell = "/bin/zsh";
    int timeout = ENV_TIMEOUT_MS;
    if (getenv("YCODE_ENV_TIMEOUT")) timeout = atoi(getenv("YCODE_ENV_TIMEOUT"));
    int fds[2];
    if (pipe(fds) != 0) return false;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    posix_spawn_file_actions_addclose(&fa, fds[1]);
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP);   /* its own group: a timeout kills what it started too */
    posix_spawnattr_setpgroup(&at, 0);
    char script[] = "printf '__YCODE_ENV_BEGIN__'; env -0; printf '__YCODE_ENV_END__'";
    char *argv[] = { (char *)shell, "-i", "-l", "-c", script, NULL };
    pid_t pid;
    int rc = posix_spawn(&pid, shell, &fa, &at, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    close(fds[1]);
    if (rc != 0) { close(fds[0]); return false; }
    yc_buf b = {0};
    char chunk[8192];
    uint64_t deadline = uv_hrtime() / 1000000 + (uint64_t)timeout;
    bool timed_out = false;
    for (;;) {
        uint64_t now = uv_hrtime() / 1000000;
        if (now >= deadline) { timed_out = true; break; }
        struct pollfd pf = { fds[0], POLLIN, 0 };
        int r = poll(&pf, 1, (int)(deadline - now));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { timed_out = r == 0; break; }
        ssize_t n = read(fds[0], chunk, sizeof chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;   /* the shell is done */
        if (b.len + (size_t)n > ENV_OUT_MAX) { timed_out = true; break; }   /* A10: a profile printing without end: given up on */
        yc_buf_append(&b, chunk, (size_t)n);
    }
    close(fds[0]);
    if (timed_out) kill(-pid, SIGKILL);
    /* A10: its output closed but it may not exit (something it started keeps it): waited for within ENV_EXIT_MS, then killed */
    int st;
    uint64_t exit_by = uv_hrtime() / 1000000 + ENV_EXIT_MS;
    for (;;) {
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid || (w < 0 && errno != EINTR)) break;
        if (uv_hrtime() / 1000000 >= exit_by) { kill(-pid, SIGKILL); while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {} break; }
        usleep(10000);
    }
    if (timed_out) {
        fprintf(stderr, "ycode: the login shell (%s) did not answer in %d ms; using the environment ycode was started with\n", shell, timeout);
        yc_buf_free(&b);
        return false;
    }
    if (!b.p) return false;
    const char *begin_m = "__YCODE_ENV_BEGIN__", *end_m = "__YCODE_ENV_END__";
    char *s = NULL;
    for (size_t i = 0; i + strlen(begin_m) <= b.len; i++)
        if (!memcmp(b.p + i, begin_m, strlen(begin_m))) { s = b.p + i + strlen(begin_m); break; }
    char *e = NULL;
    if (s)
        for (size_t i = (size_t)(s - b.p); i + strlen(end_m) <= b.len; i++)
            if (!memcmp(b.p + i, end_m, strlen(end_m))) { e = b.p + i; break; }
    if (!s || !e) { yc_buf_free(&b); return false; }
    int got = 0;
    for (char *p = s; p < e;) {
        size_t len = strnlen(p, (size_t)(e - p));
        if (len) { char *kv = yc_strndup(p, len); env_set(kv); free(kv); got++; }
        p += len + 1;
    }
    yc_buf_free(&b);
    return got > 0;
}

/* no login shell's environment: the common install folders that exist go after PATH (Winc's fallback) */
static void common_path(void) {
    const char *home = yc_home_dir();
    const char *path = NULL;
    for (int i = 0; i < g_count; i++) if (name_eq(g_env[i], "PATH=", 5)) path = g_env[i] + 5;
    yc_buf b = { 0 };
    yc_buf_puts(&b, "PATH=");
    yc_buf_puts(&b, path ? path : "/usr/bin:/bin:/usr/sbin:/sbin");
    const char *dirs[] = { "/opt/homebrew/bin", "/usr/local/bin", "~/.local/bin", "~/.cargo/bin", "~/bin", "~/go/bin" };
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++) {
        char *d = dirs[i][0] == '~' ? (home ? yc_printf("%s%s", home, dirs[i] + 1) : NULL) : yc_strdup(dirs[i]);
        struct stat st;
        if (d && stat(d, &st) == 0 && S_ISDIR(st.st_mode)) {
            size_t n = strlen(d);
            const char *at = path ? strstr(path, d) : NULL;
            bool there = at && (at[n] == ':' || at[n] == 0);
            if (!there) { yc_buf_puts(&b, ":"); yc_buf_puts(&b, d); }
        }
        free(d);
    }
    yc_buf_append(&b, "", 1);
    env_set(b.p);
    yc_buf_free(&b);
}
#endif

static uv_mutex_t ready_lock;
static bool ready_inited, ready;

static env_snap *cur(void) {
    if (!ready_inited) return NULL;
    uv_mutex_lock(&ready_lock);
    env_snap *s = g_pub;
    uv_mutex_unlock(&ready_lock);
    return s;
}

static bool same_env(const env_snap *a, const env_snap *b) {
    if (!a || !b || a->count != b->count) return false;
    for (int i = 0; i < a->count; i++) {   /* (as made: the same order when nothing changed) */
        bool found = false;
        for (int j = 0; j < b->count && !found; j++) found = !strcmp(a->list[i], b->list[j]);
        if (!found) return false;
    }
    return true;
}

/* what was made becomes what is read */
static void publish(void) {
    env_snap *s = malloc(sizeof *s);
    if (!s) abort();
    s->list = g_env ? g_env : calloc(1, sizeof(char *));
    if (!s->list) abort();
    s->count = g_count;
    g_env = NULL;
    g_count = 0;
    uv_mutex_lock(&ready_lock);
    g_changed = g_pub && !same_env(g_pub, s);
    g_pub = s;   /* (the one before stays: see env_snap) */
    ready = true;
    uv_mutex_unlock(&ready_lock);
}
void yc_env_prepare(void) { if (!ready_inited) { uv_mutex_init(&ready_lock); ready_inited = true; } }

bool yc_env_ready(void) {
    if (!ready_inited) return false;
    uv_mutex_lock(&ready_lock);   /* also orders what yc_env_init wrote before it */
    bool r = ready;
    uv_mutex_unlock(&ready_lock);
    return r;
}

void yc_env_init(void) {
    yc_env_prepare();
#ifndef _WIN32
    for (char **e = environ; e && *e; e++) env_set(*e);
    /* started from a terminal (TERM set): what it inherited is the shell's environment already (Winc's rule) */
    const char *term = getenv("TERM");
    bool captured = term && *term;
    if (!captured) captured = capture_login_env();
    if (!captured) common_path();
    g_captured = captured;
#else
    /* Windows GUI apps inherit the user environment from the shell (Explorer). Read wide and kept as UTF-8: the CRT's
     * _environ is in the ANSI code page (936 here), where a value outside it is not UTF-8 and libuv's spawn refuses
     * the whole block (EINVAL: every agent failed to start once one variable held Korean text). */
    wchar_t *we = GetEnvironmentStringsW();
    for (const wchar_t *p = we; p && *p; p += wcslen(p) + 1) {
        char *kv = yc_utf8(p);
        if (kv) env_set(kv);   /* ("=C:=C:\\…": a drive's folder, no name; env_set skips it) */
        free(kv);
    }
    if (we) FreeEnvironmentStringsW(we);
#endif
    publish();
}

bool yc_env_changed(void) {
    if (!ready_inited) return false;
    uv_mutex_lock(&ready_lock);
    bool c = g_changed;
    uv_mutex_unlock(&ready_lock);
    return c;
}

#ifndef _WIN32
static const char *login_shell(void) {
    const char *shell = getenv("SHELL");
    return shell && *shell ? shell : "/bin/zsh";
}

static void cache_take(void *u, const char *kv) { (void)u; env_set(kv); }
#endif

bool yc_env_load_cache(const char *path) {
#ifdef _WIN32
    (void)path;
    return false;   /* the user's environment is inherited there (yc_env_init): nothing to wait for */
#else
    yc_env_prepare();
    if (!path || cur()) return false;
    size_t n = 0;
    char *buf = yc_read_file(path, YC_ENVFILE_MAX, &n);
    if (!buf) return false;
    int k = yc_envfile_read(buf, n, login_shell(), (long long)time(NULL), YC_ENVFILE_MAX_AGE, cache_take, NULL);
    free(buf);
    if (k <= 0) {   /* (what cache_take set: none when it does not stand) */
        for (int i = 0; i < g_count; i++) free(g_env[i]);
        free(g_env);
        g_env = NULL;
        g_count = 0;
        return false;
    }
    publish();
    return true;
#endif
}

bool yc_env_save_cache(const char *path) {
#ifdef _WIN32
    (void)path;
    return false;
#else
    env_snap *s = cur();
    if (!path || !s || !g_captured) return false;   /* the fallback's (the shell did not answer) is not kept */
    yc_buf b = { 0 };
    yc_envfile_write(&b, login_shell(), (long long)time(NULL), s->list);
    /* made 0600 first: yc_write_atomic keeps an existing file's mode (it holds what the shell exports: tokens too) */
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) close(fd);
    bool ok = b.len <= YC_ENVFILE_MAX && yc_write_atomic(path, b.p ? b.p : "", b.len);
    yc_buf_free(&b);
    return ok;
#endif
}

char **yc_env_list(void) { env_snap *s = cur(); return s ? s->list : NULL; }

const char *yc_env_get(const char *name) {
    env_snap *s = cur();
    size_t nl = strlen(name);
    for (int i = 0; s && i < s->count; i++)
        if (name_eq(s->list[i], name, nl) && s->list[i][nl] == '=') return s->list[i] + nl + 1;
    return NULL;
}

#ifdef _WIN32
static bool batch_file(const char *p) {   /* .cmd, .bat: run only through cmd.exe, never given out (BatBadBut) */
    size_t n = p ? strlen(p) : 0;
    return n > 4 && (!_stricmp(p + n - 4, ".cmd") || !_stricmp(p + n - 4, ".bat"));
}

static bool exe_file(const char *p) {   /* .exe, .com: what CreateProcessW runs directly */
    size_t n = p ? strlen(p) : 0;
    return n > 4 && (!_stricmp(p + n - 4, ".exe") || !_stricmp(p + n - 4, ".com"));
}
#endif

char *yc_env_which(const char *cmd) {
    if (!cmd || !*cmd) return NULL;
#ifdef _WIN32
    if (batch_file(cmd)) return NULL;   /* (yc_env_command reads an npm one instead) */
#endif
    if (strchr(cmd, '/') || strchr(cmd, '\\')) return yc_file_exists(cmd) ? yc_strdup(cmd) : NULL;
    const char *first = getenv("YCODE_TEST_BIN");   /* tests: their stand-ins (tests/fake_git.sh) before the PATH's */
    if (first && *first) {
        char *full = yc_printf("%s/%s", first, cmd);
        if (yc_file_exists(full)) return full;
        free(full);
    }
    const char *path = yc_env_get("PATH");
    if (!path) return NULL;
#ifdef _WIN32
    const char sep = ';';
    /* PATHEXT is resolved here because libuv does not: .exe / .com only, never .cmd/.bat (BatBadBut) and never an
     * extensionless file (npm puts a POSIX `#!/bin/sh` shim beside every `.cmd`, e.g. `%APPDATA%\npm\codex`, which
     * CreateProcessW cannot run and would shadow `codex.cmd`). Only try "" when cmd already ends with .exe or .com. */
    static const char *const exts_bare[] = { ".exe", ".com" };
    static const char *const exts_have[] = { "" };
    const char *const *exts = exe_file(cmd) ? exts_have : exts_bare;
    size_t nexts = exe_file(cmd) ? 1 : 2;
#else
    const char sep = ':';
    static const char *const exts[] = { "" };
    size_t nexts = 1;
#endif
    const char *p = path;
    while (*p) {
        const char *q = strchr(p, sep);
        size_t n = q ? (size_t)(q - p) : strlen(p);
        if (n) {
            for (size_t k = 0; k < nexts; k++) {
                char *full = yc_printf("%.*s/%s%s", (int)n, p, cmd, exts[k]);
#ifndef _WIN32
                struct stat st;
                if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && access(full, X_OK) == 0) return full;
#else
                if (yc_file_exists(full)) return full;
#endif
                free(full);
            }
        }
        p += n;
        if (*p == sep) p++;
    }
    return NULL;
}

#ifdef _WIN32
static char *which_cmd_shim(const char *cmd) {   /* <cmd>.cmd on the PATH (or cmd itself, a path to one) */
    size_t cl = strlen(cmd);
    if (strchr(cmd, '/') || strchr(cmd, '\\'))
        return cl > 4 && !_stricmp(cmd + cl - 4, ".cmd") && yc_file_exists(cmd) ? yc_strdup(cmd) : NULL;
    const char *path = yc_env_get("PATH");
    for (const char *p = path; p && *p;) {
        const char *q = strchr(p, ';');
        size_t n = q ? (size_t)(q - p) : strlen(p);
        if (n) {
            char *full = yc_printf("%.*s/%s.cmd", (int)n, p, cmd);
            if (yc_file_exists(full)) return full;
            free(full);
        }
        p += n;
        if (*p == ';') p++;
    }
    return NULL;
}
#endif

char **yc_env_command(const char *cmd) {
    char **out = calloc(3, sizeof(char *));
    if (!out) abort();
    if ((out[0] = yc_env_which(cmd))) return out;
#ifdef _WIN32
    char *shim = cmd && *cmd ? which_cmd_shim(cmd) : NULL;
    if (shim) {
        FILE *f = fopen(shim, "rb");
        char *text = f ? malloc(YC_SHIM_MAX + 1) : NULL;
        size_t len = f && text ? fread(text, 1, YC_SHIM_MAX + 1, f) : 0;
        if (f) fclose(f);
        char target[1024];
        bool own = false;
        int kind = text && len <= YC_SHIM_MAX ? yc_cmdshim_parse(text, len, target, sizeof target, &own) : YC_SHIM_NONE;
        free(text);
        const char *slash = strrchr(shim, '/'), *bs = strrchr(shim, '\\');
        if (bs && (!slash || bs > slash)) slash = bs;
        char *dir = slash ? yc_strndup(shim, (size_t)(slash - shim)) : yc_strdup(".");
        char *script = kind ? yc_printf("%s/%s", dir, target) : NULL;
        if (script && yc_file_exists(script)) {
            if (kind == YC_SHIM_EXE) { out[0] = script; script = NULL; }
            else {
                char *own_node = own ? yc_printf("%s/node.exe", dir) : NULL;
                if (own_node && !yc_file_exists(own_node)) { free(own_node); own_node = NULL; }
                out[0] = own_node ? own_node : yc_env_which("node");
                if (out[0]) { out[1] = script; script = NULL; }
            }
        }
        free(script);
        free(dir);
        free(shim);
        if (out[0]) return out;
    }
#endif
    free(out);
    return NULL;
}

static bool dropped(const char *kv, size_t nl, const char *const *drop);
bool yc_env_dropped(const char *kv, const char *const *drop) { return dropped(kv, strcspn(kv, "="), drop); }

static bool dropped(const char *kv, size_t nl, const char *const *drop) {
    for (int j = 0; drop && drop[j]; j++) {
        size_t dl = strlen(drop[j]);
        if (dl && drop[j][dl - 1] == '*' ? nl >= dl - 1 && name_eq(kv, drop[j], dl - 1) : dl == nl && name_eq(kv, drop[j], nl)) return true;
    }
    return false;
}

char **yc_env_edit(const char *const *drop, char **set) {
    int ne = 0;
    while (set && set[ne]) ne++;
    env_snap *s = cur();
    int count = s ? s->count : 0;
    char **list = s ? s->list : NULL;
    char **out = calloc((size_t)(count + ne + 1), sizeof(char *));
    if (!out) abort();
    int k = 0;
    for (int i = 0; i < count; i++) {
        size_t nl = strcspn(list[i], "=");
        bool replaced = dropped(list[i], nl, drop);
        for (int j = 0; j < ne && !replaced; j++) replaced = name_eq(set[j], list[i], nl) && set[j][nl] == '=';
        if (!replaced) out[k++] = yc_strdup(list[i]);
    }
    for (int j = 0; j < ne; j++) out[k++] = yc_strdup(set[j]);
    return out;
}

char **yc_env_with(char **extra) { return yc_env_edit(NULL, extra); }

void yc_env_free_list(char **env) {
    if (!env) return;
    for (int i = 0; env[i]; i++) free(env[i]);
    free(env);
}
