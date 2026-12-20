/* os/daemon.h on macOS and Linux. */
#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "os/daemon.h"
#include "base/app.h"
#include "base/util.h"
#include "os/fs.h"
#include <uv.h>
#include <errno.h>
#include <stdbool.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <libproc.h>
/* private, in libsystem since macOS 10.14: the child answers for its own privacy access (TCC), not the app that
 * started it; probed on macOS 26.6 (research/ycode-core拆分设计.html 2.1). Weak: absent, it is skipped */
extern int responsibility_spawnattrs_setdisclaim(posix_spawnattr_t *attrs, int disclaim) __attribute__((weak_import));
#endif

extern char **environ;

char *yc_self_exe(void) {
#ifdef __APPLE__
    char buf[4096];
    uint32_t n = sizeof buf;
    if (_NSGetExecutablePath(buf, &n) != 0) return NULL;
    char *real = realpath(buf, NULL);
    return real ? real : yc_strdup(buf);
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return NULL;
    buf[n] = 0;
    return yc_strdup(buf);
#endif
}

bool yc_spawn_detached(const char *exe, const char *arg, const char *data_dir, const char *log, char **err) {
    posix_spawnattr_t a;
    posix_spawn_file_actions_t fa;
    posix_spawnattr_init(&a);
    posix_spawn_file_actions_init(&fa);
    short flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
#ifdef POSIX_SPAWN_SETSID
    flags |= POSIX_SPAWN_SETSID;   /* its own session: a terminal closing or our process group's signals do not reach it */
#endif
    posix_spawnattr_setflags(&a, flags);
    sigset_t none, all;
    sigemptyset(&none);
    sigfillset(&all);
    posix_spawnattr_setsigmask(&a, &none);
    posix_spawnattr_setsigdefault(&a, &all);
#ifdef __APPLE__
    /* Its own privacy permissions, not the app's (research 2.1): only for the packaged app. A bare executable (a build,
     * the tests) answering for itself is asked again for every protected place, removable volumes among them, and
     * blocks in open() on its own file until someone answers a prompt (2026-11-28: build-s2/ycode on /Volumes/WorkSpace).
     * YCODE_CORE_DISCLAIM=0 / 1 decides otherwise. */
    const char *dc = yc_app_env("CORE_DISCLAIM");
    bool disclaim = dc ? *dc == '1' : strstr(exe, ".app/Contents/MacOS/") != NULL;
    if (disclaim && responsibility_spawnattrs_setdisclaim) responsibility_spawnattrs_setdisclaim(&a, 1);
#endif
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, log ? log : "/dev/null", O_WRONLY | O_CREAT | O_APPEND, 0600);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    /* the environment: ours, YCODE_DATA_DIR set to the folder the core is for */
    int n = 0;
    while (environ[n]) n++;
    char **env = calloc((size_t)n + 2, sizeof(char *));
    if (!env) abort();
    int k = 0;
    char key[80];
    yc_snprintf(key, sizeof key, "%sDATA_DIR=", YC_APP.env);
    size_t kn = strlen(key);
    for (int i = 0; i < n; i++) if (strncmp(environ[i], key, kn)) env[k++] = environ[i];
    char *dd = yc_printf("%s%s", key, data_dir);
    env[k++] = dd;
    env[k] = NULL;
    char *argv[] = { (char *)exe, (char *)arg, NULL };
    pid_t pid = 0;
    int rc = posix_spawn(&pid, exe, &fa, &a, argv, env);
    free(dd);
    free(env);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&a);
    if (rc != 0) { if (err) *err = yc_printf("%s", strerror(rc)); return false; }
    return true;   /* not waited for: it lives on (its parent's exit makes it launchd's / init's) */
}

static uint64_t fnv(const char *s) {
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ull;
    return h;
}

char *yc_core_endpoint(const char *data_dir) {
    char *p = yc_printf("%s/run/core.sock", data_dir);
    if (strlen(p) < 100) return p;   /* sun_path holds 104 (macOS) or 108 (Linux) bytes */
    free(p);
    const char *tmp = getenv("TMPDIR");
    char *dir = yc_printf("%s/%s-%d", tmp && *tmp ? tmp : "/tmp", YC_APP.id, (int)getuid());
    yc_fs_mkdir(dir, YC_FS_PRIVATE, NULL);   /* (there already: fine) */
    p = yc_printf("%s/%016llx.sock", dir, (unsigned long long)fnv(data_dir));
    if (strlen(p) >= 100) { free(p); p = yc_printf("/tmp/%s-%d-%016llx.sock", YC_APP.id, (int)getuid(), (unsigned long long)fnv(data_dir)); }
    free(dir);
    return p;
}

bool yc_lock_take(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) { close(fd); return false; }
    return true;   /* fd kept open: the lock lasts until the process ends */
}

bool yc_pid_alive(int64_t pid) { return pid > 0 && (kill((pid_t)pid, 0) == 0 || errno == EPERM); }

bool yc_pid_runs_self(int64_t pid) {
    if (pid <= 0) return false;
    char buf[4096];
#ifdef __APPLE__
    int n = proc_pidpath((pid_t)pid, buf, sizeof buf);
    if (n <= 0) return false;
    buf[n < (int)sizeof buf ? n : (int)sizeof buf - 1] = 0;
#else
    char link[64];
    yc_snprintf(link, sizeof link, "/proc/%lld/exe", (long long)pid);
    ssize_t n = readlink(link, buf, sizeof buf - 1);
    if (n <= 0) return false;
    buf[n] = 0;
#endif
    char *self = yc_self_exe(), *real = realpath(buf, NULL);
    bool same = self && !strcmp(self, real ? real : buf);
    free(self);
    free(real);
    return same;
}
int64_t yc_self_pid(void) { return (int64_t)getpid(); }
char *yc_core_token(const char *data_dir) {
    char *path = yc_printf("%s/run/core.token", data_dir);
    FILE *f = fopen(path, "rb");
    free(path);
    if (!f) return NULL;
    char buf[80] = "";
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    return n ? yc_strdup(buf) : NULL;
}
int64_t yc_core_pid(const char *data_dir) {
    char *path = yc_printf("%s/run/core.pid", data_dir);
    FILE *f = fopen(path, "rb");
    free(path);
    if (!f) return 0;
    long long pid = 0;
    if (fscanf(f, "%lld", &pid) != 1) pid = 0;
    fclose(f);
    return (int64_t)pid;
}

bool yc_pid_kill(int64_t pid) {
    return pid > 0 && kill((pid_t)pid, SIGKILL) == 0;
}
const char *yc_build_id(void) {
    static char id[64];
    if (id[0]) return id;
    if (yc_app_env("BUILD_ID")) { yc_snprintf(id, sizeof id, "%s", yc_app_env("BUILD_ID")); return id; }   /* a test: another build */
    char *exe = yc_self_exe();
    uv_fs_t st;
    if (exe && uv_fs_stat(NULL, &st, exe, NULL) == 0) yc_snprintf(id, sizeof id, "%llu-%lld", (unsigned long long)st.statbuf.st_size, (long long)st.statbuf.st_mtim.tv_sec);
    else yc_snprintf(id, sizeof id, "?");
    if (exe) uv_fs_req_cleanup(&st);
    free(exe);
    return id;
}
char *yc_build_id_now(void) {
    char *exe = yc_self_exe(), *id;
    uv_fs_t st;
    if (exe && uv_fs_stat(NULL, &st, exe, NULL) == 0) id = yc_printf("%llu-%lld", (unsigned long long)st.statbuf.st_size, (long long)st.statbuf.st_mtim.tv_sec);
    else id = yc_strdup("?");
    if (exe) uv_fs_req_cleanup(&st);
    free(exe);
    return id;
}
#endif

bool yc_spawn_core(const char *exe, const char *data_dir, const char *log, char **err) { return yc_spawn_detached(exe, "--core", data_dir, log, err); }
