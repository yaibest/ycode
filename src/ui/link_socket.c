/* The link to a core of its own process (proto/link.h; research/ycode-core拆分设计.html 5, 9, 11): a transport thread
 * with a libuv loop of its own holds the connection to `ycode --core` over the data folder's endpoint (os/daemon.h).
 * Commands from the UI thread go into a queue the transport writes out as frames (proto/wire.c); frames read become
 * events in the queue the UI drains each frame, as in process. Starting: connect; nothing there, start the core and
 * return at once: it comes up while the window is made (tried each 20 ms), the commands meanwhile held and sent after
 * the hello. A core that cannot be started at all: start() says so and link.c runs the core in process instead; so does
 * one that has not answered CONNECT_WAIT after the start (settle). In process only with the data folder's lock taken here
 * (run/core.lock, a core's: folder_ours), so that there is one core on it: the one started, when it comes up after
 * all, finds the lock held and ends. When another has the lock, a core is there and only slow: it is waited for.
 *
 * The UI's CMD_HELLO is kept (with the core's token, read from run/core.token) and sent again first on each
 * reconnect; the UI hears of the link going down and coming back as EV_LINK (made here, never on the wire), after
 * which it subscribes again and reattaches its terminals (model.c). While down, commands are dropped and counted:
 * the resource registry sends its subscriptions again itself, and what changes things is not replayed (t3code's
 * rule): the UI says it was not done. */
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include "proto/wire.h"
#include "os/daemon.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define CONNECT_WAIT 2.0            /* seconds from start() a core this window started has to answer (sock_settle); YCODE_CORE_WAIT in tests */
#define FIRST_BACKOFF_MAX 0.25      /* the longest wait between the tries before the first connection, seconds: the window is empty until then */
#define FIRST_STUCK_BACKOFF 2.0     /* the same once that has taken LINK_STUCK_AFTER (the banner says it) */
#define SEND_QUEUE_MAX (32u << 20)  /* bytes written and not yet taken by the core: past it the link is closed */
#define BACKOFF_MAX 10.0            /* the longest wait between reconnects, seconds */
#define SPAWN_FAST 3.0              /* seconds after starting a core: connecting is tried each 20 ms */
#define PING_EVERY 5000             /* ms: a CMD_PING each (with how long events have waited for the window: core/clients.c
                                     * tells the tray when it does not take them); YCODE_LINK_PING_MS in tests */
#define LINK_STUCK_AFTER 15.0       /* seconds with nothing from the core although asked: it does not answer */
#define SHUT_WAIT_MS 500            /* at the window's end: what is written (its goodbye, its state) has this long to go */

static struct {
    uv_thread_t thread;
    uv_loop_t loop;
    uv_async_t wake_tx, quit;
    uv_pipe_t pipe;
    uv_connect_t connect;
    uv_timer_t retry, ping, shut_late;
    uv_shutdown_t shut;
    double last_rx;            /* when a frame last came (uv_hrtime seconds) */
    bool pipe_open, quitting, ever_up, spawned;
    bool bye;                  /* EV_BYE came: the core ends for a complete quit, so does the window; no reconnect */
    double pending_since;      /* when the event queue last went from empty to not (transport thread) */
    yc_queue *in, *out;        /* events to the UI; commands to the core */
    yc_wake_fn wake;
    yc_wire_reader rd;
    char *data_dir, *endpoint, *exe;
    yc_msg *hello;             /* the UI's, with the token: first on each connection */
    int state;                 /* YC_LINK_* (written by the transport thread, read by the UI thread: an int) */
    double backoff;
    double spawned_at;         /* when a core was last started (now_s), 0 none */
    size_t queued;             /* bytes being written */
    uv_mutex_t lock;           /* guards started_ok / start_done, start()'s wait */
    uv_cond_t cond;
    bool start_done, started_ok;
    bool connected;            /* the first connection made (under lock): settle's wait */
    double began;              /* when start() was called (now_s): settle waits to began + CONNECT_WAIT */
    unsigned long dropped;
    yc_msg *held, *held_tail;  /* commands before the first connection: sent after the hello (at most HELD_MAX) */
    int nheld;
} S;

#define HELD_MAX 8192           /* commands held before the first connection; past it the oldest goes */

static double now_s(void) { return (double)uv_hrtime() / 1e9; }

static double connect_wait(void) { const char *e = getenv("YCODE_CORE_WAIT"); return e && atof(e) > 0 ? atof(e) : CONNECT_WAIT; }

/* the data folder's lock taken by this process, for a core in it (held until it ends); false: a core has it */
static bool folder_ours(void) {
    char *lock = yb_printf("%s/run/core.lock", S.data_dir);
    bool ours = yb_lock_take(lock);
    free(lock);
    if (!ours) fprintf(stderr, "ycode: a core has the data folder and does not answer yet (%s): waited for\n", S.endpoint);
    return ours;
}

static void push_event(yc_msg *m) {
    if (yc_queue_push(S.in, m)) {
        S.pending_since = now_s();
        if (S.wake) S.wake();
    }
}

static void link_event(int state, bool back) {
    S.state = state;
    yc_msg *m = yc_msg_new(EV_LINK);
    m->i1 = state;
    m->i2 = back;
    push_event(m);
}

static void start_result(bool ok) {
    uv_mutex_lock(&S.lock);
    if (!S.start_done) { S.start_done = true; S.started_ok = ok; uv_cond_signal(&S.cond); }
    uv_mutex_unlock(&S.lock);
}

/* ---- writing ---- */

typedef struct { uv_write_t w; char *data; size_t n; } wreq;

static void on_written(uv_write_t *w, int status) {
    wreq *r = (wreq *)w;
    S.queued -= r->n;
    free(r->data);
    free(r);
    (void)status;   /* a failed write: the read side sees the connection end */
}

static void close_pipe(void);

static void write_msg(yc_msg *m) {
    size_t n = 0;
    char *f = yc_wire_encode(m, &n);
    yc_msg_free(m);
    if (!f) return;   /* over YC_WIRE_MAX: not sendable (a 128 MB save) */
    wreq *r = calloc(1, sizeof *r);
    if (!r) abort();
    r->data = f;
    r->n = n;
    S.queued += n;
    uv_buf_t b = uv_buf_init(f, (unsigned)n);
    if (uv_write(&r->w, (uv_stream_t *)&S.pipe, &b, 1, on_written) != 0) { S.queued -= n; free(f); free(r); close_pipe(); return; }
    if (S.queued > SEND_QUEUE_MAX) close_pipe();   /* the core does not read: it is stuck (it is restarted by reconnecting) */
}

/* the token the core wrote when it started: the first frame must carry it (research 12) */
static char *read_token(void) { return yb_core_token(S.data_dir); }

static void flush_out(void) {
    yc_msg *list = yc_queue_take_all(S.out);
    for (yc_msg *m = list, *n; m; m = n) {
        n = m->next;
        m->next = NULL;
        if (m->kind == CMD_HELLO) {   /* kept, with the token, for each connection */
            if (S.hello) yc_msg_free(S.hello);
            S.hello = m;
            if (S.state == YC_LINK_UP) {
                yc_msg *h = yc_msg_clone(m);
                free(h->s1);
                h->s1 = read_token();
                free(h->s3);
                h->s3 = yb_strdup(yb_build_id());   /* a core of another build retires (core/core.c) */
                write_msg(h);
            }
            continue;
        }
        if (S.state != YC_LINK_UP && !S.ever_up) {   /* not connected yet: kept for the first connection */
            if (S.nheld == HELD_MAX) { yc_msg *old = S.held; S.held = old->next; if (!S.held) S.held_tail = NULL; yc_msg_free(old); S.nheld--; S.dropped++; }
            if (S.held_tail) S.held_tail->next = m; else S.held = m;
            S.held_tail = m;
            S.nheld++;
            continue;
        }
        if (S.state != YC_LINK_UP && S.state != YC_LINK_STUCK) { S.dropped++; yc_msg_free(m); continue; }   /* (STUCK: connected, answering late: still sent) */
        write_msg(m);
    }
}

static void on_wake_tx(uv_async_t *a) { (void)a; flush_out(); }

/* ---- reading ---- */

static void on_frame(void *u, yc_msg *m) {
    (void)u;
    S.last_rx = now_s();
    if (S.state == YC_LINK_STUCK) link_event(YC_LINK_UP, false);   /* it answers again */
    if (m->kind == EV_PONG) { yc_msg_free(m); return; }   /* only the link wanted it */
    if (m->kind == EV_BYE) S.bye = true;
    push_event(m);
}

/* each PING_EVERY: the core asked whether it answers (nothing for LINK_STUCK_AFTER: the UI says it does not), and told
 * how long what it sent has waited for the window to take it (the window stuck: the tray offers to restart it) */
static void on_ping(uv_timer_t *t) {
    (void)t;
    if (!S.ever_up) {   /* not reached yet, and it has the folder (settle): said after as long as for one that stopped answering */
        if (S.state == YC_LINK_CONNECTING && now_s() - S.began > LINK_STUCK_AFTER) link_event(YC_LINK_STUCK, false);
        return;
    }
    if (S.state != YC_LINK_UP && S.state != YC_LINK_STUCK) return;
    double quiet = now_s() - S.last_rx;
    if (quiet > LINK_STUCK_AFTER && S.state == YC_LINK_UP) link_event(YC_LINK_STUCK, false);
    yc_queue_stats q;
    yc_queue_get_stats(S.in, &q);
    yc_msg *p = yc_msg_new(CMD_PING);
    p->i1 = q.count ? (int)(now_s() - S.pending_since) : 0;
    write_msg(p);
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    static char buf[65536];
    *b = uv_buf_init(buf, sizeof buf);
}

static void connect_now(void);
static void on_retry(uv_timer_t *t) { (void)t; connect_now(); }

static void on_pipe_closed(uv_handle_t *h) {
    (void)h;
    S.pipe_open = false;
    yc_wire_reader_free(&S.rd);
    if (S.quitting || S.bye) return;   /* (a complete quit: the window goes, no core is started again) */
    if (S.state == YC_LINK_UP) link_event(YC_LINK_DOWN, false);
    bool late = !S.ever_up && S.state == YC_LINK_STUCK;   /* (stays so until the first connection) */
    double most = S.ever_up ? BACKOFF_MAX : late ? FIRST_STUCK_BACKOFF : FIRST_BACKOFF_MAX;
    if (!late) S.state = YC_LINK_CONNECTING;
    if (!late && S.spawned_at && now_s() - S.spawned_at < SPAWN_FAST) S.backoff = 0.02;   /* a core just started: tried often until it listens */
    else S.backoff = S.backoff <= 0 ? 0.05 : S.backoff * 2 > most ? most : S.backoff * 2;
    uv_timer_start(&S.retry, on_retry, (uint64_t)(S.backoff * 1000), 0);
}

static void close_pipe(void) {
    if (S.pipe_open && !uv_is_closing((uv_handle_t *)&S.pipe)) uv_close((uv_handle_t *)&S.pipe, on_pipe_closed);
}

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    (void)s;
    if (n < 0) { close_pipe(); return; }
    if (n > 0 && !yc_wire_read(&S.rd, b->base, (size_t)n, on_frame, NULL)) close_pipe();   /* not the core's frames */
}

/* ---- connecting ---- */

static void on_connected(uv_connect_t *c, int status) {
    (void)c;
    if (status < 0) {
        /* nobody there: start the core (another window may be starting it too: its lock decides), then retry. Still
         * nobody SPAWN_FAST after a start: that one is gone (it lost the lock to a core that was ending, a retiring
         * one, or it crashed): started again, at most once a retry */
        if ((!S.spawned || now_s() - S.spawned_at > SPAWN_FAST) && S.exe) {
            S.spawned = true;
            char *log = yb_printf("%s/core.log", S.data_dir), *err = NULL;
            if (!yb_spawn_core(S.exe, S.data_dir, log, &err)) { fprintf(stderr, "ycode: the core could not be started: %s\n", err ? err : "?"); start_result(false); }
            else { S.spawned_at = now_s(); start_result(true); }   /* it comes up while the window is made (research 9.1): not waited for */
            free(err);
            free(log);
        }
        close_pipe();
        return;
    }
    if (S.state == YC_LINK_STUCK) link_event(YC_LINK_UP, false);   /* (the first connection, late) */
    S.state = YC_LINK_UP;
    uv_mutex_lock(&S.lock);
    if (!S.connected) { S.connected = true; uv_cond_broadcast(&S.cond); }
    uv_mutex_unlock(&S.lock);
    S.last_rx = now_s();
    S.backoff = 0;
    S.spawned = false;   /* gone later: started again then */
    uv_read_start((uv_stream_t *)&S.pipe, on_alloc, on_read);
    if (S.hello) {   /* the hello first, every time */
        yc_msg *h = yc_msg_clone(S.hello);
        free(h->s1);
        h->s1 = read_token();
        free(h->s3);
        h->s3 = yb_strdup(yb_build_id());
        write_msg(h);
    }
    for (yc_msg *m = S.held, *n; m; m = n) { n = m->next; m->next = NULL; write_msg(m); }   /* what waited for this first connection */
    S.held = S.held_tail = NULL;
    S.nheld = 0;
    if (S.ever_up) link_event(YC_LINK_UP, true);   /* back: the UI subscribes again (model.c) */
    S.ever_up = true;
    start_result(true);
    flush_out();
}

static void connect_now(void) {
    if (S.quitting || S.pipe_open) return;
    uv_pipe_init(&S.loop, &S.pipe, 0);
    S.pipe_open = true;
    uv_pipe_connect(&S.connect, &S.pipe, S.endpoint, on_connected);
}

/* the last writes out before the connection closes (closing it at once would drop those still queued: the goodbye
 * among them, and the core would take the window for crashed); one the core does not take closes after SHUT_WAIT_MS */
static void on_shut_late(uv_timer_t *t) {
    if (S.pipe_open && !uv_is_closing((uv_handle_t *)&S.pipe)) uv_close((uv_handle_t *)&S.pipe, on_pipe_closed);
    uv_close((uv_handle_t *)t, NULL);
}

static void on_shut(uv_shutdown_t *r, int status) {
    (void)r; (void)status;
    if (S.pipe_open && !uv_is_closing((uv_handle_t *)&S.pipe)) uv_close((uv_handle_t *)&S.pipe, on_pipe_closed);
    if (!uv_is_closing((uv_handle_t *)&S.shut_late)) { uv_timer_stop(&S.shut_late); uv_close((uv_handle_t *)&S.shut_late, NULL); }
}

static void on_quit(uv_async_t *a) {
    (void)a;
    S.quitting = true;
    flush_out();   /* the last commands (the session's state, backups, the goodbye) */
    uv_timer_stop(&S.retry);
    uv_close((uv_handle_t *)&S.retry, NULL);
    uv_timer_stop(&S.ping);
    uv_close((uv_handle_t *)&S.ping, NULL);
    uv_close((uv_handle_t *)&S.wake_tx, NULL);
    uv_close((uv_handle_t *)&S.quit, NULL);
    bool connected = S.pipe_open && !uv_is_closing((uv_handle_t *)&S.pipe) && S.state != YC_LINK_CONNECTING && S.state != YC_LINK_DOWN;
    if (connected && uv_shutdown(&S.shut, (uv_stream_t *)&S.pipe, on_shut) == 0) {
        uv_timer_start(&S.shut_late, on_shut_late, SHUT_WAIT_MS, 0);
        return;
    }
    uv_close((uv_handle_t *)&S.shut_late, NULL);
    if (S.pipe_open && !uv_is_closing((uv_handle_t *)&S.pipe)) uv_close((uv_handle_t *)&S.pipe, on_pipe_closed);
}

static void transport_main(void *arg) {
    (void)arg;
    connect_now();
    uv_run(&S.loop, UV_RUN_DEFAULT);
    uv_loop_close(&S.loop);
}

static bool sock_start(yc_wake_fn wake) {
    S.wake = wake;
    S.began = now_s();
    S.in = yc_queue_new();
    S.out = yc_queue_new();
    S.data_dir = yb_data_dir();
    char *run = yb_printf("%s/run", S.data_dir);
    yb_fs_mkdirs(run, YB_FS_SHARED, NULL);
    free(run);
    S.endpoint = yb_core_endpoint(S.data_dir);
    S.exe = getenv("YCODE_CORE_EXE") ? yb_strdup(getenv("YCODE_CORE_EXE")) : yb_self_exe();
    S.state = YC_LINK_CONNECTING;
    uv_mutex_init(&S.lock);
    uv_cond_init(&S.cond);
    uv_loop_init(&S.loop);
    uv_async_init(&S.loop, &S.wake_tx, on_wake_tx);
    uv_async_init(&S.loop, &S.quit, on_quit);
    uv_timer_init(&S.loop, &S.retry);
    uv_timer_init(&S.loop, &S.ping);
    uv_timer_init(&S.loop, &S.shut_late);
    const char *pe = getenv("YCODE_LINK_PING_MS");
    uint64_t every = pe && atoi(pe) > 0 ? (uint64_t)atoi(pe) : PING_EVERY;
    uv_timer_start(&S.ping, on_ping, every, every);
    uv_thread_create(&S.thread, transport_main, NULL);
    /* up to CONNECT_WAIT for the first connection (a core started now takes some tens of ms) */
    uv_mutex_lock(&S.lock);
    uint64_t deadline = uv_hrtime() + (uint64_t)(connect_wait() * 1e9);
    while (!S.start_done) {
        uint64_t now = uv_hrtime();
        if (now >= deadline || uv_cond_timedwait(&S.cond, &S.lock, deadline - now) != 0) break;
    }
    bool ok = S.start_done && S.started_ok;
    S.start_done = true;   /* a late connection is not waited for any more */
    uv_mutex_unlock(&S.lock);
    if (!ok && !folder_ours()) return true;   /* (a core is there: tried on) */
    if (!ok) {   /* not reached: the thread stops, link.c uses the core in process */
        uv_async_send(&S.quit);
        uv_thread_join(&S.thread);
        yc_msg *rest = yc_queue_take_all(S.out);
        for (yc_msg *m = rest, *n; m; m = n) { n = m->next; yc_msg_free(m); }
        fprintf(stderr, "ycode: no core process (%s): the core runs in this one\n", S.endpoint);
    }
    return ok;
}

/* the window made (main.c): a core this window started has had that long to come up; still not connected at
 * CONNECT_WAIT from the start, it is given up on (one that hangs as it starts: research 2.1), and the commands sent
 * so far -- the hello first -- go to the core in process instead. But when a core has the data folder by then (slow on a
 * busy machine): true, not connected yet, and the link goes on trying */
static bool sock_settle(yc_msg **held) {
    uv_mutex_lock(&S.lock);
    uint64_t deadline = (uint64_t)((S.began + connect_wait()) * 1e9);
    while (!S.connected) {
        uint64_t now = uv_hrtime();
        if (now >= deadline || uv_cond_timedwait(&S.cond, &S.lock, deadline - now) != 0) break;
    }
    bool ok = S.connected;
    uv_mutex_unlock(&S.lock);
    if (ok || !folder_ours()) return true;   /* (the lock taken: no core is on the folder, and none can be from here on) */
    uv_async_send(&S.quit);
    uv_thread_join(&S.thread);
    yc_msg *list = NULL, **tail = &list;
    if (S.hello) { *tail = S.hello; tail = &S.hello->next; S.hello = NULL; }
    if (S.held) { *tail = S.held; tail = &S.held_tail->next; S.held = S.held_tail = NULL; S.nheld = 0; }
    *tail = yc_queue_take_all(S.out);   /* sent after the transport's last look */
    *held = list;
    fprintf(stderr, "ycode: the core process did not answer (%s): the core runs in this one\n", S.endpoint);
    return false;
}

static void sock_stop(void) {   /* the window goes; the core stays while it has work (research 8) */
    uv_async_send(&S.quit);
    uv_thread_join(&S.thread);
}

static void sock_send(yc_msg *m) {
    yc_queue_push(S.out, m);
    uv_async_send(&S.wake_tx);
}

static yc_msg *sock_take(void) { return yc_queue_take_all(S.in); }

static void sock_stats(yc_queue_stats *events, yc_queue_stats *commands) {
    if (events) yc_queue_get_stats(S.in, events);
    if (commands) yc_queue_get_stats(S.out, commands);
}

static int sock_state(void) { return S.state; }

/* "End it" on the banner: the core that does not answer is killed by its pid; the connection closes and the link
 * starts another (the lock is the dead one's no more) */
static void sock_end_core(void) {
    int64_t pid = yb_core_pid(S.data_dir);
    if (pid > 0 && pid != yb_self_pid() && yb_pid_runs_self(pid)) yb_pid_kill(pid);   /* (core.pid may outlive its core: the id another's now) */
}

const yc_link_impl YC_LINK_SOCKET = { sock_start, sock_settle, sock_stop, sock_send, sock_take, sock_stats, sock_state, sock_end_core };
