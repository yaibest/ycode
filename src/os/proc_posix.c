/* Running a short command and collecting its output, POSIX: posix_spawn (macOS) or fork and exec
 * (elsewhere: glibc before 2.29 and musl have no posix_spawn_file_actions_addchdir_np, A2) into a process group of
 * its own, its output read with poll so the deadline and the cancel flag (proc.h) are checked
 * every 50 ms; a command stopped takes its whole group with it (SIGTERM, then SIGKILL). */
#include "os/proc.h"
#include "os/env.h"
#include "base/util.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define POLL_MS 50
#define TERM_GRACE 0.5   /* seconds between SIGTERM and SIGKILL */

/* why to stop now, 0 when not */
static int stop_reason(const yc_run_limits *l, double started) {
    if (yc_cancel_is_set(l->cancel)) return YC_RUN_CANCELLED;
    if (yc_now() - started >= l->seconds) return YC_RUN_TIMEOUT;
    return 0;
}

/* the whole group: SIGTERM, a moment, then SIGKILL; reaps pid */
static void stop_group(pid_t pid) {
    kill(-pid, SIGTERM);
    double t0 = yc_now();
    int st;
    while (waitpid(pid, &st, WNOHANG) == 0) {
        if (yc_now() - t0 >= TERM_GRACE) { kill(-pid, SIGKILL); while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {} break; }
        usleep(10000);
    }
    kill(-pid, SIGKILL);   /* what it started and left running */
}

#if defined(__APPLE__)
/* posix_spawn: stdin from in_path (or /dev/null), stdout (and stderr when merged) to fds[1], in cwd */
static int spawn(pid_t *pid, const char *exe, char **argv, char **env, const char *cwd, const int fds[2], bool merge_err, const char *in_path) {
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, in_path ? in_path : "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    if (merge_err) posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
    else posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    posix_spawn_file_actions_addclose(&fa, fds[1]);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (cwd) posix_spawn_file_actions_addchdir_np(&fa, cwd);   /* the non-_np name is only in macOS 26+ */
#pragma clang diagnostic pop
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    short flags = POSIX_SPAWN_SETPGROUP;   /* a group of its own: stopping it stops what it started */
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    posix_spawnattr_setflags(&at, flags);
    posix_spawnattr_setpgroup(&at, 0);
    int rc = posix_spawn(pid, exe, &fa, &at, argv, env);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    return rc;
}
#else
/* fork and exec, the same: the child only makes async-signal-safe calls (everything it needs was made
 * before the fork). A folder it cannot enter: it exits with 127, which the caller sees as a failure */
static int spawn(pid_t *pid, const char *exe, char **argv, char **env, const char *cwd, const int fds[2], bool merge_err, const char *in_path) {
    const char *in = in_path ? in_path : "/dev/null";
    pid_t p = fork();
    if (p < 0) return errno ? errno : -1;
    if (p == 0) {
        setpgid(0, 0);   /* a group of its own: stopping it stops what it started */
        int fd = open(in, O_RDONLY);
        if (fd < 0 || dup2(fd, 0) < 0) _exit(127);
        if (fd != 0) close(fd);
        if (dup2(fds[1], 1) < 0) _exit(127);
        if (merge_err) { if (dup2(fds[1], 2) < 0) _exit(127); }
        else { int nul = open("/dev/null", O_WRONLY); if (nul >= 0 && nul != 2) { dup2(nul, 2); close(nul); } }
        if (fds[1] > 2) close(fds[1]);
        if (fds[0] > 2) close(fds[0]);
        if (cwd && chdir(cwd) != 0) _exit(127);
        execve(exe, argv, env);
        _exit(127);
    }
    setpgid(p, p);   /* also here: whichever runs first, the group is there before it is signalled */
    *pid = p;
    return 0;
}
#endif

static int run(const char *cwd, char **argv, char **extra_env, char **out, size_t *out_len, size_t max_out, bool merge_err, const char *in_path,
               bool *cut) {   /* cut: over max_out, the first max_out bytes kept and *cut set (else none) */
    if (out) *out = NULL;
    if (out_len) *out_len = 0;
    yc_run_limits lim = yc_run_limits_now();
    if (yc_cancel_is_set(lim.cancel)) return YC_RUN_CANCELLED;
    char *exe = yc_env_which(argv[0]);
    if (!exe) return YC_RUN_FAILED;
    /* environment: what this command adds, then the captured login environment */
    char **extra = yc_run_env_extra(argv, extra_env);
    char **base = yc_env_list();
    int nb = 0, ne = 0;
    while (base && base[nb]) nb++;
    while (extra[ne]) ne++;
    char **env = calloc((size_t)(nb + ne + 1), sizeof(char *));
    if (!env) abort();
    for (int i = 0; i < ne; i++) env[i] = extra[i];
    const char *const *drop = yc_run_env_drop(argv);
    int kept = ne;
    for (int i = 0; i < nb; i++) if (!drop || !yc_env_dropped(base[i], drop)) env[kept++] = base[i];
    env[kept] = NULL;

    int fds[2];
    if (pipe(fds) != 0) { free(env); free(extra); free(exe); return YC_RUN_FAILED; }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);   /* not in a command another thread starts meanwhile; its copy as stdout is not close-on-exec */
    pid_t pid;
    int rc = spawn(&pid, exe, argv, env, cwd, fds, merge_err, in_path);
    close(fds[1]);
    free(env);
    free(extra);
    free(exe);
    if (rc != 0) { close(fds[0]); return YC_RUN_FAILED; }
    double started = yc_now();

    yc_buf b = { 0 };
    char chunk[16384];
    bool over = false;
    int stopped = 0;
    for (;;) {
        struct pollfd p = { fds[0], POLLIN, 0 };
        int r = poll(&p, 1, POLL_MS);
        if (r < 0 && errno != EINTR) break;
        if (r > 0) {
            ssize_t n = read(fds[0], chunk, sizeof chunk);
            if (n == 0) break;   /* every writer closed it */
            if (n < 0) { if (errno == EINTR || errno == EAGAIN) continue; break; }
            if (!over) yc_buf_append(&b, chunk, (size_t)n);
            if (b.len > max_out) over = true;   /* keep draining, so the command is not blocked writing */
        }
        if ((stopped = stop_reason(&lim, started)) != 0) break;
    }
    close(fds[0]);
    int st = 0;
    if (!stopped) {   /* its output is closed; it is exiting, or (rarely) still running: wait, within the limits */
        for (int pause_us = 1000;; pause_us = pause_us < POLL_MS * 1000 / 2 ? pause_us * 2 : POLL_MS * 1000) {
            pid_t w = waitpid(pid, &st, WNOHANG);
            if (w == pid || (w < 0 && errno != EINTR)) break;
            if ((stopped = stop_reason(&lim, started)) != 0) break;
            usleep((useconds_t)pause_us);   /* 1 ms first: most commands are gone by then */
        }
    }
    if (stopped) stop_group(pid);
    int status = stopped ? stopped : WIFEXITED(st) ? WEXITSTATUS(st) : YC_RUN_FAILED;
    if (stopped && merge_err && !over) {
        char *note = yc_run_stop_note(argv, stopped, lim.seconds);
        if (note) { yc_buf_puts(&b, note); free(note); }
    }
    if (cut) *cut = over;
    if (over && cut) { b.len = max_out; over = false; }   /* the head, whole lines or not: the caller trims */
    if (out && !over && out_len) *out_len = b.len;
    if (out) *out = over ? (yc_buf_free(&b), NULL) : yc_buf_take(&b);
    else yc_buf_free(&b);
    return status;
}

int yc_run(const char *cwd, char **argv, char **extra_env, char **out, size_t max_out) {
    return run(cwd, argv, extra_env, out, NULL, max_out, false, NULL, NULL);
}

int yc_run_merged(const char *cwd, char **argv, char **out, size_t max_out) {
    return run(cwd, argv, NULL, out, NULL, max_out, true, NULL, NULL);
}

int yc_run_bytes(const char *cwd, char **argv, char **out, size_t *out_len, size_t max_out) {
    return run(cwd, argv, NULL, out, out_len, max_out, false, NULL, NULL);
}

int yc_run_bytes_head(const char *cwd, char **argv, char **out, size_t *out_len, size_t max_out, bool *cut) {
    return run(cwd, argv, NULL, out, out_len, max_out, false, NULL, cut);
}

int yc_run_stdin(const char *cwd, char **argv, const char *in_path, char **out, size_t max_out) {
    return run(cwd, argv, NULL, out, NULL, max_out, false, in_path, NULL);
}

int yc_run_stdin_bytes(const char *cwd, char **argv, const char *in_path, char **out, size_t *out_len, size_t max_out) {
    return run(cwd, argv, NULL, out, out_len, max_out, false, in_path, NULL);
}
