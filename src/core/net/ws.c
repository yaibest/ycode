/* The core's WebSocket connections (ws.h). The ways (os/wss_*) call back on their own threads: those calls only
 * queue an event under q_lock and wake the loop; the rest is here. A connection is freed once its way has said it
 * closed (always, after a cancel too) and its timer is closed: a cancelled one stays until then, saying nothing. */
#include "core/net/ws.h"
#include "core/net/net.h"
#include "base/url.h"
#include "base/util.h"
#include "proto/msg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WS_OPENING, WS_OPEN, WS_CLOSING };

typedef struct wconn {
    struct wconn *next;
    uint64_t id, owner;
    yc_ws_cb cb;
    void *u;
    int state;
    bool ended, silent, way_done, refused, overflow, freeing;   /* overflow: (q_lock) */
    const yb_wss_impl *impl;
    yb_wss *w;
    char *url;
    yb_url pu;
    yb_http_header *hdrs;
    int nhdrs;
    int idle_ms, refuse_err;
    const char *refuse_why;
    size_t backlog;                    /* (q_lock) */
    uint64_t t0, connect_due, last_msg, close_due;
    uv_timer_t timer;
    unsigned long msgs_in, msgs_out;
    unsigned long long bytes_in, bytes_out;
} wconn;

static struct {
    uv_loop_t *loop;
    wconn *all;
    uint64_t next_id;
    int open;
    bool made, stopping;
    yc_ws_stats st;
} W;

/* ---- events from the ways' threads ---- */

enum { E_OPEN, E_MSG, E_CLOSED };
typedef struct wev {
    struct wev *next;
    wconn *c;
    int kind, err, code;
    bool binary;
    char *data, *reason, *why;
    size_t n;
} wev;

static uv_mutex_t q_lock;   /* guards q_head/q_tail/q_closed and each connection's backlog, overflow */
static wev *q_head, *q_tail;
static bool q_closed;
static uv_async_t q_async;

static void push(wev *e) {
    uv_mutex_lock(&q_lock);
    if (q_closed) { uv_mutex_unlock(&q_lock); free(e->data); free(e->reason); free(e->why); free(e); return; }
    if (e->kind == E_MSG) {
        e->c->backlog += e->n;
        if (e->c->backlog > YC_WS_BACKLOG) e->c->overflow = true;
    }
    bool wake = !q_head;
    if (q_tail) q_tail->next = e;
    else q_head = e;
    q_tail = e;
    uv_mutex_unlock(&q_lock);
    if (wake) uv_async_send(&q_async);
}

static wev *ev_new(void *u, int kind) {
    wev *e = calloc(1, sizeof *e);
    if (!e) abort();
    e->c = u;
    e->kind = kind;
    return e;
}
static void cb_open(void *u) { push(ev_new(u, E_OPEN)); }
static void cb_message(void *u, const char *p, size_t n, bool binary) {
    wev *e = ev_new(u, E_MSG);
    e->data = malloc(n + 1);
    if (!e->data) abort();
    memcpy(e->data, p, n);
    e->data[n] = 0;
    e->n = n;
    e->binary = binary;
    push(e);
}
static void cb_closed(void *u, int err, int code, const char *reason, const char *why) {
    wev *e = ev_new(u, E_CLOSED);
    e->err = err;
    e->code = code;
    e->reason = yb_strdup(reason);
    e->why = yb_strdup(why);
    push(e);
}
static const yb_wss_callbacks WAY_CB = { cb_open, cb_message, cb_closed };

/* ---- the end ---- */

static uint64_t now_ms(void) { return uv_now(W.loop); }

static void timer_closed(uv_handle_t *h) {
    wconn *c = h->data;
    for (wconn **p = &W.all; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; }
    free(c->url);
    for (int i = 0; i < c->nhdrs; i++) {
        if (c->hdrs[i].secret) memset((char *)c->hdrs[i].value, 0, strlen(c->hdrs[i].value));
        free((char *)c->hdrs[i].name);
        free((char *)c->hdrs[i].value);
    }
    free(c->hdrs);
    free(c);
}

static void maybe_free(wconn *c) {
    if (!c->ended || (c->w && !c->way_done) || c->freeing) return;
    c->freeing = true;
    uv_timer_stop(&c->timer);
    uv_close((uv_handle_t *)&c->timer, timer_closed);
}

static void log_end(wconn *c, int err, int code, const char *why) {
    const char *t = getenv("YCODE_TRACE_NET");
    bool trace = t && *t && strcmp(t, "0");
    if (!trace && (err == YB_NET_OK || c->silent)) return;
    const char *path = c->pu.host[0] ? yb_url_path(c->url, &c->pu) : "/";
    size_t np = strcspn(path, "?#");
    fprintf(stderr, "ycode ws: %s%.*s %d %s %.0fms in %lu/%lluB out %lu/%lluB %s%s%s%.*s\n", c->pu.host, (int)np, path, code,
            yb_net_err_name(err), (double)(now_ms() - c->t0), c->msgs_in, c->bytes_in, c->msgs_out, c->bytes_out,
            c->impl ? c->impl->name : "-", c->silent ? " (cancelled)" : "", why && *why != '\x01' ? ": " : "",
            why && *why != '\x01' ? (int)yb_utf8_cut(why, strlen(why), 160) : 0, why ? why : "");
}

/* the end said, once; the way told to stop when it has not ended by itself */
static void finish(wconn *c, int err, int code, const char *reason, const char *why) {
    if (c->ended) return;
    c->ended = true;
    if (!c->refused) W.open--;
    if (err == YB_NET_OK) W.st.ended_ok++;
    else W.st.ended_bad++;
    log_end(c, err, code, why);
    if (c->w && !c->way_done) c->impl->cancel(c->w);
    if (!c->silent && c->cb.on_closed) {
        yc_ws_end e = { err, code, reason, why ? why : err != YB_NET_OK ? yc_net_why_id(err) : NULL, (double)(now_ms() - c->t0) };
        c->cb.on_closed(c->u, c->id, &e);
    }
    maybe_free(c);
}

/* ---- deadlines ---- */

static void on_timer(uv_timer_t *t);

static void arm(wconn *c) {
    if (c->ended) return;
    uint64_t due = UINT64_MAX;
    if (c->refused) due = now_ms();
    else if (c->state == WS_OPENING) due = c->connect_due;
    else if (c->state == WS_CLOSING) due = c->close_due;
    else if (c->idle_ms > 0) due = c->last_msg + (uint64_t)c->idle_ms;
    if (due == UINT64_MAX) { uv_timer_stop(&c->timer); return; }
    uint64_t now = now_ms();
    uv_timer_start(&c->timer, on_timer, due > now ? due - now : 0, 0);
}

static void on_timer(uv_timer_t *t) {
    wconn *c = t->data;
    if (c->ended) return;
    if (c->refused) { finish(c, c->refuse_err, 1006, NULL, c->refuse_why); return; }
    uint64_t now = now_ms();
    if (c->state == WS_OPENING && now >= c->connect_due) { finish(c, YB_NET_TIMEOUT, 1006, NULL, NULL); return; }
    if (c->state == WS_CLOSING && now >= c->close_due) { finish(c, YB_NET_TIMEOUT, 1006, NULL, NULL); return; }
    if (c->state == WS_OPEN && c->idle_ms > 0 && now >= c->last_msg + (uint64_t)c->idle_ms) { finish(c, YB_NET_TIMEOUT, 1006, NULL, NULL); return; }
    arm(c);
}

/* ---- the events, on the loop ---- */

static void on_event(wev *e) {
    wconn *c = e->c;
    if (e->kind == E_CLOSED) {
        c->way_done = true;
        c->impl->release(c->w);
        finish(c, e->err, e->code, e->reason, e->why);
        maybe_free(c);
        return;
    }
    if (c->ended) return;
    if (e->kind == E_OPEN) {
        if (c->state == WS_OPENING) c->state = WS_OPEN;
        c->last_msg = now_ms();
        if (!c->silent && c->cb.on_open) c->cb.on_open(c->u, c->id);
        arm(c);
        return;
    }
    /* E_MSG */
    bool over;
    uv_mutex_lock(&q_lock);
    over = c->overflow;
    uv_mutex_unlock(&q_lock);
    if (over) { finish(c, YB_NET_TOO_LARGE, 1009, NULL, YC_T("core-net-too-large")); return; }
    c->last_msg = now_ms();
    c->msgs_in++;
    c->bytes_in += e->n;
    W.st.msgs_in++;
    W.st.bytes_in += e->n;
    if (!c->silent && c->cb.on_message) c->cb.on_message(c->u, c->id, e->data, e->n, e->binary);
    if (c->state == WS_OPEN && c->idle_ms > 0) arm(c);
}

static void on_async(uv_async_t *h) {
    (void)h;
    uv_mutex_lock(&q_lock);
    wev *e = q_head;
    q_head = q_tail = NULL;
    uv_mutex_unlock(&q_lock);
    while (e) {
        wev *nx = e->next;
        if (e->kind == E_MSG) {
            uv_mutex_lock(&q_lock);
            e->c->backlog -= e->n;
            uv_mutex_unlock(&q_lock);
        }
        on_event(e);   /* (may free e->c: E_CLOSED, after which no event of it follows) */
        free(e->data); free(e->reason); free(e->why);
        free(e);
        e = nx;
    }
}

/* ---- the interface ---- */

void yc_ws_setup(uv_loop_t *loop) {
    if (W.made) return;
    W.made = true;
    W.loop = loop;
    uv_mutex_init(&q_lock);
    uv_async_init(loop, &q_async, on_async);
}

bool yc_ws_available(void) { return yb_wss_native() != NULL; }

static wconn *find(uint64_t id) {
    for (wconn *c = W.all; c; c = c->next) if (c->id == id && !c->ended) return c;
    return NULL;
}

/* the URL may go: "" yes, a YC_T id why not */
static const char *url_check(const yb_url *u, bool allow_lan) {
    if (!strcmp(u->scheme, "wss")) return "";
    if (strcmp(u->scheme, "ws")) return YC_T("core-net-bad-url");
    if (yb_host_loopback(u->host)) return "";
    if (allow_lan && yb_ip_literal(u->host) && yb_ip_private(u->host)) return "";
    return YC_T("core-net-http-refused");
}

uint64_t yc_ws_open(const yc_ws_req *r, const yc_ws_cb *cb, void *u) {
    wconn *c = calloc(1, sizeof *c);
    if (!c) abort();
    c->id = ++W.next_id;
    c->owner = r->owner;
    c->cb = *cb;
    c->u = u;
    c->state = WS_OPENING;
    c->t0 = now_ms();
    c->connect_due = c->t0 + (uint64_t)(r->connect_ms > 0 ? r->connect_ms : 30000);
    c->idle_ms = r->idle_ms;
    c->impl = r->impl ? r->impl : yb_wss_native();
    c->url = yc_net_test_map(r->url ? r->url : "");
    c->hdrs = calloc((size_t)r->nheaders + 2, sizeof *c->hdrs);
    if (!c->hdrs) abort();
    bool bad = false, ua = false;
    for (int i = 0; i < r->nheaders; i++) {
        if (!yc_net_header_ok(r->headers[i].name, true) || !yc_net_header_ok(r->headers[i].value, false)) { bad = true; continue; }
        if (!strcmp(r->headers[i].name, "User-Agent")) ua = true;
        c->hdrs[c->nhdrs++] = (yb_http_header){ yb_strdup(r->headers[i].name), yb_strdup(r->headers[i].value), r->headers[i].secret };
    }
    if (!ua) c->hdrs[c->nhdrs++] = (yb_http_header){ yb_strdup("User-Agent"), yb_strdup("ycode"), false };
    uv_timer_init(W.loop, &c->timer);
    c->timer.data = c;
    c->next = W.all;
    W.all = c;
    W.st.opened++;
    const char *why = NULL;
    int err = 0;
    if (W.stopping) err = YB_NET_CANCELLED;
    else if (!c->impl) err = YB_NET_UNAVAILABLE;
    else if (bad || !yb_url_parse(c->url, &c->pu)) { err = YB_NET_PROTOCOL; why = YC_T("core-net-bad-request"); }
    else if (*(why = url_check(&c->pu, r->allow_lan))) err = YB_NET_PROTOCOL;
    else if (W.open >= YC_WS_MAX) { err = YB_NET_BUSY; why = NULL; }
    if (err) {   /* said on the next turn, never from inside this call */
        c->refused = true;
        c->refuse_err = err;
        c->refuse_why = why && *why ? why : NULL;
        arm(c);
        return c->id;
    }
    W.open++;
    char *own = NULL;
    size_t max = r->max_message ? r->max_message : YC_WS_MESSAGE_MAX;
    if (max > (16u << 20)) max = 16u << 20;
    yb_wss_request q = { c->url, c->hdrs, c->nhdrs, yc_net_proxy_choice(&c->pu, r->proxy != NULL, r->proxy, &own),
                         r->connect_ms > 0 ? r->connect_ms + 5000 : 35000, max };
    c->w = c->impl->start(&q, &WAY_CB, c);
    free(own);
    arm(c);
    return c->id;
}

bool yc_ws_send(uint64_t id, const void *data, size_t n, bool binary) {
    wconn *c = find(id);
    if (!c || c->state != WS_OPEN || !c->w) return false;
    if (!c->impl->send(c->w, data, n, binary)) { W.st.sends_refused++; return false; }
    c->msgs_out++;
    c->bytes_out += n;
    W.st.msgs_out++;
    W.st.bytes_out += n;
    return true;
}

void yc_ws_close(uint64_t id, int code, const char *reason) {
    wconn *c = find(id);
    if (!c || c->refused) return;
    if (c->state == WS_OPENING) { finish(c, YB_NET_CANCELLED, 1006, NULL, NULL); return; }
    if (c->state != WS_OPEN) return;
    c->state = WS_CLOSING;
    c->close_due = now_ms() + YC_WS_CLOSE_MS;
    c->impl->close(c->w, code ? code : 1000, reason);
    arm(c);
}

void yc_ws_cancel(uint64_t id) {
    wconn *c = find(id);
    if (!c) return;
    c->silent = true;
    finish(c, YB_NET_CANCELLED, 1006, NULL, NULL);
}

void yc_ws_cancel_owner(uint64_t owner) {
    if (!owner) return;
    for (wconn *c = W.all, *nx; c; c = nx) {
        nx = c->next;
        if (c->owner == owner && !c->ended) { c->silent = true; finish(c, YB_NET_CANCELLED, 1006, NULL, NULL); }
    }
}

void yc_ws_shutdown(void) {
    if (!W.made || W.stopping) return;
    W.stopping = true;
    for (wconn *c = W.all, *nx; c; c = nx) {
        nx = c->next;
        if (!c->ended) { c->silent = true; finish(c, YB_NET_CANCELLED, 1006, NULL, NULL); }
    }
    uv_mutex_lock(&q_lock);
    q_closed = true;
    wev *e = q_head;
    q_head = q_tail = NULL;
    uv_mutex_unlock(&q_lock);
    while (e) { wev *nx = e->next; free(e->data); free(e->reason); free(e->why); free(e); e = nx; }
    uv_close((uv_handle_t *)&q_async, NULL);
}

void yc_ws_get_stats(yc_ws_stats *out) {
    *out = W.st;
    out->open = W.open;
}
