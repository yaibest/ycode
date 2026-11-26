/* Running a short command and collecting its output, POSIX: posix_spawn into a process group of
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

static int run(const char *cwd, char **argv, char **extra_env, char **out, size_t *out_len, size_t max_out, bool merge_err, const char *in_path) {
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
    for (int i = 0; i < nb; i++) env[ne + i] = base[i];

    int fds[2];
    if (pipe(fds) != 0) { free(env); free(extra); free(exe); return YC_RUN_FAILED; }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, in_path ? in_path : "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    if (merge_err) posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
    else posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    posix_spawn_file_actions_addclose(&fa, fds[1]);
#if defined(__APPLE__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (cwd) posix_spawn_file_actions_addchdir_np(&fa, cwd);   /* the non-_np name is only in macOS 26+ */
#pragma clang diagnostic pop
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 29))
    if (cwd) posix_spawn_file_actions_addchdir_np(&fa, cwd);
#endif
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    short flags = POSIX_SPAWN_SETPGROUP;   /* a group of its own: stopping it stops what it started */
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    posix_spawnattr_setflags(&at, flags);
    posix_spawnattr_setpgroup(&at, 0);
    pid_t pid;
    int rc = posix_spawn(&pid, exe, &fa, &at, argv, env);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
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
    if (out && !over && out_len) *out_len = b.len;
    if (out) *out = over ? (yc_buf_free(&b), NULL) : yc_buf_take(&b);
    else yc_buf_free(&b);
    return status;
}

int yc_run(const char *cwd, char **argv, char **extra_env, char **out, size_t max_out) {
    return run(cwd, argv, extra_env, out, NULL, max_out, false, NULL);
}

int yc_run_merged(const char *cwd, char **argv, char **out, size_t max_out) {
    return run(cwd, argv, NULL, out, NULL, max_out, true, NULL);
}

int yc_run_bytes(const char *cwd, char **argv, char **out, size_t *out_len, size_t max_out) {
    return run(cwd, argv, NULL, out, out_len, max_out, false, NULL);
}

int yc_run_stdin(const char *cwd, char **argv, const char *in_path, char **out, size_t max_out) {
    return run(cwd, argv, NULL, out, NULL, max_out, false, in_path);
}
