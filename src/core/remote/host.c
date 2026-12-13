/* `ycode --remote-host` (docs/design/remote/remote.md "主机", transport.md "接法"): the remote host's helper process.
 * libnpf runs here, never in the core: fifty thousand lines of new network code that, should it crash or hang, takes
 * only this process (the core restarts it, core/remote/hostrun.c). It touches no user file; it moves bytes:
 *
 *   a device's session asks for the "ycode" service (protocol "ycode/1"): accepted, the service's main channel is that
 *   device's connection; the helper opens a local connection to the core (the data folder's endpoint), says CMD_BRIDGE
 *   first (the token, the route "npf", the device's key, the grade), then copies bytes both ways unread -- the device's
 *   own CMD_HELLO and frames follow, as over SSH's bridge.
 *
 * Step 2 of plan 09: direct connections only (NPF_ROLE_DIRECT: a pre-shared key, a UDP port; no platform), the
 * offline direct route of the design. What it publishes is the app resource alone (no network resource, no port
 * forwarding: it is not a proxy), hosted trust off, no remote administration.
 *
 * Threads: libnpf's callbacks run on its instance's thread; the core's connections are a libuv loop on the main thread.
 * Between them, per connection, two byte queues under one lock (here: the only shared state), and a wake. Each
 * direction is bounded: past HOST_PENDING bytes waiting for the core the channel is paused (npf_channel_pause); a
 * channel refusing (NPF_EBUSY, its 2 MB window full) stops the core's side being read until channel_writable. */
#include "base/util.h"
#include "os/daemon.h"
#include "os/fs.h"
#include "proto/route.h"
#include "proto/wire.h"
#include "proto/chan.h"
#include "core/remote/hostcfg.h"
#include <npf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#ifndef _WIN32
#include <signal.h>
#endif

#define HOST_CONNS 12                 /* devices at once (YC_REMOTE_CLIENTS); one more is refused */
#define HOST_PENDING (4u << 20)       /* bytes from a device waiting for the core: past it its channel is paused */
#define HOST_CHUNK (256u << 10)       /* bytes handed to npf_channel_send at once */

const char *yc_build_number(void);   /* core/clients.c */

typedef struct hconn {
    bool used, closing;
    uint32_t session, channel;
    char device[72];                  /* "key:<fingerprint>" */
    uv_pipe_t pipe;
    uv_connect_t connect;
    bool pipe_open, connected, reading;
    /* under H.lock: */
    yc_buf to_core;                   /* from the device (channel_data), not written to the core yet */
    bool paused;                      /* the channel paused for it */
    bool gone;                        /* the channel or session ended (npf's side) */
    uint32_t service;                 /* the device's service (its channels belong to it) */
    uint32_t chs[YC_CH_COUNT];        /* under H.lock: the libnpf channel of each record channel (chs[0] the main one) */
    bool writable;                    /* under H.lock: channel_writable came for one of them */
    /* the loop's: */
    yc_chan_reader crd;               /* the core's records */
    yc_buf pend[YC_CH_COUNT];         /* a channel's bytes from the core not taken by libnpf yet (NPF_EBUSY): within its credit */
    size_t pend_at[YC_CH_COUNT];
    size_t in_flight;                 /* bytes written to the core not yet done */
} hconn;

static struct {
    uv_loop_t *loop;
    uv_async_t wake;
    uv_signal_t sigterm;
    uv_mutex_t lock;
    npf_t *n;
    hconn conns[HOST_CONNS];
    char *dir, *endpoint;
    int rc;
    bool stopping;
} H;

static hconn *by_channel(uint32_t ch) {
    for (int i = 0; i < HOST_CONNS; i++)
        for (int k = 0; ch && H.conns[i].used && k < YC_CH_COUNT; k++) if (H.conns[i].chs[k] == ch) return &H.conns[i];
    return NULL;
}

/* ---- libnpf's thread ---- */

static void npf_log(void *user, int level, const char *line) {
    (void)user;
    if (level >= NPF_LEVEL_INFO) fprintf(stderr, "ycode host: npf %s\n", line);
}

static void on_session(void *user, uint32_t session, int up, const char *info) {
    (void)user;
    fprintf(stderr, "ycode host: session %u %s\n", session, up ? "up" : "down");
    (void)info;
    if (up) return;
    uv_mutex_lock(&H.lock);
    for (int i = 0; i < HOST_CONNS; i++) if (H.conns[i].used && H.conns[i].session == session) H.conns[i].gone = true;
    uv_mutex_unlock(&H.lock);
    uv_async_send(&H.wake);
}

/* the device's key, from the session's info ("peer": "key:<fp>") */
static void session_key(uint32_t session, char *out, size_t cap) {
    char *json = npf_sessions_json(H.n);
    out[0] = 0;
    if (json) {
        char needle[48];
        yc_snprintf(needle, sizeof needle, "\"session\":%u", session);
        const char *at = strstr(json, needle);
        const char *peer = at ? strstr(at, "\"peer\":\"") : NULL;
        if (peer) { peer += 8; const char *end = strchr(peer, '"'); if (end) yc_snprintf(out, cap, "%.*s", (int)(end - peer), peer); }
        npf_free(json);
    }
    if (!out[0]) yc_snprintf(out, cap, "session-%u", session);
}

static void on_service_request(void *user, uint32_t session, uint32_t service, const char *res, const char *svc,
                               const char *proto, const char *can_json, const char *body_json) {
    (void)user; (void)svc; (void)can_json; (void)body_json;
    if (!res || strcmp(res, "ycode") || !proto || strcmp(proto, "ycode/1")) { npf_service_answer(H.n, service, 0, "{\"why\":\"protocol\"}", NULL, 0, NULL); return; }
    uv_mutex_lock(&H.lock);
    hconn *c = NULL;
    for (int i = 0; i < HOST_CONNS && !c; i++) if (!H.conns[i].used) c = &H.conns[i];
    if (c) { memset(c, 0, sizeof *c); c->used = true; c->session = session; c->channel = 0; c->service = service; }
    uv_mutex_unlock(&H.lock);
    if (!c) { npf_service_answer(H.n, service, 0, "{\"why\":\"full\"}", NULL, 0, NULL); return; }   /* (transport.md: refused, said so) */
    uint32_t ch = 0;
    if (npf_service_answer(H.n, service, 1, NULL, NULL, 0, &ch) != NPF_OK) {
        uv_mutex_lock(&H.lock);
        c->used = false;
        uv_mutex_unlock(&H.lock);
        return;
    }
    session_key(session, c->device, sizeof c->device);
    uv_mutex_lock(&H.lock);
    c->channel = ch;
    c->chs[YC_CH_MAIN] = ch;
    uv_mutex_unlock(&H.lock);
    fprintf(stderr, "ycode host: device %s connected (channel %u)\n", c->device, ch);
    uv_async_send(&H.wake);   /* the loop opens its connection to the core */
}

static void on_channel_data(void *user, uint32_t channel, const void *buf, size_t len) {
    (void)user;
    uv_mutex_lock(&H.lock);
    hconn *c = by_channel(channel);
    if (c && !c->gone && channel == c->chs[YC_CH_MAIN]) {   /* (a device sends on the main channel only) */
        char head[5];
        yc_chan_head(head, YC_CH_MAIN, (uint32_t)len);   /* to the core as a record of the main channel */
        yc_buf_append(&c->to_core, head, 5);
        yc_buf_append(&c->to_core, buf, len);
        if (c->to_core.len > HOST_PENDING && !c->paused) { c->paused = true; npf_channel_pause(H.n, channel, 1); }
    }
    uv_mutex_unlock(&H.lock);
    uv_async_send(&H.wake);
}

static void on_channel_writable(void *user, uint32_t channel) {
    (void)user;
    uv_mutex_lock(&H.lock);
    hconn *c = by_channel(channel);
    if (c) c->writable = true;
    uv_mutex_unlock(&H.lock);
    uv_async_send(&H.wake);
}

static void on_channel_closed(void *user, uint32_t channel) {
    (void)user;
    uv_mutex_lock(&H.lock);
    hconn *c = by_channel(channel);
    if (c) c->gone = true;
    uv_mutex_unlock(&H.lock);
    uv_async_send(&H.wake);
}

/* ---- the loop: each device's connection to the core ---- */

typedef struct { uv_write_t w; hconn *c; size_t n; char data[]; } wreq;

static void conn_closed(uv_handle_t *h) {
    hconn *c = h->data;
    uv_mutex_lock(&H.lock);
    yc_buf_free(&c->to_core);
    bool had_channel = !c->gone && c->channel;
    uint32_t chs[YC_CH_COUNT];
    memcpy(chs, c->chs, sizeof chs);
    c->used = false;
    uv_mutex_unlock(&H.lock);
    yc_chan_reader_free(&c->crd);
    for (int i = 0; i < YC_CH_COUNT; i++) { yc_buf_free(&c->pend[i]); c->pend_at[i] = 0; }
    if (had_channel) for (int i = YC_CH_COUNT - 1; i >= 0; i--) if (chs[i]) npf_channel_close(H.n, chs[i]);   /* the core ended it: the device's too */
}

static void close_conn(hconn *c) {
    if (c->closing) return;
    c->closing = true;
    if (c->pipe_open && !uv_is_closing((uv_handle_t *)&c->pipe)) uv_close((uv_handle_t *)&c->pipe, conn_closed);
    else conn_closed((uv_handle_t *)&c->pipe);
}

static void on_core_written(uv_write_t *w, int status) {
    wreq *r = (wreq *)w;
    hconn *c = r->c;
    c->in_flight -= r->n;
    free(r);
    if (status < 0) { close_conn(c); return; }
    uv_async_send(&H.wake);   /* (more may wait; the channel may be resumed) */
}

static void write_core(hconn *c, const char *p, size_t n) {
    wreq *r = malloc(sizeof *r + n);
    if (!r) abort();
    r->c = c;
    r->n = n;
    memcpy(r->data, p, n);
    c->in_flight += n;
    uv_buf_t b = uv_buf_init(r->data, (unsigned)n);
    if (uv_write(&r->w, (uv_stream_t *)&c->pipe, &b, 1, on_core_written) != 0) { c->in_flight -= n; free(r); close_conn(c); }
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    b->base = malloc(HOST_CHUNK);
    if (!b->base) abort();
    b->len = HOST_CHUNK;
}

/* the priority of a record channel's libnpf channel (transport.md: interactive 0, terminal 1, bulk 2, prefetch 3) */
static int prio_of(int ch) { return ch == YC_CH_TERM ? 1 : ch == YC_CH_BULK ? 2 : ch == YC_CH_PREFETCH ? 3 : 0; }

/* a channel's bytes to libnpf, as far as it takes them; each taken a credit to the core */
static void flush_ch(hconn *c, int ch) {
    if (c->closing) return;
    uv_mutex_lock(&H.lock);
    uint32_t id = c->chs[ch];
    uv_mutex_unlock(&H.lock);
    if (!id && ch != YC_CH_MAIN && c->pend[ch].len > c->pend_at[ch]) {   /* its first bytes: the channel opened (only the callee opens) */
        npf_channel_opt o;
        npf_channel_opt_init(&o);
        o.service = c->service;
        o.tag = ch;
        o.prio = prio_of(ch);
        if (npf_channel_open(H.n, c->session, &o, &id) != NPF_OK) { close_conn(c); return; }
        uv_mutex_lock(&H.lock);
        c->chs[ch] = id;
        uv_mutex_unlock(&H.lock);
    }
    while (id && c->pend_at[ch] < c->pend[ch].len) {
        size_t n = c->pend[ch].len - c->pend_at[ch];
        if (n > HOST_CHUNK) n = HOST_CHUNK;
        int rc = npf_channel_send(H.n, id, c->pend[ch].p + c->pend_at[ch], n);
        if (rc == NPF_EBUSY) return;   /* channel_writable comes */
        if (rc != NPF_OK) { close_conn(c); return; }
        c->pend_at[ch] += n;
        char credit[10];
        yc_chan_head(credit, YC_CH_CREDIT, 5);
        credit[5] = (char)ch;
        for (int i = 0; i < 4; i++) credit[6 + i] = (char)((uint32_t)n >> (8 * i));
        write_core(c, credit, sizeof credit);
    }
    if (c->pend_at[ch] == c->pend[ch].len) { c->pend[ch].len = 0; c->pend_at[ch] = 0; }
}

static void on_core_record(void *u, int ch, const char *p, size_t len) {
    hconn *c = u;
    if (ch == YC_CH_CREDIT || c->closing) return;   /* (the core sends no credits) */
    yc_buf_append(&c->pend[ch], p, len);
    flush_ch(c, ch);
}

static void on_core_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    hconn *c = s->data;
    if (n < 0) { free(b->base); close_conn(c); return; }
    if (n > 0 && !yc_chan_read(&c->crd, b->base, (size_t)n, on_core_record, c)) close_conn(c);   /* not records: the core is broken */
    free(b->base);
}

static void on_core_connected(uv_connect_t *req, int status) {
    hconn *c = req->data;
    if (status < 0) { fprintf(stderr, "ycode host: the core is not there (%s)\n", uv_strerror(status)); close_conn(c); return; }
    char *token = yc_core_token(H.dir);
    if (!token) { close_conn(c); return; }
    yc_msg *m = yc_msg_new(CMD_BRIDGE);   /* the core counts it as a remote client's (core/clients.c) */
    m->s1 = token;
    m->s2 = yc_strdup("npf");
    m->s3 = yc_strdup(c->device);
    m->i1 = YC_SCOPE_FULL;   /* a direct key is given to "full" devices only (remote.md "离线直连") */
    m->i2 = 1;               /* records follow, on channels (proto/chan.h) */
    size_t fn = 0;
    char *f = yc_wire_encode(m, &fn);
    yc_msg_free(m);
    write_core(c, f, fn);
    free(f);
    c->connected = true;
    uv_read_start((uv_stream_t *)&c->pipe, on_alloc, on_core_read);
    uv_async_send(&H.wake);
}

static void on_wake(uv_async_t *a) {
    (void)a;
    for (int i = 0; i < HOST_CONNS; i++) {
        hconn *c = &H.conns[i];
        uv_mutex_lock(&H.lock);
        bool used = c->used && c->channel, gone = c->gone, writable = c->writable;
        c->writable = false;
        yc_buf from = { 0 };
        if (used && c->connected && c->to_core.len && c->in_flight < HOST_PENDING) { from = c->to_core; memset(&c->to_core, 0, sizeof c->to_core); }
        bool resume = c->paused && !c->to_core.len;
        if (resume) c->paused = false;
        uv_mutex_unlock(&H.lock);
        if (!used || c->closing) { yc_buf_free(&from); continue; }
        if (!c->pipe_open && !gone) {   /* a new device: its connection to the core */
            uv_pipe_init(H.loop, &c->pipe, 0);
            c->pipe.data = c;
            c->connect.data = c;
            c->pipe_open = true;
            uv_pipe_connect(&c->connect, &c->pipe, H.endpoint, on_core_connected);
        }
        if (from.len) write_core(c, from.p, from.len);
        yc_buf_free(&from);
        if (resume) npf_channel_pause(H.n, c->channel, 0);
        if (writable) for (int k = 0; k < YC_CH_COUNT; k++) flush_ch(c, k);
        if (gone) close_conn(c);
    }
}

/* its core gone (killed, crashed): this ends too, the port let go of (the next core starts another) */
static int64_t parent_pid;
static void on_parent_check(uv_timer_t *t) {
    (void)t;
    if (parent_pid > 0 && !yc_pid_alive(parent_pid)) { fprintf(stderr, "ycode host: its core has gone: ending\n"); H.stopping = true; uv_stop(H.loop); }
}

static void on_signal(uv_signal_t *s, int sig) {
    (void)s; (void)sig;
    H.stopping = true;
    uv_stop(H.loop);
}

int yc_remote_host_main(void) {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    memset(&H, 0, sizeof H);
    H.loop = uv_default_loop();
    H.dir = yc_data_dir();
    H.endpoint = yc_core_endpoint(H.dir);
    yc_host_cfg cfg;
    char why[200];
    if (!yc_host_cfg_load(H.dir, &cfg, why, sizeof why)) { fprintf(stderr, "ycode host: %s\n", why); return 2; }
    char *npf_dir = yc_printf("%s/remote/host-npf", H.dir);
    yc_fs_mkdirs(npf_dir, YC_FS_PRIVATE, NULL);
    uv_mutex_init(&H.lock);
    uv_async_init(H.loop, &H.wake, on_wake);
    uv_signal_init(H.loop, &H.sigterm);
    uv_signal_start(&H.sigterm, on_signal, SIGTERM);
    uv_unref((uv_handle_t *)&H.sigterm);
    static uv_timer_t parent_timer;
    const char *pp = getenv("YCODE_HOST_PARENT");
    parent_pid = pp ? atoll(pp) : 0;
    uv_timer_init(H.loop, &parent_timer);
    if (parent_pid > 0) uv_timer_start(&parent_timer, on_parent_check, 2000, 2000);
    uv_unref((uv_handle_t *)&parent_timer);

    npf_callbacks cb;
    npf_callbacks_init(&cb);
    cb.log = npf_log;
    cb.session = on_session;
    cb.service_request = on_service_request;
    cb.channel_data = on_channel_data;
    cb.channel_writable = on_channel_writable;
    cb.channel_closed = on_channel_closed;
    npf_setup su;
    npf_setup_init(&su);
    su.direct_host = cfg.direct_host[0] ? cfg.direct_host : NULL;
    su.direct_port = (uint16_t)cfg.direct_port;
    su.direct_psk = cfg.psk;
    su.no_hosted_trust = 1;   /* the platform signs nothing that lets anyone in (remote.md "身份和认证") */
    npf_options o;
    npf_options_init(&o);
    o.setup = &su;
    o.data_dir = npf_dir;
    o.role = NPF_ROLE_DIRECT;
    o.log_level = getenv("YCODE_NPF_DEBUG") ? NPF_LEVEL_DEBUG : NPF_LEVEL_WARN;
    o.cb = &cb;
    o.app_name = "ycode";
    o.app_ver = yc_build_number();
    o.flags = NPF_OPT_NO_SAVED_OBJECTS;   /* (what it publishes is said here, each start; nothing kept by libnpf) */
    char err[256] = "";
    if (npf_create(&o, &H.n, err, sizeof err) != NPF_OK) { fprintf(stderr, "ycode host: libnpf: %s\n", err); free(npf_dir); return 2; }
    /* the one thing published: ycode's own service, protocol ycode/1 (transport.md "接法") */
    static const char *const protos[] = { "ycode/1" };
    npf_resource r;
    npf_resource_init(&r);
    r.type = NPF_RES_APP;
    r.name = "ycode";
    r.svc = "ycode";
    r.title = "YCode";
    r.proto = protos;
    r.nproto = 1;
    r.up = 1;
    if (npf_resource_put(H.n, &r, err, sizeof err) != NPF_OK) { fprintf(stderr, "ycode host: publishing: %s\n", err); npf_destroy(H.n); free(npf_dir); return 2; }
    if (npf_start(H.n) != NPF_OK) { fprintf(stderr, "ycode host: libnpf did not start\n"); npf_destroy(H.n); free(npf_dir); return 2; }
    fprintf(stderr, "ycode host: listening for direct connections on %s:%d\n", cfg.direct_host[0] ? cfg.direct_host : "*", cfg.direct_port);
    memset(&cfg, 0, sizeof cfg);   /* (the key is libnpf's now) */
    uv_run(H.loop, UV_RUN_DEFAULT);
    npf_stop(H.n);
    npf_destroy(H.n);
    free(npf_dir);
    free(H.endpoint);
    free(H.dir);
    return H.rc;
}
