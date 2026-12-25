/* Commands kept running for a bot's automations (watch.h). Each is a shell of its own process group in its bot's folder, with
 * the login environment, stdout and stderr as one pipe read on the loop: at most READ_SECOND bytes a second (then the pipe fills
 * and the command waits), its lines kept by wakebuf.c. One that ends is started again after 1, 2, 4 ... 60 s; given up after
 * YC_WATCH_SHORTS ends in a row that came within YC_WATCH_SHORT. It has no deadline, being meant to stay: what bounds it is how
 * many there are, what is kept of its output, and that it goes, its whole group, as soon as its automation is off, deleted or
 * paused, and with the core. A core that crashes leaves none either: the shell that starts it first leaves a guard in the group
 * that waits on a pipe only the core holds, and ends the group when that closes (Windows: the kill-on-close job). */
#include "core/core_internal.h"
#include "core/bot/wakebuf.h"
#include "core/bot/watch.h"
#include "base/util.h"
#include "os/env.h"
#ifdef _WIN32
#include "os/win32.h"
#else
#include <signal.h>
#endif
#include <stdlib.h>
#include <string.h>

#define READ_SECOND (4u << 20)      /* bytes a second read of one; more: not read until the next second */
#define GRACE_MS 2000               /* from SIGTERM to SIGKILL; and how long a pipe is waited for after its command ended */
#define TAIL 400                    /* its last words, for why it was given up */

typedef struct child child;
typedef struct {
    int64_t id, bot;                /* 0: a free place */
    char *cmd, *match;
    bool once, wanted;
    child *c;                       /* NULL: not running now */
    double started, again_at, wait; /* again_at: the next start, wait: the pause before it */
    int shorts;                     /* ends in a row that came too soon */
    char *gave_up;                  /* why */
    bool came;                      /* (once) ended, with status */
    int status;
    double look_at;                 /* told then how it stands, 0 nobody asked */
    yc_wake lines;
    char tail[TAIL + 1];
} watch;

struct child {
    uv_process_t proc;
    uv_pipe_t in, out;
    uv_timer_t timer;
    watch *w;                       /* NULL: let go, only ending */
    size_t read;                    /* this second */
    int open;                       /* handles not closed yet */
    bool started, exited, out_done, held, closing;
    int64_t status;
#ifdef _WIN32
    HANDLE job;
#endif
};

static watch W[YC_WATCH_MAX];
static child *all[YC_WATCH_MAX * 2];   /* running and ending ones; none free: the next start waits */

static watch *get(int64_t id) { for (int i = 0; id && i < YC_WATCH_MAX; i++) if (W[i].id == id) return &W[i]; return NULL; }

static void group_end(child *c, bool force) {
    if (!c->started) return;
#ifdef _WIN32
    (void)force;
    if (c->job) TerminateJobObject(c->job, 1);
#else
    if (c->proc.pid > 0) kill(-c->proc.pid, force ? SIGKILL : SIGTERM);
#endif
}

static void on_closed(uv_handle_t *h) {
    child *c = h->data;
    if (--c->open) return;
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) if (all[i] == c) all[i] = NULL;
#ifdef _WIN32
    if (c->job) CloseHandle(c->job);
#endif
    free(c);
}

static void close_child(child *c) {
    if (c->closing) return;
    c->closing = true;
    uv_close((uv_handle_t *)&c->in, on_closed);
    uv_close((uv_handle_t *)&c->out, on_closed);
    uv_close((uv_handle_t *)&c->timer, on_closed);
    uv_close((uv_handle_t *)&c->proc, on_closed);
}

/* its last words as text: valid UTF-8 (a store and a message want no less), without the blanks at its end */
static const char *tail_of(watch *w) {
    static char out[TAIL + 1];
    size_t i = 0, n = strlen(w->tail), k = 0;
    if (n == TAIL) while (i < n && ((unsigned char)w->tail[i] & 0xC0) == 0x80) i++;   /* (cut in a character) */
    while (i < n) {
        unsigned char c = (unsigned char)w->tail[i];
        size_t l = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (l > 1 && (i + l > n || !yb_utf8_valid(w->tail + i, l))) { out[k++] = '?'; i++; continue; }
        while (l--) out[k++] = w->tail[i++];
    }
    while (k && (out[k - 1] == '\n' || out[k - 1] == '\r' || out[k - 1] == ' ')) k--;
    out[k] = 0;
    return out;
}

static void looked(watch *w, bool running, int64_t status) {
    if (!w->look_at) return;
    w->look_at = 0;
    yc_auto_watch_looked(w->id, running, (int)status, tail_of(w));
}

static void ended(watch *w, int64_t status) {   /* its command is over and all it said read */
    double now = yb_now();
    w->c = NULL;
    yc_wake_end(&w->lines, now, w->match);
    looked(w, false, status);
    if (w->once) { w->came = true; w->status = (int)status; return; }
    if (now - w->started >= YC_WATCH_SHORT) { w->shorts = 0; w->wait = 0; }
    else if (++w->shorts >= YC_WATCH_SHORTS) {
        const char *last = tail_of(w);
        w->gave_up = yb_printf("exit %lld%s%s", (long long)status, *last ? ": " : "", last);
        return;
    }
    w->wait = w->wait ? (w->wait * 2 > 60 ? 60 : w->wait * 2) : 1;
    w->again_at = now + w->wait;
}

static void maybe_done(child *c) {
    if (!c->exited || !c->out_done || c->closing) return;
    watch *w = c->w;
    c->w = NULL;
    int64_t status = c->status;
    group_end(c, true);   /* (its guard; what it left behind) */
    close_child(c);
    if (w) ended(w, status);
}

static void on_timer(uv_timer_t *t) {   /* told to end and has not; or it ended and something else holds its pipe */
    child *c = t->data;
    group_end(c, true);
    if (c->exited) { c->out_done = true; uv_read_stop((uv_stream_t *)&c->out); maybe_done(c); }
}

static void on_exit_cb(uv_process_t *p, int64_t status, int sig) {
    child *c = p->data;
    c->exited = true;
    c->status = sig ? -sig : status;
    if (!c->w) c->out_done = true;   /* (nobody reads it any more) */
    if (c->held && !c->out_done) { c->held = false; c->read = 0; }   /* (the rest of it: at most a pipe's worth) */
    group_end(c, false);
    if (!c->out_done) uv_timer_start(&c->timer, on_timer, GRACE_MS, 0);
    maybe_done(c);
}

static void alloc_cb(uv_handle_t *h, size_t want, uv_buf_t *b) {   /* (the loop's: one read at a time) */
    static char buf[64u << 10];
    (void)h; (void)want;
    *b = uv_buf_init(buf, sizeof buf);
}

static void keep_tail(watch *w, const char *s, size_t n) {
    size_t have = strlen(w->tail), take = n > TAIL ? TAIL : n, keep = have + take > TAIL ? TAIL - take : have;
    memmove(w->tail, w->tail + have - keep, keep);
    for (size_t i = 0; i < take; i++) { char ch = s[n - take + i]; w->tail[keep + i] = ch ? ch : '?'; }
    w->tail[keep + take] = 0;
}

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    child *c = s->data;
    if (n < 0) { uv_read_stop(s); c->out_done = true; maybe_done(c); return; }
    if (!c->w || n == 0) return;
    yc_wake_feed(&c->w->lines, yb_now(), b->base, (size_t)n, c->w->match);
    keep_tail(c->w, b->base, (size_t)n);
    c->read += (size_t)n;
    if (c->read >= READ_SECOND && !c->exited) { c->held = true; uv_read_stop(s); }
}

static void let_go(watch *w) {   /* its command told to end; nobody hears what it still says */
    child *c = w->c;
    if (!c) return;
    w->c = NULL;
    c->w = NULL;
    uv_read_stop((uv_stream_t *)&c->out);
    if (c->exited) { c->out_done = true; maybe_done(c); return; }
    group_end(c, false);
    uv_timer_start(&c->timer, on_timer, GRACE_MS, 0);
}

static void forget(watch *w) {
    let_go(w);
    yc_wake_free(&w->lines);
    free(w->cmd); free(w->match); free(w->gave_up);
    memset(w, 0, sizeof *w);
}

static void begin(watch *w) {
    size_t at = 0;
    while (at < sizeof all / sizeof all[0] && all[at]) at++;
    if (at == sizeof all / sizeof all[0]) { w->again_at = yb_now() + 1; return; }
    child *c = calloc(1, sizeof *c);
    if (!c) abort();
    all[at] = c;
    c->w = w;
    w->c = c;
    w->started = yb_now();
    w->tail[0] = 0;
    w->lines.npart = 0;
    uv_pipe_init(&CORE.loop, &c->in, 0);
    uv_pipe_init(&CORE.loop, &c->out, 0);
    uv_timer_init(&CORE.loop, &c->timer);
    c->in.data = c->out.data = c->timer.data = c->proc.data = c;
    c->open = 4;
    char *dir = yc_bot_folder(w->bot);
#ifdef _WIN32
    char *sh = yb_env_which("sh"), *line = yb_printf("exec 2>&1\n%s", w->cmd);
    char *argv[] = { sh ? sh : "sh", "-c", line, NULL };
#else
    const char *own = yb_env_get("SHELL");
    static char GUARD[] = "exec 3<&0; (cat <&3; kill -KILL -$$) >/dev/null 2>&1 & exec 3<&-; exec \"$1\" -c \"$2\" </dev/null 2>&1";
    char *sh = NULL, *line = NULL, *argv[] = { "/bin/sh", "-c", GUARD, "sh", (char *)(own && *own ? own : "/bin/sh"), w->cmd, NULL };
#endif
    uv_stdio_container_t io[3] = {
        { .flags = UV_CREATE_PIPE | UV_READABLE_PIPE, .data.stream = (uv_stream_t *)&c->in },
        { .flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE, .data.stream = (uv_stream_t *)&c->out },
        { .flags = UV_IGNORE } };
    uv_process_options_t o = { .exit_cb = on_exit_cb, .file = argv[0], .args = argv, .cwd = dir, .env = yb_env_list(), .stdio = io, .stdio_count = 3,
                               .flags = UV_PROCESS_DETACHED | UV_PROCESS_WINDOWS_HIDE };
#ifdef _WIN32
    c->job = yb_kill_job();
    uv_win_spawn_job(c->job);
#endif
    int rc = uv_spawn(&CORE.loop, &c->proc, &o);
#ifdef _WIN32
    uv_win_spawn_job(NULL);
#endif
    free(dir); free(sh); free(line);
    if (rc != 0) {
        yb_snprintf(w->tail, sizeof w->tail, "%s: %s", argv[0], uv_strerror(rc));
        c->w = NULL;
        close_child(c);
        ended(w, -1);
        return;
    }
    c->started = true;
    uv_read_start((uv_stream_t *)&c->out, alloc_cb, on_read);
}

static bool same(const char *a, const char *b) { return !strcmp(a ? a : "", b ? b : ""); }

void yc_watch_begin(void) { for (int i = 0; i < YC_WATCH_MAX; i++) W[i].wanted = false; }

void yc_watch_want(int64_t id, int64_t bot, const char *cmd, const char *match, bool once) {
    watch *w = get(id);
    if (w && (!same(w->cmd, cmd) || !same(w->match, match) || w->once != once)) { double look = w->look_at; forget(w); w->look_at = look; }
    if (!w || !w->id) {
        for (int i = 0; !w && i < YC_WATCH_MAX; i++) if (!W[i].id) w = &W[i];
        if (!w) return;   /* (YC_WATCH_MAX: yc_auto_put refused more; one from an older record waits for a place) */
        w->id = id;
        w->bot = bot;
        w->cmd = yb_strdup(cmd);
        w->match = yb_strdup(match);
        w->once = once;
    }
    w->wanted = true;
    if (!w->c && !w->gave_up && !w->came && yb_now() >= w->again_at) begin(w);
}

void yc_watch_end(void) {
    double now = yb_now();
    for (int i = 0; i < YC_WATCH_MAX; i++) {
        watch *w = &W[i];
        if (!w->id) continue;
        if (!w->wanted) { forget(w); continue; }
        if (w->look_at && now >= w->look_at) looked(w, w->c != NULL, 0);
        child *c = w->c;
        if (!c) continue;
        c->read = 0;
        if (c->held && !c->out_done) { c->held = false; uv_read_start((uv_stream_t *)&c->out, alloc_cb, on_read); }
    }
}

char *yc_watch_take(int64_t id, bool now_) {
    watch *w = get(id);
    double now = yb_now();
    if (!w) return now_ ? yb_strdup("") : NULL;
    return now_ || yc_wake_due(&w->lines, now) ? yc_wake_take(&w->lines, now) : NULL;
}

bool yc_watch_came(int64_t id, int *status, char **said) {
    watch *w = get(id);
    if (!w || !w->came) return false;
    *status = w->status;
    *said = yc_wake_take_last(&w->lines, yb_now());
    if (!**said && w->match && *w->tail) { free(*said); *said = yb_strdup(tail_of(w)); }
    return true;
}

bool yc_watch_gave_up(int64_t id, char **why) {
    watch *w = get(id);
    if (!w || !w->gave_up) return false;
    *why = yb_strdup(w->gave_up);
    return true;
}

bool yc_watch_look(int64_t id) {
    watch *w = get(id);
    if (!w || !w->c) return false;
    w->look_at = yb_now() + YC_WATCH_FIRST;
    return true;
}

int yc_watch_running(void) {
    int n = 0;
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) n += all[i] && all[i]->started && !all[i]->exited;
    return n;
}

void yc_watch_stop_all(void) {
    for (int i = 0; i < YC_WATCH_MAX; i++) if (W[i].id) forget(&W[i]);
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) if (all[i] && !all[i]->exited) group_end(all[i], true);
}
