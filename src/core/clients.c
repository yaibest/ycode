/* The clients of this core and where each event goes (research/ycode-core拆分设计.html 4, 5, 12). In process there is
 * one client, id 1, the window's UI: its events go into the queue it drains (proto/link.h). A core of its own process
 * (`ycode --core`, yc_clients_listen) has a connection per client on the data folder's endpoint: the first frame must
 * be CMD_HELLO with the core's token (run/core.token), else the connection is closed; then it is a client (an id, a
 * bit) until it closes. yc_emit hands every event here: its recipients are its `to`, else its kind's audience
 * (proto/route.h), less the clients not connected; an event for nobody is dropped; one for several is encoded once.
 *
 * The resident process (batch 11, docs/design/product/tray-resident.md) has both: the tray in process, always id 1
 * (INPROC_ID), getting only the kinds its menu shows (yc_audience_tray) through the in-process queue, and the windows
 * as connections. The windows as the tray shows them (EV_CLIENTS): one that went without its goodbye (CMD_BYE) while
 * the core worked, one that does not answer (no frame for CLIENT_SILENT, or its window not taking what waits for it for
 * CLIENT_STUCK, as its pings say). */
#include "core/core_internal.h"
#include "core/remote/service.h"
#include "core/lanes.h"
#include "proto/route.h"
#include "proto/wire.h"
#include "proto/hold.h"
#include "proto/zc.h"
#include "proto/chan.h"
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
#define INPROC_ID 1u              /* a core process's client in process (the tray), when it has one */
static bool inproc;               /* a core process with a client in process too (yc_clients_listen's with_inproc) */
static struct { size_t routed, dropped, to_one; } st;
static uint32_t only;   /* while a client is greeted: everything goes to it alone (yc_route_only) */

void yc_route_only(uint32_t mask) { only = mask; }

static char *names[YC_CLIENTS + 1];   /* each client's name (its hello's s2): its window's state is kept under it */

uint32_t yc_clients_connected(void) { return connected; }

void yc_client_named(uint32_t id, const char *name) {
    if (id < 1 || id > YC_CLIENTS) return;
    free(names[id]);
    names[id] = name && *name ? yb_strdup(name) : NULL;
}

/* the ui_state key of a client's window: "window" for the local one (as before clients had names) */
char *yc_window_key(uint32_t id) {
    const char *n = id >= 1 && id <= YC_CLIENTS ? names[id] : NULL;
    return n && strcmp(n, "local") ? yb_printf("window:%s", n) : yb_strdup("window");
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

#define CLIENT_SEND_MAX (32u << 20)   /* bytes written to a local client and not yet taken, before the one being sent: past it the
                                       * client is stuck, closed (B8: one large frame, a picture, is not counted against it) */
/* a remote client's budget (transport.md "慢客户端不拖别人", YC_CLIENT_BACKLOG remote): past it nothing more is written to it,
 * its events held and merged (proto/hold.h) until it is under half again; it is closed when it took nothing for
 * REMOTE_DEAD seconds, or its hold is over YC_HOLD_MAX. Its backlog does not count for the agents' output (B7): an
 * agent is read on whatever a remote client's network does. YCODE_REMOTE_BACKLOG sets the budget in tests */
#define REMOTE_BACKLOG (4u << 20)
#define REMOTE_DEAD 60.0

#define CLIENT_SILENT 20.0   /* seconds with no frame from a window (its link pings each 5 s): it does not answer */
#define CLIENT_STUCK 30.0    /* seconds events waited for a window to take them (its pings say): it does not answer.
                              * YCODE_CLIENT_STUCK sets both in tests */

typedef struct conn {
    uv_pipe_t pipe;
    uv_shutdown_t shut;
    yc_wire_reader rd;
    uint32_t id;           /* 0 until its hello */
    size_t queued;
    bool closing, bye, raise_only, stuck;   /* said goodbye; a second launch only raising the window; does not answer */
    int64_t pid;           /* its process (its hello's i2), 0 not said */
    double last_rx;        /* when a frame last came (yb_now) */
    double drop_at;        /* YCODE_TEST_REMOTE_DROP (tests): closed then, as a link quiet past REMOTE_DEAD is; 0 not */
    int waited;            /* its last ping's i1: seconds its window has not taken what waits */
    /* batch 9: a remote client (its connection began with CMD_BRIDGE: the SSH bridge's, the remote host's helper's);
     * scope YC_SCOPE_LOCAL for a local one, else the grade it came in with (VIEW, FULL) */
    bool remote, refused;   /* refused: told why, its connection ending (nothing more read from it) */
    int scope;
    char route[8];         /* "ssh", "npf" ("" local) */
    char device[72];       /* the device's key fingerprint (npf), "" none */
    double last_input;     /* when it last sent a command that is the person's (not a ping, a subscription): notifications */
    yc_hold hold;          /* a remote one's events past its budget, merged */
    int notifier;          /* EV_NOTIFIER's i1 last sent to it, -1 none yet */
    bool compact;          /* its frames in the compact form (proto/wire.h), from after its EV_HELLO chose YC_CAP_COMPACT */
    yc_zc *zc;             /* its frames compressed (proto/zc.h), from after its EV_HELLO chose YC_CAP_ZSTD */
    /* channels (proto/chan.h): the remote host's helper's connection, records after its CMD_BRIDGE (i2 1); each channel its
     * own compression, its credit (bytes written, not yet handed to libnpf), what waits for credit, merged */
    bool mux;
    yc_chan_reader crd;
    yc_zc *zch[YC_CH_COUNT];
    size_t ch_used[YC_CH_COUNT];
    yc_hold ch_hold[YC_CH_COUNT];
    yc_chan_sticky sticky;
    size_t z_in, z_out;    /* bytes before and after (metrics) */
    double last_drain;     /* when a write to it last finished (yb_now) */
    /* uploads (transport.md "客户端 → core"): its large commands on the bulk channel, claimed in order on the main one */
    yc_wire_reader up_rd;
    struct { uint32_t id; char *f; size_t n; } ups[YC_UPLOADS];
    int nups;
    size_t up_bytes;
    uint32_t wait_id;      /* a CMD_UPLOADED whose upload has not come, 0 none: the main channel's bytes wait in held */
    double wait_at;
    double up_seen;        /* when bytes of an upload last came on the bulk channel: a slow one (a throttled relay) waits on */
    yb_buf held;
    struct conn *next;
} conn;
static struct { unsigned long uploads, waited, timed_out; } UP;   /* (metrics) */

static conn *conns;
static conn *by_id[YC_CLIENTS + 1];
static conn *client_conn(uint32_t id) { return id >= 1 && id <= YC_CLIENTS ? by_id[id] : NULL; }
static struct { size_t held, merged, closed; } RS;
static void notifiers(void);   /* remote backlog: events held, merged away, clients closed for it */
static void close_conn(conn *c);
static void resume(conn *c);   /* an upload's wait over */
static int remotes(void) { int n = 0; for (conn *c = conns; c; c = c->next) n += c->remote && !c->closing; return n; }
static uv_pipe_t server;
static char token[65];
static void (*on_gone)(void);   /* a client went (core/core.c: the last one gone, the core may end) */
static double alone_since;      /* when the last client went (yb_now), 0 while one is there or none ever went */
static double alone_for;        /* how long it was without one before the latest client came */

double yc_clients_alone_for(void) { return alone_for; }

typedef struct { int refs; size_t n; char data[]; } shared_frame;
typedef struct { uv_write_t w; shared_frame *f; conn *c; } wreq;

/* ---- remote clients (batch 9, docs/design/remote/remote.md) ---- */

#ifndef YCODE_VERSION_TEXT
#define YCODE_VERSION_TEXT "0.0.0-dev"
#endif
#ifndef YCODE_COMMIT_TEXT
#define YCODE_COMMIT_TEXT "nogit"
#endif
/* the build number: the version and the commit (CMake's), the same on every platform (yb_build_id is the executable's
 * size and time: this machine's "the file was replaced" only) */
const char *yc_build_number(void) { return YCODE_VERSION_TEXT "+" YCODE_COMMIT_TEXT; }

static int remotes(void);
static conn *client_conn(uint32_t id);

static uint64_t caps[YC_CLIENTS + 1];   /* each client's capability bits (its hello's ver) */
void yc_client_set_caps(uint32_t id, uint64_t c) { if (id >= 1 && id <= YC_CLIENTS) caps[id] = c; }
uint64_t yc_client_caps(uint32_t id) { return id >= 1 && id <= YC_CLIENTS ? caps[id] : 0; }

/* EV_HELLO's s1 (msg.h): what a client must know of this core's machine to show its paths and times */
char *yc_hello_about(uint32_t id) {
#ifdef _WIN32
    const char *os = "windows", *sep = "\\";
#elif defined(__APPLE__)
    const char *os = "macos", *sep = "/";
#else
    const char *os = "linux", *sep = "/";
#endif
    conn *c = client_conn(id);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "machine", yb_machine_id());
    char name[256];
    yc_computer_name(name, sizeof name, false);
    yyjson_mut_obj_add_strcpy(d, o, "name", name);
    yyjson_mut_obj_add_str(d, o, "os", os);
    yyjson_mut_obj_add_str(d, o, "sep", sep);
    yyjson_mut_obj_add_str(d, o, "home", yb_home_dir());
    yyjson_mut_obj_add_str(d, o, "build", yc_build_number());
    yyjson_mut_obj_add_bool(d, o, "remote", c && c->remote);
    yyjson_mut_obj_add_int(d, o, "scope", c ? c->scope : YC_SCOPE_LOCAL);
    yyjson_mut_obj_add_str(d, o, "route", c ? c->route : "");
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    char *out = yb_strdup(json ? json : "{}");
    free(json);
    return out;
}

/* the clients connected that are on this machine (in process: the one there is) */
uint32_t yc_clients_local(void) {
    uint32_t m = connected;
    for (conn *c = conns; c; c = c->next) if (c->id && c->remote) m &= ~yc_client_bit(c->id);
    return m;
}

/* the clients that may change things: this machine's windows, remote ones of "full" (not the tray, which shows no dialog) */
uint32_t yc_clients_full(void) {
    uint32_t m = listening && inproc ? connected & ~yc_client_bit(INPROC_ID) : connected;
    for (conn *c = conns; c; c = c->next) if (c->id && c->scope < YC_SCOPE_FULL) m &= ~yc_client_bit(c->id);
    return m;
}

const char *yc_client_name(uint32_t id) { return id >= 1 && id <= YC_CLIENTS && names[id] ? names[id] : ""; }

/* ---- the device table's side (remote/devices.c) ---- */
static const char *device_key(const conn *c) {
    const char *n = c->id >= 1 && c->id <= YC_CLIENTS ? names[c->id] : NULL;
    return c->device[0] && strcmp(c->device, "-") ? c->device : n ? n : "";
}
bool yc_clients_device_connected(const char *key) {
    for (conn *c = conns; c; c = c->next) if (c->id && c->remote && !c->closing && !strcmp(device_key(c), key)) return true;
    return false;
}
void yc_clients_device_scope(const char *key, int scope) {
    for (conn *c = conns; c; c = c->next) if (c->id && c->remote && !strcmp(device_key(c), key) && scope && scope < c->scope) {
        c->scope = scope;
#ifdef YC_HAVE_TOOLS
        if (scope < YC_SCOPE_FULL) yc_tools_client_lowered(c->id);
#endif
    }
}
void yc_clients_device_drop(const char *key) {
    for (conn *c = conns, *n; c; c = n) { n = c->next; if (c->id && c->remote && !strcmp(device_key(c), key)) close_conn(c); }
}
int yc_clients_remote_count(void) { return remotes(); }

bool yc_client_remote(uint32_t id) { conn *c = client_conn(id); return c && c->remote; }
int yc_client_scope(uint32_t id) { conn *c = client_conn(id); return c ? c->scope : YC_SCOPE_LOCAL; }   /* in process: local */

static void on_closed(uv_handle_t *h) {
    conn *c = h->data;
    yc_wire_reader_free(&c->rd);
    yc_hold_free(&c->hold);
    yc_zc_free(c->zc);
    yc_chan_reader_free(&c->crd);
    for (int i = 0; i < YC_CH_COUNT; i++) { yc_zc_free(c->zch[i]); yc_hold_free(&c->ch_hold[i]); }
    yc_wire_reader_free(&c->up_rd);
    for (int i = 0; i < c->nups; i++) free(c->ups[i].f);
    yb_buf_free(&c->held);
    free(c);
}

/* ---- the windows as the tray shows them (EV_CLIENTS) ---- */
static struct { int windows; bool lost; int lost_work; bool stuck; int64_t stuck_pid; bool sent; } W;

static void clients_said(void) {
    int windows = 0;
    bool stuck = false;
    int64_t pid = 0;
    for (conn *c = conns; c; c = c->next) {
        if (!c->id || c->closing || c->raise_only) continue;
        windows++;
        if (c->stuck && !stuck) { stuck = true; pid = c->pid; }
    }
    if (W.sent && windows == W.windows && stuck == W.stuck && pid == W.stuck_pid) return;
    W.windows = windows;
    W.stuck = stuck;
    W.stuck_pid = pid;
    W.sent = true;
    if (!listening || CORE.quitting) return;
    yc_msg *m = yc_msg_new(EV_CLIENTS);
    m->i1 = windows;
    m->i2 = W.lost;
    m->i3 = stuck;
    m->ver = (uint64_t)(stuck ? pid : 0);
    m->seq = W.lost_work;
    yc_emit(m);
}

static void clients_changed(void) { W.sent = false; clients_said(); }

/* Linux with logind (remote.md "衔接"): the user's linger off means the user's manager -- and a core started by
 * `systemd-run --user` with it -- may end when their last session does. Said once a run, to the first remote client */
static void linger_notice(uint32_t id) {
#if !defined(_WIN32) && !defined(__APPLE__)
    static bool told;
    if (told) return;
    told = true;
    const char *user = getenv("USER");
    if (!user || !*user) return;
    uv_fs_t st;
    bool logind = uv_fs_stat(NULL, &st, "/run/systemd/system", NULL) == 0;   /* (two stats, once a run) */
    uv_fs_req_cleanup(&st);
    if (!logind) return;
    char *path = yb_printf("/var/lib/systemd/linger/%s", user);
    bool linger = uv_fs_stat(NULL, &st, path, NULL) == 0;
    uv_fs_req_cleanup(&st);
    free(path);
    if (linger) return;
    yc_msg *t = yc_msg_new(EV_TOAST);
    t->s1 = yc_t("core-linger", user, NULL);
    t->i1 = 0;
    t->to = yc_client_bit(id);
    yc_emit(t);
#else
    (void)id;
#endif
}

/* Which remote client posts the system notifications (remote.md "衔接"): of those the person used within
 * YC_NOTIFY_RECENT, the latest; none of them used, every one. Each told when its part changes (EV_NOTIFIER). Local
 * windows take no part: they post as before, whatever a remote client did. */
static void notifiers(void) {
    if (!listening || CORE.quitting) return;
    double now = yb_now(), best = 0;
    conn *pick = NULL;
    for (conn *c = conns; c; c = c->next)
        if (c->id && c->remote && !c->closing && c->last_input && now - c->last_input < YC_NOTIFY_RECENT && c->last_input > best) { best = c->last_input; pick = c; }
    for (conn *c = conns; c; c = c->next) {
        if (!c->id || !c->remote || c->closing || c->raise_only) continue;
        int part = !pick || pick == c;
        if (part == c->notifier) continue;
        c->notifier = part;
        yc_msg *m = yc_msg_new(EV_NOTIFIER);
        m->i1 = part;
        m->to = yc_client_bit(c->id);
        yc_emit(m);
    }
}

/* each second (core.c's flush): which windows do not answer */
void yc_clients_tick(void) {
    if (!listening) return;
    static double limit;
    if (!limit) { const char *e = getenv("YCODE_CLIENT_STUCK"); limit = e && atof(e) > 0 ? atof(e) : -1; }
    double silent = limit > 0 ? limit : CLIENT_SILENT, waited = limit > 0 ? limit : CLIENT_STUCK, now = yb_now();
    for (conn *c = conns; c; c = c->next) {
        if (!c->id || c->closing || c->raise_only) continue;
        static double upload_wait;
        if (!upload_wait) { const char *e = getenv("YCODE_UPLOAD_WAIT"); upload_wait = e && atof(e) > 0 ? atof(e) : YC_UPLOAD_WAIT; }   /* (tests: shorter) */
        double since = c->up_seen > c->wait_at ? c->up_seen : c->wait_at;   /* (from its last bytes: 1 MB at 128 kbit/s is 70 s) */
        if (c->wait_id && now - since > upload_wait) {   /* its upload stopped coming: the command fails, said; the rest go on */
            UP.timed_out++;
            fprintf(stderr, "ycode core: client %u: upload %u: nothing of it for %.0f s: its command dropped\n", c->id, c->wait_id, upload_wait);
            yc_msg *t = yc_msg_new(EV_TOAST);
            t->s1 = yb_strdup(YC_T("core-upload-timeout"));
            t->i1 = 2;
            t->to = yc_client_bit(c->id);
            yc_emit(t);
            resume(c);
            if (c->closing) continue;
        }
        if (c->drop_at && now >= c->drop_at) {
            fprintf(stderr, "ycode core: remote client %u closed (YCODE_TEST_REMOTE_DROP)\n", c->id);
            close_conn(c);
            break;
        }
        if (c->remote && c->queued && now - c->last_drain > REMOTE_DEAD) {   /* took nothing for a minute: gone */
            RS.closed++;
            fprintf(stderr, "ycode core: remote client %u took nothing for %.0f s: closed\n", c->id, REMOTE_DEAD);
            close_conn(c);
            break;   /* (the list changed; the next tick sees the rest) */
        }
        bool stuck = now - c->last_rx > silent || c->waited >= waited;
        if (stuck != c->stuck) fprintf(stderr, "ycode core: client %u %s\n", c->id, stuck ? "does not answer" : "answers again");
        c->stuck = stuck;
    }
    clients_said();
    notifiers();   /* (one used a while ago is not the latest any more) */
}

/* CMD_RAISE: the windows but the one that asked come to the front */
void yc_clients_raise(uint32_t from, const char *args) {
    uint32_t to = 0;
    for (conn *c = conns; c; c = c->next) if (c->id && c->id != from && !c->closing && !c->raise_only) to |= yc_client_bit(c->id);
    if (!to) return;
    yc_msg *m = yc_msg_new(EV_RAISE);
    m->s1 = args && *args ? yb_strdup(args) : NULL;
    m->to = to;
    yc_emit(m);
}

/* CMD_QUIT from a client: every client is told to go (and not to start another core) */
void yc_clients_bye(void) {
    if (listening) yc_emit(yc_msg_new(EV_BYE));
}

bool yc_clients_inproc(void) { return inproc; }

static void close_conn(conn *c) {
    if (c->closing) return;
    c->closing = true;
    for (conn **pp = &conns; *pp; pp = &(*pp)->next) if (*pp == c) { *pp = c->next; break; }
    if (c->id) fprintf(stderr, "ycode core: client %u gone%s\n", c->id, c->bye || c->raise_only || CORE.quitting ? "" : " without a goodbye");
    if (c->id && c->zc && c->z_in) fprintf(stderr, "ycode core: client %u sent %zu bytes compressed to %zu (%.0f%%)\n", c->id, c->z_in, c->z_out, 100.0 * (double)c->z_out / (double)c->z_in);
    if (c->id && !c->bye && !c->raise_only && !CORE.quitting) {   /* crashed or killed: shown when there is work it left */
        int work = yc_core_work();
        if (work) { W.lost = true; W.lost_work = work; W.sent = false; }
    }
    if (c->id) {   /* a client gone: what it held goes with it */
        connected &= ~yc_client_bit(c->id);
        by_id[c->id] = NULL;
        yc_res_client_gone((int)c->id);
        yc_term_client_gone((int)c->id);
#ifdef YC_HAVE_TOOLS
        yc_tools_client_gone(c->id);
#endif
        yc_srvlink_client_gone((int)c->id);
        yc_client_named(c->id, NULL);
    }
    uv_close((uv_handle_t *)&c->pipe, on_closed);
    if (c->id && !yc_clients_count()) alone_since = yb_now();
    if (c->id) clients_said();
    if (c->id && c->remote) { notifiers(); yc_devices_gone(); }
    if (c->id && on_gone) on_gone();
}

static size_t remote_budget(void) {
    static size_t b;
    if (!b) { const char *e = getenv("YCODE_REMOTE_BACKLOG"); b = e && atol(e) > 0 ? (size_t)atol(e) : REMOTE_BACKLOG; }
    return b;
}

static void write_frame(conn *c, shared_frame *f);
static void write_record(conn *c, int ch, const yc_msg *m, const char *frame, size_t n);

/* a remote client under half its budget again: what was held goes, as far as the budget goes */
static void drain_hold(conn *c) {
    while (!c->closing && c->hold.head && c->queued < remote_budget()) {
        yc_msg *m = yc_hold_take(&c->hold);
        size_t n = 0;
        char *bytes = c->compact ? yc_wire_encode_compact(m, &n) : yc_wire_encode(m, &n);
        yc_msg_free(m);
        if (!bytes) continue;
        shared_frame *f = malloc(sizeof *f + n);
        if (!f) abort();
        f->refs = 1;
        f->n = n;
        memcpy(f->data, bytes, n);
        free(bytes);
        write_frame(c, f);
        if (--f->refs == 0) free(f);
    }
}

static void on_written(uv_write_t *w, int status) {
    wreq *r = (wreq *)w;
    conn *c = r->c;
    c->queued -= r->f->n;
    c->last_drain = yb_now();
    if (--r->f->refs == 0) free(r->f);
    free(r);
    if (status < 0 && !c->closing) { close_conn(c); return; }
    if (!c->closing && c->remote && c->hold.head && c->queued < remote_budget() / 2) drain_hold(c);
}

static void write_frame(conn *c, shared_frame *f) {
    shared_frame *mine = NULL;
    if (c->zc) {   /* compressed for it alone: its context holds what it was sent before */
        yb_buf z = { 0 };
        if (!yc_zc_put(c->zc, f->data, f->n, &z)) { yb_buf_free(&z); close_conn(c); return; }
        c->z_in += f->n;
        c->z_out += z.len;
        mine = malloc(sizeof *mine + z.len);
        if (!mine) abort();
        mine->refs = 1;
        mine->n = z.len;
        memcpy(mine->data, z.p, z.len);
        yb_buf_free(&z);
        f = mine;
    }
    wreq *r = calloc(1, sizeof *r);
    if (!r) abort();
    r->f = f;
    r->c = c;
    f->refs++;
    size_t before = c->queued;
    c->queued += f->n;
    if (!before) c->last_drain = yb_now();   /* (the wait for it to read starts now) */
    uv_buf_t b = uv_buf_init(f->data, (unsigned)f->n);
    if (uv_write(&r->w, (uv_stream_t *)&c->pipe, &b, 1, on_written) != 0) { c->queued -= f->n; f->refs--; free(r); if (mine && --mine->refs == 0) free(mine); close_conn(c); return; }
    if (mine && --mine->refs == 0) free(mine);   /* (the write holds it) */
    if (!c->remote && before > CLIENT_SEND_MAX) { fprintf(stderr, "ycode core: client %u does not read: closed\n", c->id); close_conn(c); }
}

static shared_frame *frame_of(const yc_msg *m, bool compact) {
    size_t n = 0;
    char *bytes = compact ? yc_wire_encode_compact(m, &n) : yc_wire_encode(m, &n);
    if (!bytes) return NULL;
    shared_frame *f = malloc(sizeof *f + n);
    if (!f) abort();
    f->refs = 1;   /* held here until every write is queued */
    f->n = n;
    memcpy(f->data, bytes, n);
    free(bytes);
    return f;
}

/* ---- the helper's connections: records on channels, each within its credit (proto/chan.h) ---- */

static void write_record(conn *c, int ch, const yc_msg *m, const char *frame, size_t n) {
    yb_buf z = { 0 };
    const char *payload = frame;
    size_t pn = n;
    if (c->zch[ch]) {
        if (!yc_zc_put(c->zch[ch], frame, n, &z)) { yb_buf_free(&z); close_conn(c); return; }
        c->z_in += n;
        c->z_out += z.len;
        payload = z.p;
        pn = z.len;
    }
    shared_frame *f = malloc(sizeof *f + 5 + pn);
    if (!f) abort();
    f->refs = 1;
    f->n = 5 + pn;
    yc_chan_head(f->data, ch, (uint32_t)pn);
    if (pn) memcpy(f->data + 5, payload, pn);
    yb_buf_free(&z);
    c->ch_used[ch] += pn;
    if (ch == YC_CH_BULK) yc_chan_wrote(&c->sticky, m, pn);
    yc_zc *keep = c->zc;
    c->zc = NULL;   /* (the record's bytes are compressed already) */
    write_frame(c, f);
    c->zc = keep;
    if (--f->refs == 0) free(f);
}

/* a frame for a helper's connection: on its channel, or held (merged) while the channel has no credit */
static void send_mux(conn *c, yc_msg *m, bool owned) {
    size_t n = 0;
    char *bytes = c->compact ? yc_wire_encode_compact(m, &n) : yc_wire_encode(m, &n);
    if (!bytes) { if (owned) yc_msg_free(m); return; }
    int ch = yc_chan_pick(&c->sticky, m, n);
    if (c->ch_hold[ch].head || (c->ch_used[ch] && c->ch_used[ch] + n > YC_CH_CREDIT_MAX)) {
        RS.held++;
        size_t merged = c->ch_hold[ch].merged;
        bool ok = yc_hold_push(&c->ch_hold[ch], owned ? m : yc_msg_clone(m));
        RS.merged += c->ch_hold[ch].merged - merged;
        free(bytes);
        if (!ok) { RS.closed++; fprintf(stderr, "ycode core: remote client %u holds too much: closed\n", c->id); close_conn(c); }
        return;
    }
    write_record(c, ch, m, bytes, n);
    free(bytes);
    if (owned) yc_msg_free(m);
}

static void drain_channel(conn *c, int ch) {
    while (!c->closing && c->ch_hold[ch].head && (!c->ch_used[ch] || c->ch_used[ch] < YC_CH_CREDIT_MAX / 2)) {
        yc_msg *m = yc_hold_take(&c->ch_hold[ch]);
        size_t n = 0;
        char *bytes = c->compact ? yc_wire_encode_compact(m, &n) : yc_wire_encode(m, &n);
        if (bytes) write_record(c, ch, m, bytes, n);
        free(bytes);
        yc_msg_free(m);
    }
}

/* the helper's records: the device's bytes (its frames), or a credit */
static void on_frame(void *u, yc_msg *m);

/* an upload's command run (its frame decoded); then what waited behind it */
static void run_upload(conn *c, int k) {
    char *f = c->ups[k].f;
    size_t n = c->ups[k].n;
    c->up_bytes -= n;
    memmove(&c->ups[k], &c->ups[k + 1], sizeof c->ups[0] * (size_t)(c->nups - k - 1));
    c->nups--;
    yc_msg *m = NULL;
    size_t used = 0;
    if (yc_wire_decode(f, n, &m, &used) == 1 && used == n && m->kind != CMD_UPLOAD && m->kind != CMD_UPLOADED) on_frame(c, m);
    else { yc_msg_free(m); close_conn(c); }
    free(f);
}

static void resume(conn *c) {   /* the wait over: the main channel's bytes held meanwhile read now */
    c->wait_id = 0;
    yb_buf held = c->held;
    memset(&c->held, 0, sizeof c->held);
    /* (the reader keeps the frames already in it from the read that stopped: they go first) */
    if (!c->closing && !yc_wire_read(&c->rd, held.len ? held.p : "", held.len, on_frame, c)) close_conn(c);
    if (c->wait_id) c->rd.stop = false;   /* waits again: what is left stays in the reader */
    yb_buf_free(&held);
}

static void on_upload(void *u, yc_msg *m) {
    conn *c = u;
    if (!c->closing && m->kind == CMD_TOOLS) { on_frame(c, m); return; }   /* (a file's bytes: in their own order, claimed by nothing) */
    if (c->closing || m->kind != CMD_UPLOAD || !m->blob || !m->nblob) { yc_msg_free(m); return; }
    while (c->nups && (c->nups == YC_UPLOADS || c->up_bytes + m->nblob > YC_UPLOAD_BYTES)) {   /* full: the oldest goes */
        c->up_bytes -= c->ups[0].n;
        free(c->ups[0].f);
        memmove(&c->ups[0], &c->ups[1], sizeof c->ups[0] * (size_t)(c->nups - 1));
        c->nups--;
    }
    c->ups[c->nups].id = (uint32_t)m->seq;
    c->ups[c->nups].f = m->blob;
    c->ups[c->nups].n = m->nblob;
    c->up_bytes += m->nblob;
    c->nups++;
    m->blob = NULL; m->nblob = 0;
    yc_msg_free(m);
    UP.uploads++;
    if (c->wait_id == c->ups[c->nups - 1].id) { run_upload(c, c->nups - 1); if (!c->closing) resume(c); }
}

/* CMD_UPLOADED on the main channel: its command now, or waited for */
static bool claim_upload(conn *c, uint32_t id) {
    for (int k = 0; k < c->nups; k++) if (c->ups[k].id == id) { run_upload(c, k); return true; }
    c->wait_id = id ? id : 1;
    c->wait_at = yb_now();
    c->rd.stop = true;   /* (the rest of this read waits in the reader: taken with the held bytes) */
    UP.waited++;
    fprintf(stderr, "ycode core: client %u: upload %u waited for\n", c->id, id);
    return false;
}

static void on_record(void *u, int ch, const char *p, size_t len) {
    conn *c = u;
    if (c->closing) return;
    if (ch == YC_CH_CREDIT) {
        int which = (unsigned char)p[0];
        uint32_t bytes = 0;
        for (int i = 0; i < 4; i++) bytes |= (uint32_t)(unsigned char)p[1 + i] << (8 * i);
        if (which >= YC_CH_COUNT || bytes > c->ch_used[which]) { close_conn(c); return; }
        c->ch_used[which] -= bytes;
        if (which == YC_CH_BULK) yc_chan_handed(&c->sticky, bytes);
        drain_channel(c, which);
        return;
    }
    if (ch == YC_CH_BULK) { c->up_seen = yb_now(); if (!yc_wire_read(&c->up_rd, p, len, on_upload, c)) close_conn(c); return; }
    if (ch != YC_CH_MAIN) return;
    if (c->wait_id) {   /* a command waits for its upload: what follows it waits too, in order */
        if (c->held.len + len > YC_UPLOAD_HELD) { fprintf(stderr, "ycode core: client %u: too much behind an upload: closed\n", c->id); close_conn(c); return; }
        yb_buf_append(&c->held, p, len);
        return;
    }
    if (!yc_wire_read(&c->rd, p, len, on_frame, c)) close_conn(c);
    if (c->wait_id) c->rd.stop = false;   /* (stopped at the claim: the frames after it stay in the reader until resume) */
}

static void deliver(yc_msg *m, uint32_t to) {
    shared_frame *plain = NULL, *compact_f = NULL;   /* each made once, when a recipient wants it */
    bool tried_plain = false, tried_small = false;
    for (uint32_t id = 1; id <= YC_CLIENTS; id++) {
        conn *c = by_id[id];
        if (!c || c->closing || !(to & yc_client_bit(id))) continue;
        if (c->mux) {   /* the helper's: channels and credits (its own budget; not the socket's) */
            send_mux(c, m, false);
            if ((m->kind == EV_HELLO || m->kind == EV_CAPS) && (m->seq & (YC_CAP_COMPACT | YC_CAP_ZSTD)) && !c->compact && !c->zch[0]) {   /* after its hello (or its early EV_CAPS) */
                c->compact = (m->seq & YC_CAP_COMPACT) != 0;
                for (int i = 0; i < YC_CH_COUNT && (m->seq & YC_CAP_ZSTD); i++) c->zch[i] = yc_zc_compressor();
                fprintf(stderr, "ycode core: client %u: channels%s%s\n", c->id, c->compact ? ", compact frames" : "", c->zch[0] ? ", compressed" : "");
            }
            continue;
        }
        if (c->remote && (c->hold.head || c->queued >= remote_budget())) {   /* over its budget: held, merged */
            RS.held++;
            size_t merged = c->hold.merged;
            bool ok = yc_hold_push(&c->hold, yc_msg_clone(m));
            RS.merged += c->hold.merged - merged;
            if (!ok) { RS.closed++; fprintf(stderr, "ycode core: remote client %u holds too much: closed\n", id); close_conn(c); }
            continue;
        }
        shared_frame *f;
        if (c->compact) { if (!tried_small) { compact_f = frame_of(m, true); tried_small = true; } f = compact_f; }
        else { if (!tried_plain) { plain = frame_of(m, false); tried_plain = true; } f = plain; }
        if (!f) continue;   /* (over YC_WIRE_MAX) */
        write_frame(c, f);
        if ((m->kind == EV_HELLO || m->kind == EV_CAPS) && c->remote && (m->seq & (YC_CAP_COMPACT | YC_CAP_ZSTD)) && !c->compact && !c->zc) {   /* after its hello (or EV_CAPS) */
            c->compact = (m->seq & YC_CAP_COMPACT) != 0;
            if (m->seq & YC_CAP_ZSTD) c->zc = yc_zc_compressor();
            fprintf(stderr, "ycode core: client %u:%s%s\n", c->id, c->compact ? " compact frames" : "", c->zc ? " compressed" : "");
        }
    }
    yc_msg_free(m);
    if (plain && --plain->refs == 0) free(plain);
    if (compact_f && --compact_f->refs == 0) free(compact_f);
}

static void on_shut(uv_shutdown_t *r, int status);

/* one message to one connection that may have no id yet (a refused hello's answer) */
static void send_now(conn *c, yc_msg *m) {
    size_t n = 0;
    char *bytes = yc_wire_encode(m, &n);
    yc_msg_free(m);
    if (!bytes) return;
    shared_frame *f = malloc(sizeof *f + n);
    if (!f) abort();
    f->refs = 1;
    f->n = n;
    memcpy(f->data, bytes, n);
    free(bytes);
    wreq *r = calloc(1, sizeof *r);
    if (!r) abort();
    r->f = f;
    r->c = c;
    c->queued += n;
    uv_buf_t b = uv_buf_init(f->data, (unsigned)n);
    if (uv_write(&r->w, (uv_stream_t *)&c->pipe, &b, 1, on_written) != 0) { c->queued -= n; free(f); free(r); }
}

/* a frame from a client: its hello (with the token) makes it one, then its commands are the core's as in process */
static void on_frame(void *u, yc_msg *m) {
    conn *c = u;
    if (c->closing || c->refused) { yc_msg_free(m); return; }
    c->last_rx = yb_now();
    if (c->id && m->kind == CMD_BYE) { c->bye = true; yc_msg_free(m); return; }   /* (its connection ends next) */
    if (c->id && c->mux && m->kind == CMD_UPLOADED) { uint32_t id = (uint32_t)m->seq; yc_msg_free(m); claim_upload(c, id); return; }
    if (m->kind == CMD_UPLOAD || m->kind == CMD_UPLOADED) { yc_msg_free(m); return; }   /* (not on another connection, not here) */
    if (c->id && m->kind == CMD_PING) c->waited = m->i1;
    if (!c->id && !c->remote && m->kind == CMD_BRIDGE) {   /* a remote client's connection: marked, then its own hello */
        bool ok = m->s1 && strlen(m->s1) == strlen(token) && (m->i1 == YC_SCOPE_VIEW || m->i1 == YC_SCOPE_FULL);
        unsigned diff = 0;
        for (size_t i = 0; ok && token[i]; i++) diff |= (unsigned)(m->s1[i] ^ token[i]);
        if (!ok || diff) { yc_msg_free(m); close_conn(c); return; }
        if (remotes() >= YC_REMOTE_CLIENTS) {   /* transport.md "上限": refused, said so */
            fprintf(stderr, "ycode core: a remote client refused: %d already\n", YC_REMOTE_CLIENTS);
            yc_msg_free(m); close_conn(c); return;
        }
        c->remote = true;
        c->scope = m->i1;
        if (m->i2 & 1) { c->mux = true; c->rd.stop = true; }   /* records follow (proto/chan.h): on_read takes the rest */
        yb_snprintf(c->route, sizeof c->route, "%s", m->s2 ? m->s2 : "ssh");
        yb_snprintf(c->device, sizeof c->device, "%s", m->s3 ? m->s3 : "");
        yc_core_superseded(m->s4, m->i3 == YC_BRIDGE_TAKE_OVER);
        yc_msg_free(m);
        return;
    }
    if (c->id && !yc_scope_allows(c->scope, m->kind)) {   /* not its grade (a "view" device's change, a remote quit): refused */
        if (m->kind == CMD_TOOLS) {   /* (its page says it: no toast) */
            if (m->i1 == YC_TOOLS_OPEN) {
                yc_msg *t = yc_msg_new(EV_TOOLS);
                t->i1 = YC_TOOLS_REFUSED; t->i2 = m->i2; t->i3 = YC_TOOLNO_SCOPE; t->seq = m->seq;
                t->to = yc_client_bit(c->id);
                yc_emit(t);
            }
            yc_msg_free(m);
            return;
        }
        if (m->kind != CMD_QUIT && m->kind != CMD_RAISE) {   /* (the person told; a remote link never sends those two) */
            yc_msg *t = yc_msg_new(EV_TOAST);
            t->s1 = yb_strdup(YC_T("core-remote-refused"));
            t->i1 = 2;
            t->to = yc_client_bit(c->id);
            yc_emit(t);
        }
        fprintf(stderr, "ycode core: client %u may not send command %d: refused\n", c->id, m->kind);
        yc_msg_free(m);
        return;
    }
    if (c->id && c->remote && m->kind != CMD_PING && m->kind != CMD_SUB && m->kind != CMD_UNSUB && m->kind != CMD_TERM_ACK && m->kind != CMD_UI_STATE_SAVE && m->kind != CMD_TOOLS)
        { bool first = c->last_input == 0 || yb_now() - c->last_input > 5; c->last_input = yb_now(); if (first) notifiers(); }   /* the person at that client: notifications go to the latest (notifiers) */
    if (!c->id) {
        /* the token, compared whole (not stopping at the first difference); a bridged connection proved it already in its
         * CMD_BRIDGE (the remote host's helper's devices do not know it) */
        bool ok = m->kind == CMD_HELLO && (c->remote || (m->s1 && strlen(m->s1) == strlen(token)));
        unsigned diff = 0;
        for (size_t i = 0; ok && !c->remote && token[i]; i++) diff |= (unsigned)(m->s1[i] ^ token[i]);
        uint32_t id = 0;
        /* the free id after the last one given, round the ring: a task or a reply still going to a client that went (its
         * id kept in the task, in a queued message's `to`) does not reach the next one to connect, which took another */
        static uint32_t last_id;
        for (uint32_t i = 1; ok && !diff && i <= YC_CLIENTS && !id; i++) {
            uint32_t k = (last_id + i - 1) % YC_CLIENTS + 1;
            if (!by_id[k] && !(inproc && k == INPROC_ID)) id = k;   /* (the tray's is kept) */
        }
        if (id) last_id = id;
        if (!ok || diff || !id) { yc_msg_free(m); close_conn(c); return; }   /* not ours (or one too many) */
        /* a window of another build (an update): this core ends once it has nothing to do, and the windows come back to a
         * new one (research/ycode-core拆分设计.html 10) -- if it is this core that is out of date (its executable on disk
         * changed since it started): a window still running the old build must not make the new core go. One that speaks
         * another protocol cannot be served meanwhile */
        /* the protocol's range: the client's [i3 (0: i1), i1] meets this core's [YC_PROTO_MIN, YC_PROTO_VERSION] (transport.md
         * "会话层"); a remote client of another build is normal (libnpf's route), it never makes the core retire */
        int lo = m->i3 > 0 ? m->i3 : m->i1, hi = m->i1;
        bool fits = lo <= YC_PROTO_VERSION && hi >= YC_PROTO_MIN;
        bool other_build = !c->remote && ((m->s3 && strcmp(m->s3, yb_build_id())) || !fits);
        char *disk = other_build ? yb_build_id_now() : NULL;
        if (disk && strcmp(disk, yb_build_id())) yc_core_retire();   /* only when it is the one out of date: its file was replaced */
        free(disk);
        if (!fits) {
            fprintf(stderr, "ycode core: a client of protocol %d..%d (this core's is %d..%d): closed\n", lo, hi, YC_PROTO_MIN, YC_PROTO_VERSION);
            if (c->remote) {   /* told in a fixed form before it goes (its link does not try again) */
                yc_msg *h = yc_msg_new(EV_HELLO);
                h->i1 = 0;
                h->s1 = yb_printf("{\"incompatible\":true,\"min\":%d,\"max\":%d}", YC_PROTO_MIN, YC_PROTO_VERSION);
                send_now(c, h);
                c->refused = true;   /* what was written goes, then the connection ends (on_shut) */
                c->shut.data = c;
                yc_msg_free(m);
                if (uv_shutdown(&c->shut, (uv_stream_t *)&c->pipe, on_shut) != 0) close_conn(c);
                return;
            }
            yc_msg_free(m); close_conn(c); return;
        }
        alone_for = alone_since ? yb_now() - alone_since : 0;   /* it worked with no window meanwhile */
        alone_since = 0;
        c->id = id;
        c->pid = m->i2;
        if (!c->remote) c->scope = YC_SCOPE_LOCAL;
        c->raise_only = m->s2 && !strcmp(m->s2, "raise");
        by_id[id] = c;
        if (!c->raise_only) { W.lost = false; W.lost_work = 0; clients_changed(); }
        c->notifier = -1;   /* a window back: the one lost is not shown any more */
        fprintf(stderr, "ycode core: client %u (%s) connected%s%s\n", id, m->s2 ? m->s2 : "?", c->remote ? " remote by " : "", c->remote ? c->route : "");
        connected |= yc_client_bit(id);
        free(m->s1);   /* the token goes no further */
        m->s1 = NULL;
    }
    m->from = c->id;
    bool hello = m->kind == CMD_HELLO && c->remote;
    if (hello) {   /* the device table: remembered, its grade lowered when it was, refused when revoked */
        yc_client_named(c->id, m->s2);
        static bool dropped;   /* (tests: the remote client of this name closed 2 s after its first hello, once; its link,
                                * its session still up, must come back by itself: docs/remote.md "重连") */
        const char *drop = getenv("YCODE_TEST_REMOTE_DROP");
        if (drop && m->s2 && !strcmp(drop, m->s2) && !dropped) { dropped = true; c->drop_at = yb_now() + 2; }
        int scope = yc_devices_seen(device_key(c), m->s2, c->route, c->scope);
        if (!scope) {   /* told in the fixed form (its window clears what it showed of this machine, tries no more), then closed */
            fprintf(stderr, "ycode core: a revoked device (%s): closed\n", device_key(c));
            yc_msg_free(m);
            yc_msg *h = yc_msg_new(EV_HELLO);
            h->i1 = 0;
            h->s1 = yb_strdup("{\"revoked\":true}");
            if (c->mux) send_mux(c, h, true); else send_now(c, h);
            c->refused = true;
            c->shut.data = c;
            if (uv_shutdown(&c->shut, (uv_stream_t *)&c->pipe, on_shut) != 0) close_conn(c);
            return;
        }
        c->scope = scope;
    }
    yc_core_accept(m);
    if (hello) notifiers();   /* after its greeting: its part, and the others' again */
    if (hello && !strcmp(c->route, "npf") && c->scope == YC_SCOPE_FULL && !strncmp(c->device, "key:", 4)) yc_remote_direct_key_to(c->id);   /* offline direct */
    if (hello) linger_notice(c->id);
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) { (void)h; (void)want; static char buf[65536]; *b = uv_buf_init(buf, sizeof buf); }

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    conn *c = s->data;
    if (n < 0) { close_conn(c); return; }
    if (n <= 0) return;
    if (c->mux && !c->rd.stop) {   /* records: the device's frames inside them */
        if (!yc_chan_read(&c->crd, b->base, (size_t)n, on_record, c)) close_conn(c);
        return;
    }
    if (!yc_wire_read(&c->rd, b->base, (size_t)n, on_frame, c)) { close_conn(c); return; }   /* not frames: closed */
    if (c->mux && c->rd.stop && !c->closing) {   /* its CMD_BRIDGE said records follow: what came after it is records */
        c->rd.stop = false;
        size_t rest = c->rd.len;
        char *tail = rest ? malloc(rest) : NULL;
        if (rest && !tail) abort();
        if (rest) memcpy(tail, c->rd.p, rest);
        c->rd.len = 0;
        if (rest && !yc_chan_read(&c->crd, tail, rest, on_record, c)) close_conn(c);
        free(tail);
    }
}

static void on_connection(uv_stream_t *srv, int status) {
    if (status < 0) return;
    conn *c = calloc(1, sizeof *c);
    if (!c) abort();
    uv_pipe_init(srv->loop, &c->pipe, 0);
    c->pipe.data = c;
    c->last_rx = yb_now();
    if (uv_accept(srv, (uv_stream_t *)&c->pipe) != 0) { uv_close((uv_handle_t *)&c->pipe, on_closed); return; }
    c->next = conns;
    conns = c;
    uv_read_start((uv_stream_t *)&c->pipe, on_alloc, on_read);
}

/* The core as a process of its own: clients on the endpoint, the token they must say. The lock (os/daemon.h) is held,
 * so no other core uses the endpoint: an old socket file is a dead core's and is replaced. */
bool yc_clients_listen(uv_loop_t *loop, const char *endpoint, const char *tok, void (*gone)(void), bool with_inproc) {
    yb_snprintf(token, sizeof token, "%s", tok);
    on_gone = gone;
#ifndef _WIN32
    yb_fs_remove(endpoint, NULL);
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
    inproc = with_inproc;
    connected = inproc ? yc_client_bit(INPROC_ID) : 0;   /* no client until one says hello (the tray's from the start) */
    return true;
}

int yc_clients_count(void) {
    int n = 0;
    for (uint32_t id = 1; id <= YC_CLIENTS; id++) n += by_id[id] != NULL;
    return n;
}

/* at a complete quit the windows are told so (EV_BYE): what was written to them goes before their connections close
 * (a stuck one is closed with the rest after SHUT_WAIT_MS) */
#define SHUT_WAIT_MS 1000
static uv_timer_t shut_timer;

static void on_shut(uv_shutdown_t *r, int status) { (void)status; close_conn(r->data); }
static void on_shut_late(uv_timer_t *t) { while (conns) close_conn(conns); uv_close((uv_handle_t *)t, NULL); }

void yc_clients_stop(void) {
    bool waiting = false;
    for (conn *c = conns, *n; c; c = n) {
        n = c->next;
        if (c->id && c->queued) {
            c->shut.data = c;
            if (uv_shutdown(&c->shut, (uv_stream_t *)&c->pipe, on_shut) == 0) { waiting = true; continue; }
        }
        close_conn(c);
    }
    if (waiting) {
        uv_timer_init(&CORE.loop, &shut_timer);
        uv_timer_start(&shut_timer, on_shut_late, SHUT_WAIT_MS, 0);
        uv_unref((uv_handle_t *)&shut_timer);   /* the shutdowns keep the loop; this only ends a stuck one's */
    }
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
    if (listening && !yb_on_loop_thread()) {   /* its recipients decided here (the task's client), sent from the loop */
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
    if (listening && inproc && (to & yc_client_bit(INPROC_ID))) {   /* the tray, in process: the kinds it shows */
        to &= ~yc_client_bit(INPROC_ID);
        if (yc_audience_tray(m->kind)) {
            yc_msg *t = to ? yc_msg_clone(m) : m;
            if (yc_queue_push(yc_core_out, t) && yc_core_wake) yc_core_wake();
            if (!to) return;
        } else if (!to) { yc_msg_free(m); return; }
    }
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
    for (conn *c = conns; c; c = c->next) if (!c->remote && c->queued > most) most = c->queued;   /* (a remote one's is held: not the agents' concern) */
    return most;
}

/* the remote backlog's counts (RK_STATS, the self tests) */
void yc_clients_remote_stats(size_t *held, size_t *merged, size_t *closed) {
    if (held) *held = RS.held;
    if (merged) *merged = RS.merged;
    if (closed) *closed = RS.closed;
}
