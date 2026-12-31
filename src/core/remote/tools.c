/* The files and the ports of this computer for the clients that come from another one (docs/remote.md "文件和端口"): CMD_TOOLS'
 * channels, joined to one helper process (`<this program> --tools-host`, src/desk/tools.c), which does what they ask with
 * the person's own rights: reads and writes the files, connects to the ports. The core reads none of it: it carries the
 * channels' bytes and holds each side to what the other has taken.
 *
 *   client  --CMD_TOOLS-->  core  --libyremote's proto/upipe.h, standard input-->   helper
 *           <--EV_TOOLS---        <--standard output--------------------------
 *
 * Whoever has a terminal here (YC_SCOPE_FULL) may; a device that may only look is refused (clients.c, before this).
 * Toward the client a channel's bytes go within its window (proto/toolflow.h); what waits is at most TOOLS_HIGH and what
 * the helper had written when it was told to pause, past TOOLS_QUEUE_MAX the channel is closed. Toward the helper no more
 * than the client's window is on its way: "taken" is said once the pipe took it, and while the helper's disk is behind
 * (its PAUSE) it is not said.
 *
 * The helper is started by the first channel asked for, one for every client, and ends by itself a minute after the last
 * went. One that ends while it is used: its channels are closed (a client's engine asks again and goes on where it was);
 * TOOLS_RESTARTS starts within TOOLS_WINDOW seconds, then refused until they are older. Loop thread only. */
#include "core/core_internal.h"
#include "os/daemon.h"
#include "proto/route.h"
#include "proto/toolflow.h"
#include "yremote/proto/caps.h"
#include "yremote/proto/upipe.h"
#include "yremote/session/node.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TOOLS_HIGH (256u << 10)        /* more than this waits for the client: the helper told to pause */
#define TOOLS_LOW (64u << 10)
#define TOOLS_QUEUE_MAX (4u << 20)
#define TOOLS_RESTARTS 3
#define TOOLS_WINDOW 60.0
typedef char tools_chunk_fits[YC_TOOLS_CHUNK >= YR_UP_DATA_MAX ? 1 : -1];   /* (a channel message in one BYTES) */

typedef struct chunk { struct chunk *next; size_t n; char data[]; } chunk;
typedef struct {
    bool open;
    uint32_t seq;                      /* its opening's number */
    /* toward the client */
    yc_tflow f;
    chunk *head, *tail;
    size_t queued;
    bool told;                         /* the helper told to pause */
    /* from the client */
    uint64_t got, passed, said;        /* came, taken by the pipe, told the client */
    bool behind;                       /* the helper's disk is (its PAUSE) */
} way;
typedef struct { bool used; uint16_t conn; way w[YC_TOOLCHS]; } peer;

typedef struct {                       /* one run of it; freed when its three handles are closed */
    uv_process_t proc;
    uv_pipe_t in, out;
    yr_up_reader rd;
    int open;
    bool ended, hello;
} helper;

static struct {
    helper *h;                         /* NULL: none runs */
    peer p[YC_CLIENTS + 1];
    uint16_t next;
    double starts[TOOLS_RESTARTS];
    int nstarts;
    yc_tools_stats st;
} T;

static const uint8_t TAG[YC_TOOLCHS] = { YR_TAG_FILES, YR_TAG_FS, YR_TAG_FWD };

static char *copied(const void *b, size_t n) { char *p = yb_malloc(n); memcpy(p, b, n); return p; }

/* ---- to the client ---- */

static void say(uint32_t client, int op, int ch, uint32_t seq, uint64_t ver, int i3, const void *b, size_t n) {
    yc_msg *m = yc_msg_new(EV_TOOLS);
    m->i1 = op;
    m->i2 = ch;
    m->i3 = i3;
    m->seq = seq;
    m->ver = ver;
    if (n) { m->blob = copied(b, n); m->nblob = n; }
    m->to = yc_client_bit(client);
    yc_emit(m);
}

static void way_free(way *w) {
    for (chunk *c = w->head, *n; c; c = n) { n = c->next; free(c); }
    memset(w, 0, sizeof *w);
}

/* ---- to the helper ---- */

typedef struct { uv_write_t w; uint8_t head[YR_UP_HEAD]; char *data; size_t n; uint32_t client, seq; int ch; } hwrite;

static void taken(uint32_t client, int ch) {   /* what the pipe took told the client, a good part at a time */
    way *w = &T.p[client].w[ch];
    if (!w->open || w->behind || w->passed - w->said < YC_TFLOW_SAY) return;
    w->said = w->passed;
    say(client, YC_TOOLS_TAKEN, ch, w->seq, w->said, 0, NULL, 0);
}

static void on_wrote(uv_write_t *u, int status) {
    hwrite *q = (hwrite *)u;
    if (status == 0 && q->client && q->n) {
        way *w = &T.p[q->client].w[q->ch];
        if (w->open && w->seq == q->seq) { w->passed += q->n; taken(q->client, q->ch); }
    }
    free(q->data);
    free(q);
}

/* data: taken over when own, else copied */
static void say_to(uint8_t op, uint8_t cls, uint16_t conn, char *data, size_t n, bool own, uint32_t client, int ch, uint32_t seq) {
    if (!T.h) { if (own) free(data); return; }
    hwrite *q = yb_calloc(1, sizeof *q);
    yr_up_head(q->head, op, cls, conn, n);
    q->data = own ? data : n ? copied(data, n) : NULL;
    q->n = n;
    q->client = client; q->ch = ch; q->seq = seq;
    uv_buf_t b[2] = { uv_buf_init((char *)q->head, sizeof q->head), uv_buf_init(q->data, (unsigned)n) };
    if (uv_write(&q->w, (uv_stream_t *)&T.h->in, b, n ? 2 : 1, on_wrote) != 0) { free(q->data); free(q); }   /* (it is ending: gone() follows) */
}
static void tell_u8(uint8_t op, int ch, uint16_t conn, uint8_t v) { say_to(op, TAG[ch], conn, (char *)&v, 1, false, 0, 0, 0); }

/* ---- a channel ---- */

static void way_close(uint32_t client, int ch, bool tell_client, bool tell_helper) {
    peer *p = &T.p[client];
    way *w = &p->w[ch];
    if (!w->open) return;
    uint32_t seq = w->seq;
    way_free(w);
    if (tell_helper) say_to(YR_UP_CLOSED, TAG[ch], p->conn, NULL, 0, false, 0, 0, 0);
    if (tell_client) { T.st.closed++; say(client, YC_TOOLS_CLOSE, ch, seq, 0, 0, NULL, 0); }
}

static void pump(uint32_t client, int ch) {
    peer *p = &T.p[client];
    way *w = &p->w[ch];
    while (w->head && yc_tflow_room(&w->f, w->head->n)) {
        chunk *c = w->head;
        w->head = c->next;
        if (!w->head) w->tail = NULL;
        w->queued -= c->n;
        yc_tflow_sent(&w->f, c->n);
        say(client, YC_TOOLS_BYTES, ch, w->seq, 0, 0, c->data, c->n);
        free(c);
    }
    if (w->told && w->queued < TOOLS_LOW) { w->told = false; tell_u8(YR_UP_PAUSE, ch, p->conn, 0); }
}

static void from_helper(uint32_t client, int ch, const uint8_t *data, size_t n) {
    peer *p = &T.p[client];
    way *w = &p->w[ch];
    if (!w->open || !n) return;
    T.st.out += n;
    if (!w->head && yc_tflow_room(&w->f, n)) {
        yc_tflow_sent(&w->f, n);
        say(client, YC_TOOLS_BYTES, ch, w->seq, 0, 0, data, n);
        return;
    }
    if (w->queued + n > TOOLS_QUEUE_MAX) {
        fprintf(stderr, "ycode core: client %u: a tools channel (%d) holds too much: closed\n", client, ch);
        way_close(client, ch, true, true);
        return;
    }
    chunk *c = yb_malloc(sizeof *c + n);
    c->next = NULL;
    c->n = n;
    memcpy(c->data, data, n);
    if (w->tail) w->tail->next = c; else w->head = c;
    w->tail = c;
    w->queued += n;
    if (w->queued > T.st.queue_peak) T.st.queue_peak = w->queued;
    if (!w->told && w->queued > TOOLS_HIGH) { w->told = true; T.st.paused++; tell_u8(YR_UP_PAUSE, ch, p->conn, 1); }
}

/* ---- the helper ---- */

static void h_closed(uv_handle_t *u) {
    helper *h = u->data;
    if (--h->open) return;
    yr_up_reader_free(&h->rd);
    free(h);
}

/* it ended, or cannot be spoken with: every channel closed; a later one starts another */
static void gone(helper *h) {
    if (h->ended) return;
    h->ended = true;
    if (T.h == h) T.h = NULL;
    uv_close((uv_handle_t *)&h->in, h_closed);    /* (its standard input at its end: it goes) */
    uv_close((uv_handle_t *)&h->out, h_closed);
    for (uint32_t c = 1; c <= YC_CLIENTS; c++) {
        if (!T.p[c].used) continue;
        for (int ch = 0; ch < YC_TOOLCHS; ch++) way_close(c, ch, !CORE.quitting, false);
        T.p[c].used = false;
    }
}

static void on_exit_(uv_process_t *u, int64_t status, int sig) {
    helper *h = u->data;
    if (status || sig) fprintf(stderr, "ycode core: the files' and ports' process ended (status %lld, signal %d)\n", (long long)status, sig);
    gone(h);
    uv_close((uv_handle_t *)&h->proc, h_closed);
}

static uint32_t client_of(uint16_t conn) {
    for (uint32_t c = 1; c <= YC_CLIENTS; c++) if (T.p[c].used && T.p[c].conn == conn) return c;
    return 0;
}

static void on_up(void *u, const yr_up_msg *m) {
    helper *h = u;
    if (h->ended) return;
    if (m->op == YR_UP_HELLO) {
        h->hello = m->len == 1 && m->data[0] == YR_UP_VERSION;
        if (!h->hello) { fprintf(stderr, "ycode core: the files' and ports' process is of another version\n"); gone(h); }   /* (this program's file was replaced: the next core has its like) */
        return;
    }
    if (!h->hello) return;
    if (m->op == YR_UP_LOG) { fprintf(stderr, "ycode core: files and ports: %.*s\n", (int)(m->len > YR_UP_LOG_MAX ? YR_UP_LOG_MAX : m->len), (const char *)m->data); return; }
    uint32_t client = client_of(m->conn);
    int ch = -1;
    for (int i = 0; i < YC_TOOLCHS; i++) if (TAG[i] == m->cls) ch = i;
    if (!client || ch < 0) return;
    if (m->op == YR_UP_BYTES) from_helper(client, ch, m->data, m->len);
    else if (m->op == YR_UP_PAUSE && m->len) {
        T.p[client].w[ch].behind = m->data[0] != 0;
        taken(client, ch);
    }
}

static void on_alloc(uv_handle_t *u, size_t want, uv_buf_t *b) {
    (void)u; (void)want;
    static char buf[65536];
    *b = uv_buf_init(buf, sizeof buf);
}

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    helper *h = s->data;
    if (h->ended) return;
    if (n < 0 || (n > 0 && yr_up_feed(&h->rd, b->base, (size_t)n, on_up, h) < 0)) gone(h);
}

static bool start(void) {
    if (T.h) return true;
    if (CORE.quitting) return false;
    double now = yb_now();
    if (T.nstarts == TOOLS_RESTARTS && now - T.starts[0] < TOOLS_WINDOW) return false;
    char *exe = yb_self_exe();
    if (!exe) return false;
    helper *h = yb_calloc(1, sizeof *h);
    char *args[] = { exe, "--tools-host", NULL };
    uv_pipe_init(&CORE.loop, &h->in, 0);
    uv_pipe_init(&CORE.loop, &h->out, 0);
    h->proc.data = h->in.data = h->out.data = h;
    uv_stdio_container_t io[3] = { { .flags = UV_CREATE_PIPE | UV_READABLE_PIPE, .data.stream = (uv_stream_t *)&h->in },
                                   { .flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE, .data.stream = (uv_stream_t *)&h->out },
                                   { .flags = UV_INHERIT_FD, .data.fd = 2 } };
    uv_process_options_t o = { .exit_cb = on_exit_, .file = exe, .args = args, .stdio = io, .stdio_count = 3, .flags = UV_PROCESS_WINDOWS_HIDE };
    yr_up_reader_init(&h->rd);
    int rc = uv_spawn(&CORE.loop, &h->proc, &o);
    free(exe);
    h->open = 3;
    if (T.nstarts == TOOLS_RESTARTS) { memmove(T.starts, T.starts + 1, sizeof T.starts[0] * (TOOLS_RESTARTS - 1)); T.nstarts--; }
    T.starts[T.nstarts++] = now;
    if (rc != 0) {
        fprintf(stderr, "ycode core: the files' and ports' process not started: %s\n", uv_strerror(rc));
        h->ended = true;
        uv_close((uv_handle_t *)&h->in, h_closed);
        uv_close((uv_handle_t *)&h->out, h_closed);
        uv_close((uv_handle_t *)&h->proc, h_closed);
        return false;
    }
    uv_read_start((uv_stream_t *)&h->out, on_alloc, on_read);
    T.h = h;
    T.st.starts++;
    return true;
}

/* ---- the client's ---- */

static void le32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

static void open_way(uint32_t client, int ch, uint32_t seq) {
    peer *p = &T.p[client];
    way_close(client, ch, false, true);   /* (its earlier opening: the client counts one more) */
    if (!start()) { T.st.refused++; say(client, YC_TOOLS_REFUSED, ch, seq, 0, YC_TOOLNO_BUSY, NULL, 0); return; }
    if (!p->used) {
        do T.next++; while (!T.next || client_of(T.next));
        p->used = true;
        p->conn = T.next;
        uint8_t b[8];
        le32(b, YR_PERM_FS | YR_PERM_FWD);
        le32(b + 4, YR_FEAT_FILES_Z);
        say_to(YR_UP_CONN, 0, p->conn, (char *)b, sizeof b, false, 0, 0, 0);
    }
    way *w = &p->w[ch];
    w->open = true;
    w->seq = seq;
    yc_tflow_init(&w->f, ch);
    T.st.opened++;
    say_to(YR_UP_OPENED, TAG[ch], p->conn, NULL, 0, false, 0, 0, 0);
    say(client, YC_TOOLS_OPENED, ch, seq, 0, 0, NULL, 0);
}

void yc_tools_command(yc_msg *m) {
    uint32_t client = m->from;
    int ch = m->i2;
    if (client < 1 || client > YC_CLIENTS || ch < 0 || ch >= YC_TOOLCHS) return;
    peer *p = &T.p[client];
    way *w = &p->w[ch];
    uint32_t seq = (uint32_t)m->seq;
    if (m->i1 == YC_TOOLS_PING) { say(client, YC_TOOLS_PONG, ch, seq, 0, m->i3, NULL, 0); return; }
    if (m->i1 == YC_TOOLS_OPEN) { open_way(client, ch, seq); return; }
    if (m->i1 == YC_TOOLS_RTT) {
        int ms = m->i3 < 1 ? 1 : m->i3 > 60000 ? 60000 : m->i3;
        for (int i = 0; i < YC_TOOLCHS; i++) if (p->w[i].open) yc_tflow_rtt(&p->w[i].f, ms);
        uint8_t b[4];
        le32(b, (uint32_t)ms);
        if (p->used) say_to(YR_UP_RTT, 0, p->conn, (char *)b, sizeof b, false, 0, 0, 0);
        return;
    }
    if (!w->open || w->seq != seq) return;   /* (an earlier opening's) */
    switch (m->i1) {
    case YC_TOOLS_BYTES:
        if (!m->blob || !m->nblob) return;
        if (m->nblob > YR_UP_DATA_MAX || w->got - w->said + m->nblob > YC_TFLOW_MAX + YC_TOOLS_CHUNK) {   /* (no client of ours: more than its window) */
            fprintf(stderr, "ycode core: client %u: a tools channel (%d) sent past its window: closed\n", client, ch);
            way_close(client, ch, true, true);
            return;
        }
        w->got += m->nblob;
        T.st.in += m->nblob;
        say_to(YR_UP_BYTES, TAG[ch], p->conn, m->blob, m->nblob, true, client, ch, seq);
        m->blob = NULL;
        m->nblob = 0;
        break;
    case YC_TOOLS_TAKEN:
        if (!yc_tflow_taken(&w->f, m->ver, yb_now())) { way_close(client, ch, true, true); return; }
        pump(client, ch);
        break;
    case YC_TOOLS_CLOSE: way_close(client, ch, false, true); break;
    default: break;
    }
}

void yc_tools_client_gone(uint32_t client) {
    if (client < 1 || client > YC_CLIENTS || !T.p[client].used) return;
    peer *p = &T.p[client];
    for (int ch = 0; ch < YC_TOOLCHS; ch++) way_free(&p->w[ch]);
    say_to(YR_UP_GONE, 0, p->conn, NULL, 0, false, 0, 0, 0);
    p->used = false;
}

void yc_tools_client_lowered(uint32_t client) {
    if (client < 1 || client > YC_CLIENTS || !T.p[client].used) return;
    for (int ch = 0; ch < YC_TOOLCHS; ch++) way_close(client, ch, true, false);
    yc_tools_client_gone(client);
}

void yc_tools_stop(void) { if (T.h) gone(T.h); }
void yc_tools_get_stats(yc_tools_stats *s) { *s = T.st; s->running = T.h ? T.h->proc.pid : 0; }
