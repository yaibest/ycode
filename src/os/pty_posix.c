/* PTY, POSIX: forkpty, read with a uv_poll on the master side. */
#include "os/pty.h"
#include "base/app.h"
#include "os/env.h"
#include "base/util.h"
#include <stdio.h>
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
    yc_buf in;                    /* input not taken yet (C2): in.p + in_off .. in.len, written when the terminal is writable */
    size_t in_off;
};

static void on_poll(uv_poll_t *h, int status, int events);

/* what the poll waits for: output unless paused or ended, and writable while input waits */
static void watch(yc_pty *p) {
    if (p->closing || p->fd < 0) return;
    int ev = 0;
    if (!p->paused && !p->eof_at) ev |= UV_READABLE | UV_DISCONNECT;
    if (p->in.len > p->in_off) ev |= UV_WRITABLE;
    if (ev) uv_poll_start(&p->poll, ev, on_poll);
    else uv_poll_stop(&p->poll);
}

static void in_clear(yc_pty *p) { yc_buf_free(&p->in); p->in_off = 0; }

/* as much of the waiting input as the terminal takes now */
static void flush_in(yc_pty *p) {
    while (p->in.len > p->in_off) {
        ssize_t w = write(p->fd, p->in.p + p->in_off, p->in.len - p->in_off);
        if (w > 0) { p->in_off += (size_t)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;   /* the poll says when it takes more */
        break;   /* the terminal is gone: what waited goes */
    }
    in_clear(p);
}


static void on_handle_closed(uv_handle_t *h) {
    yc_pty *p = h->data;
    if (--p->handles == 0) free(p);
}

/* A7: shells closed that had not ended by then: waited for every 500 ms, their group killed past 2 s, so none is left
 * a zombie. At most ORPHANS_MAX (the terminals there can be); one past it is killed at once */
#define ORPHANS_MAX 64
static struct { pid_t pid; uint64_t since; } orphans[ORPHANS_MAX];
static int norphans;
static uv_timer_t orphan_timer;
static bool orphan_timer_made;

static void orphans_reap(uv_timer_t *t) {
    int keep = 0;
    for (int i = 0; i < norphans; i++) {
        int st;
        if (waitpid(orphans[i].pid, &st, WNOHANG) == orphans[i].pid) continue;   /* gone */
        if (uv_now(t->loop) - orphans[i].since > 2000) kill(-orphans[i].pid, SIGKILL);
        orphans[keep++] = orphans[i];
    }
    norphans = keep;
    if (!norphans) uv_timer_stop(t);
}

static void orphan_add(uv_loop_t *loop, pid_t pid) {
    if (norphans == ORPHANS_MAX) { kill(-pid, SIGKILL); waitpid(pid, NULL, WNOHANG); return; }
    orphans[norphans].pid = pid;
    orphans[norphans++].since = uv_now(loop);
    if (!orphan_timer_made) { uv_timer_init(loop, &orphan_timer); uv_unref((uv_handle_t *)&orphan_timer); orphan_timer_made = true; }
    if (!uv_is_active((uv_handle_t *)&orphan_timer)) uv_timer_start(&orphan_timer, orphans_reap, 500, 500);
}

static void finish(yc_pty *p) {
    if (p->closing) return;
    p->closing = true;
    uv_poll_stop(&p->poll);
    in_clear(p);
    if (p->fd >= 0) { close(p->fd); p->fd = -1; }
    int st = 0, status = p->status;   /* reaped already: its status */
    if (p->pid > 0) {
        if (waitpid(p->pid, &st, WNOHANG) == p->pid) status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;   /* it ended on its own */
        else {
            kill(-p->pid, SIGHUP);
            if (waitpid(p->pid, &st, WNOHANG) == p->pid) status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
            else orphan_add(p->reap.loop, p->pid);   /* A7: reaped later */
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
    if (events & UV_WRITABLE) {
        flush_in(p);
        watch(p);   /* drained: no longer waiting to write */
    }
    if (!(events & (UV_READABLE | UV_DISCONNECT)) || p->paused || p->eof_at) return;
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
        p->eof_at = uv_now(p->reap.loop);
        if (!p->eof_at) p->eof_at = 1;
        in_clear(p);   /* no one reads it any more */
        watch(p);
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

char *yc_pty_default_shell(void) {
    const char *shell = yc_env_get("SHELL");
    if (shell && shell[0] == '/') return yc_strdup(shell);
    /* no $SHELL (a service, a CI runner): the first that is there; Linux often has no zsh */
    static const char *const fallback[] = { "/bin/zsh", "/bin/bash", "/usr/bin/zsh", "/usr/bin/bash", NULL };
    for (int i = 0; fallback[i]; i++) if (access(fallback[i], X_OK) == 0) return yc_strdup(fallback[i]);
    return yc_strdup("/bin/sh");
}

/* the shells that start a login shell with -l (the others: no argument, an unknown one would stop them) */
static bool takes_login(const char *shell) {
    static const char *const names[] = { "sh", "bash", "zsh", "fish", "ksh", "mksh", "dash", "tcsh", "csh", "nu", "pwsh", "xonsh", "yash", "oksh", NULL };
    const char *base = strrchr(shell, '/');
    base = base ? base + 1 : shell;
    for (int i = 0; names[i]; i++) if (!strcmp(base, names[i])) return true;
    return false;
}

static bool listed(char **v, int n, const char *path) {
    for (int i = 0; i < n; i++) if (!strcmp(v[i], path)) return true;
    return false;
}

char *yc_pty_shells(void) {
    char *v[YC_PTY_SHELLS];
    int n = 0;
    v[n++] = yc_pty_default_shell();
    /* /etc/shells: the system's list (16 KB read at most; comments and what is not there left out) */
    FILE *f = fopen("/etc/shells", "rb");
    if (f) {
        char line[1024];
        size_t total = 0;
        while (n < YC_PTY_SHELLS && total < 16384 && fgets(line, sizeof line, f)) {
            total += strlen(line);
            size_t len = strcspn(line, "\r\n#");
            while (len && (line[len - 1] == ' ' || line[len - 1] == '\t')) len--;
            line[len] = 0;
            if (line[0] != '/' || listed(v, n, line) || access(line, X_OK) != 0) continue;
            v[n++] = yc_strdup(line);
        }
        fclose(f);
    }
    /* shells installed without being added there (a package manager's fish, nu, pwsh) */
    static const char *const more[] = { "zsh", "bash", "fish", "nu", "pwsh", "xonsh", "elvish", NULL };
    for (int i = 0; more[i] && n < YC_PTY_SHELLS; i++) {
        char *p = yc_env_which(more[i]);
        if (p && !listed(v, n, p) && access(p, X_OK) == 0) v[n++] = p;
        else free(p);
    }
    yc_buf b = { 0 };
    for (int i = 0; i < n; i++) { yc_buf_append(&b, v[i], strlen(v[i])); yc_buf_append(&b, "\n", 1); free(v[i]); }
    yc_buf_append(&b, "", 1);
    return b.p;
}

yc_pty *yc_pty_open(uv_loop_t *loop, const char *cwd, char **env, char **extra_env, const char *shell_in, const char *command, int cols, int rows,
                    const yc_pty_handlers *h, void *u, char **err) {
    struct winsize ws = { (unsigned short)(rows > 0 ? rows : 24), (unsigned short)(cols > 0 ? cols : 80), 0, 0 };
    char *sh = shell_in && *shell_in ? yc_strdup(shell_in) : yc_pty_default_shell();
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
    char term_program[64];   /* (before the fork, as the rest) */
    yc_snprintf(term_program, sizeof term_program, "TERM_PROGRAM=%s", YC_APP.id);
    cenv[k++] = term_program;
    cenv[k] = NULL;
    char *cmdline = command ? yc_strdup(command) : NULL;
    bool login = takes_login(sh);   /* before the fork: only exec-safe calls after it */
    /* The child's failure before its program runs (no folder to start in, no shell to run) comes back on a pipe that
     * closes on exec, as libuv's uv_spawn does: the read below ends at the exec (nothing) or with the child's errno.
     * Without it the child ended with 127 and no word, and the terminal showed an empty screen. */
    int ep[2] = { -1, -1 };
    if (pipe(ep) == 0) { fcntl(ep[0], F_SETFD, FD_CLOEXEC); fcntl(ep[1], F_SETFD, FD_CLOEXEC); }
    else ep[0] = ep[1] = -1;
    int fd = -1;
    pid_t pid = forkpty(&fd, NULL, NULL, &ws);
    if (pid < 0) {
        int e = errno;
        if (ep[0] >= 0) { close(ep[0]); close(ep[1]); }
        free(cenv); free(sh); free(cmdline);
        if (err) *err = yc_printf("forkpty failed: %s", strerror(e));
        return NULL;
    }
    if (pid == 0) {
        int e = 0;
        bool in_dir = !cwd || chdir(cwd) == 0;
        if (!in_dir) e = errno;
        else {
            signal(SIGPIPE, SIG_DFL);
            char *argv[5] = { sh, NULL };
            int a = 1;
            if (login) argv[a++] = "-l";
            if (cmdline) { argv[a++] = "-c"; argv[a++] = cmdline; }
            execve(sh, argv, cenv);
            e = errno;
        }
        int what[2] = { in_dir ? 2 : 1, e };   /* 1: the folder, 2: the program */
        if (ep[1] >= 0) { ssize_t w; do w = write(ep[1], what, sizeof what); while (w < 0 && errno == EINTR); }
        _exit(127);
    }
    int what[2] = { 0, 0 };
    if (ep[0] >= 0) {
        close(ep[1]);
        ssize_t got;
        do got = read(ep[0], what, sizeof what); while (got < 0 && errno == EINTR);   /* until the exec, or the child's word */
        close(ep[0]);
        if (got != (ssize_t)sizeof what) what[0] = 0;
    }
    if (what[0]) {   /* it never ran: reaped (it has ended or is ending), the terminal closed, said why */
        int st;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        close(fd);
        if (err) *err = yc_printf("%s: %s", what[0] == 1 ? cwd : sh, strerror(what[1]));
        free(cenv); free(sh); free(cmdline);
        return NULL;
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
    watch(p);
    uv_timer_start(&p->reap, on_reap, 500, 500);
    return p;
}

bool yc_pty_write(yc_pty *p, const char *data, size_t len) {
    if (!p || p->closing || p->fd < 0 || p->eof_at) return true;
    if (!len) return true;
    if (p->in.len - p->in_off + len > YC_PTY_INPUT_MAX) return false;   /* too much waiting: this one dropped */
    if (p->in_off) {   /* what was written goes from the front: the buffer holds at most what waits */
        memmove(p->in.p, p->in.p + p->in_off, p->in.len - p->in_off);
        p->in.len -= p->in_off;
        p->in_off = 0;
    }
    yc_buf_append(&p->in, data, len);
    flush_in(p);
    watch(p);
    return true;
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
    watch(p);
}

/* a program in front of the shell: the terminal's foreground process group is not the shell's own (it leads its
 * session and group), or the pty runs a command line; an interactive shell at its prompt is not busy */
bool yc_pty_foreground_busy(yc_pty *p) {
    if (!p || p->closing || p->fd < 0 || p->pid <= 0) return false;
    if (p->command) return true;
    pid_t fg = tcgetpgrp(p->fd);
    return fg > 0 && fg != p->pid;
}
