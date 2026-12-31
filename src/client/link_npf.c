/* The link to a remote environment's core through libnpf (proto/link.h; docs/design/remote/transport.md "接法"): a
 * direct environment (plan 09 step 2: a host's address, port and pre-shared key; no platform) for now. libnpf makes
 * and keeps the session (Noise NNpsk0 over AnLiu, UDP; it mends itself after a network change and connects again
 * after a drop); this link asks the host for the "ycode" service (protocol "ycode/1") each time a session comes up,
 * and the service's main channel carries the frames both ways, as SSH's standard input and output do.
 *
 * Threads: libnpf's callbacks run on its instance's thread and only note what happened (under S.lock) and wake the
 * transport thread (a libuv loop of its own, as the other links have), which reads the frames, sends the commands
 * (npf_channel_send: a full channel, NPF_EBUSY, waits for channel_writable) and tells the UI (EV_LINK). The UI thread
 * never calls libnpf. Commands while down are dropped and counted, as with the other links.
 *
 * Two ways at most (docs/remote.md "离线直连"): the environment's own (WAY_MAIN: the platform, or its direct address) is
 * there for as long as the link is. A platform one down for BACKUP_AFTER gets a second beside it (WAY_BACKUP): an
 * instance that calls the host's kept LAN addresses, all at once. The first session up is used; on the backup, the
 * main one goes on trying, and the link moves back to it once its session is up. */
#include "base/util.h"
#include "os/fs.h"
#include "proto/link.h"
#include "proto/wire.h"
#include "proto/chan.h"
#include "proto/zc.h"
#include "proto/platform.h"
#include "proto/envroute.h"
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
#define NPF_DEAD 45.0             /* seconds with no frame although pinged: the session ended here (npf_session_end), called
                                   * again; 3 pings (YCODE_LINK_PING_MS in tests: 3 of those) */
#define NPF_SEND_MAX (32u << 20)  /* bytes of frames waiting for the channel: past it the oldest commands go (counted) */
#define NPF_CHUNK (1u << 20)      /* bytes handed to npf_channel_send at once (its most is NPF_CHANNEL_BUFFER) */
#define NPF_HELD_MAX 4096
#define BACKUP_AFTER 15000        /* ms down before the kept direct addresses are tried beside the platform (docs/remote.md
                                   * "离线直连"); YCODE_LINK_BACKUP_MS in tests */
#define BACK_CHECK 500            /* ms between looks whether what is on its way let the link move back to the platform */

/* a way to the host: an instance of libnpf and its session. Which one is used: S.way (the transport thread's; also under
 * lock, libnpf's threads read it). The callbacks' user is their way */
enum { WAY_MAIN, WAY_BACKUP, WAYS };
typedef struct {
    npf_t *n;                      /* NULL: none (the transport thread's once it runs) */
    uint32_t peers[YC_OFFLINE_ADDRS];
    int npeers;
    uint32_t session;              /* its session up now, 0 none (under lock) */
} npf_way;

typedef struct { int n, port; char host[YC_OFFLINE_ADDRS][64]; uint8_t psk[32]; char dir[1024]; } backup_target;

static struct {
    uv_thread_t thread;
    bool thread_on;
    uv_loop_t loop;
    uv_async_t wake_tx, quit, npf_ev;
    uv_timer_t ping, quality, svc_again;   /* svc_again: the service asked again on the session still up (svc_later) */
    uv_timer_t kick_t;             /* while down and someone looks (yc_link_npf_foreground): tried again each KICK_MS */
    uv_timer_t probe_t;            /* back from the background: the ping sent then must be answered within PROBE_MS */
    bool kick, fg;                 /* under lock: tried now asked (yc_link_npf_kick); the window in front, the app active */
    bool resume, renew;            /* under lock: back after AWAY_PROBE_S away (checked now); the network changed (sockets anew) */
    double away_s;                 /* ... how long it was away (under lock) */
    double bg_at;                  /* when it went to the background, 0 in front (under lock) */
    double probe_at;               /* the probe's ping sent then (transport thread), 0 none */
    int svc_tries;                 /* ... asked again on this session since it last had the channel (the transport thread) */
    bool svc_retry;                /* ... one due (under lock: libnpf's thread sets it) */
    bool svc_due;                  /* ... its timer came: asked now (under lock) */
    /* the reconnects measured (docs/remote.md "重连"; the transport thread): when the link started, went down, its
     * session came up, the service was asked for, its channel came, the core's hello; 0 not yet */
    double t_start, t_down, t_session, t_asked, t_channel;
    bool hello_due;                /* the core's hello not come yet on this channel: its time logged when it does */
    int path_seen;                 /* the path last logged (NPF_PATH_*), 0 none */
    yc_link_npf_counts counts;
    double ping_at;                /* the ping in flight sent then (its pong: the response time), 0 none (transport thread) */
    npf_way ways[WAYS];
    int way;                       /* WAY_*: the one in use (written by the transport thread, under lock) */
    uv_timer_t backup_t;           /* down since BACKUP_AFTER: the backup made */
    uv_timer_t back_t;             /* on the backup with the main one up: moved back once nothing is on its way */
    backup_target backup;          /* under lock: the kept direct addresses, n 0 none */
    yc_queue *in_q, *out_q;
    yc_wake_fn wake;
    yc_wire_reader rd;
    yc_msg *hello, *held, *held_tail;
    int nheld;
    int state;                     /* YC_LINK_* (written by the transport thread) */
    bool ever_up, failed;
    double last_rx;
    yb_buf out;                    /* frames not yet taken by the channel (transport thread) */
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
    yb_buf in;                     /* the channel's bytes not yet read */
    uint32_t xch[YC_CH_COUNT];     /* the host's other channels (terminal, bulk, prefetch: proto/chan.h), by tag; [0] unused */
    yb_buf xin[YC_CH_COUNT];       /* their bytes not yet read */
    char status[256];
    int path, net_ms, app_ms;      /* the status bar's (yc_link_npf_quality): NPF_PATH_*, the transport's round trip, the
                                    * core's answer to a ping; 0 / -1 not known */
    int bad_why, bad_left_s;       /* ... the UDP relay found unreliable: its signs, the seconds before UDP is tried again */
    int64_t bad_at;
} S;

static double now_s(void) { return (double)uv_hrtime() / 1e9; }
static npf_t *cur(void) { return S.ways[S.way].n; }   /* the instance in use (the transport thread) */
static bool on_platform(void) { return S.platform && S.way == WAY_MAIN; }

/* libnpf found the UDP relay unreliable (its binds answered, the data lost: patch 0003): this window's next links, to
 * any environment, start on the WS relay until then, not losing a session's data again first. The window process's
 * own (the UI thread: start and stop) */
static double udp_bad_until;
static int udp_bad_why;            /* ... the signs that made it (NPF_UDPBAD_* bits), when (Unix s): the status bar's card */
static int64_t udp_bad_at;

static void lock_init(void) {   /* (the UI thread's: the link's target or its start, whichever comes first) */
    static bool made;
    if (!made) { uv_mutex_init(&S.lock); made = true; }
}

static void set_status(const char *t) { uv_mutex_lock(&S.lock); yb_snprintf(S.status, sizeof S.status, "%s", t); uv_mutex_unlock(&S.lock); }

void yc_link_npf_status(char *out, size_t cap, bool *failed) {
    uv_mutex_lock(&S.lock);
    yb_snprintf(out, cap, "%s", S.status);
    if (failed) *failed = S.failed;
    uv_mutex_unlock(&S.lock);
}

static void (*tools)(const yc_msg *m);   /* (yc_link_npf_tools) */
void yc_link_npf_tools(void (*on)(const yc_msg *m)) { tools = on; }

static void push_event(yc_msg *m) { if (yc_queue_push(S.in_q, m) && S.wake) S.wake(); }

/* the status bar's: how the session goes now (direct: a link without a platform), its round trips (-1 not known) */
void yc_link_npf_udp_bad(int *why, int64_t *at, int *left_s) {
    uv_mutex_lock(&S.lock);
    if (why) *why = S.bad_why;
    if (at) *at = S.bad_at;
    if (left_s) *left_s = S.bad_left_s;
    uv_mutex_unlock(&S.lock);
}

void yc_link_npf_counts_get(yc_link_npf_counts *out) {
    uv_mutex_lock(&S.lock);
    *out = S.counts;
    uv_mutex_unlock(&S.lock);
}

static void count(unsigned *what) { uv_mutex_lock(&S.lock); (*what)++; uv_mutex_unlock(&S.lock); }

static int ms_since(double t) { return t > 0 ? (int)((now_s() - t) * 1000 + 0.5) : -1; }

static const char *path_name(int path) {
    if (!path) return "none";
    if (!on_platform()) return "direct";
    return path == NPF_PATH_DIRECT ? "p2p" : path == NPF_PATH_UDP_RELAY ? "udp relay" : path == NPF_PATH_WS_RELAY ? "ws relay" : "?";
}

void yc_link_npf_quality(int *path, bool *platform, int *net_ms, int *app_ms) {
    uv_mutex_lock(&S.lock);
    if (path) *path = S.path;
    if (platform) *platform = on_platform();
    if (net_ms) *net_ms = S.net_ms;
    if (app_ms) *app_ms = S.app_ms;
    uv_mutex_unlock(&S.lock);
}

static void on_ping(uv_timer_t *t);

/* tried now (docs/remote.md "重连"): libnpf retries a lost session itself, its delays doubling to 2 minutes (only a
 * change of addresses or a suspended process resets them). Nobody waits that long at a window in front or an app in
 * use: they try now (a "try again", the app coming to the front, the window focused) and while down every KICK_MS
 * (+-25 %), only while someone looks, so a fleet of devices in the background does not storm the platform */
#define KICK_MS 15000
void yc_link_npf_kick(void) {
    if (!S.thread_on) return;
    uv_mutex_lock(&S.lock);
    S.kick = true;
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

/* the app back in front after this long away: its link is checked at once (a phone suspended it: the NAT's mapping, the
 * platform's connection and the core's side may all be gone while the session still looks up here) */
#define AWAY_PROBE_S 3.0
#define AWAY_RENEW_S 20.0   /* ... down after this long away: libnpf's sockets and signaling opened anew, not reused */
#define PROBE_MS 2500       /* the check's ping answered within this, or the session is given up on and called again */
#define START_QUIET_S 5.0   /* a link this new is still starting: "try now" does not open its sockets again */

void yc_link_npf_foreground(bool on) {
    if (!S.thread_on) return;
    uv_mutex_lock(&S.lock);
    bool changed = S.fg != on;
    S.fg = on;
    if (changed && on) {
        S.kick = true;
        if (S.bg_at > 0 && now_s() - S.bg_at >= AWAY_PROBE_S) { S.resume = true; S.away_s = now_s() - S.bg_at; }
        S.bg_at = 0;
    } else if (changed) S.bg_at = now_s();
    uv_mutex_unlock(&S.lock);
    if (changed) uv_async_send(&S.npf_ev);
}

/* the device's network changed (the app's path monitor: Wi-Fi <-> cellular, a VPN): libnpf's sockets and signaling anew */
void yc_link_npf_network_changed(void) {
    if (!S.thread_on) return;
    uv_mutex_lock(&S.lock);
    S.renew = true;
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

/* the check after the background: nothing since its ping -- the session given up on, everything opened anew */
static void close_local(void);
static uint32_t chan;   /* (defined with the transport thread's below: a tentative one here) */
static void on_probe(uv_timer_t *t) {
    (void)t;
    if (!S.probe_at) return;
    bool heard = S.last_rx >= S.probe_at;
    S.probe_at = 0;
    if (heard || !chan) return;
    count(&S.counts.dead);
    uv_mutex_lock(&S.lock);
    uint32_t session = S.session;
    S.renew = true;
    uv_mutex_unlock(&S.lock);
    fprintf(stderr, "ycode npf link: back from the background, nothing in %d ms: its session ended, opened anew\n", PROBE_MS);
    close_local();
    if (session) npf_session_end(cur(), session);
    uv_async_send(&S.npf_ev);
}

static void on_kick_t(uv_timer_t *t) { (void)t; yc_link_npf_kick(); }

/* the service asked again on the session still up: its channel ended (the core closed this device's connection: a link
 * quiet past its REMOTE_DEAD while libnpf mended the session, 2026-12-17; the window's own close of a broken channel), or
 * a transient refusal (NPF_ESTATE: the session moving to another relay; a timeout). Nothing else would ask: libnpf brings
 * no new session while this one is up. Each time later, SVC_FIRST_MS doubling to SVC_MAX_MS, for as long as the session
 * lasts (a new one asks at once) */
#define SVC_FIRST_MS 500
#define SVC_MAX_MS 8000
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
    npf_t *main_n = S.ways[WAY_MAIN].n;
    if (session && cur() && npf_session_get(cur(), session, &si) == NPF_OK) { path = si.path; net = si.srtt_ms; }
    if (main_n && npf_node_get(main_n, &ni) == NPF_OK && ni.relay_udp_bad_ms > 0) {
        left = (int)(ni.relay_udp_bad_ms / 1000);
        why = ni.relay_udp_bad_why ? ni.relay_udp_bad_why : udp_bad_why;   /* (handed over: the instance before found it) */
        at = ni.relay_udp_bad_at ? ni.relay_udp_bad_at : udp_bad_at;
    }
    if (path && path != S.path_seen) {   /* (the logs: when it moved, e.g. a punch's P2P after the relay) */
        fprintf(stderr, "ycode npf link: path %s%s%s, %d ms after the start\n", S.path_seen ? path_name(S.path_seen) : "", S.path_seen ? " -> " : "",
                path_name(path), ms_since(S.t_start));
        S.path_seen = path;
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

static bool in_use(const void *user) { return user == &S.ways[S.way]; }   /* (under lock) the callback's way is the one in use */

static void cb_session(void *user, uint32_t session, int up, const char *info) {
    npf_way *w = user;
    if (getenv("YCODE_NPF_DEBUG")) fprintf(stderr, "ycode npf link: session %u %s %s\n", session, up ? "up" : "down", info ? info : "");
    uv_mutex_lock(&S.lock);
    if (up) {
        S.counts.sessions++;
        if (w == &S.ways[WAY_MAIN] || !w->session) w->session = session;   /* (the backup's: several addresses may answer, the first is it) */
    }
    else if (w->session == session) w->session = 0;
    if (!in_use(w)) ;   /* (noted: pick_way, on the transport thread) */
    else if (up) { S.session = session; S.session_new = true; }
    /* (|=: libnpf tells the channels' ends first, channel_closed set it and cleared S.channel; an = here lost it, and the
     * link stayed up on a channel that was gone, the next session's channel then read with this one's readers) */
    else if (S.session == session) { S.session = 0; S.channel_gone |= S.channel != 0; S.channel = 0; }
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

static void cb_service(void *user, int rc, uint32_t service, const char *body, const npf_slot *slots, size_t nslots, uint32_t channel) {
    (void)service; (void)body; (void)slots; (void)nslots;
    if (getenv("YCODE_NPF_DEBUG")) fprintf(stderr, "ycode npf link: service rc %d channel %u\n", rc, channel);
    uv_mutex_lock(&S.lock);
    if (!in_use(user)) { uv_mutex_unlock(&S.lock); return; }   /* (asked on the way left since) */
    if (rc == NPF_OK) { S.channel = channel; S.channel_new = true; }
    else {
        /* answered, not taken: asked again later on this session (svc_later; it stayed up and nothing else would ask, the
         * window waiting for ever: 2026-12-15) -- a transient refusal (NPF_ESTATE: the session moving to another relay
         * as it was asked; a timeout), or no service yet (NPF_EUNAVAIL: the host's helper starting again). Final, not
         * asked again: another protocol, or not allowed */
        S.svc_retry = true;
        if (rc == NPF_EVERSION || rc == NPF_EFORBIDDEN || rc == NPF_EUNAVAIL)
            yb_snprintf(S.status, sizeof S.status, rc == NPF_EVERSION ? "incompatible" : "no service");
        if ((rc == NPF_EVERSION || rc == NPF_EFORBIDDEN) && user == &S.ways[WAY_MAIN]) S.failed = true;   /* (the backup's: the platform may still say otherwise) */
    }
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

static void cb_channel_data(void *user, uint32_t channel, const void *buf, size_t len) {
    uv_mutex_lock(&S.lock);
    if (!in_use(user)) ;   /* (each instance numbers its channels itself) */
    else if (channel == S.channel) yb_buf_append(&S.in, buf, len);
    else for (int t = 1; t < YC_CH_COUNT; t++) if (channel && S.xch[t] == channel) yb_buf_append(&S.xin[t], buf, len);
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

static void cb_writable(void *user, uint32_t channel) {
    uv_mutex_lock(&S.lock);
    if (in_use(user) && (channel == S.channel || (channel && channel == S.xch[YC_CH_BULK]))) S.writable = true;   /* (the bulk one: uploads) */
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.npf_ev);
}

/* the host opens its other channels (terminal, bulk, prefetch) on the service: taken, by their tag */
static int cb_channel_open(void *user, uint32_t session, uint32_t service, uint32_t channel, int tag) {
    (void)session; (void)service;
    if (tag <= YC_CH_MAIN || tag >= YC_CH_COUNT) return 0;
    uv_mutex_lock(&S.lock);
    bool take = in_use(user);
    if (take) S.xch[tag] = channel;
    uv_mutex_unlock(&S.lock);
    return take;
}

static void cb_channel_closed(void *user, uint32_t channel) {
    uv_mutex_lock(&S.lock);
    if (in_use(user)) {
        if (channel == S.channel) { S.channel = 0; S.channel_gone = true; }
        for (int t = 1; t < YC_CH_COUNT; t++) if (channel && S.xch[t] == channel) S.xch[t] = 0;
    }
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
static yb_buf up_out;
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
        int rc = npf_channel_send(cur(), ch, up_out.p + up_at, n);
        if (rc != NPF_OK) return;   /* NPF_EBUSY: channel_writable comes; closing: the channel goes */
        up_at += n;
    }
    if (up_at == up_out.len) { up_out.len = 0; up_at = 0; }
}

static void flush_out(void) {
    while (chan && S.out_at < S.out.len) {
        size_t n = S.out.len - S.out_at;
        if (n > NPF_CHUNK) n = NPF_CHUNK;
        int rc = npf_channel_send(cur(), chan, S.out.p + S.out_at, n);
        if (rc == NPF_EBUSY) return;   /* channel_writable comes */
        if (rc != NPF_OK) return;      /* (closing: channel_closed comes) */
        S.out_at += n;
    }
    if (S.out_at == S.out.len) { S.out.len = 0; S.out_at = 0; }
}

static int file_seq;      /* the files' opening whose bytes went last (0 none) ... */
static bool file_bulk;    /* ... and where: the bulk channel */

static void write_msg(yc_msg *m) {
    size_t n = 0;
    bool file = m->kind == CMD_TOOLS && m->i1 == YC_TOOLS_BYTES && m->i2 == YC_TOOLCH_FILES;
    int seq = m->seq;
    char *f = yc_wire_encode(m, &n);
    yc_msg_free(m);
    if (!f) return;
    /* a file's bytes: on the bulk channel as they are, one after the other, behind every command (their window holds them:
     * proto/toolflow.h). The host opens that channel only when it has something for it: the opening's answer (proto/chan.c), so
     * it is here by now. Chosen once an opening: some there and some on the main one would overtake each other */
    if (file && file_seq != seq) { file_seq = seq; file_bulk = bulk_channel() != 0; }
    if (file && file_bulk) { yb_buf_append(&up_out, f, n); free(f); flush_up(); return; }
    if (n > YC_CH_BULK_FROM && caps > 0 && (caps & YC_CAP_UPLOAD) && bulk_channel() && up_out.len - up_at + n <= NPF_SEND_MAX) {
        yc_msg *u = yc_msg_new(CMD_UPLOAD), *r = yc_msg_new(CMD_UPLOADED);
        u->seq = r->seq = (int)++up_seq;
        u->blob = f; u->nblob = n;   /* (handed over) */
        size_t un = 0, rn = 0;
        char *uf = yc_wire_encode(u, &un), *rf = yc_wire_encode(r, &rn);
        yc_msg_free(u); yc_msg_free(r);
        const char *late = getenv("YCODE_UPLOAD_LATE");   /* (self tests: "1" the first upload late; "drop" also the second never sent) */
        if (uf && rf && late && strstr(late, "drop") && up_seq == 2) { yb_buf_append(&S.out, rf, rn); uploads++; }
        else if (uf && rf) {
            yb_buf_append(&up_out, uf, un);
            yb_buf_append(&S.out, rf, rn);
            uploads++;
            if (late && up_seq == 1) up_late = true;
        } else S.dropped++;
        free(uf); free(rf);
        flush_up();
        flush_out();
        return;
    }
    if (S.out.len - S.out_at + n > NPF_SEND_MAX) { S.dropped++; free(f); return; }   /* the host takes nothing: dropped, counted */
    yb_buf_append(&S.out, f, n);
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

static bool backup_no;   /* the core refused the hello that came the direct way */

static void on_frame(void *u, yc_msg *m) {
    (void)u;
    S.last_rx = now_s();
    if (S.state == YC_LINK_STUCK) link_event(YC_LINK_UP, false);
    if (m->kind == EV_HELLO && m->i1 == 0 && S.way == WAY_BACKUP) { backup_no = true; yc_msg_free(m); return; }   /* (let go below: the platform's word counts) */
    if (m->kind == EV_HELLO && m->i1 == 0) {   /* the protocols do not meet, or this device was revoked: said, not tried again */
        uv_mutex_lock(&S.lock);
        S.failed = true;
        yb_snprintf(S.status, sizeof S.status, "%s", m->s1 && strstr(m->s1, "\"revoked\"") ? "revoked" : "incompatible");
        uv_mutex_unlock(&S.lock);
        yc_msg_free(m);
        return;
    }
    if (m->kind == EV_TOOLS) { if (tools) tools(m); yc_msg_free(m); return; }
    if (m->kind == EV_BYE) { yc_msg_free(m); return; }   /* the host's complete quit is not this window's */
    if (m->kind == EV_PONG && S.ping_at > 0) {   /* the status bar's response time: the window's ping, the remote core's answer */
        int ms = (int)((now_s() - S.ping_at) * 1000 + 0.5);
        S.ping_at = 0;
        uv_mutex_lock(&S.lock);
        S.app_ms = ms;
        uv_mutex_unlock(&S.lock);
    }
    if (m->kind == EV_HELLO && S.hello_due) {   /* up again: how long it took, and where (docs/remote.md "重连") */
        S.hello_due = false;
        int total = ms_since(S.t_down);
        uv_mutex_lock(&S.lock);
        S.counts.last_up_ms = total;
        unsigned again = S.counts.channels - 1, reasked = S.counts.reasked;
        uv_mutex_unlock(&S.lock);
        double t0 = S.t_down;
        uv_mutex_lock(&S.lock);
        uint32_t session = S.session;
        uv_mutex_unlock(&S.lock);
        npf_session_info si;   /* (the path now: the quality timer's may not have run yet) */
        int path = session && npf_session_get(cur(), session, &si) == NPF_OK ? si.path : 0;
        char ses[24];
        if (S.t_session > 0) yb_snprintf(ses, sizeof ses, "+%d", (int)((S.t_session - t0) * 1000));
        else yb_snprintf(ses, sizeof ses, "kept");   /* (the same session: only its channel had ended) */
        fprintf(stderr, "ycode npf link: up in %d ms (session %s, service asked +%d, channel +%d, hello +%d; path %s; %s, %u asked again)\n", total,
                ses, S.t_asked > 0 ? (int)((S.t_asked - t0) * 1000) : -1, S.t_channel > 0 ? (int)((S.t_channel - t0) * 1000) : -1, total,
                path_name(path), again ? "again" : "first", reasked);
    }
    if ((m->kind == EV_HELLO || m->kind == EV_CAPS) && caps < 0) {   /* the other channels are compact / compressed as this hello
                                                                       * (or the early EV_CAPS) chose, from their start */
        caps = m->seq;
        for (int t = 1; t < YC_CH_COUNT; t++) {
            yc_wire_reader_free(&xrd[t]);
            xrd[t].compact = (caps & YC_CAP_COMPACT) != 0;
            if (caps & YC_CAP_ZSTD) xrd[t].zd = yc_zc_decompressor();
        }
    }
    if (m->kind == EV_CAPS) { yc_msg_free(m); return; }   /* (the link's own: nothing for the model) */
    push_event(m);
}

static bool asking;   /* a service request out on this session, its answer (cb_service) not come yet */

static void on_backup_t(uv_timer_t *t);
static void backup_later(void) {   /* down (or starting) on the platform: the backup's wait begins */
    const char *ms = getenv("YCODE_LINK_BACKUP_MS");
    if (S.platform) uv_timer_start(&S.backup_t, on_backup_t, ms && atoi(ms) > 0 ? (uint64_t)atoi(ms) : BACKUP_AFTER, 0);
}

static void channel_down(void) {   /* the main channel gone (the host's close, its session's end, the window's own): down */
    chan = 0;
    caps = -1;
    uv_mutex_lock(&S.lock);
    for (int t = 1; t < YC_CH_COUNT; t++) { S.xch[t] = 0; yb_buf_free(&S.xin[t]); }
    uv_mutex_unlock(&S.lock);
    for (int t = 1; t < YC_CH_COUNT; t++) yc_wire_reader_free(&xrd[t]);
    yc_wire_reader_free(&S.rd);
    memset(&S.rd, 0, sizeof S.rd);
    S.rd.compact_after_hello = true;   /* (the core's frames are compact after its hello: proto/wire.h) */
    S.out.len = S.out_at = 0;
    file_seq = 0;
    up_out.len = up_at = 0;   /* (another channel is another connection of the core's: its uploads begin again) */
    S.hello_due = false;
    S.t_down = now_s();
    S.t_session = S.t_asked = S.t_channel = 0;
    set_status("waiting");
    if (S.state == YC_LINK_UP || S.state == YC_LINK_STUCK) link_event(YC_LINK_DOWN, false);
    else S.state = YC_LINK_DOWN;
    backup_later();
}

/* the other way in use from here: its session, if up, is a new one to ask the service on (channel_down came first) */
static void use_way(int way) {
    uv_mutex_lock(&S.lock);
    S.way = way;
    S.path = 0;
    S.session = S.ways[way].session;
    S.session_new = S.session != 0;
    S.channel = 0;
    S.channel_new = S.channel_gone = S.writable = S.svc_retry = S.svc_due = false;
    for (int t = 1; t < YC_CH_COUNT; t++) { S.xch[t] = 0; yb_buf_free(&S.xin[t]); }
    yb_buf_free(&S.in);
    uv_mutex_unlock(&S.lock);
    asking = false;
    uv_timer_stop(&S.svc_again);
    S.path_seen = 0;   /* (the other way's: named by which is in use) */
}

/* the window gives the channel up (not frames; nothing for NPF_DEAD): closed here, all of the service's channels (libnpf
 * tells no channel_closed for a close of our own, so S.channel is cleared here, or nothing would ask again) */
static void close_local(void) {
    if (!chan) return;
    uv_mutex_lock(&S.lock);
    uint32_t x[YC_CH_COUNT];
    memcpy(x, S.xch, sizeof x);
    if (S.channel == chan) S.channel = 0;
    uv_mutex_unlock(&S.lock);
    for (int t = 1; t < YC_CH_COUNT; t++) if (x[t]) npf_channel_close(cur(), x[t]);
    npf_channel_close(cur(), chan);
    channel_down();
}

static void svc_later(void) {
    int ms = S.svc_tries >= 4 ? SVC_MAX_MS : SVC_FIRST_MS << S.svc_tries;
    if (ms > SVC_MAX_MS) ms = SVC_MAX_MS;
    S.svc_tries++;
    uv_timer_start(&S.svc_again, on_svc_again, (uint64_t)ms, 0);
}

/* ---- the two ways (the transport thread) ---- */

static void way_end(int w) {   /* its instance ended: it tells the host, its callbacks have ended when this returns */
    npf_way *x = &S.ways[w];
    if (x->n) { npf_stop(x->n); npf_destroy(x->n); }
    uv_mutex_lock(&S.lock);
    memset(x, 0, sizeof *x);
    uv_mutex_unlock(&S.lock);
}

static void callbacks(npf_callbacks *cb, npf_way *w) {
    npf_callbacks_init(cb);
    cb->user = w;
    cb->log = cb_log;
    cb->session = cb_session;
    cb->channel_data = cb_channel_data;
    cb->channel_writable = cb_writable;
    cb->channel_closed = cb_channel_closed;
    cb->channel_open = cb_channel_open;
}

/* still down: the kept direct addresses called beside the platform, all of them (which one this computer reaches is not
 * known: the host's list has its virtual interfaces' too), from the start again when only one was left (pick_way) */
static void on_backup_t(uv_timer_t *t) {
    (void)t;
    uv_mutex_lock(&S.lock);
    backup_target b = S.backup;
    bool failed = S.failed;
    uv_mutex_unlock(&S.lock);
    npf_way *w = &S.ways[WAY_BACKUP];
    if (chan || failed || !b.n || (w->n && w->npeers == b.n)) { memset(&b, 0, sizeof b); return; }
    if (S.way == WAY_BACKUP && S.session) { memset(&b, 0, sizeof b); backup_later(); return; }   /* (its service being asked for) */
    if (S.way == WAY_BACKUP) use_way(WAY_MAIN);
    way_end(WAY_BACKUP);
    yb_fs_mkdirs(b.dir, YB_FS_PRIVATE, NULL);
    npf_callbacks cb;
    callbacks(&cb, w);
    npf_setup su;
    npf_setup_init(&su);
    npf_options o;
    npf_options_init(&o);
    o.setup = &su;
    o.data_dir = b.dir;
    o.role = NPF_ROLE_DIRECT;
    o.log_level = getenv("YCODE_NPF_DEBUG") ? NPF_LEVEL_DEBUG : NPF_LEVEL_WARN;
    o.cb = &cb;
    o.app_name = "ycode";
    o.flags = NPF_OPT_NO_SAVED_OBJECTS | NPF_OPT_NO_SAVED_SETTINGS;
    char err[256] = "";
    if (npf_create(&o, &w->n, err, sizeof err) != NPF_OK) {
        w->n = NULL;
        fprintf(stderr, "ycode npf link: the offline direct way not started: %s\n", err);
        memset(&b, 0, sizeof b);
        backup_later();
        return;
    }
    for (int i = 0; i < b.n; i++) {
        npf_peer_opt po;
        npf_peer_opt_init(&po);
        po.target = NPF_TARGET_DIRECT;
        po.host = b.host[i];
        po.port = (uint16_t)b.port;
        po.psk = b.psk;
        po.connect = NPF_CONNECT_KEEP;
        po.flags = NPF_CONFIGURED;
        w->peers[i] = 0;
        npf_peer_create(w->n, &po, &w->peers[i], err, sizeof err);   /* (one refused, a name that is no address: the others) */
    }
    w->npeers = b.n;
    fprintf(stderr, "ycode npf link: not reached for %d ms, its offline direct key tried beside the platform (%d addresses, port %d)\n", ms_since(S.t_down), b.n, b.port);
    memset(&b, 0, sizeof b);
    npf_start(w->n);
}

static bool on_its_way(void) {   /* commands or an upload not yet taken by the channel: a move would lose them */
    return S.out_at < S.out.len || up_at < up_out.len;
}

static void on_back_t(uv_timer_t *t) { (void)t; uv_async_send(&S.npf_ev); }

/* which way: a session where there is none in use; the main one's as soon as it is up (the platform when it can be
 * reached: docs/design/remote/remote.md "离线直连"), once nothing sent is on its way. -> moved */
static bool pick_way(void) {
    uv_mutex_lock(&S.lock);
    uint32_t main_s = S.ways[WAY_MAIN].session, backup_s = 0;
    uv_mutex_unlock(&S.lock);
    npf_way *b = &S.ways[WAY_BACKUP];
    if (S.way == WAY_BACKUP && main_s) {
        if (chan && on_its_way()) { uv_timer_start(&S.back_t, on_back_t, BACK_CHECK, 0); return false; }
        fprintf(stderr, "ycode npf link: the platform reached again: moved back to it from the direct way\n");
        close_local();
        use_way(WAY_MAIN);
        way_end(WAY_BACKUP);
        return true;
    }
    if (S.way == WAY_MAIN && b->n && main_s && chan) { way_end(WAY_BACKUP); return false; }   /* (the platform came first) */
    if (S.way == WAY_MAIN && !main_s && !chan && b->n) {
        uint32_t all[YC_OFFLINE_ADDRS];
        size_t n = 0;   /* (asked, not only the one noted: that may have ended with another address's still up) */
        npf_session_info si;   /* the address that answered kept, the others not called any more */
        if (npf_session_list(b->n, all, YC_OFFLINE_ADDRS, &n) != NPF_OK) return false;
        backup_s = n ? all[0] : 0;
        if (!n || npf_session_get(b->n, backup_s, &si) != NPF_OK) return false;
        uv_mutex_lock(&S.lock);
        b->session = backup_s;
        uv_mutex_unlock(&S.lock);
        for (int i = 0; i < b->npeers; i++) if (b->peers[i] && b->peers[i] != si.peer) npf_peer_remove(b->n, b->peers[i]);
        b->peers[0] = si.peer;
        b->npeers = 1;
        fprintf(stderr, "ycode npf link: the direct way used while the platform is not reached\n");
        use_way(WAY_BACKUP);
        return true;
    }
    return false;
}

static void on_npf_ev(uv_async_t *a) {
    (void)a;
    pick_way();
    uv_mutex_lock(&S.lock);
    uint32_t session = S.session, channel = S.channel;
    bool session_new = S.session_new, channel_new = S.channel_new, gone = S.channel_gone, writable = S.writable, svc_retry = S.svc_retry;
    bool svc_due = S.svc_due, failed = S.failed, kick = S.kick, fg = S.fg, resume = S.resume, renew = S.renew;
    double away = S.away_s;
    S.kick = S.resume = S.renew = false;
    S.svc_retry = S.svc_due = false;
    S.session_new = S.channel_new = S.channel_gone = S.writable = false;
    yb_buf in = S.in;
    memset(&S.in, 0, sizeof S.in);
    yb_buf xin[YC_CH_COUNT];
    memset(xin, 0, sizeof xin);
    if (caps >= 0) for (int t = 1; t < YC_CH_COUNT; t++) { xin[t] = S.xin[t]; memset(&S.xin[t], 0, sizeof S.xin[t]); }
    uv_mutex_unlock(&S.lock);
    if (getenv("YCODE_NPF_DEBUG")) fprintf(stderr, "ycode npf link: ev session=%u new=%d channel=%u new=%d gone=%d in=%zu chan=%u state=%d\n", session, session_new, channel, channel_new, gone, in.len, chan, S.state);
    if (gone && chan && channel != chan) {   /* the channel or its session ended: down until a service again */
        fprintf(stderr, "ycode npf link: the channel ended%s, %d ms after it came\n", session ? " (its session still up: asked again)" : "", ms_since(S.t_channel));
        channel_down();
    }
    if (svc_retry || (channel_new && !channel)) asking = false;   /* (answered: a refusal, or a channel that ended at once) */
    if (session_new) {   /* a session: the service asked for at once, the delays from the start again */
        S.svc_tries = 0;
        asking = false;
        uv_timer_stop(&S.svc_again);
        S.t_session = now_s();
        fprintf(stderr, "ycode npf link: session %u up, %d ms after %s\n", session, ms_since(S.t_down), S.ever_up ? "it went down" : "the start");
    }
    if (!session) { asking = false; uv_timer_stop(&S.svc_again); }   /* (none to ask on: a new session's comes) */
    if (resume && chan && !failed) {   /* back from the background with the channel: is it still there? asked at once */
        write_msg(yc_msg_new(CMD_PING));
        S.ping_at = S.probe_at = now_s();
        uv_timer_start(&S.probe_t, on_probe, PROBE_MS, 0);
        fprintf(stderr, "ycode npf link: back after %.0f s away: checked\n", away);
    }
    if (resume && !chan && away >= AWAY_RENEW_S) renew = true;   /* (down and long away: nothing it holds is worth keeping) */
    npf_t *main_n = S.ways[WAY_MAIN].n, *backup_n = S.ways[WAY_BACKUP].n;
    if (renew && !failed && backup_n) npf_network_changed(backup_n);
    if (renew && !failed && main_n && !chan) {   /* sockets and signaling anew (nothing up to lose), then the host called */
        int rc = npf_network_changed(main_n);
        fprintf(stderr, "ycode npf link: opened anew (%s): rc %d\n", resume ? "back from the background" : "the network changed", rc);
        kick = false;
    } else if (renew && chan && main_n) {   /* up: libnpf moves the session to the new network itself, told now not on its timer */
        int rc = npf_network_changed(main_n);
        fprintf(stderr, "ycode npf link: the network changed while up: rc %d\n", rc);
    }
    if (kick && !failed && !chan && now_s() - S.t_start < START_QUIET_S && !S.ever_up) kick = false;   /* (still starting: let it) */
    if (kick && !failed && !chan) {   /* tried now: the service on the session there, or the session itself */
        count(&S.counts.kicks);
        if (session) {
            if (!asking) { uv_timer_stop(&S.svc_again); S.svc_tries = 0; svc_due = true; }
        } else {
            npf_node_info ni;
            bool offline = S.platform && npf_node_get(main_n, &ni) == NPF_OK && !ni.online;
            /* the platform not reached: its signaling waits out its own delay too; npf_network_changed tries both now
             * (the sockets opened again: nothing of this instance is up to lose) */
            npf_peer_info pi;
            uint32_t peer = S.ways[WAY_MAIN].peers[0];
            int own = npf_peer_get(main_n, peer, &pi) == NPF_OK ? pi.retry_in_ms : -1;   /* (libnpf's own retry: the logs) */
            int rc = offline ? npf_network_changed(main_n) : npf_peer_connect_now(main_n, peer);
            fprintf(stderr, "ycode npf link: tried now (%s): rc %d, libnpf's own retry was in %d ms\n", offline ? "the platform and the host" : "the host", rc, own);
            for (int i = 0; backup_n && i < S.ways[WAY_BACKUP].npeers; i++) if (S.ways[WAY_BACKUP].peers[i]) npf_peer_connect_now(backup_n, S.ways[WAY_BACKUP].peers[i]);
        }
    }
    bool need = session && !chan && !asking && !failed && !(channel_new && channel);
    if (need && (session_new || svc_due)) {
        uint32_t service = 0;
        set_status("asking");
        if (!session_new) count(&S.counts.reasked);
        S.t_asked = now_s();
        int rc = npf_service_open(cur(), session, "ycode", "ycode/1", NULL, cb_service, &S.ways[S.way], &service);
        if (getenv("YCODE_NPF_DEBUG")) fprintf(stderr, "ycode npf link: service asked rc %d\n", rc);
        if (rc == NPF_OK) asking = true;
        else { set_status("refused"); svc_later(); }   /* (NPF_ESTATE: the session going; a new one asks anew) */
    } else if (need && !uv_is_active((uv_handle_t *)&S.svc_again)) svc_later();
    if (channel_new && channel) {   /* the service accepted: up, the hello first */
        if (chan && chan != channel) channel_down();   /* (a channel before it not told gone: its readers not this one's) */
        asking = false;
        chan = channel;
        S.svc_tries = 0;
        uv_timer_stop(&S.svc_again);
        uv_timer_stop(&S.backup_t);
        S.state = YC_LINK_UP;
        S.last_rx = now_s();
        S.t_channel = now_s();
        S.hello_due = true;
        count(&S.counts.channels);
        set_status("connected");
        send_hello();
        for (yc_msg *m = S.held, *nx; m; m = nx) { nx = m->next; m->next = NULL; write_msg(m); }
        S.held = S.held_tail = NULL;
        S.nheld = 0;
        link_event(YC_LINK_UP, S.ever_up);
        uv_timer_start(&S.ping, on_ping, 300, uv_timer_get_repeat(&S.ping));   /* (the status bar's first response time soon, not a ping's interval later) */
        S.ever_up = true;
        on_wake_tx(NULL);
        if (S.way == WAY_MAIN && S.ways[WAY_BACKUP].n) way_end(WAY_BACKUP);   /* (the platform came first) */
    }
    bool broken = in.len && chan && !yc_wire_read(&S.rd, in.p, in.len, on_frame, NULL);
    yb_buf_free(&in);
    bool caps_now = caps >= 0;
    for (int t = 1; t < YC_CH_COUNT && chan && !broken; t++)   /* the other channels: each its own frames */
        if (xin[t].len && !yc_wire_read(&xrd[t], xin[t].p, xin[t].len, on_frame, NULL)) broken = true;
    for (int t = 1; t < YC_CH_COUNT; t++) yb_buf_free(&xin[t]);
    if (broken) {   /* not frames: the channel closed, the service asked again on this session */
        fprintf(stderr, "ycode npf link: not frames from the host: its channel closed, asked again\n");
        close_local();
        uv_async_send(&S.npf_ev);
    }
    if (backup_no) {   /* the direct way let go for good, the platform goes on being tried */
        backup_no = false;
        fprintf(stderr, "ycode npf link: refused on the direct way: only the platform from now\n");
        close_local();
        use_way(WAY_MAIN);
        way_end(WAY_BACKUP);
        uv_mutex_lock(&S.lock);
        memset(&S.backup, 0, sizeof S.backup);
        uv_mutex_unlock(&S.lock);
        uv_async_send(&S.npf_ev);
    }
    if (!caps_now && caps >= 0) uv_async_send(&S.npf_ev);   /* (the hello came in this turn: what waited on the others goes next) */
    bool keep = fg && !chan && !failed;   /* (tried again while down and looked at) */
    if (keep && !uv_is_active((uv_handle_t *)&S.kick_t)) uv_timer_start(&S.kick_t, on_kick_t, KICK_MS * 3 / 4 + uv_hrtime() / 1000 % (KICK_MS / 2), 0);
    else if (!keep) uv_timer_stop(&S.kick_t);
    if (writable) flush_out();
    flush_up();   /* (also once the host opened its bulk channel) */
}

static void on_ping(uv_timer_t *t) {
    (void)t;
    if (S.state != YC_LINK_UP && S.state != YC_LINK_STUCK) return;
    double quiet = now_s() - S.last_rx;
    double dead = (double)uv_timer_get_repeat(&S.ping) * 3 / 1000;   /* (NPF_DEAD at the 15 s pings) */
    if (quiet > dead && chan) {
        /* pinged, nothing for this long: the session given up on. A host gone without a word (its helper or its machine
         * ended) leaves libnpf's session up for its idle limit, 120 s, and a service asked on it is never answered: it
         * ends here, libnpf calls again (patch 0006) */
        count(&S.counts.dead);
        uv_mutex_lock(&S.lock);
        uint32_t session = S.session;
        uv_mutex_unlock(&S.lock);
        fprintf(stderr, "ycode npf link: nothing from the host for %.0f s although pinged: its session ended, called again\n", quiet);
        close_local();
        if (session) npf_session_end(cur(), session);
        uv_async_send(&S.npf_ev);
        return;
    }
    if (quiet > dead / 3 && S.state == YC_LINK_UP) link_event(YC_LINK_STUCK, false);
    write_msg(yc_msg_new(CMD_PING));
    S.ping_at = now_s();
    if (up_late) { up_late = false; flush_up(); }
}

/* The transport thread is the one that uses the instance, so it is the one that ends it (SC10: the UI thread did, while
 * this one could still be in a call on it): the last commands handed over, then the instance, then the loop's handles
 * (libnpf's callbacks wake npf_ev: they have ended once npf_destroy returns). The UI thread waits for the thread only */
static void on_quit(uv_async_t *a) {
    (void)a;
    on_wake_tx(NULL);
    if (S.ways[WAY_MAIN].n) {
        npf_node_info ni;
        if (npf_node_get(S.ways[WAY_MAIN].n, &ni) == NPF_OK) {
            udp_bad_until = ni.relay_udp_bad_ms > 0 ? now_s() + ni.relay_udp_bad_ms / 1000.0 : 0;
            if (ni.relay_udp_bad_why) { udp_bad_why = ni.relay_udp_bad_why; udp_bad_at = ni.relay_udp_bad_at; }
        }
    }
    way_end(WAY_BACKUP);
    way_end(WAY_MAIN);
    uv_timer_stop(&S.ping);
    uv_close((uv_handle_t *)&S.ping, NULL);
    uv_timer_stop(&S.quality);
    uv_close((uv_handle_t *)&S.quality, NULL);
    uv_timer_stop(&S.svc_again);
    uv_close((uv_handle_t *)&S.svc_again, NULL);
    uv_timer_stop(&S.kick_t);
    uv_close((uv_handle_t *)&S.kick_t, NULL);
    uv_timer_stop(&S.probe_t);
    uv_close((uv_handle_t *)&S.probe_t, NULL);
    uv_timer_stop(&S.backup_t);
    uv_close((uv_handle_t *)&S.backup_t, NULL);
    uv_timer_stop(&S.back_t);
    uv_close((uv_handle_t *)&S.back_t, NULL);
    uv_close((uv_handle_t *)&S.wake_tx, NULL);
    uv_close((uv_handle_t *)&S.quit, NULL);
    uv_close((uv_handle_t *)&S.npf_ev, NULL);
}

static void transport_main(void *arg) {
    (void)arg;
    uv_run(&S.loop, UV_RUN_DEFAULT);
    uv_loop_close(&S.loop);
}

void yc_link_npf_backup(const char *direct, const char *dir) {
    backup_target b;
    memset(&b, 0, sizeof b);
    b.n = yc_route_offline(direct, b.host, &b.port, b.psk);
    yb_snprintf(b.dir, sizeof b.dir, "%s", dir ? dir : "");
    lock_init();
    uv_mutex_lock(&S.lock);
    S.backup = b;
    uv_mutex_unlock(&S.lock);
    memset(&b, 0, sizeof b);
}

void yc_link_npf_platform(const char *config, uint64_t number, const char *secret, const char *dir) {
    yc_link_npf_backup(NULL, NULL);
    S.platform = true;
    free(S.config);
    S.config = yb_strdup(config ? config : "");
    S.number = number;
    yb_snprintf(S.secret, sizeof S.secret, "%s", secret ? secret : "");
    yb_snprintf(S.dir, sizeof S.dir, "%s", dir ? dir : "");
}

void yc_link_npf_target(const char *host, int port, const uint8_t psk[32], const char *dir) {
    yc_link_npf_backup(NULL, NULL);
    S.platform = false;
    yb_snprintf(S.host, sizeof S.host, "%s", host ? host : "");
    S.port = port;
    memcpy(S.psk, psk, 32);
    yb_snprintf(S.dir, sizeof S.dir, "%s", dir ? dir : "");
}

static bool npf_link_start(yc_wake_fn wake) {
    lock_init();
    S.wake = wake;
    S.in_q = yc_queue_new();
    S.out_q = yc_queue_new();
    S.state = YC_LINK_CONNECTING;
    memset(&S.counts, 0, sizeof S.counts);   /* (the UI thread's start: libnpf's and the transport's threads not running yet) */
    S.counts.last_up_ms = -1;
    S.t_start = S.t_down = now_s();
    S.t_session = S.t_asked = S.t_channel = 0;
    S.hello_due = false;
    S.path_seen = 0;
    asking = false;
    S.ever_up = S.failed = false;
    S.hello = S.held = S.held_tail = NULL;
    S.nheld = 0;
    memset(S.ways, 0, sizeof S.ways);
    S.way = WAY_MAIN;
    S.session = S.channel = 0;
    S.session_new = S.channel_new = S.channel_gone = S.writable = false;
    chan = 0;
    caps = -1;
    memset(&S.rd, 0, sizeof S.rd);
    S.rd.compact_after_hello = true;   /* (the core's frames are compact after its hello: proto/wire.h) */
    set_status("starting");
    yb_fs_mkdirs(S.dir, YB_FS_PRIVATE, NULL);
    npf_callbacks cb;
    npf_way *w = &S.ways[WAY_MAIN];
    callbacks(&cb, w);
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
    /* login_nat_wait off (libnpf patch 0009): the host called as soon as the platform is logged in, over the relay, the
     * NAT measured meanwhile and the direct path punched after (1.6 s sooner on a phone, docs/mobile.md) */
    o.overrides = S.platform ? "remote_admin = off\nlogin_nat_wait = 0\n" : NULL;
    o.log_level = getenv("YCODE_NPF_DEBUG") ? NPF_LEVEL_DEBUG : NPF_LEVEL_WARN;
    o.cb = &cb;
    o.app_name = "ycode";
    o.flags = S.platform ? 0 : NPF_OPT_NO_SAVED_OBJECTS | NPF_OPT_NO_SAVED_SETTINGS;   /* (a platform node keeps its pinned keys, as the platform's e2e does) */
    char err[256] = "";
    if (getenv("YCODE_NPF_NO_BYPASS")) npf_udp_hook_set(npf_no_bypass, NULL);
    int crc = npf_create(&o, &w->n, err, sizeof err);
    yc_platform_free(&pl);
    if (crc != NPF_OK) { char st[300]; yb_snprintf(st, sizeof st, "libnpf: %s", err); set_status(st); S.failed = true; return true; }
    if (getenv("YCODE_NPF_UDP_BAD_MS") && atoi(getenv("YCODE_NPF_UDP_BAD_MS")) > 0 && udp_bad_until <= now_s()) udp_bad_until = now_s() + atoi(getenv("YCODE_NPF_UDP_BAD_MS")) / 1000.0;   /* (tests: a link starting with it) */
    if (udp_bad_until > now_s()) npf_relay_udp_bad_set(w->n, (int64_t)((udp_bad_until - now_s()) * 1000));   /* (before npf_start: at once) */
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
    if (npf_peer_create(w->n, &po, &w->peers[0], err, sizeof err) != NPF_OK) { char st[300]; yb_snprintf(st, sizeof st, "libnpf: %s", err); set_status(st); S.failed = true; }
    w->npeers = 1;
    memset(S.psk, 0, sizeof S.psk);   /* (libnpf's now) */
    memset(S.secret, 0, sizeof S.secret);
    uv_loop_init(&S.loop);
    uv_async_init(&S.loop, &S.wake_tx, on_wake_tx);
    uv_async_init(&S.loop, &S.quit, on_quit);
    uv_async_init(&S.loop, &S.npf_ev, on_npf_ev);
    uv_timer_init(&S.loop, &S.ping);
    uv_timer_init(&S.loop, &S.quality);
    uv_timer_init(&S.loop, &S.svc_again);
    uv_timer_init(&S.loop, &S.kick_t);
    uv_timer_init(&S.loop, &S.probe_t);
    uv_timer_init(&S.loop, &S.backup_t);
    uv_timer_init(&S.loop, &S.back_t);
    backup_later();
    S.kick = S.fg = S.resume = S.renew = false;
    S.bg_at = S.away_s = S.probe_at = 0;
    S.svc_tries = 0; S.svc_retry = false;
    uv_timer_start(&S.quality, on_quality, QUALITY_MS, QUALITY_MS);
    S.path = 0; S.net_ms = S.app_ms = -1; S.ping_at = 0;
    const char *pe = getenv("YCODE_LINK_PING_MS");
    uint64_t every = pe && atoi(pe) > 0 ? (uint64_t)atoi(pe) : NPF_PING;
    uv_timer_start(&S.ping, on_ping, every, every);
    uv_thread_create(&S.thread, transport_main, NULL);
    S.thread_on = true;
    if (!S.failed) { set_status("waiting"); npf_start(w->n); }
    return true;
}

static void free_list(yc_msg *m) { for (yc_msg *nx; m; m = nx) { nx = m->next; yc_msg_free(m); } }

static void npf_link_stop(void) {
    if (S.thread_on) { uv_async_send(&S.quit); uv_thread_join(&S.thread); S.thread_on = false; }
    free_list(S.held);
    S.held = S.held_tail = NULL;
    if (S.hello) { yc_msg_free(S.hello); S.hello = NULL; }
    yc_queue_free(S.in_q);
    yc_queue_free(S.out_q);
    S.in_q = S.out_q = NULL;
    yb_buf_free(&S.out);
    S.out_at = 0;
    yb_buf_free(&up_out);
    up_at = 0;
    yb_buf_free(&S.in);
    yc_wire_reader_free(&S.rd);
    for (int t = 1; t < YC_CH_COUNT; t++) { yb_buf_free(&S.xin[t]); yc_wire_reader_free(&xrd[t]); S.xch[t] = 0; }
    memset(&S.backup, 0, sizeof S.backup);   /* (it has the host's key) */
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
