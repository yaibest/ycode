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
#include "proto/platform.h"
#include <npf.h>
#include <npf/sys.h>   /* npf_udp_hook_set */
#include "core/remote/hostprobe.h"
#include <npf/module.h>
#include <npf/crypto.h>   /* (npf_fp: the "key:<fp>" a session names its peer by) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include <yyjson.h>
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
    yb_buf to_core;                   /* from the device (channel_data), not written to the core yet */
    unsigned paused;                  /* the channels paused for it (a bit each, by record channel) */
    bool gone;                        /* the channel or session ended (npf's side) */
    uint32_t service;                 /* the device's service (its channels belong to it) */
    uint32_t chs[YC_CH_COUNT];        /* under H.lock: the libnpf channel of each record channel (chs[0] the main one) */
    bool writable;                    /* under H.lock: channel_writable came for one of them */
    /* the loop's: */
    yc_chan_reader crd;               /* the core's records */
    yb_buf pend[YC_CH_COUNT];         /* a channel's bytes from the core not taken by libnpf yet (NPF_EBUSY): within its credit */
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
    unsigned slow_ms;                 /* YCODE_TEST_HOST_SLOW (tests): the loop this late to each wake, as on a busy machine */
} H;

static hconn *by_channel(uint32_t ch) {
    for (int i = 0; i < HOST_CONNS; i++)
        for (int k = 0; ch && H.conns[i].used && k < YC_CH_COUNT; k++) if (H.conns[i].chs[k] == ch) return &H.conns[i];
    return NULL;
}

/* ---- libnpf's thread ---- */

static void host_log(void *user, int level, const char *line) {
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
        yb_snprintf(needle, sizeof needle, "\"session\":%u", session);
        const char *at = strstr(json, needle);
        const char *peer = at ? strstr(at, "\"peer\":\"") : NULL;
        if (peer) { peer += 8; const char *end = strchr(peer, '"'); if (end) yb_snprintf(out, cap, "%.*s", (int)(end - peer), peer); }
        npf_free(json);
    }
    if (!out[0]) yb_snprintf(out, cap, "session-%u", session);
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
    int k = !c ? -1 : channel == c->chs[YC_CH_MAIN] ? YC_CH_MAIN : channel == c->chs[YC_CH_BULK] ? YC_CH_BULK : -1;   /* (a device sends its
                                                       * commands on the main channel, their uploads on the bulk one) */
    if (c && !c->gone && k >= 0) {
        char head[5];
        yc_chan_head(head, k, (uint32_t)len);   /* to the core as a record of that channel */
        yb_buf_append(&c->to_core, head, 5);
        yb_buf_append(&c->to_core, buf, len);
        if (c->to_core.len > HOST_PENDING && !(c->paused & (1u << k))) { c->paused |= 1u << k; npf_channel_pause(H.n, channel, 1); }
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
    yc_chan_reader_free(&c->crd);
    for (int i = 0; i < YC_CH_COUNT; i++) { yb_buf_free(&c->pend[i]); c->pend_at[i] = 0; }
    uv_mutex_lock(&H.lock);
    yb_buf_free(&c->to_core);
    bool had_channel = c->channel != 0;
    uint32_t chs[YC_CH_COUNT];
    memcpy(chs, c->chs, sizeof chs);
    c->used = false;   /* (the next device's from here: nothing of it touched below) */
    uv_mutex_unlock(&H.lock);
    /* the core ended it: the device's channels too; or the device's main one ended: the others this side opened (a
     * session has 30 streams: a device that comes back on the same session must not find them used up). One that has
     * ended already: NPF_ENOENT, nothing */
    if (had_channel) for (int i = YC_CH_COUNT - 1; i >= 0; i--) if (chs[i]) npf_channel_close(H.n, chs[i]);
}

static void close_conn(hconn *c) {
    if (c->closing) return;
    c->closing = true;
    if (c->pipe_open && !uv_is_closing((uv_handle_t *)&c->pipe)) uv_close((uv_handle_t *)&c->pipe, conn_closed);
    else { c->pipe.data = c; conn_closed((uv_handle_t *)&c->pipe); }   /* (gone before its pipe was opened: a phone's second try, given up) */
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
    yb_buf_append(&c->pend[ch], p, len);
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
    if (c->closing) return;   /* (the device gone meanwhile) */
    if (status < 0) { fprintf(stderr, "ycode host: the core is not there (%s)\n", uv_strerror(status)); close_conn(c); return; }
    char *token = yb_core_token(H.dir);
    if (!token) { close_conn(c); return; }
    yc_msg *m = yc_msg_new(CMD_BRIDGE);   /* the core counts it as a remote client's (core/clients.c) */
    m->s1 = token;
    m->s2 = yb_strdup("npf");
    m->s3 = yb_strdup(c->device);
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

static void platform_state(void);

static void on_wake(uv_async_t *a) {
    (void)a;
    if (H.slow_ms) uv_sleep(H.slow_ms);
    platform_state();
    for (int i = 0; i < HOST_CONNS; i++) {
        hconn *c = &H.conns[i];
        uv_mutex_lock(&H.lock);
        bool used = c->used && c->channel, gone = c->gone, writable = c->writable;
        c->writable = false;
        yb_buf from = { 0 };
        if (used && c->connected && c->to_core.len && c->in_flight < HOST_PENDING) { from = c->to_core; memset(&c->to_core, 0, sizeof c->to_core); }
        unsigned resume = !c->to_core.len ? c->paused : 0;
        uint32_t rch[YC_CH_COUNT];
        memcpy(rch, c->chs, sizeof rch);
        if (resume) c->paused = 0;
        uv_mutex_unlock(&H.lock);
        if (!used || c->closing) { yb_buf_free(&from); continue; }
        if (!c->pipe_open && !gone) {   /* a new device: its connection to the core */
            uv_pipe_init(H.loop, &c->pipe, 0);
            c->pipe.data = c;
            c->connect.data = c;
            c->pipe_open = true;
            uv_pipe_connect(&c->connect, &c->pipe, H.endpoint, on_core_connected);
        }
        if (from.len) write_core(c, from.p, from.len);
        yb_buf_free(&from);
        for (int k = 0; k < YC_CH_COUNT; k++) if ((resume & (1u << k)) && rch[k]) npf_channel_pause(H.n, rch[k], 0);
        if (writable) for (int k = 0; k < YC_CH_COUNT; k++) flush_ch(c, k);
        if (gone) close_conn(c);
    }
}

/* ---- the platform (plan 09 step 3; ycode-platform's CONTRACT.md): a number, an owner, share codes ----
 * The helper keeps what the core and `ycode remote` show in remote/host-status.json ({platform, number, online, owner,
 * error}), and takes requests as files: remote/requests/<id>.req (JSON {op: "share", uses, ttl, label} or
 * {op: "password", value}), its answer in <id>.out ({ok, code, number, link, error}). An account to log in with (the
 * owner, whom share codes need) is remote/host-account.json ({login, password}; login "#claim" and a claim code as the
 * password: `ycode remote claim`), removed once the platform answered (taken or refused). */
static struct {
    bool on;
    yc_platform p;
    char status_path[1024], req_dir[1024], account_path[1024];
    bool error_new;   /* an error the status file has not had yet (a login's answer) */
    uint64_t number;
    bool online, logging_in;
    uint64_t owner;
    char error[200];
} PL;

static int by_login_create(npf_t *n, char *err, size_t errcap) { (void)err; (void)errcap; n->by_login = 1; return 0; }
/* the owner is the account logged in on this host (CONTRACT.md: a model-credential host takes the platform's owner only
 * this way) */
/* YCODE_NPF_NO_BYPASS=1: libnpf's sockets stay on the routing table's choice. Its built-in hook binds them to the
 * physical interface when a VPN has the default route, which cuts off a peer on another local interface (a VM's
 * bridge: tools/orb-e2e.sh; docs/known-issues.md) */
static int npf_no_bypass(int fd, int family, void *arg) { (void)fd; (void)family; (void)arg; return 0; }
static const npf_module ycode_module = { .name = "ycode", .create = by_login_create };

static void write_status(void) {
    if (!PL.on) return;
    char *json = yb_printf("{\"platform\":\"%s\",\"name\":\"%s\",\"number\":\"%llu\",\"online\":%s,\"owner\":\"%llu\",\"error\":\"%s\"}\n",
                           PL.p.id, PL.p.name, (unsigned long long)PL.number, PL.online ? "true" : "false", (unsigned long long)PL.owner, PL.error);
    yb_fs_write_atomic(PL.status_path, json, strlen(json), YB_FS_FILE_PRIVATE, NULL);
    free(json);
}

static void on_login(void *user, int ok, const char *reply) {
    (void)user;
    PL.logging_in = false;
    if (ok || reply) yb_fs_remove(PL.account_path, NULL);   /* (a refusal too: not sent again each second; the error shown) */
    if (ok) PL.error[0] = 0;
    else {   /* the platform's error key and message, not its whole reply */
        yyjson_doc *d = reply ? yyjson_read(reply, strlen(reply), 0) : NULL;
        const char *k = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "error"));
        const char *msg = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "message"));
        if (k) yb_snprintf(PL.error, sizeof PL.error, "login: %.60s%s%.100s%s", k, msg ? " (" : "", msg ? msg : "", msg ? ")" : "");
        else yb_snprintf(PL.error, sizeof PL.error, "login: %.150s", reply ? reply : "refused");
        yyjson_doc_free(d);
    }
    for (char *e = PL.error; *e; e++) if (*e == '"' || *e == '\\' || (unsigned char)*e < 0x20) *e = '\'';   /* (into the status's JSON) */
    PL.error_new = true;
    fprintf(stderr, "ycode host: account login %s\n", ok ? "taken" : "refused");
    uv_async_send(&H.wake);
}

static void account_login(void) {
    if (!PL.on || !PL.online || PL.logging_in) return;
    size_t n = 0;
    char *text = yb_fs_read(PL.account_path, 4096, &n);
    if (!text) return;
    PL.logging_in = true;
    if (npf_request(H.n, "account_login", text, 1, on_login, NULL) != NPF_OK) PL.logging_in = false;
    memset(text, 0, n);
    free(text);
}

static void npf_event(void *user, const char *name, const char *json) {
    (void)user;
    if (!strcmp(name, "online") || !strcmp(name, "offline") || !strcmp(name, "enrolled") || !strcmp(name, "account") || !strcmp(name, "enroll_failed")) {
        if (!strcmp(name, "enroll_failed")) yb_snprintf(PL.error, sizeof PL.error, "enrolment: %.150s", json ? json : "");
        uv_async_send(&H.wake);   /* (the loop reads the node's state and writes the status) */
    }
}

/* where a device that lacks the platform fetches its config (https://<a>/.well-known/ycode-platform.json; the device
 * checks the config's id is the link's): the server's host, its port only when not 443; "" when it is not plain */
static void pair_address(char *out, size_t cap) {
    const char *u = PL.p.server_url, *p = strstr(u, "://");
    p = p ? p + 3 : u;
    size_t n = strcspn(p, "/?#");
    if (n > 6 && !memcmp(p + n - 4, ":443", 4)) n -= 4;
    for (size_t i = 0; i < n; i++)
        if (!((p[i] >= 'a' && p[i] <= 'z') || (p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= '0' && p[i] <= '9') || p[i] == '.' || p[i] == '-' || p[i] == ':')) { out[0] = 0; return; }
    yb_snprintf(out, cap, "%.*s", (int)n, p);
}

typedef struct { char id[64]; } share_req;
static void on_share(void *user, int rc, const char *code, const npf_share_info *s) {
    share_req *r = user;
    (void)s;
    char *path = yb_printf("%s/%s.out", PL.req_dir, r->id), *json;
    char addr[256] = "";
    pair_address(addr, sizeof addr);
    if (rc == NPF_OK && code)
        json = yb_printf("{\"ok\":true,\"code\":\"%s\",\"number\":\"%llu\",\"link\":\"ycode://pair/%s/%llu/%s%s%s\"}\n", code,
                         (unsigned long long)PL.number, PL.p.id, (unsigned long long)PL.number, code, addr[0] ? "?a=" : "", addr);
    else json = yb_printf("{\"ok\":false,\"error\":\"%s\"}\n", rc == NPF_EUNAVAIL ? "no owner: log in to an account first (ycode remote login)" :
                          rc == NPF_ESTATE ? "not online" : rc == NPF_EBUSY ? "too many codes" : "refused");
    yb_fs_write_atomic(path, json, strlen(json), YB_FS_FILE_PRIVATE, NULL);
    free(json); free(path); free(r);
}

/* a claim code for this computer's desk node (core/remote/desk.c asks; the platform's claim_new, its CONTRACT.md 4b):
 * the code, or the platform's error key, in the request's answer file. The code is only that node's to use */
static void on_desk_claim(void *user, int ok, const char *reply) {   /* (libnpf's thread) */
    share_req *r = user;
    yyjson_doc *d = reply ? yyjson_read(reply, strlen(reply), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *v = yyjson_get_str(ok ? yyjson_obj_get(yyjson_obj_get(o, "data"), "code") : yyjson_obj_get(o, "error"));
    char word[64];
    yb_snprintf(word, sizeof word, "%s", v ? v : ok ? "no code" : reply ? "refused" : "offline");
    for (char *c = word; *c; c++) if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) *c = '_';
    char *path = yb_printf("%s/%s.out", PL.req_dir, r->id), *json = yb_printf("{\"ok\":%s,\"%s\":\"%s\"}\n", ok && v ? "true" : "false", ok && v ? "code" : "error", word);
    yb_fs_write_atomic(path, json, strlen(json), YB_FS_FILE_PRIVATE, NULL);
    if (ok) { memset(word, 0, sizeof word); memset(json, 0, strlen(json)); }
    else fprintf(stderr, "ycode host: no claim code for the desk node: %s\n", word);
    yyjson_doc_free(d);
    free(json); free(path); free(r);
}

static void probe_ask(bool now);
static void on_pref_set(void *user, int ok, const char *reply);
/* each second: the requests waiting (remote/requests/<id>.req) */
static void on_requests(uv_timer_t *t) {
    (void)t;
    if (!PL.on) return;
    account_login();   /* (an account written by `ycode remote login` meanwhile) */
    probe_ask(false);  /* (each YC_PROBE_EVERY_S) */
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, PL.req_dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t e;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
        size_t l = strlen(e.name);
        if (l < 5 || l > 60 || strcmp(e.name + l - 4, ".req")) continue;
        char *path = yb_printf("%s/%s", PL.req_dir, e.name);
        size_t n = 0;
        char *text = yb_fs_read(path, 4096, &n);
        yb_fs_remove(path, NULL);   /* (taken: answered once) */
        free(path);
        yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
        if (text) { memset(text, 0, n); free(text); }
        yyjson_val *o = yyjson_doc_get_root(d);
        const char *op = yyjson_get_str(yyjson_obj_get(o, "op"));
        char id[64];
        yb_snprintf(id, sizeof id, "%.*s", (int)(l - 4), e.name);
        if (op && !strcmp(op, "share")) {
            npf_share_opt so;
            npf_share_opt_init(&so);
            int uses = (int)yyjson_get_int(yyjson_obj_get(o, "uses"));
            int64_t ttl = yyjson_get_sint(yyjson_obj_get(o, "ttl"));
            if (uses > 0 && uses <= 100) so.uses = uses;
            if (ttl > 0 && ttl <= 30 * 86400) so.ttl_s = ttl;
            const char *label = yyjson_get_str(yyjson_obj_get(o, "label"));
            so.label = label && *label ? label : NULL;
            share_req *r = calloc(1, sizeof *r);
            if (!r) abort();
            yb_snprintf(r->id, sizeof r->id, "%s", id);
            char err[200] = "";
            int rc = npf_share_new(H.n, &so, on_share, r, err, sizeof err);
            if (rc != NPF_OK) on_share(r, rc, NULL, NULL);
        } else if (op && !strcmp(op, "claim_desk")) {
            const char *num = yyjson_get_str(yyjson_obj_get(o, "number"));
            share_req *r = calloc(1, sizeof *r);
            if (!r) abort();
            yb_snprintf(r->id, sizeof r->id, "%s", id);
            char body[96];
            yb_snprintf(body, sizeof body, "{\"kind\":\"desk\",\"number\":\"%llu\"}", num ? strtoull(num, NULL, 10) : 0ull);
            if (!PL.online || npf_request(H.n, "claim_new", body, 1, on_desk_claim, r) != NPF_OK) on_desk_claim(r, 0, NULL);
        } else if (op && !strcmp(op, "probe")) {   /* the settings page's "measure again" */
            probe_ask(true);
        } else if (op && !strcmp(op, "relay_pref")) {   /* the settings page's relay node choice ("" automatic) */
            const char *nd = yyjson_get_str(yyjson_obj_get(o, "node"));
            yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
            yyjson_mut_val *mo = yyjson_mut_obj(md);
            yyjson_mut_doc_set_root(md, mo);
            yyjson_mut_obj_add_strcpy(md, mo, "node", nd ? nd : "");
            char *body = yyjson_mut_write(md, 0, NULL);
            yyjson_mut_doc_free(md);
            if (body && PL.online) npf_request(H.n, "relay_pref_set", body, 1, on_pref_set, NULL);
            free(body);
        } else if (op && !strcmp(op, "unpair")) {   /* a device revoked on this machine (core/remote/devices.c): its pairing gone here too */
            const char *key = yyjson_get_str(yyjson_obj_get(o, "key"));
            unsigned long long fp = 0;
            int removed = 0;
            if (key && sscanf(key, "key:%16llx", &fp) == 1) {
                static npf_pairing rows[NPF_PAIRINGS_MAX];
                size_t count = 0;
                if (npf_pairing_list(H.n, rows, NPF_PAIRINGS_MAX, &count) == NPF_OK)
                    for (size_t k = 0; k < count; k++) if (npf_fp(rows[k].key) == fp && npf_pairing_remove(H.n, rows[k].row) == NPF_OK) removed++;
            }
            fprintf(stderr, "ycode host: unpaired %s (%d row%s)\n", key ? key : "?", removed, removed == 1 ? "" : "s");
        } else if (op && !strcmp(op, "password")) {
            const char *v = yyjson_get_str(yyjson_obj_get(o, "value"));
            char err[200] = "";
            int rc = v ? npf_pairing_password_set(H.n, v, err, sizeof err) : NPF_EINVAL;
            char *out = yb_printf("%s/%s.out", PL.req_dir, id), *json = yb_printf("{\"ok\":%s,\"error\":\"%s\"}\n", rc == NPF_OK ? "true" : "false", rc == NPF_OK ? "" : "not set (8 to 127 bytes)");
            yb_fs_write_atomic(out, json, strlen(json), YB_FS_FILE_PRIVATE, NULL);
            free(out); free(json);
        }
        yyjson_doc_free(d);
    }
    uv_fs_req_cleanup(&req);
}

/* ---- the relay nodes probed (core/remote/hostprobe.c): when online, each YC_PROBE_EVERY_S, and when asked ---- */
#define YC_PROBE_EVERY_S 600
#define YC_LIST_EVERY_S 60    /* the list (the account's relay node choice: another computer may change it) */
static double probe_last, list_last;   /* yb_now() of the last round, the last list asked; 0 none */
static bool probe_asking, list_asking;
static void on_reported(void *user, int ok, const char *reply) { (void)user; (void)reply; if (!ok) fprintf(stderr, "ycode host: probe report refused\n"); }
static void on_probed(void *user, const char *report) {
    (void)user;
    if (PL.on && PL.online && npf_request(H.n, "probe_report", report, 1, on_reported, NULL) != NPF_OK) fprintf(stderr, "ycode host: probe report not sent\n");
}
static void on_nodes(void *user, int ok, const char *reply) {
    (void)user;
    probe_asking = false;
    if (!ok || !reply || !yc_probe_run(reply, strlen(reply), on_probed, NULL)) fprintf(stderr, "ycode host: relay nodes not probed (%s)\n", ok ? "no list" : "refused");
}
static void on_list(void *user, int ok, const char *reply) {
    (void)user;
    list_asking = false;
    if (ok && reply) yc_probe_list(reply, strlen(reply));
}
static void probe_ask(bool now) {
    if (!PL.on || !PL.online || probe_asking) return;
    if (now || !probe_last || yb_now() - probe_last >= YC_PROBE_EVERY_S) {
        probe_last = list_last = yb_now();
        probe_asking = npf_request(H.n, "relay_nodes", "{}", 1, on_nodes, NULL) == NPF_OK;
    } else if (!list_asking && yb_now() - list_last >= YC_LIST_EVERY_S) {
        list_last = yb_now();
        list_asking = npf_request(H.n, "relay_nodes", "{}", 1, on_list, NULL) == NPF_OK;
    }
}
/* the settings page's choice: to the platform, for the whole account (its answer is the list again) */
static void on_pref_set(void *user, int ok, const char *reply) {
    (void)user;
    if (ok && reply) yc_probe_list(reply, strlen(reply));
    else fprintf(stderr, "ycode host: relay choice refused: %.200s\n", reply ? reply : "");
}

static void platform_state(void) {
    if (!PL.on) return;
    npf_node_info ni;
    if (npf_node_get(H.n, &ni) != NPF_OK) return;
    bool changed = ni.number != PL.number || (ni.online != 0) != PL.online || ni.account_id != PL.owner;
    if (ni.account_id && ni.account_id != PL.owner) PL.error[0] = 0;   /* (in an account now: an older login's error is past) */
    PL.number = ni.number;
    PL.online = ni.online != 0;
    PL.owner = ni.account_id;
    if (changed || PL.error_new) write_status();
    PL.error_new = false;
    account_login();
    probe_ask(false);
}

/* its core gone (killed, crashed): this ends too, the port let go of (the next core starts another) */
static int64_t parent_pid;
static void on_parent_check(uv_timer_t *t) {
    (void)t;
    if (parent_pid > 0 && !yb_pid_alive(parent_pid)) { fprintf(stderr, "ycode host: its core has gone: ending\n"); H.stopping = true; uv_stop(H.loop); }
}

static void on_signal(uv_signal_t *s, int sig) {
    (void)s; (void)sig;
    H.stopping = true;
    uv_stop(H.loop);
}

/* the core's word to end (core/remote/hostrun.c helper_stop): its pipe on the standard input closed, as SIGTERM (which
 * Windows does not have: a kill there ends the process before its sessions are told) */
static uv_pipe_t ctl_in;
static void ctl_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) { (void)h; (void)want; static char buf[64]; *b = uv_buf_init(buf, sizeof buf); }
static void ctl_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    (void)s; (void)b;
    if (n < 0) { fprintf(stderr, "ycode host: asked to end by the core: the sessions told\n"); H.stopping = true; uv_stop(H.loop); }
}

int yc_remote_host_main(void) {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    memset(&H, 0, sizeof H);
    H.loop = uv_default_loop();
    const char *slow = getenv("YCODE_TEST_HOST_SLOW");
    H.slow_ms = slow && atoi(slow) > 0 && atoi(slow) <= 5000 ? (unsigned)atoi(slow) : 0;
    H.dir = yb_data_dir();
    H.endpoint = yb_core_endpoint(H.dir);
    yc_host_cfg cfg;
    char why[200];
    if (!yc_host_cfg_load(H.dir, &cfg, why, sizeof why)) { fprintf(stderr, "ycode host: %s\n", why); return 2; }
    /* a platform imported (remote/platform.json, `ycode remote platform import`): this node on it, else direct only */
    char *ppath = yb_printf("%s/remote/platform.json", H.dir);
    size_t pn = 0;
    char *ptext = yb_fs_read(ppath, YC_PLATFORM_MAX, &pn);
    free(ppath);
    const char *pwhy = NULL;
    PL.on = ptext && yc_platform_parse(ptext, pn, &PL.p, &pwhy) && PL.p.model_cred[0];
    if (ptext && !PL.on) fprintf(stderr, "ycode host: remote/platform.json not used: %s\n", pwhy ? pwhy : "no model credential");
    free(ptext);
    char *npf_dir = yb_printf("%s/remote/%s", H.dir, PL.on ? "host-node" : "host-npf");
    if (PL.on) {
        yb_snprintf(PL.status_path, sizeof PL.status_path, "%s/remote/host-status.json", H.dir);
        yb_snprintf(PL.req_dir, sizeof PL.req_dir, "%s/remote/requests", H.dir);
        yb_snprintf(PL.account_path, sizeof PL.account_path, "%s/remote/host-account.json", H.dir);
        yb_fs_mkdirs(PL.req_dir, YB_FS_PRIVATE, NULL);
        npf_register_module(&ycode_module);
    }
    if (PL.on) {
        /* the node's identity there (its number, its credential) is that platform's: another platform's (an import,
         * a platform installed again with new keys) is refused by it for ever ("unauthenticated", 2026-12-17 on
         * 102windev). Its platform's id kept beside it; another one now: the folder kept aside, enrolled anew */
        char *mark = yb_printf("%s/platform-id", npf_dir);
        size_t mn = 0;
        char *was = yb_fs_read(mark, 64, &mn);
        if (was && (mn != strlen(PL.p.id) || memcmp(was, PL.p.id, mn))) {
            char *aside = yb_printf("%s.%.*s.old", npf_dir, (int)(mn < 32 ? mn : 32), was);
            for (int i = 2; yb_fs_exists(aside) && i < 100; i++) { free(aside); aside = yb_printf("%s.%.*s.old%d", npf_dir, (int)(mn < 32 ? mn : 32), was, i); }
            bool moved = yb_fs_rename(npf_dir, aside, NULL);
            fprintf(stderr, "ycode host: the node's identity was another platform's (%.*s): %s %s\n", (int)(mn < 32 ? mn : 32), was,
                    moved ? "kept aside as" : "could not be moved to", aside);
            free(aside);
        }
        free(was);
        yb_fs_mkdirs(npf_dir, YB_FS_PRIVATE, NULL);
        if (!yb_fs_exists(mark)) yb_fs_write_atomic(mark, PL.p.id, strlen(PL.p.id), YB_FS_FILE_PRIVATE, NULL);   /* (a folder from
                                                                   * before this mark: taken as this platform's) */
        free(mark);
    }
    yb_fs_mkdirs(npf_dir, YB_FS_PRIVATE, NULL);
    uv_mutex_init(&H.lock);
    uv_async_init(H.loop, &H.wake, on_wake);
    uv_signal_init(H.loop, &H.sigterm);
    uv_signal_start(&H.sigterm, on_signal, SIGTERM);
    uv_unref((uv_handle_t *)&H.sigterm);
    if (uv_guess_handle(0) == UV_NAMED_PIPE && uv_pipe_init(H.loop, &ctl_in, 0) == 0) {   /* (started by a core: its pipe) */
        if (uv_pipe_open(&ctl_in, 0) == 0 && uv_read_start((uv_stream_t *)&ctl_in, ctl_alloc, ctl_read) == 0) uv_unref((uv_handle_t *)&ctl_in);
    }
    yc_probe_init(H.loop, H.dir);
    static uv_timer_t parent_timer;
    const char *pp = getenv("YCODE_HOST_PARENT");
    parent_pid = pp ? atoll(pp) : 0;
    uv_timer_init(H.loop, &parent_timer);
    if (parent_pid > 0) uv_timer_start(&parent_timer, on_parent_check, 2000, 2000);
    uv_unref((uv_handle_t *)&parent_timer);

    npf_callbacks cb;
    npf_callbacks_init(&cb);
    cb.log = host_log;
    cb.session = on_session;
    cb.service_request = on_service_request;
    cb.channel_data = on_channel_data;
    cb.channel_writable = on_channel_writable;
    cb.channel_closed = on_channel_closed;
    cb.event = npf_event;
    npf_setup su;
    npf_setup_init(&su);
    su.direct_host = cfg.direct_host[0] ? cfg.direct_host : NULL;
    su.direct_port = (uint16_t)cfg.direct_port;
    su.direct_psk = cfg.psk;
    su.no_hosted_trust = 1;   /* the platform signs nothing that lets anyone in (remote.md "身份和认证") */
    if (PL.on) {   /* CONTRACT.md 2: the platform's roots and list, the model credential (a number at the first start) */
        su.roots = (const uint8_t (*)[32])PL.p.roots;
        su.nroots = PL.p.nroots;
        su.serverlist = PL.p.serverlist;
        su.serverlist_len = PL.p.serverlist_len;
        su.model_cred = PL.p.model_cred;
        su.model = "ycode";
        su.machine_peers = 1;   /* devices without accounts: let in by their key once paired */
        /* tests and demos: another host on this machine (the platform takes the same hardware with a new key for a
         * clone: libnpf's own rule, right for real use); "a|b|c" and a serial of its own */
        su.hw_info = getenv("YCODE_NPF_HW_INFO");
        su.serial = getenv("YCODE_NPF_SERIAL");
    }
    npf_options o;
    npf_options_init(&o);
    o.setup = &su;
    o.data_dir = npf_dir;
    o.role = PL.on ? NPF_ROLE_NODE : NPF_ROLE_DIRECT;
    o.overrides = PL.on ? "remote_admin = off\n" : NULL;   /* no remote administration (remote.md) */
    o.log_level = getenv("YCODE_NPF_DEBUG") ? NPF_LEVEL_DEBUG : NPF_LEVEL_WARN;
    o.cb = &cb;
    o.app_name = "ycode";
    o.app_ver = yc_build_number();
    o.flags = NPF_OPT_NO_SAVED_OBJECTS;   /* (what it publishes is said here, each start; nothing kept by libnpf) */
    char err[256] = "";
    if (getenv("YCODE_NPF_NO_BYPASS")) npf_udp_hook_set(npf_no_bypass, NULL);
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
    {   /* the safety floor as libnpf has it in effect (plan 09 "安全底线"; tests/run.sh asserts it): no hosted trust, no remote
         * administration, ycode's service the one thing published */
        char ht[32] = "", ra[32] = "", names[200] = "";
        npf_config_get(H.n, "hosted_trust", ht, sizeof ht);
        npf_config_get(H.n, "remote_admin", ra, sizeof ra);
        npf_resource_info res[8];
        size_t nres = 0;
        npf_resource_list(H.n, 0, res, 8, &nres);
        size_t at = 0;
        for (size_t i = 0; i < nres && i < 8; i++) {
            yb_snprintf(names + at, sizeof names - at, "%s%s/%d", i ? "," : "", res[i].name, res[i].type);
            at = strlen(names);
        }
        fprintf(stderr, "ycode host: in effect hosted_trust=%s remote_admin=%s published=%zu (%s)\n", ht, ra, nres, names);
    }
    static uv_timer_t req_timer;
    uv_timer_init(H.loop, &req_timer);
    if (PL.on) {
        fprintf(stderr, "ycode host: on the platform %s (%s)\n", PL.p.name, PL.p.id);
        write_status();
        uv_timer_start(&req_timer, on_requests, 1000, 1000);
        uv_unref((uv_handle_t *)&req_timer);
    }
    memset(&cfg, 0, sizeof cfg);   /* (the key is libnpf's now) */
    uv_run(H.loop, UV_RUN_DEFAULT);
    npf_stop(H.n);
    npf_destroy(H.n);
    if (PL.on) { PL.online = false; write_status(); yc_platform_free(&PL.p); }
    free(npf_dir);
    free(H.endpoint);
    free(H.dir);
    return H.rc;
}
