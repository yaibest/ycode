/* The clients of this core and where each event goes (research/ycode-core拆分设计.html 4, 5, 12). In process there is
 * one client, id 1, the window's UI: its events go into the queue it drains (proto/link.h). A core of its own process
 * (`ycode --core`, yc_clients_listen) has a connection per client on the data folder's endpoint: the first frame must
 * be CMD_HELLO with the core's token (run/core.token), else the connection is closed; then it is a client (an id, a
 * bit) until it closes. yc_emit hands every event here: its recipients are its `to`, else its kind's audience
 * (proto/route.h), less the clients not connected; an event for nobody is dropped; one for several is encoded once. */
#include "core/core_internal.h"
#include "core/sched.h"
#include "proto/route.h"
#include "proto/wire.h"
#include "core/res.h"
#include "os/daemon.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

extern yc_queue *yc_core_out;
extern void (*yc_core_wake)(void);

static uint32_t connected = 1u;   /* in process: the window's UI, from the start (it may be told of a failure before its hello) */
static bool listening;            /* a core of its own process: clients are connections */
static struct { size_t routed, dropped, to_one; } st;
static uint32_t only;   /* while a client is greeted: everything goes to it alone (yc_route_only) */

void yc_route_only(uint32_t mask) { only = mask; }

static char *names[YC_CLIENTS + 1];   /* each client's name (its hello's s2): its window's state is kept under it */

uint32_t yc_clients_connected(void) { return connected; }

void yc_client_named(uint32_t id, const char *name) {
    if (id < 1 || id > YC_CLIENTS) return;
    free(names[id]);
    names[id] = name && *name ? yc_strdup(name) : NULL;
}

/* the ui_state key of a client's window: "window" for the local one (as before clients had names) */
char *yc_window_key(uint32_t id) {
    const char *n = id >= 1 && id <= YC_CLIENTS ? names[id] : NULL;
    return n && strcmp(n, "local") ? yc_printf("window:%s", n) : yc_strdup("window");
}

/* events made on a pool thread (a git job's end, a search's batches): a core process writes to its connections on the
 * loop only (libuv), so they wait in this queue (locked: the one shared structure here) for the loop to send them */
static yc_queue *off_loop;
static uv_async_t off_loop_async;

static void on_off_loop(uv_async_t *a) {
    (void)a;
    for (yc_msg *m = yc_queue_take_all(off_loop), *n; m; m = n) {
        n = m->next;
        m->next = NULL;
        yc_route(m);
    }
}

/* ---- connections ---- */

#define CLIENT_SEND_MAX (32u << 20)   /* bytes written to a client and not yet taken, before the one being sent: past it the
                                       * client is stuck, closed (B8: one large frame, a picture, is not counted against it) */

typedef struct conn {
    uv_pipe_t pipe;
    yc_wire_reader rd;
    uint32_t id;           /* 0 until its hello */
    size_t queued;
    bool closing;
    struct conn *next;
} conn;

static conn *conns;
static conn *by_id[YC_CLIENTS + 1];
static uv_pipe_t server;
static char token[65];
static void (*on_gone)(void);   /* a client went (core/core.c: the last one gone, the core may end) */
static double alone_since;      /* when the last client went (yc_now), 0 while one is there or none ever went */
static double alone_for;        /* how long it was without one before the latest client came */

double yc_clients_alone_for(void) { return alone_for; }

typedef struct { int refs; size_t n; char data[]; } shared_frame;
typedef struct { uv_write_t w; shared_frame *f; conn *c; } wreq;

static void on_closed(uv_handle_t *h) {
    conn *c = h->data;
    yc_wire_reader_free(&c->rd);
    free(c);
}

static void close_conn(conn *c) {
    if (c->closing) return;
    c->closing = true;
    for (conn **pp = &conns; *pp; pp = &(*pp)->next) if (*pp == c) { *pp = c->next; break; }
    if (c->id) fprintf(stderr, "ycode core: client %u gone\n", c->id);
    if (c->id) {   /* a client gone: what it held goes with it */
        connected &= ~yc_client_bit(c->id);
        by_id[c->id] = NULL;
        yc_res_client_gone((int)c->id);
        yc_term_client_gone((int)c->id);
        yc_client_named(c->id, NULL);
    }
    uv_close((uv_handle_t *)&c->pipe, on_closed);
    if (c->id && !yc_clients_count()) alone_since = yc_now();
    if (c->id && on_gone) on_gone();
}

static void on_written(uv_write_t *w, int status) {
    wreq *r = (wreq *)w;
    r->c->queued -= r->f->n;
    if (--r->f->refs == 0) free(r->f);
    if (status < 0 && !r->c->closing) close_conn(r->c);
    free(r);
}

static void deliver(yc_msg *m, uint32_t to) {
    size_t n = 0;
    char *bytes = yc_wire_encode(m, &n);
    yc_msg_free(m);
    if (!bytes) return;
    shared_frame *f = malloc(sizeof *f + n);
    if (!f) abort();
    f->refs = 1;   /* held here until every write is queued */
    f->n = n;
    memcpy(f->data, bytes, n);
    free(bytes);
    for (uint32_t id = 1; id <= YC_CLIENTS; id++) {
        conn *c = by_id[id];
        if (!c || c->closing || !(to & yc_client_bit(id))) continue;
        wreq *r = calloc(1, sizeof *r);
        if (!r) abort();
        r->f = f;
        r->c = c;
        f->refs++;
        size_t before = c->queued;
        c->queued += n;
        uv_buf_t b = uv_buf_init(f->data, (unsigned)n);
        if (uv_write(&r->w, (uv_stream_t *)&c->pipe, &b, 1, on_written) != 0) { c->queued -= n; f->refs--; free(r); close_conn(c); continue; }
        if (before > CLIENT_SEND_MAX) { fprintf(stderr, "ycode core: client %u does not read: closed\n", id); close_conn(c); }
    }
    if (--f->refs == 0) free(f);
}

/* a frame from a client: its hello (with the token) makes it one, then its commands are the core's as in process */
static void on_frame(void *u, yc_msg *m) {
    conn *c = u;
    if (c->closing) { yc_msg_free(m); return; }
    if (!c->id) {
        bool ok = m->kind == CMD_HELLO && m->s1 && strlen(m->s1) == strlen(token);
        unsigned diff = 0;   /* compared whole, not stopping at the first difference */
        for (size_t i = 0; ok && token[i]; i++) diff |= (unsigned)(m->s1[i] ^ token[i]);
        uint32_t id = 0;
        /* the free id after the last one given, round the ring: a task or a reply still going to a client that went (its
         * id kept in the task, in a queued message's `to`) does not reach the next one to connect, which took another */
        static uint32_t last_id;
        for (uint32_t i = 1; ok && !diff && i <= YC_CLIENTS && !id; i++) {
            uint32_t k = (last_id + i - 1) % YC_CLIENTS + 1;
            if (!by_id[k]) id = k;
        }
        if (id) last_id = id;
        if (!ok || diff || !id) { yc_msg_free(m); close_conn(c); return; }   /* not ours (or one too many) */
        /* a window of another build (an update): this core ends once it has nothing to do, and the windows come back to a
         * new one (research/ycode-core拆分设计.html 10) -- if it is this core that is out of date (its executable on disk
         * changed since it started): a window still running the old build must not make the new core go. One that speaks
         * another protocol cannot be served meanwhile */
        bool other_build = (m->s3 && strcmp(m->s3, yc_build_id())) || m->i1 != YC_PROTO_VERSION;
        char *disk = other_build ? yc_build_id_now() : NULL;
        if (disk && strcmp(disk, yc_build_id())) yc_core_retire();   /* only when it is the one out of date: its file was replaced */
        free(disk);
        if (m->i1 != YC_PROTO_VERSION) { fprintf(stderr, "ycode core: a client of protocol %d (this core's is %d): closed\n", m->i1, YC_PROTO_VERSION); yc_msg_free(m); close_conn(c); return; }
        alone_for = alone_since ? yc_now() - alone_since : 0;   /* it worked with no window meanwhile */
        alone_since = 0;
        c->id = id;
        by_id[id] = c;
        fprintf(stderr, "ycode core: client %u (%s) connected\n", id, m->s2 ? m->s2 : "?");
        connected |= yc_client_bit(id);
        free(m->s1);   /* the token goes no further */
        m->s1 = NULL;
    }
    m->from = c->id;
    yc_core_accept(m);
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) { (void)h; (void)want; static char buf[65536]; *b = uv_buf_init(buf, sizeof buf); }

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    conn *c = s->data;
    if (n < 0) { close_conn(c); return; }
    if (n > 0 && !yc_wire_read(&c->rd, b->base, (size_t)n, on_frame, c)) close_conn(c);   /* not frames: closed */
}

static void on_connection(uv_stream_t *srv, int status) {
    if (status < 0) return;
    conn *c = calloc(1, sizeof *c);
    if (!c) abort();
    uv_pipe_init(srv->loop, &c->pipe, 0);
    c->pipe.data = c;
    if (uv_accept(srv, (uv_stream_t *)&c->pipe) != 0) { uv_close((uv_handle_t *)&c->pipe, on_closed); return; }
    c->next = conns;
    conns = c;
    uv_read_start((uv_stream_t *)&c->pipe, on_alloc, on_read);
}

/* The core as a process of its own: clients on the endpoint, the token they must say. The lock (os/daemon.h) is held,
 * so no other core uses the endpoint: an old socket file is a dead core's and is replaced. */
bool yc_clients_listen(uv_loop_t *loop, const char *endpoint, const char *tok, void (*gone)(void)) {
    snprintf(token, sizeof token, "%s", tok);
    on_gone = gone;
#ifndef _WIN32
    remove(endpoint);
#endif
    if (uv_pipe_init(loop, &server, 0) != 0) return false;
    if (uv_pipe_bind(&server, endpoint) != 0 || uv_listen((uv_stream_t *)&server, 16, on_connection) != 0) {
        uv_close((uv_handle_t *)&server, NULL);
        return false;
    }
#ifndef _WIN32
    chmod(endpoint, 0600);
#endif
    off_loop = yc_queue_new();
    uv_async_init(loop, &off_loop_async, on_off_loop);
    listening = true;
    connected = 0;   /* no client until one says hello */
    return true;
}

int yc_clients_count(void) {
    int n = 0;
    for (uint32_t id = 1; id <= YC_CLIENTS; id++) n += by_id[id] != NULL;
    return n;
}

void yc_clients_stop(void) {
    while (conns) close_conn(conns);
    if (listening && !uv_is_closing((uv_handle_t *)&server)) uv_close((uv_handle_t *)&server, NULL);
    if (listening && !uv_is_closing((uv_handle_t *)&off_loop_async)) { on_off_loop(NULL); uv_close((uv_handle_t *)&off_loop_async, NULL); }
}

uint32_t yc_route_to(const yc_msg *m) {
    if (m->to) return m->to & connected;
    if (only) return only & connected;
    switch (yc_audience(m->kind)) {
    case YC_AUD_REQUESTER: case YC_AUD_ONE: {
        uint32_t bit = yc_client_bit(yc_requester_now());
        return bit && (bit & connected) ? bit : connected;   /* no one asked (a timer's): everyone */
    }
    case YC_AUD_NONE:
#ifndef NDEBUG
        fprintf(stderr, "ycode: event kind %d has no audience (proto/route.c)\n", m->kind);
#endif
        return connected;
    case YC_AUD_SUBSCRIBERS: case YC_AUD_WATCHERS: case YC_AUD_ATTACHED: {
        /* their makers set `to` for the ones watching; unset, it answers the client that asked (a subscription's
         * first answer, from the command or the task it queued), else everyone */
        uint32_t bit = yc_client_bit(yc_requester_now());
        return bit && (bit & connected) ? bit : connected;
    }
    default:
        return connected;
    }
}

void yc_route(yc_msg *m) {
    if (listening && !yc_on_loop_thread()) {   /* its recipients decided here (the task's client), sent from the loop */
        if (!m->to) {
            int aud = yc_audience(m->kind);
            uint32_t bit = yc_client_bit(yc_requester_now());
            if (aud != YC_AUD_ALL && bit) m->to = bit;
        }
        if (yc_queue_push(off_loop, m)) uv_async_send(&off_loop_async);
        return;
    }
    uint32_t to = yc_route_to(m);
    if (!to) { st.dropped++; yc_msg_free(m); return; }
    st.routed++;
    if (to != connected) st.to_one++;
    if (listening) { deliver(m, to); return; }
    if (yc_wire_on()) m = yc_wire_roundtrip(m);   /* YCODE_WIRE: every message as bytes and back */
    /* wake the UI only when the queue was empty: it takes everything there at once, so one wake per
     * batch (a streaming agent or a busy terminal sent one per message before) */
    if (yc_queue_push(yc_core_out, m) && yc_core_wake) yc_core_wake();
}

/* B7: what waits to go to the clients (bytes): the in-process queue, else the most any connection has waiting */
size_t yc_clients_backlog(void) {
    size_t most = 0;
    if (yc_core_out) { yc_queue_stats q; yc_queue_get_stats(yc_core_out, &q); most = q.bytes; }
    for (conn *c = conns; c; c = c->next) if (c->queued > most) most = c->queued;
    return most;
}
