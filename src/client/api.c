/* include/ycode_client.h: the phone apps' library (plan 17). One instance per process; its own thread (a libuv loop)
 * owns the catalog (store.c), the read model (model.c), the copies of resources (res.c) and the link (link_npf.c).
 *
 * Between the app's threads and this one, two things only, each under the one lock L.lock:
 *   - the inbox: what the app sent -- commands, pictures, terminal input -- in order (bounded: YCC_INBOX_MAX), taken by
 *     the loop when woken (uv_async);
 *   - the views used: each key's use count, its last document and version, and which changed since the app last asked.
 * (and the counters as the last frame left them, for ycc_stats).
 * The loop builds documents outside the lock and puts them in under it; the app copies them out under it. Nothing
 * else is shared: what the core says is applied on the loop only. The terminals' bytes are client/term.c's, under its own
 * lock (term.h), and the remote desktop's grant client/desk.c's, under its own (desk.h). */
#include "ycode_client.h"
#include "client/cmds.h"
#include "client/desk.h"
#include "client/link_npf.h"
#include "client/model.h"
#include "client/res.h"
#include "client/store.h"
#include "client/term.h"
#include "client/views.h"
#include "client/viewcache.h"
#include "base/util.h"
#include "proto/envroute.h"
#include "proto/link.h"
#include "proto/platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include <yyjson.h>

#define YCC_INBOX_MAX 256     /* commands waiting for the loop; past them ycc_cmd says false */
#define YCC_USED_MAX 256      /* view keys used at once; past them ycc_use says false */
#define YCC_RES_CACHE (64u << 20)   /* copies of views let go of kept in memory (the window's 32 MB): a phone goes back and */
#define YCC_RES_CACHE_SECONDS 900.0 /* forth between a few threads, each coming back without asking again within 15 min */
#define YCC_RES_GRACE 30.0    /* seconds a resource stays subscribed unused (the window's is 2): a thread left a moment ago, or
                                 * the page scrolled away from, comes back without a round trip over a slow link; the copies
                                 * after that stay in res' cache (UI_RES_CACHE_BYTES) */
#define STATUS_MS 500         /* the link's step looked at this often (it changes without an event) */

/* what the app sent, in order: a command's JSON, a picture, or a terminal's open / input / resize / close / ack */
enum { IN_JSON = 0, IN_ATTACH, IN_TOPEN, IN_TINPUT, IN_TRESIZE, IN_TCLOSE, IN_TACK, IN_VCACHE };   /* VCACHE: a view let go of, its last document (name its key) */
#define TINPUT_MERGE (64u << 10)   /* a terminal's input queued while the loop is busy, merged into one entry up to this */
typedef struct inbox {
    int type;
    char *data;               /* JSON, a picture's bytes, input bytes (owned) */
    size_t n;
    int64_t a, b;             /* thread and project (ATTACH); root (T*), the root it starts in instead (TOPEN) */
    int i1, i2, i3, i4;       /* ATTACH: seq, kind; T*: idx, cols, rows; TACK: gen; TINPUT i4: 1 the emulator's replies; TOPEN i4: 1 for an empty view */
    uint64_t off;             /* TACK: the offset */
    char *name;               /* ATTACH: a file's name */
    struct inbox *next;
} inbox;
typedef struct {
    char key[YCC_KEY_MAX];
    int refs;
    char *json;               /* the last document, NULL none yet */
    size_t n;
    void *bytes;              /* beside it (image:'s pixels), NULL none; nbytes long */
    size_t nbytes;
    uint64_t ver;             /* vers as it was written: a key let go of and used again never has an older one's (the apps keep the
                               * last document past its page, and read it again only at another version) */
    bool changed;             /* since ycc_changes last took it */
    bool built;               /* the loop wrote it at least once (a new key is written whatever is dirty) */
    uint64_t sig;             /* the signature of the resource behind it when it was last written (views.h ycc_view_use) */
    bool ready;               /* its document had all its data (views.h ycc_view_ready): kept in the display cache */
    bool cached;              /* its document is the display cache's, its data not here yet */
} used;

struct ycc {
    uv_thread_t thread;
    uv_loop_t loop;
    uv_async_t in_async, link_async, quit_async;
    uv_timer_t frame, status_timer;
    uv_mutex_t lock;
    inbox *in_head, *in_tail;
    int nin;
    used keys[YCC_USED_MAX];
    int nkeys, nchanged;
    ycc_wake_fn wake;
    void *user;
    char *name, *build, *data_dir;
    /* the loop's own */
    bool linked;              /* the libnpf link started */
    bool foreground;          /* the app active ({"op":"foreground"}): the link tries now and while down */
    char env[YCC_ENV_ID];
    char status[200];
    bool failed, identity_bad;
    char pending_secret[32];  /* a pairing's code, for the next connection only */
    int term_size[YC_TERMS];  /* each terminal index's last size, cols << 16 | rows (opening again after the link came back) */
    unsigned long frames, published, same, cmds, cmd_errors;
    /* the counters as the last frame left them, for ycc_stats on the app's thread (under the lock) */
    struct { unsigned long frames, published, same, cmds, cmd_errors, events, items_peak, dirty_overflows; int res_keys; size_t res_bytes; } snap;
};

static ycc L;
static bool opened;
static uint64_t vers;         /* the documents written so far, all keys' (under the lock; past a close too: the app holds its last ones) */

/* ---- on the loop ---- */

static void link_wake(void) { uv_async_send(&L.link_async); }

static void send_core(yc_msg *m) {
    if (L.linked) YC_LINK_NPF.send(m);
    else yc_msg_free(m);
}

static void toast_id(const char *id) {
    yc_msg m;
    memset(&m, 0, sizeof m);
    m.kind = EV_TOAST;
    m.s1 = (char *)id;
    m.i1 = 2;
    cmodel_apply(&m);
}

static void link_stop(void) {
    if (!L.linked) return;
    ui_res_switch();          /* (the old core told, while its link is still there) */
    YC_LINK_NPF.stop();
    L.linked = false;
    cmodel_reset();
    ycc_term_reset();
    ycc_desk_reset();
    yc_msg m;
    memset(&m, 0, sizeof m);
    m.kind = EV_LINK;
    m.i1 = YC_LINK_DOWN;
    cmodel_apply(&m);
}

static void hello(void) {
    yc_msg *h = yc_msg_new(CMD_HELLO);
    h->i1 = YC_PROTO_VERSION;
    h->i3 = YC_PROTO_MIN;
    h->ver = YC_CAPS;
    h->s2 = yb_strdup(L.name);
    h->s3 = yb_strdup(L.build);
    YC_LINK_NPF.send(h);
}

static const char *connect_env(const char *id) {
    const ycc_env *e = ycc_store_find(id);
    if (!e) return "ycc-env-unknown";
    if (L.linked) link_stop();
    else ui_res_switch();     /* (what the views asked for while there was no link went nowhere: asked again on this one) */
    char dir[1024], host[256], pid[17];
    int port;
    uint8_t psk[32];
    unsigned long long number;
    ycc_store_npf_dir(e->id, dir, sizeof dir);
    if (yc_route_direct(e->route, host, sizeof host, &port, psk)) yc_link_npf_target(host, port, psk, dir);
    else if (yc_route_npf(e->route, pid, &number)) {
        const ycc_platform_entry *p = ycc_store_platform(pid);
        if (!p) return "ycc-env-platform-unknown";
        yc_link_npf_platform(p->config, number, L.pending_secret[0] ? L.pending_secret : NULL, dir);
    } else return "ycc-env-route-bad";
    memset(psk, 0, sizeof psk);
    memset(L.pending_secret, 0, sizeof L.pending_secret);
    yb_snprintf(L.env, sizeof L.env, "%s", e->id);
    L.identity_bad = false;
    ycc_store_set_current(e->id);
    if (!YC_LINK_NPF.start(link_wake)) return "ycc-link-start";
    L.linked = true;
    yc_link_npf_foreground(L.foreground);
    hello();
    cmodel_dirty("app");
    cmodel_dirty("envs");
    return NULL;
}

static const char *run_op(ycc_op *op) {
    char id[YCC_ENV_ID], pid[17], code[32];
    unsigned long long number;
    const char *why = NULL;
    switch (op->kind) {
    case YCC_OP_CORE:
        if (!L.linked) return "ycc-not-connected";
        send_core(op->msg);
        op->msg = NULL;
        return NULL;
    case YCC_OP_PAIR: {
        if (!yc_pair_link(op->a, pid, &number, code)) return "ycc-pair-link-bad";
        if (!ycc_store_platform(pid)) {
            if (!op->c) return "ycc-pair-platform-unknown";   /* (the app fetches it from the link's ?a= and asks again) */
            char got[17];
            if ((why = ycc_store_add_platform_as(op->c, pid, got))) return why;
        }
        char route[64];
        yb_snprintf(route, sizeof route, "npf:%s:%llu", pid, number);
        if ((why = ycc_store_add(op->b, route, pid, id))) return why;
        yb_snprintf(L.pending_secret, sizeof L.pending_secret, "%s", code);
        memset(code, 0, sizeof code);
        cmodel_dirty("envs");
        return connect_env(id);
    }
    case YCC_OP_PLATFORM_ADD: why = ycc_store_add_platform(op->a, pid); cmodel_dirty("envs"); return why;
    case YCC_OP_PLATFORM_FORGET: why = ycc_store_forget_platform(op->a); cmodel_dirty("envs"); return why;
    case YCC_OP_ENV_ADD:
        why = ycc_store_add(op->b, op->a, NULL, id);
        cmodel_dirty("envs");
        return why ? why : connect_env(id);
    case YCC_OP_ENV_CONNECT: return connect_env(op->a);
    case YCC_OP_ENV_DISCONNECT:
        link_stop();
        L.env[0] = 0;
        ycc_store_set_current(NULL);
        cmodel_dirty("envs");
        return NULL;
    case YCC_OP_ENV_REMOVE:
        if (!strcmp(op->a, L.env)) { link_stop(); L.env[0] = 0; }
        ycc_vcache_forget_env(op->a);
        why = ycc_store_remove(op->a);
        cmodel_dirty("envs");
        return why;
    case YCC_OP_ENV_RENAME: why = ycc_store_rename(op->a, op->b); cmodel_dirty("envs"); return why;
    case YCC_OP_RECONNECT:
        if (!L.linked) return "ycc-not-connected";
        yc_link_npf_kick();
        return NULL;
    case YCC_OP_NETWORK:   /* libnpf's sockets and signaling anew (a direct link's too) */
        if (L.linked) yc_link_npf_network_changed();
        return NULL;
    case YCC_OP_FOREGROUND:   /* (kept for the next link too: an app active when it connects) */
        L.foreground = op->n != 0;
        if (L.linked) yc_link_npf_foreground(L.foreground);
        return NULL;
    case YCC_OP_DESK: ycc_desk_ask((int)op->n, op->a != NULL); return NULL;   /* (refused in the "desk" view, not by a toast) */
    case YCC_OP_DESK_CANCEL: ycc_desk_cancel(); return NULL;
    case YCC_OP_TOAST_DONE: {
        cm_app *a = cmodel_app();
        for (int i = 0; i < a->ntoasts; i++)
            if (a->toasts[i].id == op->n) {
                free(a->toasts[i].text);
                memmove(&a->toasts[i], &a->toasts[i + 1], (size_t)(a->ntoasts - i - 1) * sizeof a->toasts[0]);
                a->ntoasts--;
                cmodel_dirty("app");
                break;
            }
        return NULL;
    }
    }
    return "ycc-cmd-unknown";
}

/* the host's hello: its identity checked against the one kept (a changed one: refused, the link stopped) */
static void check_identity(const yc_msg *m) {
    if (!m->i1 || !m->s1) return;
    yyjson_doc *d = yyjson_read(m->s1, strlen(m->s1), 0);
    yyjson_val *root = yyjson_doc_get_root(d);
    const char *machine = yyjson_get_str(yyjson_obj_get(root, "machine")), *name = yyjson_get_str(yyjson_obj_get(root, "name"));
    bool ok = ycc_store_seen(L.env, machine, name, (int64_t)yb_now());
    yyjson_doc_free(d);
    if (ok) { cmodel_dirty("envs"); return; }
    L.identity_bad = true;
    link_stop();
    toast_id("ycc-env-identity-changed");
}

static void frame(void);
static void terms_again(void);

static void desk_event(const yc_msg *m) {   /* the grant, with the way there this environment has */
    const ycc_env *e = ycc_store_find(L.env);
    const ycc_platform_entry *p = NULL;
    char pid[17];
    unsigned long long number;
    if (e && yc_route_npf(e->route, pid, &number)) p = ycc_store_platform(pid);
    ycc_desk_event(m, e ? e->route : NULL, p ? p->config : NULL);
}

static void on_link(uv_async_t *a) {
    (void)a;
    if (!L.linked) return;
    for (yc_msg *m = YC_LINK_NPF.take_events(), *nx; m; m = nx) {
        nx = m->next;
        m->next = NULL;
        if (m->kind == EV_RES || m->kind == EV_HELLO) ui_res_apply(m);
        if (m->kind == EV_HELLO) check_identity(m);
        if (m->kind == EV_TERM_DATA && m->i1 > 0 && m->s1) {   /* the bytes kept for the app; acked as it reads them */
            if (ycc_term_data(m->thread, m->i3, m->seq, m->ver, m->s1, (size_t)m->i1)) cmodel_dirty_term(m->thread, m->i3);
        }
        if (m->kind == EV_TERM_EXIT) { ycc_term_exit(m->thread, m->i3, m->seq, m->i1, m->s1, m->i2 == 1); cmodel_dirty_term(m->thread, m->i3); }
        if (m->kind == EV_LINK && m->i2) terms_again();
        if (m->kind == EV_DESK) desk_event(m);
        if (L.linked && m->kind != EV_RES) cmodel_apply(m);
        yc_msg_free(m);
        if (!L.linked) {   /* (stopped by an identity check: what is left is the old host's) */
            for (yc_msg *r = nx, *q; r; r = q) { q = r->next; yc_msg_free(r); }
            break;
        }
    }
    frame();
}

static void term_open_msg(int64_t root, int idx, int64_t at, int gen, int cols, int rows, uint64_t holds) {
    yc_msg *m = yc_msg_new(CMD_TERM_OPEN);
    m->thread = root;
    m->i3 = idx;
    m->i1 = cols;
    m->i2 = rows;
    m->seq = gen;
    m->ver = holds;
    m->base = (uint64_t)at;
    send_core(m);
}

/* one entry of the inbox, on the loop: NULL done, or why not (a message id) */
static const char *run_in(inbox *in) {
    if (in->type == IN_JSON) {
        ycc_op op;
        const char *why = ycc_cmd_parse(in->data, in->n, &op);
        if (!why) why = run_op(&op);
        ycc_op_free(&op);
        return why;
    }
    if (!L.linked) return in->type == IN_TACK ? NULL : "ycc-not-connected";
    yc_msg *m = NULL;
    switch (in->type) {
    case IN_ATTACH:
        m = yc_msg_new(CMD_ATTACH_IMAGE);
        m->thread = in->a;
        m->project = in->b;
        m->seq = in->i1;
        m->i1 = in->i2;
        m->s1 = in->name; in->name = NULL;
        m->blob = in->data; m->nblob = in->n; in->data = NULL;   /* (handed over, not copied) */
        break;
    case IN_TOPEN: {
        uint64_t holds = 0;
        if (in->i4) ycc_term_close_slot(in->a, in->i1);   /* (a view that starts empty: what is held here was another's, the core sends its ring) */
        int gen = ycc_term_open_slot(in->a, in->i1, in->b, &holds);
        if (gen < 0) return "ycc-term-too-many";
        L.term_size[in->i1] = in->i2 << 16 | in->i3;
        term_open_msg(in->a, in->i1, in->b, gen, in->i2, in->i3, holds);
        cmodel_dirty_term(in->a, in->i1);
        return NULL;
    }
    case IN_TINPUT:
        m = yc_msg_new(CMD_TERM_INPUT);
        m->thread = in->a;
        m->i3 = in->i1;
        m->i1 = (int)in->n;
        m->s1 = in->data; in->data = NULL;
        m->seq = in->i4;   /* 1: replies, not typed (they take no size) */
        break;
    case IN_TRESIZE:
        m = yc_msg_new(CMD_TERM_RESIZE);
        m->thread = in->a;
        m->i3 = in->i1;
        m->i1 = in->i2;
        m->i2 = in->i3;
        L.term_size[in->i1] = in->i2 << 16 | in->i3;
        break;
    case IN_TCLOSE:
        m = yc_msg_new(CMD_TERM_CLOSE);
        m->thread = in->a;
        m->i3 = in->i1;
        ycc_term_close_slot(in->a, in->i1);
        cmodel_dirty_term(in->a, in->i1);
        break;
    case IN_VCACHE:
        if (ycc_view_keep(in->name)) ycc_vcache_put(L.env, in->name, in->data, in->n, 0, true);
        break;
    case IN_TACK:
        m = yc_msg_new(CMD_TERM_ACK);
        m->thread = in->a;
        m->i3 = in->i1;
        m->seq = in->i4;
        m->ver = in->off;
        break;
    }
    if (m) send_core(m);
    return NULL;
}

/* the link came back: each open terminal opens again with the offset it holds (the core sends what it lacks) */
static void terms_again(void) {
    int64_t roots[YCC_TERMS_MAX], ats[YCC_TERMS_MAX];
    int idxs[YCC_TERMS_MAX], gens[YCC_TERMS_MAX];
    uint64_t holds[YCC_TERMS_MAX];
    int n = ycc_term_list(roots, idxs, ats, gens, holds, YCC_TERMS_MAX);
    for (int i = 0; i < n; i++) {
        int sz = L.term_size[idxs[i]];
        term_open_msg(roots[i], idxs[i], ats[i], gens[i], sz >> 16 ? sz >> 16 : 80, sz & 0xffff ? sz & 0xffff : 24, holds[i]);
    }
}

static void on_inbox(uv_async_t *a) {
    (void)a;
    uv_mutex_lock(&L.lock);
    inbox *in = L.in_head;
    L.in_head = L.in_tail = NULL;
    L.nin = 0;
    uv_mutex_unlock(&L.lock);
    for (inbox *nx; in; in = nx) {
        nx = in->next;
        const char *why = run_in(in);
        L.cmds++;
        if (why) { L.cmd_errors++; toast_id(why); }
        free(in->data);
        free(in->name);
        free(in);
    }
    frame();
}

static void on_status(uv_timer_t *t) {
    (void)t;
    char st[200] = "";
    bool failed = false;
    if (L.linked) yc_link_npf_status(st, sizeof st, &failed);
    else if (L.identity_bad) { yb_snprintf(st, sizeof st, "identity"); failed = true; }
    if (L.linked) {   /* the link's quality: the "link" view, when it changed */
        int path = 0, net = -1, ping = -1;
        bool plat = false;
        yc_link_npf_quality(&path, &plat, &net, &ping);
        static int last[4] = { -2, -2, -2, -2 };
        if (path != last[0] || plat != last[1] || net != last[2] || ping != last[3]) {
            last[0] = path; last[1] = plat; last[2] = net; last[3] = ping;
            ycc_views_quality(path, plat, net, ping);
            cmodel_dirty("link");
        }
    }
    if (strcmp(st, L.status) || failed != L.failed) {
        yb_snprintf(L.status, sizeof L.status, "%s", st);
        L.failed = failed;
        ycc_views_link(L.status, L.failed, L.env);
        cmodel_dirty("app");
        frame();
    }
}

static void on_frame_due(uv_timer_t *t) { (void)t; frame(); }

/* the used keys' copy (their names), under the lock */
static int used_keys(char (*out)[YCC_KEY_MAX]) {
    uv_mutex_lock(&L.lock);
    int n = L.nkeys;
    for (int i = 0; i < n; i++) memcpy(out[i], L.keys[i].key, YCC_KEY_MAX);
    uv_mutex_unlock(&L.lock);
    return n;
}

/* one tick: what the used views need asked for, res' frame ended, their documents written again where dirty */
static void frame(void) {
    static char names[YCC_USED_MAX][YCC_KEY_MAX];
    static uint64_t sigs[YCC_USED_MAX];
    L.frames++;
    ycc_views_link(L.status, L.failed, L.env);
    int n = used_keys(names);
    ui_res_frame_begin();
    for (int i = 0; i < n; i++) sigs[i] = ycc_view_use(names[i]);
    ycc_desk_use();
    double due = ui_res_frame_end((double)uv_hrtime() / 1e9), desk_due = -1;
    yc_msg *ask = ycc_desk_step(L.linked, L.name, yb_now(), &desk_due);
    if (ask) send_core(ask);
    if (desk_due >= 0 && (due < 0 || due > desk_due)) due = desk_due;
    cmodel_trim();
    bool wake = false;
    for (int i = 0; i < n; i++) {
        uv_mutex_lock(&L.lock);
        used *u = NULL;
        for (int k = 0; k < L.nkeys; k++) if (!strcmp(L.keys[k].key, names[i])) u = &L.keys[k];
        bool need = u && (!u->built || cmodel_is_dirty(names[i]) || u->sig != sigs[i]);
        uv_mutex_unlock(&L.lock);
        if (!need) continue;
        size_t len = 0;
        char *json = ycc_view_build(names[i], &len);
        size_t bn = 0;
        void *bytes = ycc_view_take_bytes(&bn);
        /* the display cache (client/viewcache.h): a document with all its data kept; one without stood in for by the kept */
        bool rd = ycc_view_ready(), from_cache = false;
        if (rd && ycc_view_keep(names[i])) ycc_vcache_put(L.env, names[i], json, len, 0, false);
        else if (ycc_vcache_wanted(names[i])) {
            uv_mutex_lock(&L.lock);
            bool serving = false;
            for (int k = 0; k < L.nkeys; k++) if (!strcmp(L.keys[k].key, names[i])) serving = L.keys[k].cached;
            uv_mutex_unlock(&L.lock);
            if (serving) { free(json); free(bytes); continue; }   /* (still the kept one: its data not here yet) */
            size_t cn = 0;
            char *kept = ycc_vcache_get(L.env, names[i], &cn);
            if (kept) { free(json); json = kept; len = cn; from_cache = true; }
        }
        uv_mutex_lock(&L.lock);
        u = NULL;
        for (int k = 0; k < L.nkeys; k++) if (!strcmp(L.keys[k].key, names[i])) u = &L.keys[k];
        if (u) { u->sig = sigs[i]; u->ready = rd; u->cached = from_cache; }
        if (u && bytes) { free(u->bytes); u->bytes = bytes; u->nbytes = bn; bytes = NULL; }
        free(bytes);
        if (u && u->json && u->n == len && !memcmp(u->json, json, len)) { L.same++; u->built = true; free(json); json = NULL; }
        else if (u) {
            free(u->json);
            u->json = json;
            u->n = len;
            u->ver = ++vers;
            u->built = true;
            json = NULL;
            L.published++;
            if (!u->changed) { u->changed = true; wake |= L.nchanged++ == 0; }
        }
        uv_mutex_unlock(&L.lock);
        free(json);
    }
    cmodel_dirty_clear();
    cm_stats ms;
    cmodel_get_stats(&ms);
    ui_res_stats rs;
    ui_res_get_stats(&rs);
    uv_mutex_lock(&L.lock);
    L.snap.frames = L.frames; L.snap.published = L.published; L.snap.same = L.same; L.snap.cmds = L.cmds; L.snap.cmd_errors = L.cmd_errors;
    L.snap.events = ms.events; L.snap.items_peak = ms.items_loaded_peak; L.snap.dirty_overflows = ms.dirty_overflows;
    L.snap.res_keys = rs.keys; L.snap.res_bytes = rs.cached_bytes;
    uv_mutex_unlock(&L.lock);
    if (wake && L.wake) L.wake(L.user);
    for (int i = 0; i < n; i++)   /* a background task's output shown: a frame each second, to ask it again */
        if (!strncmp(names[i], "bgout:", 6) && (due < 0 || due > 1.0)) due = 1.0;
    if (due >= 0) uv_timer_start(&L.frame, on_frame_due, (uint64_t)(due * 1000) + 1, 0);
}

static void close_cb(uv_handle_t *h) { (void)h; }

static void on_quit(uv_async_t *a) {
    (void)a;
    link_stop();
    uv_close((uv_handle_t *)&L.in_async, close_cb);
    uv_close((uv_handle_t *)&L.link_async, close_cb);
    uv_close((uv_handle_t *)&L.quit_async, close_cb);
    uv_close((uv_handle_t *)&L.frame, close_cb);
    uv_close((uv_handle_t *)&L.status_timer, close_cb);
}

static void loop_main(void *arg) {
    (void)arg;
    ycc_vcache_open(L.data_dir);   /* (on the loop: its folder read here, not on the app's thread) */
    ui_res_set_grace(YCC_RES_GRACE);
    ui_res_set_cache(YCC_RES_CACHE, YCC_RES_CACHE_SECONDS);
    const char *cur = ycc_store_current();
    if (cur && *cur) {
        char id[YCC_ENV_ID];
        yb_snprintf(id, sizeof id, "%s", cur);
        const char *why = connect_env(id);
        if (why) toast_id(why);
    }
    frame();
    uv_run(&L.loop, UV_RUN_DEFAULT);
}

/* ---- the app's ---- */

/* queued for the loop: false when YCC_INBOX_MAX wait (in freed). A terminal's input right after the same terminal's is
 * merged into it (typing faster than the loop takes it is one entry, not many) */
static bool push(inbox *in) {
    uv_mutex_lock(&L.lock);
    inbox *t = L.in_tail;
    if (in->type == IN_TINPUT && t && t->type == IN_TINPUT && t->a == in->a && t->i1 == in->i1 && t->i4 == in->i4 && t->n + in->n <= TINPUT_MERGE) {   /* (replies not with keys) */
        char *grown = realloc(t->data, t->n + in->n);   /* (small: bounded by TINPUT_MERGE) */
        if (!grown) abort();
        memcpy(grown + t->n, in->data, in->n);
        t->data = grown;
        t->n += in->n;
        uv_mutex_unlock(&L.lock);
        free(in->data);
        free(in);
        uv_async_send(&L.in_async);
        return true;
    }
    bool ok = L.nin < YCC_INBOX_MAX;
    if (ok) {
        if (L.in_tail) L.in_tail->next = in; else L.in_head = in;
        L.in_tail = in;
        L.nin++;
    }
    uv_mutex_unlock(&L.lock);
    if (!ok) { free(in->data); free(in->name); free(in); return false; }
    uv_async_send(&L.in_async);
    return true;
}

static inbox *entry(int type) { inbox *in = calloc(1, sizeof *in); if (!in) abort(); in->type = type; return in; }

ycc *ycc_open(const ycc_options *o) {
    if (opened || !o || !o->data_dir) return NULL;
    memset(&L, 0, sizeof L);
    ycc_store_secrets(o->secret_put, o->secret_get, o->user);
    if (!ycc_store_open(o->data_dir)) return NULL;
    L.wake = o->wake;
    L.user = o->user;
    L.name = yb_strdup(o->name && *o->name ? o->name : "phone");
    L.build = yb_strdup(o->build);
    L.data_dir = yb_strdup(o->data_dir);
    uv_mutex_init(&L.lock);
    uv_loop_init(&L.loop);
    uv_async_init(&L.loop, &L.in_async, on_inbox);
    uv_async_init(&L.loop, &L.link_async, on_link);
    uv_async_init(&L.loop, &L.quit_async, on_quit);
    uv_timer_init(&L.loop, &L.frame);
    uv_timer_init(&L.loop, &L.status_timer);
    uv_timer_start(&L.status_timer, on_status, STATUS_MS, STATUS_MS);
    ui_res_test_reset();
    ui_res_hooks(send_core);
    ui_res_home_hook(NULL, NULL);
    ui_res_text_hook(NULL, NULL);
    cmodel_reset();
    cmodel_res_kinds();
    ycc_term_reset();
    ycc_desk_reset();         /* (its lock made, before there are two threads) */
    ycc_views_link("", false, "");
    opened = true;
    uv_thread_create(&L.thread, loop_main, NULL);
    return &L;
}

void ycc_close(ycc *c) {
    if (!c || !opened) return;
    uv_async_send(&L.quit_async);
    uv_thread_join(&L.thread);
    uv_loop_close(&L.loop);
    cmodel_reset();
    ui_res_test_reset();
    ycc_store_close();
    ycc_vcache_close();
    ycc_term_reset();
    ycc_desk_reset();
    for (inbox *in = L.in_head, *nx; in; in = nx) { nx = in->next; free(in->data); free(in->name); free(in); }
    for (int i = 0; i < L.nkeys; i++) { free(L.keys[i].json); free(L.keys[i].bytes); }
    uv_mutex_destroy(&L.lock);
    free(L.name);
    free(L.data_dir);
    free(L.build);
    memset(&L, 0, sizeof L);
    opened = false;
}

bool ycc_cmd(ycc *c, const char *json, size_t len) {
    if (!c || !json || len > YCC_CMD_MAX) return false;
    inbox *in = entry(IN_JSON);
    in->data = yb_strndup(json, len);
    in->n = len;
    return push(in);
}

bool ycc_attach(ycc *c, int64_t thread, int64_t project, int seq, int kind, const char *name, const void *data, size_t len) {
    if (!c || !data || !len || len > YC_ATTACH_MAX || kind < 0 || kind > 2 || (kind == 2 && (!name || !*name))) return false;
    inbox *in = entry(IN_ATTACH);
    in->data = malloc(len);
    if (!in->data) { free(in); return false; }   /* (a large allocation: refused, not fatal) */
    memcpy(in->data, data, len);
    in->n = len;
    in->a = thread;
    in->b = project;
    in->i1 = seq;
    in->i2 = kind;
    in->name = yb_strdup(name);
    return push(in);
}

static bool term_entry_as(ycc *c, int type, int64_t root, int idx, int cols, int rows, const char *bytes, size_t len, bool reply) {
    if (!c || idx < 0 || idx >= YC_TERMS || root <= 0) return false;
    inbox *in = entry(type);
    in->a = root;
    in->i1 = idx;
    in->i2 = cols;
    in->i3 = rows;
    in->i4 = reply;
    if (bytes && len) { in->data = yb_strndup(bytes, len); in->n = len; }
    return push(in);
}

static bool term_entry(ycc *c, int type, int64_t root, int idx, int cols, int rows, const char *bytes, size_t len) {
    return term_entry_as(c, type, root, idx, cols, rows, bytes, len, false);
}

bool ycc_term_open(ycc *c, int64_t root, int idx, int cols, int rows) { return cols > 0 && rows > 0 && term_entry(c, IN_TOPEN, root, idx, cols, rows, NULL, 0); }
bool ycc_term_open_at(ycc *c, int64_t root, int idx, int64_t at, int cols, int rows) {
    if (!c || idx < 0 || idx >= YC_TERMS || root <= 0 || at < 0 || cols <= 0 || rows <= 0) return false;
    inbox *in = entry(IN_TOPEN);
    in->a = root;
    in->b = at;
    in->i4 = 1;
    in->i1 = idx;
    in->i2 = cols;
    in->i3 = rows;
    return push(in);
}
bool ycc_term_input(ycc *c, int64_t root, int idx, const char *bytes, size_t len) {   /* (replies told apart by their shape) */
    return bytes && len && len <= TINPUT_MERGE && term_entry_as(c, IN_TINPUT, root, idx, 0, 0, bytes, len, ycc_term_looks_reply(bytes, len));
}
bool ycc_term_reply(ycc *c, int64_t root, int idx, const char *bytes, size_t len) {
    return bytes && len && len <= TINPUT_MERGE && term_entry_as(c, IN_TINPUT, root, idx, 0, 0, bytes, len, true);
}
bool ycc_term_resize(ycc *c, int64_t root, int idx, int cols, int rows) { return cols > 0 && rows > 0 && term_entry(c, IN_TRESIZE, root, idx, cols, rows, NULL, 0); }
bool ycc_term_close(ycc *c, int64_t root, int idx) { return term_entry(c, IN_TCLOSE, root, idx, 0, 0, NULL, 0); }

size_t ycc_term_read(ycc *c, int64_t root, int idx, char *out, size_t cap, bool *exited, int *status) {
    if (!c || !out || !cap) return 0;
    uint64_t ack = 0;
    int gen = 0;
    size_t n = ycc_term_take(root, idx, out, cap, NULL, exited, status, &ack, &gen);
    if (ack) {   /* what was read is acknowledged to the core (through the loop: it owns the link) */
        inbox *in = entry(IN_TACK);
        in->a = root;
        in->i1 = idx;
        in->i4 = gen;
        in->off = ack;
        push(in);   /* (refused when the inbox is full: the next read acks the later offset) */
    }
    return n;
}

bool ycc_use(ycc *c, const char *key) {
    if (!c || !key || !*key || strlen(key) >= YCC_KEY_MAX) return false;
    uv_mutex_lock(&L.lock);
    bool ok = true, added = false;
    used *u = NULL;
    for (int i = 0; i < L.nkeys; i++) if (!strcmp(L.keys[i].key, key)) u = &L.keys[i];
    if (u) u->refs++;
    else if (L.nkeys == YCC_USED_MAX) ok = false;
    else {
        u = &L.keys[L.nkeys++];
        memset(u, 0, sizeof *u);
        yb_snprintf(u->key, sizeof u->key, "%s", key);
        u->refs = 1;
        added = true;
    }
    uv_mutex_unlock(&L.lock);
    if (added) uv_async_send(&L.in_async);   /* (a frame: its document written) */
    return ok;
}

void ycc_drop(ycc *c, const char *key) {
    if (!c || !key) return;
    uv_mutex_lock(&L.lock);
    for (int i = 0; i < L.nkeys; i++) {
        used *u = &L.keys[i];
        if (strcmp(u->key, key) || --u->refs > 0) continue;
        if (u->changed) L.nchanged--;
        if (u->json && u->ready && ycc_vcache_wanted(u->key)) {   /* its last state to the display cache, on the loop (which keeps
                                                                     * only what is worth it: the model is the loop's) */
            inbox *in = calloc(1, sizeof *in);
            if (!in) abort();
            in->type = IN_VCACHE;
            in->data = u->json;
            in->n = u->n;
            in->name = yb_strdup(u->key);
            u->json = NULL;
            free(u->bytes);
            L.keys[i] = L.keys[--L.nkeys];
            uv_mutex_unlock(&L.lock);
            if (!push(in)) {}   /* (full: not kept, nothing lost but the cache's copy) */
            uv_async_send(&L.in_async);
            return;
        }
        free(u->json);
        free(u->bytes);
        L.keys[i] = L.keys[--L.nkeys];
        break;
    }
    uv_mutex_unlock(&L.lock);
}

int ycc_changes(ycc *c, char (*out)[YCC_KEY_MAX], int cap) {
    if (!c || !out || cap <= 0) return 0;
    int n = 0;
    uv_mutex_lock(&L.lock);
    for (int i = 0; i < L.nkeys && n < cap; i++)
        if (L.keys[i].changed) {
            memcpy(out[n++], L.keys[i].key, YCC_KEY_MAX);
            L.keys[i].changed = false;
            L.nchanged--;
        }
    uv_mutex_unlock(&L.lock);
    return n;
}

bool ycc_next_change(ycc *c, char *out, size_t cap) {
    if (!c || !out || !cap) return false;
    bool got = false;
    uv_mutex_lock(&L.lock);
    for (int i = 0; i < L.nkeys && !got; i++)
        if (L.keys[i].changed) {
            yb_snprintf(out, cap, "%s", L.keys[i].key);
            L.keys[i].changed = false;
            L.nchanged--;
            got = true;
        }
    uv_mutex_unlock(&L.lock);
    return got;
}

char *ycc_view(ycc *c, const char *key, size_t *len, uint64_t *ver) {
    if (!c || !key) return NULL;
    char *out = NULL;
    uv_mutex_lock(&L.lock);
    for (int i = 0; i < L.nkeys; i++)
        if (!strcmp(L.keys[i].key, key) && L.keys[i].json) {
            out = yb_strndup(L.keys[i].json, L.keys[i].n);
            if (len) *len = L.keys[i].n;
            if (ver) *ver = L.keys[i].ver;
            break;
        }
    uv_mutex_unlock(&L.lock);
    return out;
}

void *ycc_bytes(ycc *c, const char *key, size_t *len) {
    if (!c || !key || !len) return NULL;
    void *out = NULL;
    *len = 0;
    uv_mutex_lock(&L.lock);   /* (a copy made while held: at most one picture, YCC_IMAGE_SIDE squared) */
    for (int i = 0; i < L.nkeys; i++)
        if (!strcmp(L.keys[i].key, key) && L.keys[i].bytes) {
            out = malloc(L.keys[i].nbytes);
            if (out) { memcpy(out, L.keys[i].bytes, L.keys[i].nbytes); *len = L.keys[i].nbytes; }
            break;
        }
    uv_mutex_unlock(&L.lock);
    return out;
}

char *ycc_desk_take(ycc *c, int seq, size_t *len) { return c ? ycc_desk_take_give(seq, len) : NULL; }

void ycc_free(void *p) { free(p); }

char *ycc_stats(ycc *c) {
    if (!c) return NULL;
    uv_mutex_lock(&L.lock);
    int keys = L.nkeys, inbox_n = L.nin;
    size_t bytes = 0;
    for (int i = 0; i < L.nkeys; i++) bytes += L.keys[i].n;
    char *out = yb_printf("{\"frames\":%lu,\"published\":%lu,\"same\":%lu,\"cmds\":%lu,\"cmd_errors\":%lu,\"keys\":%d,\"inbox\":%d,"
                          "\"view_bytes\":%zu,\"events\":%lu,\"items_loaded_peak\":%lu,\"dirty_overflows\":%lu,\"res_keys\":%d,"
                          "\"res_cached_bytes\":%zu}",
                          L.snap.frames, L.snap.published, L.snap.same, L.snap.cmds, L.snap.cmd_errors, keys, inbox_n, bytes, L.snap.events,
                          L.snap.items_peak, L.snap.dirty_overflows, L.snap.res_keys, L.snap.res_bytes);
    uv_mutex_unlock(&L.lock);
    return out;
}

char *ycc_highlight(const char *lang, const char *code, size_t len, size_t *out_len) {
    size_t n = 0;
    char *json = ycc_highlight_json(lang, code, len, &n);
    if (out_len) *out_len = n;
    return json;
}
