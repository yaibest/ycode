/* A shell command kept going by the core, its whole group ended with it (shrun.h). */
#include "core/shrun.h"
#include "core/core_internal.h"
#include "base/util.h"
#include "os/env.h"
#ifdef _WIN32
#include "os/win32.h"
#else
#include <signal.h>
#endif
#include <stdlib.h>
#include <string.h>

struct yc_shrun {
    uv_process_t proc;
    uv_pipe_t in, out;
    uv_timer_t timer;
    void (*said)(void *u, const char *s, size_t n);   /* both NULL: let go, only ending */
    void (*ended)(void *u, int64_t status);
    void *u;
    size_t read;                    /* since the last yc_shrun_more */
    int open;                       /* handles not closed yet */
    bool started, exited, out_done, held, closing;
    int64_t status;
#ifdef _WIN32
    HANDLE job;
#endif
};

static yc_shrun *all[YC_SHRUN_MAX];

static int place(void) { for (int i = 0; i < YC_SHRUN_MAX; i++) if (!all[i]) return i; return -1; }
bool yc_shrun_room(void) { return place() >= 0; }

static void group_end(yc_shrun *c, bool force) {
    if (!c->started) return;
#ifdef _WIN32
    (void)force;
    if (c->job) TerminateJobObject(c->job, 1);
#else
    if (c->proc.pid > 0) kill(-c->proc.pid, force ? SIGKILL : SIGTERM);
#endif
}

static void on_closed(uv_handle_t *h) {
    yc_shrun *c = h->data;
    if (--c->open) return;
    for (int i = 0; i < YC_SHRUN_MAX; i++) if (all[i] == c) all[i] = NULL;
#ifdef _WIN32
    if (c->job) CloseHandle(c->job);
#endif
    free(c);
}

static void close_all(yc_shrun *c) {
    if (c->closing) return;
    c->closing = true;
    uv_close((uv_handle_t *)&c->in, on_closed);
    uv_close((uv_handle_t *)&c->out, on_closed);
    uv_close((uv_handle_t *)&c->timer, on_closed);
    uv_close((uv_handle_t *)&c->proc, on_closed);
}

static void maybe_done(yc_shrun *c) {
    if (!c->exited || !c->out_done || c->closing) return;
    void (*ended)(void *, int64_t) = c->ended;
    void *u = c->u;
    const int64_t status = c->status;
    c->ended = NULL;
    c->said = NULL;
    group_end(c, true);   /* (its guard; what it left behind) */
    close_all(c);
    if (ended) ended(u, status);
}

static void on_timer(uv_timer_t *t) {   /* told to end and has not; or it ended and something else holds its pipe */
    yc_shrun *c = t->data;
    group_end(c, true);
    if (c->exited) { c->out_done = true; uv_read_stop((uv_stream_t *)&c->out); maybe_done(c); }
}

static void on_exit_cb(uv_process_t *p, int64_t status, int sig) {
    yc_shrun *c = p->data;
    c->exited = true;
    c->status = sig ? -sig : status;
    if (!c->said) c->out_done = true;   /* (nobody reads it any more, or it wrote to a file) */
    if (c->held && !c->out_done) { c->held = false; c->read = 0; }   /* (the rest of it: at most a pipe's worth) */
    group_end(c, false);
    if (!c->out_done) uv_timer_start(&c->timer, on_timer, YC_SHRUN_GRACE_MS, 0);
    maybe_done(c);
}

static void alloc_cb(uv_handle_t *h, size_t want, uv_buf_t *b) {   /* (the loop's: one read at a time) */
    static char buf[64u << 10];
    (void)h; (void)want;
    *b = uv_buf_init(buf, sizeof buf);
}

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    yc_shrun *c = s->data;
    if (n < 0) { uv_read_stop(s); c->out_done = true; maybe_done(c); return; }
    if (!c->said || n == 0) return;
    c->said(c->u, b->base, (size_t)n);
    c->read += (size_t)n;
    if (c->read >= YC_SHRUN_READ && !c->exited) { c->held = true; uv_read_stop(s); }
}

void yc_shrun_more(yc_shrun *c) {
    c->read = 0;
    if (c->held && !c->out_done) { c->held = false; uv_read_start((uv_stream_t *)&c->out, alloc_cb, on_read); }
}

void yc_shrun_end(yc_shrun *c) {
    c->said = NULL;
    c->ended = NULL;
    uv_read_stop((uv_stream_t *)&c->out);
    if (c->exited) { c->out_done = true; maybe_done(c); return; }
    group_end(c, false);
    uv_timer_start(&c->timer, on_timer, YC_SHRUN_GRACE_MS, 0);
}

yc_shrun *yc_shrun_start(const yc_shrun_opts *o, char **err) {
    const int at = place();
    const bool file = o->fd > 0;
    *err = NULL;
    if (at < 0) { *err = yb_strdup("too many commands run already"); return NULL; }
    yc_shrun *c = calloc(1, sizeof *c);
    if (!c) abort();
    all[at] = c;
    c->said = file ? NULL : o->said;
    c->ended = o->ended;
    c->u = o->u;
    c->out_done = file;
    uv_pipe_init(&CORE.loop, &c->in, 0);
    uv_pipe_init(&CORE.loop, &c->out, 0);
    uv_timer_init(&CORE.loop, &c->timer);
    c->in.data = c->out.data = c->timer.data = c->proc.data = c;
    c->open = 4;
#ifdef _WIN32
    char *sh = yb_env_which("sh"), *line = yb_printf("exec 2>&1\n%s", o->cmd);
    char *argv[] = { sh ? sh : "sh", "-c", line, NULL };
#else
    const char *own = yb_env_get("SHELL");
    static char GUARD[] = "exec 3<&0; (cat <&3; kill -KILL -$$) >/dev/null 2>&1 & exec 3<&-; exec \"$1\" -c \"$2\" </dev/null 2>&1";
    char *sh = NULL, *line = NULL, *argv[] = { "/bin/sh", "-c", GUARD, "sh", (char *)(own && *own ? own : "/bin/sh"), (char *)o->cmd, NULL };
#endif
    uv_stdio_container_t io[3] = {
        { .flags = UV_CREATE_PIPE | UV_READABLE_PIPE, .data.stream = (uv_stream_t *)&c->in },
        { .flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE, .data.stream = (uv_stream_t *)&c->out },
        { .flags = UV_IGNORE } };
    if (file) { io[1].flags = UV_INHERIT_FD; io[1].data.fd = o->fd; }
    uv_process_options_t po = { .exit_cb = on_exit_cb, .file = argv[0], .args = argv, .cwd = o->dir, .env = o->env ? o->env : yb_env_list(), .stdio = io, .stdio_count = 3,
                                .flags = UV_PROCESS_DETACHED | UV_PROCESS_WINDOWS_HIDE };
#ifdef _WIN32
    c->job = yb_kill_job();
    uv_win_spawn_job(c->job);
#endif
    const int rc = uv_spawn(&CORE.loop, &c->proc, &po);
#ifdef _WIN32
    uv_win_spawn_job(NULL);
#endif
    if (rc != 0) *err = yb_printf("%s: %s", argv[0], uv_strerror(rc));
    free(sh); free(line);
    if (rc != 0) { c->said = NULL; c->ended = NULL; close_all(c); return NULL; }
    c->started = true;
    if (!file) uv_read_start((uv_stream_t *)&c->out, alloc_cb, on_read);
    return c;
}

int yc_shrun_running(void) {
    int n = 0;
    for (int i = 0; i < YC_SHRUN_MAX; i++) n += all[i] && all[i]->started && !all[i]->exited;
    return n;
}

void yc_shrun_kill_all(void) { for (int i = 0; i < YC_SHRUN_MAX; i++) if (all[i] && !all[i]->exited) group_end(all[i], true); }
