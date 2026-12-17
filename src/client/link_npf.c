/* The link to a remote environment's core through libnpf (proto/link.h; docs/design/remote/transport.md "接法"): a
 * direct environment (plan 09 step 2: a host's address, port and pre-shared key; no platform) for now. libnpf makes
 * and keeps the session (Noise NNpsk0 over AnLiu, UDP; it mends itself after a network change and connects again
 * after a drop); this link asks the host for the "ycode" service (protocol "ycode/1") each time a session comes up,
 * and the service's main channel carries the frames both ways, as SSH's standard input and output do.
 *
 * Threads: libnpf's callbacks run on its instance's thread and only note what happened (under S.lock) and wake the
 * transport thread (a libuv loop of its own, as the other links have), which reads the frames, sends the commands
 * (npf_channel_send: a full channel, NPF_EBUSY, waits for channel_writable) and tells the UI (EV_LINK). The UI thread
 * never calls libnpf. Commands while down are dropped and counted, as with the other links. */
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include "proto/wire.h"
#include "proto/chan.h"
#include "proto/zc.h"
#include "proto/platform.h"
#include "client/link_npf.h"
#include <npf.h>
#include <npf/sys.h>   /* npf_udp_hook_set */
#include <stdio.h>

/* YCODE_NPF_NO_BYPASS=1: libnpf's sockets stay on the routing table's choice. Its built-in hook binds them to the
 * physical interface when a VPN has the default route, which cuts off a peer on another local interface (a VM's
 * bridge: tools/orb-e2e.sh; docs/known-issues.md) */
static int npf_no_bypass(int fd, int family, void *arg) { (void)fd; (void)family; (void)arg; return 0; }
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define NPF_PING 15000            /* ms between pings (transport.md "保活"); YCODE_LINK_PING_MS in tests */
#define NPF_DEAD 45.0             /* seconds with no frame although pinged: told down (libnpf mends the session itself) */
#define NPF_SEND_MAX (32u << 20)  /* bytes of frames waiting for the channel: past it the oldest commands go (counted) */
#define NPF_CHUNK (1u << 20)      /* bytes handed to npf_channel_send at once (its most is NPF_CHANNEL_BUFFER) */
#define NPF_HELD_MAX 4096

static struct {
    uv_thread_t thread;
    bool thread_on;
    uv_loop_t loop;
    uv_async_t wake_tx, quit, npf_ev;
    uv_timer_t ping, quality, svc_again;   /* svc_again: the service asked again (a transient refusal, SVC_TRIES) */
    int svc_tries;                 /* ... asked again on this session so far (the transport thread) */
    bool svc_retry;                /* ... one due (under lock: libnpf's thread sets it) */
    bool svc_due;                  /* ... its timer came: asked now (under lock) */
    double ping_at;                /* the ping in flight sent then (its pong: the response time), 0 none (transport thread) */
    npf_t *n;
    uint32_t peer;
    yc_queue *in_q, *out_q;
    yc_wake_fn wake;
    yc_wire_reader rd;
    yc_msg *hello, *held, *held_tail;
    int nheld;
    int state;                     /* YC_LINK_* (written by the transport thread) */
    bool ever_up, failed;
    double last_rx;
    yc_buf out;                    /* frames not yet taken by the channel (transport thread) */
    size_t out_at;
    unsigned long dropped;
    char host[256], dir[1024];
    int port;
    uint8_t psk[32];
    bool platform;                 /* by number on a platform (else direct) */
    char *config;                  /* the platform's config (owned) */
    uint64_t number;
    char secret[128];              /* the first pairing's share code or password, "" none (wiped once given to libnpf) */
    /* under lock: what libnpf's thread saw */
    uv_mutex_t lock;
    uint32_t session;              /* the session up now, 0 none */
    bool session_new;              /* came up: the service to ask for */
    uint32_t channel;              /* the service's main channel, 0 none */
    bool channel_new, channel_gone, writable;
    yc_buf in;                     /* the channel's bytes not yet read */
    uint32_t xch[YC_CH_COUNT];     /* the host's other channels (terminal, bulk, prefetch: proto/chan.h), by tag; [0] unused */
    yc_buf xin[YC_CH_COUNT];       /* their bytes not yet read */
    char status[256];
    int path, net_ms, app_ms;      /* the status bar's (yc_link_npf_quality): NPF_PATH_*, the transport's round trip, the
                                    * core's answer to a ping; 0 / -1 not known */
    int bad_why, bad_left_s;       /* ... the UDP relay found unreliable: its signs, the seconds before UDP is tried again */
    int64_t bad_at;
} S;

static double now_s(void) { return (double)uv_hrtime() / 1e9; }

/* libnpf found the UDP relay unreliable (its binds answered, the data lost: patch 0003): this window's next links, to
 * any environment, start on the WS relay until then, not losing a session's data again first. The window process's
 * own (the UI thread: start and stop) */
static double udp_bad_until;
static int udp_bad_why;            /* ... the signs that made it (NPF_UDPBAD_* bits), when (Unix s): the status bar's card */
static int64_t udp_bad_at;

static void set_status(const char *t) { uv_mutex_lock(&S.lock); yc_snprintf(S.status, sizeof S.status, "%s", t); uv_mutex_unlock(&S.lock); }

void yc_link_npf_status(char *out, size_t cap, bool *failed) {
    uv_mutex_lock(&S.lock);
    yc_snprintf(out, cap, "%s", S.status);
    if (failed) *failed = S.failed;
    uv_mutex_unlock(&S.lock);
}

static void push_event(yc_msg *m) { if (yc_queue_push(S.in_q, m) && S.wake) S.wake(); }

/* the status bar's: how the session goes now (direct: a link without a platform), its round trips (-1 not known) */
void yc_link_npf_udp_bad(int *why, int64_t *at, int *left_s) {
    uv_mutex_lock(&S.lock);
    if (why) *why = S.bad_why;
    if (at) *at = S.bad_at;
    if (left_s) *left_s = S.bad_left_s;
    uv_mutex_unlock(&S.lock);
}

void yc_link_npf_quality(int *path, bool *platform, int *net_ms, int *app_ms) {
    uv_mutex_lock(&S.lock);
    if (path) *path = S.path;
    if (platform) *platform = S.platform;
    if (net_ms) *net_ms = S.net_ms;
    if (app_ms) *app_ms = S.app_ms;
    uv_mutex_unlock(&S.lock);
}

static void on_ping(uv_timer_t *t);

/* the service asked again (cb_service's transient refusal): as a new session's would be */
#define SVC_TRIES 5
static void on_svc_again(uv_timer_t *t) {
    (void)t;
    uv_mutex_lock(&S.lock);
    bool ask = S.session && !S.channel;
    if (ask) S.svc_due = true;
    uv_mutex_unlock(&S.lock);
    if (ask) uv_async_send(&S.npf_ev);
}

/* every QUALITY_MS on the transport thread: the session's path and its transport's round trip, from libnpf */
#define QUALITY_MS 2000
static void on_quality(uv_timer_t *t) {
    (void)t;
    uv_mutex_lock(&S.lock);
    uint32_t session = S.session;
    uv_mutex_unlock(&S.lock);
    npf_session_info si;
    npf_node_info ni;
    int path = 0, net = -1, why = 0, left = 0;
    int64_t at = 0;
    if (session && S.n && npf_session_get(S.n, session, &si) == NPF_OK) { path = si.path; net = si.srtt_ms; }
    if (S.n && npf_node_get(S.n, &ni) == NPF_OK && ni.relay_udp_bad_ms > 0) {
        left = (int)(ni.relay_udp_bad_ms / 1000);
        why = ni.relay_udp_bad_why ? ni.relay_udp_bad_why : udp_bad_why;   /* (handed over: the instance before found it) */
        at = ni.relay_udp_bad_at ? ni.relay_udp_bad_at : udp_bad_at;
    }
    uv_mutex_lock(&S.lock);
    S.path = path;
    S.net_ms = net;
    S.bad_why = why;
    S.bad_left_s = left;
    S.bad_at = at;
    if (!path) S.app_ms = -1;
    uv_mutex_unlock(&S.lock);
}

static void link_event(int state, bool back) {
    S.state = state;
    yc_msg *m = yc_msg_new(EV_LINK);
    m->i1 = state;
    m->i2 = back;
    push_event(m);
}

/* ---- libnpf's thread: noted, the transport woken ---- */

static void cb_log(void *user, int level, const char *line) { (void)user; if (level >= NPF_LEVEL_WARN || getenv("YCODE_NPF_DEBUG")) fprintf(stderr, "ycode npf: %s\n", line); }

static void cb_session(void *user, uint32_t session, int up, const char *info) {
    (void)user;
    if (getenv("YCODE_NPF_DEBUG")) fprintf(stderr, "ycode npf link: session %u %s %s\n", session, up ? "up" : "down", info ? info : "");
    uv_mutex_lock(&S.lock);
    if (up) { S.session = session; S.session_new = true; }
    else if (S.session == session) { S.session = 0; S.channel_gone = S.channel != 0; S.channel = 0; }
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

static void cb_service(void *user, int rc, uint32_t service, const char *body, const npf_slot *slots, size_t nslots, uint32_t channel) {
    (void)user; (void)service; (void)body; (void)slots; (void)nslots;
    if (getenv("YCODE_NPF_DEBUG")) fprintf(stderr, "ycode npf link: service rc %d channel %u\n", rc, channel);
    uv_mutex_lock(&S.lock);
    if (rc == NPF_OK) { S.channel = channel; S.channel_new = true; }
    else if (rc != NPF_EVERSION && rc != NPF_EFORBIDDEN && rc != NPF_EUNAVAIL && S.session) {
        /* transient (NPF_ESTATE: the session moving to another relay as it was asked; a timeout): asked again in a
         * second on this session (it stayed up; nothing else would ask, the window waiting for ever: 2026-12-15) */
        S.svc_retry = true;
    } else {
        yc_snprintf(S.status, sizeof S.status, rc == NPF_EVERSION ? "incompatible" : rc == NPF_EFORBIDDEN || rc == NPF_EUNAVAIL ? "no service" : "refused");
        if (rc == NPF_EVERSION || rc == NPF_EFORBIDDEN) S.failed = true;
    }
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

static void cb_channel_data(void *user, uint32_t channel, const void *buf, size_t len) {
    (void)user;
    uv_mutex_lock(&S.lock);
    if (channel == S.channel) yc_buf_append(&S.in, buf, len);
    else for (int t = 1; t < YC_CH_COUNT; t++) if (channel && S.xch[t] == channel) yc_buf_append(&S.xin[t], buf, len);
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

static void cb_writable(void *user, uint32_t channel) {
    (void)user;
    uv_mutex_lock(&S.lock);
    if (channel == S.channel || (channel && channel == S.xch[YC_CH_BULK])) S.writable = true;   /* (the bulk one: uploads) */
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

/* the host opens its other channels (terminal, bulk, prefetch) on the service: taken, by their tag */
static int cb_channel_open(void *user, uint32_t session, uint32_t service, uint32_t channel, int tag) {
    (void)user; (void)session; (void)service;
    if (tag <= YC_CH_MAIN || tag >= YC_CH_COUNT) return 0;
    uv_mutex_lock(&S.lock);
    S.xch[tag] = channel;
    uv_mutex_unlock(&S.lock);
    return 1;
}

static void cb_channel_closed(void *user, uint32_t channel) {
    (void)user;
    uv_mutex_lock(&S.lock);
    if (channel == S.channel) { S.channel = 0; S.channel_gone = true; }
    for (int t = 1; t < YC_CH_COUNT; t++) if (channel && S.xch[t] == channel) S.xch[t] = 0;
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

/* ---- the transport thread ---- */

static uint32_t chan;   /* the main channel as the transport thread knows it (0 down) */
static yc_wire_reader xrd[YC_CH_COUNT];   /* the other channels' readers (set up from the hello's choice) */
static int caps = -1;                     /* the core's hello's capability bits, -1 not yet: the other channels wait for it */

/* uploads (transport.md "客户端 → core"): a command's frame over YC_CH_BULK_FROM goes as CMD_UPLOAD on the host's bulk
 * channel (once it has opened it and the core said YC_CAP_UPLOAD), CMD_UPLOADED in its place on the main one: the small
 * commands behind it are not stuck behind its bytes; the core runs them in order all the same */
static yc_buf up_out;
static size_t up_at;
static uint32_t up_seq;
static unsigned long uploads;   /* (metrics) */
unsigned long yc_link_npf_uploads(void) { return uploads; }   /* (self tests; the transport thread writes it, a count read late is fine) */

static uint32_t bulk_channel(void) { uv_mutex_lock(&S.lock); uint32_t ch = S.xch[YC_CH_BULK]; uv_mutex_unlock(&S.lock); return ch; }

static bool up_late;   /* YCODE_UPLOAD_LATE (self tests): an upload's bytes held until the next ping, its claim first: the core waits */

static void flush_up(void) {
    if (up_late) return;
    uint32_t ch = up_at < up_out.len ? bulk_channel() : 0;
    while (ch && up_at < up_out.len) {
        size_t n = up_out.len - up_at;
        if (n > NPF_CHUNK) n = NPF_CHUNK;
        int rc = npf_channel_send(S.n, ch, up_out.p + up_at, n);
        if (rc != NPF_OK) return;   /* NPF_EBUSY: channel_writable comes; closing: the channel goes */
        up_at += n;
    }
    if (up_at == up_out.len) { up_out.len = 0; up_at = 0; }
}

static void flush_out(void) {
    while (chan && S.out_at < S.out.len) {
        size_t n = S.out.len - S.out_at;
        if (n > NPF_CHUNK) n = NPF_CHUNK;
        int rc = npf_channel_send(S.n, chan, S.out.p + S.out_at, n);
        if (rc == NPF_EBUSY) return;   /* channel_writable comes */
        if (rc != NPF_OK) return;      /* (closing: channel_closed comes) */
        S.out_at += n;
    }
    if (S.out_at == S.out.len) { S.out.len = 0; S.out_at = 0; }
}

static void write_msg(yc_msg *m) {
    size_t n = 0;
    char *f = yc_wire_encode(m, &n);
    yc_msg_free(m);
    if (!f) return;
    if (n > YC_CH_BULK_FROM && caps > 0 && (caps & YC_CAP_UPLOAD) && bulk_channel() && up_out.len - up_at + n <= NPF_SEND_MAX) {
        yc_msg *u = yc_msg_new(CMD_UPLOAD), *r = yc_msg_new(CMD_UPLOADED);
        u->seq = r->seq = (int)++up_seq;
        u->blob = f; u->nblob = n;   /* (handed over) */
        size_t un = 0, rn = 0;
        char *uf = yc_wire_encode(u, &un), *rf = yc_wire_encode(r, &rn);
        yc_msg_free(u); yc_msg_free(r);
        const char *late = getenv("YCODE_UPLOAD_LATE");   /* (self tests: "1" the first upload late; "drop" also the second never sent) */
        if (uf && rf && late && strstr(late, "drop") && up_seq == 2) { yc_buf_append(&S.out, rf, rn); uploads++; }
        else if (uf && rf) {
            yc_buf_append(&up_out, uf, un);
            yc_buf_append(&S.out, rf, rn);
            uploads++;
            if (late && up_seq == 1) up_late = true;
        } else S.dropped++;
        free(uf); free(rf);
        flush_up();
        flush_out();
        return;
    }
    if (S.out.len - S.out_at + n > NPF_SEND_MAX) { S.dropped++; free(f); return; }   /* the host takes nothing: dropped, counted */
    yc_buf_append(&S.out, f, n);
    free(f);
    flush_out();
}

static void send_hello(void) {
    if (!S.hello) return;
    yc_msg *h = yc_msg_clone(S.hello);
    free(h->s1);
    h->s1 = NULL;   /* (the helper's CMD_BRIDGE proved the token: core/clients.c) */
    write_msg(h);
}

static void on_wake_tx(uv_async_t *a) {
    (void)a;
    for (yc_msg *m = yc_queue_take_all(S.out_q), *nx; m; m = nx) {
        nx = m->next;
        m->next = NULL;
        if (m->kind == CMD_QUIT || m->kind == CMD_RAISE) { yc_msg_free(m); continue; }   /* never to a remote core */
        if (m->kind == CMD_HELLO) { if (S.hello) yc_msg_free(S.hello); S.hello = m; if (S.state == YC_LINK_UP) send_hello(); continue; }
        if (S.state != YC_LINK_UP && !S.ever_up) {
            if (S.nheld == NPF_HELD_MAX) { yc_msg *old = S.held; S.held = old->next; if (!S.held) S.held_tail = NULL; yc_msg_free(old); S.nheld--; S.dropped++; }
            if (S.held_tail) S.held_tail->next = m; else S.held = m;
            S.held_tail = m;
            S.nheld++;
            continue;
        }
        if (S.state != YC_LINK_UP && S.state != YC_LINK_STUCK) { S.dropped++; yc_msg_free(m); continue; }   /* (STUCK: connected, answering late: still sent) */
        write_msg(m);
    }
}

static void on_frame(void *u, yc_msg *m) {
    (void)u;
    S.last_rx = now_s();
    if (S.state == YC_LINK_STUCK) link_event(YC_LINK_UP, false);
    if (m->kind == EV_HELLO && m->i1 == 0) {   /* the protocols do not meet, or this device was revoked: said, not tried again */
        uv_mutex_lock(&S.lock);
        S.failed = true;
        yc_snprintf(S.status, sizeof S.status, "%s", m->s1 && strstr(m->s1, "\"revoked\"") ? "revoked" : "incompatible");
        uv_mutex_unlock(&S.lock);
        yc_msg_free(m);
        return;
    }
    if (m->kind == EV_BYE) { yc_msg_free(m); return; }   /* the host's complete quit is not this window's */
    if (m->kind == EV_PONG && S.ping_at > 0) {   /* the status bar's response time: the window's ping, the remote core's answer */
        int ms = (int)((now_s() - S.ping_at) * 1000 + 0.5);
        S.ping_at = 0;
        uv_mutex_lock(&S.lock);
        S.app_ms = ms;
        uv_mutex_unlock(&S.lock);
    }
    if (m->kind == EV_HELLO && caps < 0) {   /* the other channels are compact / compressed as this hello chose, from their start */
        caps = m->seq;
        for (int t = 1; t < YC_CH_COUNT; t++) {
            yc_wire_reader_free(&xrd[t]);
            xrd[t].compact = (caps & YC_CAP_COMPACT) != 0;
            if (caps & YC_CAP_ZSTD) xrd[t].zd = yc_zc_decompressor();
        }
    }
    push_event(m);
}

static void on_npf_ev(uv_async_t *a) {
    (void)a;
    uv_mutex_lock(&S.lock);
    uint32_t session = S.session, channel = S.channel;
    bool session_new = S.session_new, channel_new = S.channel_new, gone = S.channel_gone, writable = S.writable, svc_retry = S.svc_retry;
    bool svc_due = S.svc_due;
    S.svc_retry = S.svc_due = false;
    S.session_new = S.channel_new = S.channel_gone = S.writable = false;
    yc_buf in = S.in;
    memset(&S.in, 0, sizeof S.in);
    yc_buf xin[YC_CH_COUNT];
    memset(xin, 0, sizeof xin);
    if (caps >= 0) for (int t = 1; t < YC_CH_COUNT; t++) { xin[t] = S.xin[t]; memset(&S.xin[t], 0, sizeof S.xin[t]); }
    uv_mutex_unlock(&S.lock);
    if (getenv("YCODE_NPF_DEBUG")) fprintf(stderr, "ycode npf link: ev session=%u new=%d channel=%u new=%d gone=%d in=%zu chan=%u state=%d\n", session, session_new, channel, channel_new, gone, in.len, chan, S.state);
    if (gone && chan) {   /* the channel or its session ended: down until a new session's service */
        chan = 0;
        caps = -1;
        uv_mutex_lock(&S.lock);
        for (int t = 1; t < YC_CH_COUNT; t++) { S.xch[t] = 0; yc_buf_free(&S.xin[t]); }
        uv_mutex_unlock(&S.lock);
        for (int t = 1; t < YC_CH_COUNT; t++) yc_wire_reader_free(&xrd[t]);
        yc_wire_reader_free(&S.rd);
        memset(&S.rd, 0, sizeof S.rd);
    S.rd.compact_after_hello = true;   /* (the core's frames are compact after its hello: proto/wire.h) */
        S.out.len = S.out_at = 0;
        up_out.len = up_at = 0;   /* (a new session is another connection of the core's: its uploads begin again) */
        set_status("waiting");
        if (S.state == YC_LINK_UP || S.state == YC_LINK_STUCK) link_event(YC_LINK_DOWN, false);
        else S.state = YC_LINK_DOWN;
    }
    if (session_new) S.svc_tries = 0;
    if (svc_retry && session && !chan && !session_new) {
        if (S.svc_tries < SVC_TRIES) { S.svc_tries++; uv_timer_start(&S.svc_again, on_svc_again, 1000, 0); }
        else set_status("refused");
    }
    if ((session_new || (svc_due && !chan)) && session) {   /* a session: the service asked for (again: svc_due) */
        uint32_t service = 0;
        set_status("asking");
        int rc = npf_service_open(S.n, session, "ycode", "ycode/1", NULL, cb_service, NULL, &service);
        if (getenv("YCODE_NPF_DEBUG")) fprintf(stderr, "ycode npf link: service asked rc %d\n", rc);
        if (rc != NPF_OK) set_status("refused");
    }
    if (channel_new && channel) {   /* the service accepted: up, the hello first */
        chan = channel;
        S.state = YC_LINK_UP;
        S.last_rx = now_s();
        set_status("connected");
        send_hello();
        for (yc_msg *m = S.held, *nx; m; m = nx) { nx = m->next; m->next = NULL; write_msg(m); }
        S.held = S.held_tail = NULL;
        S.nheld = 0;
        link_event(YC_LINK_UP, S.ever_up);
        uv_timer_start(&S.ping, on_ping, 300, uv_timer_get_repeat(&S.ping));   /* (the status bar's first response time soon, not a ping's interval later) */
        S.ever_up = true;
        on_wake_tx(NULL);
    }
    if (in.len && chan && !yc_wire_read(&S.rd, in.p, in.len, on_frame, NULL)) {   /* not frames: the channel closed, started again */
        npf_channel_close(S.n, chan);
        uv_mutex_lock(&S.lock);
        S.channel_gone = true;
        uv_mutex_unlock(&S.lock);
        uv_async_send(&S.npf_ev);
    }
    yc_buf_free(&in);
    bool caps_now = caps >= 0;
    for (int t = 1; t < YC_CH_COUNT && chan; t++) {   /* the other channels: each its own frames */
        if (xin[t].len && !yc_wire_read(&xrd[t], xin[t].p, xin[t].len, on_frame, NULL)) {
            npf_channel_close(S.n, chan);
            uv_mutex_lock(&S.lock);
            S.channel_gone = true;
            uv_mutex_unlock(&S.lock);
            uv_async_send(&S.npf_ev);
        }
        yc_buf_free(&xin[t]);
    }
    if (!caps_now && caps >= 0) uv_async_send(&S.npf_ev);   /* (the hello came in this turn: what waited on the others goes next) */
    if (writable) flush_out();
    flush_up();   /* (also once the host opened its bulk channel) */
}

static void on_ping(uv_timer_t *t) {
    (void)t;
    if (S.state != YC_LINK_UP && S.state != YC_LINK_STUCK) return;
    double quiet = now_s() - S.last_rx;
    if (quiet > NPF_DEAD / 3 && S.state == YC_LINK_UP) link_event(YC_LINK_STUCK, false);
    write_msg(yc_msg_new(CMD_PING));
    S.ping_at = now_s();
    if (up_late) { up_late = false; flush_up(); }
}

static void on_quit(uv_async_t *a) {
    (void)a;
    on_wake_tx(NULL);
    uv_timer_stop(&S.ping);
    uv_close((uv_handle_t *)&S.ping, NULL);
    uv_timer_stop(&S.quality);
    uv_close((uv_handle_t *)&S.quality, NULL);
    uv_timer_stop(&S.svc_again);
    uv_close((uv_handle_t *)&S.svc_again, NULL);
    uv_close((uv_handle_t *)&S.wake_tx, NULL);
    uv_close((uv_handle_t *)&S.quit, NULL);
    uv_close((uv_handle_t *)&S.npf_ev, NULL);
}

static void transport_main(void *arg) {
    (void)arg;
    uv_run(&S.loop, UV_RUN_DEFAULT);
    uv_loop_close(&S.loop);
}

void yc_link_npf_platform(const char *config, uint64_t number, const char *secret, const char *dir) {
    S.platform = true;
    free(S.config);
    S.config = yc_strdup(config ? config : "");
    S.number = number;
    yc_snprintf(S.secret, sizeof S.secret, "%s", secret ? secret : "");
    yc_snprintf(S.dir, sizeof S.dir, "%s", dir ? dir : "");
}

void yc_link_npf_target(const char *host, int port, const uint8_t psk[32], const char *dir) {
    S.platform = false;
    yc_snprintf(S.host, sizeof S.host, "%s", host ? host : "");
    S.port = port;
    memcpy(S.psk, psk, 32);
    yc_snprintf(S.dir, sizeof S.dir, "%s", dir ? dir : "");
}

static bool npf_link_start(yc_wake_fn wake) {
    static bool lock_made;
    if (!lock_made) { uv_mutex_init(&S.lock); lock_made = true; }
    S.wake = wake;
    S.in_q = yc_queue_new();
    S.out_q = yc_queue_new();
    S.state = YC_LINK_CONNECTING;
    S.ever_up = S.failed = false;
    S.hello = S.held = S.held_tail = NULL;
    S.nheld = 0;
    S.session = S.channel = 0;
    S.session_new = S.channel_new = S.channel_gone = S.writable = false;
    chan = 0;
    caps = -1;
    memset(&S.rd, 0, sizeof S.rd);
    S.rd.compact_after_hello = true;   /* (the core's frames are compact after its hello: proto/wire.h) */
    set_status("starting");
    yc_fs_mkdirs(S.dir, YC_FS_PRIVATE, NULL);
    npf_callbacks cb;
    npf_callbacks_init(&cb);
    cb.log = cb_log;
    cb.session = cb_session;
    cb.channel_data = cb_channel_data;
    cb.channel_writable = cb_writable;
    cb.channel_closed = cb_channel_closed;
    cb.channel_open = cb_channel_open;
    npf_setup su;
    npf_setup_init(&su);   /* (a direct instance that only calls: no listener of its own) */
    yc_platform pl;
    memset(&pl, 0, sizeof pl);
    const char *why = NULL;
    if (S.platform) {   /* CONTRACT.md 3: a node with no credential (no number): its pinned host keys survive a restart */
        if (!yc_platform_parse(S.config, strlen(S.config), &pl, &why)) { set_status("no platform"); S.failed = true; return true; }
        su.roots = (const uint8_t (*)[32])pl.roots;
        su.nroots = pl.nroots;
        su.serverlist = pl.serverlist;
        su.serverlist_len = pl.serverlist_len;
        su.no_hosted_trust = 1;
    }
    npf_options o;
    npf_options_init(&o);
    o.setup = &su;
    o.data_dir = S.dir;
    o.role = S.platform ? NPF_ROLE_NODE : NPF_ROLE_DIRECT;
    o.overrides = S.platform ? "remote_admin = off\n" : NULL;
    o.log_level = getenv("YCODE_NPF_DEBUG") ? NPF_LEVEL_DEBUG : NPF_LEVEL_WARN;
    o.cb = &cb;
    o.app_name = "ycode";
    o.flags = S.platform ? 0 : NPF_OPT_NO_SAVED_OBJECTS | NPF_OPT_NO_SAVED_SETTINGS;   /* (a platform node keeps its pinned keys, as the platform's e2e does) */
    char err[256] = "";
    if (getenv("YCODE_NPF_NO_BYPASS")) npf_udp_hook_set(npf_no_bypass, NULL);
    int crc = npf_create(&o, &S.n, err, sizeof err);
    yc_platform_free(&pl);
    if (crc != NPF_OK) { char st[300]; yc_snprintf(st, sizeof st, "libnpf: %s", err); set_status(st); S.failed = true; return true; }
    if (getenv("YCODE_NPF_UDP_BAD_MS") && atoi(getenv("YCODE_NPF_UDP_BAD_MS")) > 0 && udp_bad_until <= now_s()) udp_bad_until = now_s() + atoi(getenv("YCODE_NPF_UDP_BAD_MS")) / 1000.0;   /* (tests: a link starting with it) */
    if (udp_bad_until > now_s()) npf_relay_udp_bad_set(S.n, (int64_t)((udp_bad_until - now_s()) * 1000));   /* (before npf_start: at once) */
    npf_peer_opt po;
    npf_peer_opt_init(&po);
    if (S.platform) {   /* by number; the secret only the first time (libnpf tells a share code from a password) */
        po.target = NPF_TARGET_NUMBER;
        po.number = S.number;
        po.password = S.secret[0] ? S.secret : NULL;
    } else {
        po.target = NPF_TARGET_DIRECT;
        po.host = S.host;
        po.port = (uint16_t)S.port;
        po.psk = S.psk;
    }
    po.connect = NPF_CONNECT_KEEP;
    po.flags = NPF_CONFIGURED;
    if (npf_peer_create(S.n, &po, &S.peer, err, sizeof err) != NPF_OK) { char st[300]; yc_snprintf(st, sizeof st, "libnpf: %s", err); set_status(st); S.failed = true; }
    memset(S.psk, 0, sizeof S.psk);   /* (libnpf's now) */
    memset(S.secret, 0, sizeof S.secret);
    uv_loop_init(&S.loop);
    uv_async_init(&S.loop, &S.wake_tx, on_wake_tx);
    uv_async_init(&S.loop, &S.quit, on_quit);
    uv_async_init(&S.loop, &S.npf_ev, on_npf_ev);
    uv_timer_init(&S.loop, &S.ping);
    uv_timer_init(&S.loop, &S.quality);
    uv_timer_init(&S.loop, &S.svc_again);
    S.svc_tries = 0; S.svc_retry = false;
    uv_timer_start(&S.quality, on_quality, QUALITY_MS, QUALITY_MS);
    S.path = 0; S.net_ms = S.app_ms = -1; S.ping_at = 0;
    const char *pe = getenv("YCODE_LINK_PING_MS");
    uint64_t every = pe && atoi(pe) > 0 ? (uint64_t)atoi(pe) : NPF_PING;
    uv_timer_start(&S.ping, on_ping, every, every);
    uv_thread_create(&S.thread, transport_main, NULL);
    S.thread_on = true;
    if (!S.failed) { set_status("waiting"); npf_start(S.n); }
    return true;
}

static void free_list(yc_msg *m) { for (yc_msg *nx; m; m = nx) { nx = m->next; yc_msg_free(m); } }

static void npf_link_stop(void) {
    if (S.n) {
        npf_node_info ni;
        if (npf_node_get(S.n, &ni) == NPF_OK) {
            udp_bad_until = ni.relay_udp_bad_ms > 0 ? now_s() + ni.relay_udp_bad_ms / 1000.0 : 0;
            if (ni.relay_udp_bad_why) { udp_bad_why = ni.relay_udp_bad_why; udp_bad_at = ni.relay_udp_bad_at; }
        }
        npf_stop(S.n); npf_destroy(S.n); S.n = NULL;   /* (its callbacks end before it returns) */
    }
    if (S.thread_on) { uv_async_send(&S.quit); uv_thread_join(&S.thread); S.thread_on = false; }
    free_list(S.held);
    S.held = S.held_tail = NULL;
    if (S.hello) { yc_msg_free(S.hello); S.hello = NULL; }
    yc_queue_free(S.in_q);
    yc_queue_free(S.out_q);
    S.in_q = S.out_q = NULL;
    yc_buf_free(&S.out);
    S.out_at = 0;
    yc_buf_free(&up_out);
    up_at = 0;
    yc_buf_free(&S.in);
    yc_wire_reader_free(&S.rd);
    for (int t = 1; t < YC_CH_COUNT; t++) { yc_buf_free(&S.xin[t]); yc_wire_reader_free(&xrd[t]); S.xch[t] = 0; }
    S.state = YC_LINK_DOWN;
}

static void npf_link_send(yc_msg *m) {
    if (!S.thread_on) { yc_msg_free(m); return; }
    yc_queue_push(S.out_q, m);
    uv_async_send(&S.wake_tx);
}

static yc_msg *npf_link_take(void) { return S.in_q ? yc_queue_take_all(S.in_q) : NULL; }

static void npf_link_stats(yc_queue_stats *events, yc_queue_stats *commands) {
    if (events) { if (S.in_q) yc_queue_get_stats(S.in_q, events); else memset(events, 0, sizeof *events); }
    if (commands) { if (S.out_q) yc_queue_get_stats(S.out_q, commands); else memset(commands, 0, sizeof *commands); }
}

static int npf_link_state(void) { return S.state; }

const yc_link_impl YC_LINK_NPF = { npf_link_start, NULL, npf_link_stop, npf_link_send, npf_link_take, npf_link_stats, npf_link_state, NULL };
