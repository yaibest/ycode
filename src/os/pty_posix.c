/* PTY, POSIX: forkpty, read with a uv_poll on the master side. */
#include "os/pty.h"
#include "os/env.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif

struct yc_pty {
    uv_poll_t poll;
    uv_timer_t reap;
    yc_pty_handlers h;
    void *u;
    int fd;
    pid_t pid;
    int handles;
    int status;                   /* the exit status once reaped, -1 by a signal */
    uint64_t eof_at;              /* the output ended (ms, the loop's clock): reaped soon, else hung up after 2 s; 0 not yet */
    bool closing;
    bool paused;                  /* not read for now (yc_pty_pause) */
    bool command;                 /* a command line run, not an interactive shell: busy while it runs */
};


static void on_handle_closed(uv_handle_t *h) {
    yc_pty *p = h->data;
    if (--p->handles == 0) free(p);
}

static void finish(yc_pty *p) {
    if (p->closing) return;
    p->closing = true;
    uv_poll_stop(&p->poll);
    if (p->fd >= 0) { close(p->fd); p->fd = -1; }
    int st = 0, status = p->status;   /* reaped already: its status */
    if (p->pid > 0) {
        if (waitpid(p->pid, &st, WNOHANG) == p->pid) status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;   /* it ended on its own */
        else {
            kill(-p->pid, SIGHUP);
            if (waitpid(p->pid, &st, WNOHANG) == p->pid) status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        }
        p->pid = -1;
    }
    if (p->h.on_exit) p->h.on_exit(p, status, p->u);
    uv_close((uv_handle_t *)&p->poll, on_handle_closed);
    uv_close((uv_handle_t *)&p->reap, on_handle_closed);
}

static void on_reap(uv_timer_t *t);

/* Reads what is there in one go: a terminal hands its output over a line at a time, so the reads are
 * gathered into one buffer and delivered when it is full or the terminal has nothing more (a program
 * printing lines fast made one message per line, 286,000 for 30 MB). At most 8 buffers a callback. */
static void on_poll(uv_poll_t *h, int status, int events) {
    yc_pty *p = h->data;
    if (status < 0) { finish(p); return; }
    char buf[65536];
    size_t used = 0;
    for (int rounds = 0; rounds < 8;) {
        ssize_t n = read(p->fd, buf + used, sizeof buf - used);
        if (n > 0) {
            used += (size_t)n;
            if (used < sizeof buf) continue;
        } else if (n < 0 && errno == EINTR) continue;
        if (used) {   /* full, or nothing more to read for now (EAGAIN), or the end: hand over what came */
            if (p->h.on_data) p->h.on_data(p, buf, used, p->u);
            used = 0;
            rounds++;
            if (p->paused || p->closing) return;   /* on_data paused it: the rest stays in the kernel's buffer */
            if (n > 0) continue;
        }
        if (n < 0 && errno == EAGAIN) return;
        if (n > 0) continue;
        /* EOF or EIO: the program is ending. Its status comes when it is reaped (soon, every 20 ms);
         * killing it now would lose that status. */
        uv_poll_stop(&p->poll);
        p->eof_at = uv_now(p->reap.loop);
        if (!p->eof_at) p->eof_at = 1;
        uv_timer_start(&p->reap, on_reap, 20, 20);
        return;
    }
}

/* the shell can exit while something still holds the terminal open */
static void on_reap(uv_timer_t *t) {
    yc_pty *p = t->data;
    int st;
    if (p->pid > 0 && waitpid(p->pid, &st, WNOHANG) == p->pid) { p->status = WIFEXITED(st) ? WEXITSTATUS(st) : -1; p->pid = -1; finish(p); }
    else if (p->eof_at && uv_now(t->loop) - p->eof_at > 2000) finish(p);   /* still there without its terminal: hung up */
}

yc_pty *yc_pty_open(uv_loop_t *loop, const char *cwd, char **env, char **extra_env, const char *command, int cols, int rows, const yc_pty_handlers *h,
                    void *u, char **err) {
    struct winsize ws = { (unsigned short)(rows > 0 ? rows : 24), (unsigned short)(cols > 0 ? cols : 80), 0, 0 };
    const char *shell = yc_env_get("SHELL");
    if (!shell || !*shell) shell = "/bin/zsh";
    /* environment for the child: built before fork, since only exec-safe calls may follow it */
    int n = 0, ne = 0;
    while (env && env[n]) n++;
    while (extra_env && extra_env[ne]) ne++;
    char **cenv = calloc((size_t)(n + ne) + 4, sizeof(char *));
    int k = 0;
    for (int i = 0; i < ne; i++) cenv[k++] = extra_env[i];   /* first: getenv takes the first */
    for (int i = 0; i < n; i++)
        if (strncmp(env[i], "TERM=", 5) && strncmp(env[i], "COLORTERM=", 10) && strncmp(env[i], "TERM_PROGRAM=", 13)) cenv[k++] = env[i];
    cenv[k++] = "TERM=xterm-256color";
    cenv[k++] = "COLORTERM=truecolor";
    cenv[k++] = "TERM_PROGRAM=ycode";
    cenv[k] = NULL;
    char *sh = yc_strdup(shell);
    char *cmdline = command ? yc_strdup(command) : NULL;
    int fd = -1;
    pid_t pid = forkpty(&fd, NULL, NULL, &ws);
    if (pid < 0) { free(cenv); free(sh); free(cmdline); if (err) *err = yc_printf("forkpty failed: %s", strerror(errno)); return NULL; }
    if (pid == 0) {
        if (cwd && chdir(cwd) != 0) _exit(127);
        signal(SIGPIPE, SIG_DFL);
        char *argv[] = { sh, "-l", cmdline ? "-c" : NULL, cmdline, NULL };
        execve(sh, argv, cenv);
        _exit(127);
    }
    free(cenv);
    free(sh);
    free(cmdline);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    yc_pty *p = calloc(1, sizeof *p);
    p->h = *h;
    p->u = u;
    p->fd = fd;
    p->pid = pid;
    p->command = command != NULL;
    p->status = -1;
    p->handles = 2;
    uv_poll_init(loop, &p->poll, fd);
    uv_timer_init(loop, &p->reap);
    p->poll.data = p->reap.data = p;
    uv_poll_start(&p->poll, UV_READABLE | UV_DISCONNECT, on_poll);
    uv_timer_start(&p->reap, on_reap, 500, 500);
    return p;
}

void yc_pty_write(yc_pty *p, const char *data, size_t len) {
    if (!p || p->closing || p->fd < 0) return;
    while (len) {
        ssize_t w = write(p->fd, data, len);
        if (w > 0) { data += w; len -= (size_t)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && errno == EAGAIN) {   /* the shell is not reading: wait briefly */
            struct timespec ts = { 0, 2000000 };
            nanosleep(&ts, NULL);
            continue;
        }
        break;
    }
}

void yc_pty_resize(yc_pty *p, int cols, int rows) {
    if (!p || p->closing || p->fd < 0 || cols <= 0 || rows <= 0) return;
    struct winsize ws = { (unsigned short)rows, (unsigned short)cols, 0, 0 };
    ioctl(p->fd, TIOCSWINSZ, &ws);
}

void yc_pty_close(yc_pty *p) {
    if (!p || p->closing) return;
    p->h.on_data = NULL;
    p->h.on_exit = NULL;
    if (p->pid > 0) kill(-p->pid, SIGHUP);
    finish(p);
}

void yc_pty_pause(yc_pty *p, bool paused) {
    if (!p || p->closing || p->paused == paused) return;
    p->paused = paused;
    if (p->eof_at) return;   /* its output ended: nothing to read */
    if (paused) uv_poll_stop(&p->poll);
    else uv_poll_start(&p->poll, UV_READABLE | UV_DISCONNECT, on_poll);
}

/* a program in front of the shell: the terminal's foreground process group is not the shell's own (it leads its
 * session and group), or the pty runs a command line; an interactive shell at its prompt is not busy */
bool yc_pty_foreground_busy(yc_pty *p) {
    if (!p || p->closing || p->fd < 0 || p->pid <= 0) return false;
    if (p->command) return true;
    pid_t fg = tcgetpgrp(p->fd);
    return fg > 0 && fg != p->pid;
}
