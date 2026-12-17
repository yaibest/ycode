/* The core's network host (net.h; docs/design/os/network.md). The ways (os/http_*) call back on their own threads:
 * those calls only queue an event (EV below) under ev_lock and wake the loop (ev_async); everything else is here, on
 * the loop. A request (nreq) runs one attempt (natt) at a time: a redirect ends one and starts the next. An attempt
 * lives until its way says done and is released, even when its request has gone (cancelled, timed out). */
#include "core/net/net.h"
#include "core/sched.h"
#include "base/url.h"
#include "base/httphead.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/env.h"
#include "proto/msg.h"
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef YCODE_VERSION_TEXT
#define YCODE_VERSION_TEXT "0.0.0-dev"
#endif
#if defined(__APPLE__)
#define NET_PLATFORM "macOS"
#elif defined(_WIN32)
#define NET_PLATFORM "Windows"
#else
#define NET_PLATFORM "Linux"
#endif

typedef struct nreq nreq;

typedef struct natt {
    nreq *r;                     /* NULL once its request let it go */
    const yc_http_impl *impl;
    yc_http *h;
    size_t queued;               /* its bytes in the event queue (ev_lock) */
    bool paused;                 /* (ev_lock) */
    bool done;
} natt;

enum { ST_WAITING, ST_RESOLVING, ST_RUNNING, ST_ENDING, ST_DONE };

struct nreq {
    uint64_t id, owner;
    nreq *next;                  /* all of them */
    int state;
    yc_net_cb cb;
    void *u;
    bool silent;                 /* cancelled: nothing more said */
    bool secret_path;            /* the request's: its path not logged */
    char *method, *url, *body;
    size_t nbody;
    yc_http_header *hdrs;
    int nhdrs;
    yc_url pu;
    char hostkey[YC_HOST_MAX + 8];   /* "host:port": what YC_NET_PER_HOST counts */
    char *proxy;                 /* the request's own (NULL: N6) */
    bool proxy_own, allow_lan, no_redirect, collect;
    const yc_http_impl *impl;
    int connect_ms;
    size_t max_body;
    uint64_t t0, total_due, idle_ms, last_byte;
    uv_timer_t timer;
    bool timer_on;
    natt *att;
    int redirects;
    char *head;                  /* the final response's */
    size_t nhead;
    int status;
    yc_buf acc;                  /* collect's body */
    size_t bytes;
    /* to_file */
    char *file;
    uv_file fd;
    size_t writing;              /* bytes handed to the IO lane, not written yet */
    int writes;                  /* write tasks not back yet */
    bool write_failed;
    /* the end, while it waits for the file */
    int end_err;
    long end_code;
    char *end_why;
    uv_getaddrinfo_t gai;
    bool resolving;              /* gai out: the request is not freed before its callback */
    bool refused;                /* refused in yc_net_start: ended by the timer's first turn */
};

static struct {
    uv_loop_t *loop;
    nreq *all;
    uint64_t next_id;
    int running, waiting;
    bool env_ok, stopping, made;
    char *proxy;                 /* the setting's */
    yc_net_stats st;
} N;

/* ---- the bridge for the pool's state (yc_net_fetch, at the end) ---- */

typedef struct fjob {
    struct fjob *next;
    uv_mutex_t lock;             /* guards everything below (the loop and the waiting thread) */
    uv_cond_t cond;
    const yc_net_req *req;       /* the caller's, while it waits (the loop reads it only under lock) */
    uint64_t id;
    int refs;                    /* the waiter's, the loop's */
    bool started, done, abandoned;
    yc_net_reply rep;
} fjob;

static uv_mutex_t fq_lock;       /* the jobs handed to the loop */
static fjob *fq;
static uv_async_t fq_async;
static bool fq_made;
static uv_once_t fq_once = UV_ONCE_INIT;
static void fq_init(void) { uv_mutex_init(&fq_lock); }

static void on_fq(uv_async_t *a);

/* ---- the events from the ways' threads ---- */

enum { EV_HEAD, EV_DATA, EV_DONE };
typedef struct ev {
    struct ev *next;
    natt *a;
    int kind, status, err;
    long code;
    char *data;                  /* the head, a piece of the body, why */
    size_t n;
} ev;

static uv_mutex_t ev_lock;       /* guards ev_head/ev_tail, ev_closed, each natt's queued and paused */
static ev *ev_head, *ev_tail;
static bool ev_closed;
static uv_async_t ev_async;

static void push(natt *a, int kind, int status, int err, long code, const char *data, size_t n) {
    ev *e = calloc(1, sizeof *e);
    if (!e) abort();
    e->a = a;
    e->kind = kind;
    e->status = status;
    e->err = err;
    e->code = code;
    e->n = n;
    if (data) {
        e->data = malloc(n + 1);
        if (!e->data) abort();
        memcpy(e->data, data, n);
        e->data[n] = 0;
    }
    bool pause = false, wake;
    uv_mutex_lock(&ev_lock);
    if (ev_closed) { uv_mutex_unlock(&ev_lock); free(e->data); free(e); return; }
    if (kind == EV_DATA) {
        a->queued += n;
        if (a->queued > YC_NET_CREDIT && !a->paused) { a->paused = true; pause = true; }
    }
    wake = !ev_head;
    if (ev_tail) ev_tail->next = e;
    else ev_head = e;
    ev_tail = e;
    uv_mutex_unlock(&ev_lock);
    if (pause) a->impl->pause(a->h, true);   /* (from the way's own thread: allowed, os/http.h) */
    if (wake) uv_async_send(&ev_async);
}

static void cb_head(void *u, int status, const char *head, size_t n) { push(u, EV_HEAD, status, 0, 0, head, n); }
static void cb_data(void *u, const char *p, size_t n) { if (n) push(u, EV_DATA, 0, 0, 0, p, n); }
static void cb_done(void *u, int err, long code, const char *why) { push(u, EV_DONE, 0, err, code, why, why ? strlen(why) : 0); }
static const yc_http_callbacks WAY_CB = { cb_head, cb_data, cb_done };

/* ---- small things ---- */

const char *yc_net_why_id(int err) {
    switch (err) {
    case YC_NET_DNS: return YC_T("core-net-dns");
    case YC_NET_CONNECT: return YC_T("core-net-connect");
    case YC_NET_PROXY: return YC_T("core-net-proxy");
    case YC_NET_TLS: return YC_T("core-net-tls");
    case YC_NET_TIMEOUT: return YC_T("core-net-timeout");
    case YC_NET_TOO_LARGE: return YC_T("core-net-too-large");
    case YC_NET_PROTOCOL: return YC_T("core-net-protocol");
    case YC_NET_CANCELLED: return YC_T("core-net-cancelled");
    case YC_NET_UNAVAILABLE: return YC_T("core-net-unavailable");
    case YC_NET_BUSY: return YC_T("core-net-busy");
    case YC_NET_FILE: return YC_T("core-net-file");
    default: return NULL;
    }
}

static uint64_t now_ms(void) { return uv_now(N.loop); }

static bool same_ci(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return false;
    }
    return !*a && !*b;
}

static nreq *find(uint64_t id) {
    for (nreq *r = N.all; r; r = r->next) if (r->id == id && r->state != ST_DONE) return r;
    return NULL;
}

static int host_running(const char *key) {
    int n = 0;
    for (nreq *r = N.all; r; r = r->next) if ((r->state == ST_RUNNING || r->state == ST_RESOLVING || r->state == ST_ENDING) && !strcmp(r->hostkey, key)) n++;
    return n;
}

static void log_end(nreq *r, int err) {
    const char *t = getenv("YCODE_TRACE_NET");
    bool trace = t && *t && strcmp(t, "0");
    if (err == YC_NET_OK && !trace) return;
    if (r->silent && !trace) return;
    const char *path = r->secret_path ? "/..." : r->url ? yc_url_path(r->url, &r->pu) : "/";
    size_t np = strcspn(path, "?#");   /* never the query: a key may be in it */
    fprintf(stderr, "ycode net: %s %s%.*s %d %s %.0fms %zuB %s%s\n", r->method, r->pu.host, (int)np, path, r->status,
            err == YC_NET_FILE ? "file" : yc_net_err_name(err), (double)(now_ms() - r->t0), r->bytes, r->impl ? r->impl->name : "-",
            r->silent ? " (cancelled)" : "");
}

/* ---- the end of a request ---- */

static void admit(void);

static void req_closed(uv_handle_t *h) {
    nreq *r = h->data;
    for (nreq **p = &N.all; *p; p = &(*p)->next) if (*p == r) { *p = r->next; break; }
    free(r->method); free(r->url); free(r->body); free(r->proxy); free(r->head); free(r->file); free(r->end_why);
    for (int i = 0; i < r->nhdrs; i++) {
        if (r->hdrs[i].secret) memset((char *)r->hdrs[i].value, 0, strlen(r->hdrs[i].value));
        free((char *)r->hdrs[i].name);
        free((char *)r->hdrs[i].value);
    }
    free(r->hdrs);
    yc_buf_free(&r->acc);
    free(r);
}

/* the attempt let go: its way told to stop; it is freed when the way says done */
static void drop_att(nreq *r) {
    natt *a = r->att;
    if (!a) return;
    r->att = NULL;
    a->r = NULL;
    if (!a->done) a->impl->cancel(a->h);
}

static void file_close_work(void *u);
static void file_after(void *u, bool ran);

static void deliver(nreq *r, int err, long code, const char *why) {
    int was = r->state;
    r->state = ST_DONE;
    if (was == ST_RUNNING || was == ST_RESOLVING || was == ST_ENDING) N.running--;
    else if (was == ST_WAITING) N.waiting--;
    N.st.ends[err <= YC_NET_FILE ? err : YC_NET_PROTOCOL]++;
    log_end(r, err);
    if (!r->silent) {
        yc_net_result res = { 0 };
        res.err = err;
        res.status = r->status;
        res.os_code = code;
        res.why = why ? why : (err != YC_NET_OK ? yc_net_why_id(err) : NULL);
        res.head = r->head;
        res.nhead = r->nhead;
        res.body = r->collect ? (r->acc.p ? r->acc.p : "") : NULL;
        res.nbody = r->collect ? r->acc.len : 0;
        res.url = r->url;
        res.bytes = r->bytes;
        res.ms = (double)(now_ms() - r->t0);
        r->cb.on_done(r->u, r->id, &res);
    }
    if (r->timer_on) uv_timer_stop(&r->timer);
    if (r->resolving) uv_cancel((uv_req_t *)&r->gai);   /* (closed when its callback comes) */
    else uv_close((uv_handle_t *)&r->timer, req_closed);
    admit();
}

/* how it ended: at once, or after its file is closed (and removed when it failed) */
static void end(nreq *r, int err, long code, const char *why) {
    if (r->state == ST_DONE || r->state == ST_ENDING) return;
    drop_att(r);
    if (r->file && r->state != ST_WAITING) {   /* (made, closed, or removed by the IO lane, after the writes still out) */
        r->state = ST_ENDING;
        r->end_err = err;
        r->end_code = code;
        r->end_why = yc_strdup(why);
        if (!r->writes) {
            r->writes++;
            yc_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND };
            yc_sched(&o, file_close_work, file_after, r);
        }
        return;
    }
    deliver(r, err, code, why);
}

/* ---- the body to a file (IO lane, one task at a time a request: written in order) ---- */

typedef struct { nreq *r; char *data; size_t n; bool ok; } wjob;

static void file_write_work(void *u) {
    wjob *w = u;
    nreq *r = w->r;   /* (only its fd and file are read here; the loop does not change them while writes are out) */
    uv_fs_t q;
    if (r->fd < 0) {
        yc_fs_remove(r->file, NULL);
        int fd = uv_fs_open(NULL, &q, r->file, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_TRUNC, 0600, NULL);
        uv_fs_req_cleanup(&q);
        if (fd < 0) { w->ok = false; return; }
        r->fd = fd;
    }
    size_t at = 0;
    while (at < w->n) {
        uv_buf_t b = uv_buf_init(w->data + at, (unsigned)(w->n - at));
        int got = uv_fs_write(NULL, &q, r->fd, &b, 1, -1, NULL);
        uv_fs_req_cleanup(&q);
        if (got <= 0) { w->ok = false; return; }
        at += (size_t)got;
    }
    w->ok = true;
}

static void resume_maybe(nreq *r);

static void file_write_after(void *u, bool ran) {
    wjob *w = u;
    nreq *r = w->r;
    r->writes--;
    r->writing -= w->n;
    if (!ran || !w->ok) r->write_failed = true;
    free(w->data);
    free(w);
    if (r->state == ST_ENDING) {
        if (!r->writes) {
            r->writes++;
            yc_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND };
            yc_sched(&o, file_close_work, file_after, r);
        }
        return;
    }
    if (r->write_failed) { end(r, YC_NET_FILE, 0, NULL); return; }
    resume_maybe(r);
}

static void file_close_work(void *u) {
    nreq *r = u;
    uv_fs_t q;
    bool ok = r->end_err == YC_NET_OK && !r->write_failed;
    if (r->fd < 0 && ok) {   /* an empty body: an empty file */
        yc_fs_remove(r->file, NULL);
        int fd = uv_fs_open(NULL, &q, r->file, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_TRUNC, 0600, NULL);
        uv_fs_req_cleanup(&q);
        if (fd < 0) r->write_failed = true;
        else r->fd = fd;
    }
    if (r->fd >= 0) { uv_fs_close(NULL, &q, r->fd, NULL); uv_fs_req_cleanup(&q); }
    r->fd = -1;
    if (!ok || r->write_failed) yc_fs_remove(r->file, NULL);   /* a part of a body is no file */
}

static void file_after(void *u, bool ran) {
    nreq *r = u;
    (void)ran;
    r->writes--;
    int err = r->write_failed && r->end_err == YC_NET_OK ? YC_NET_FILE : r->end_err;
    deliver(r, err, r->end_code, r->end_why);
}

static void to_file(nreq *r, ev *e) {
    wjob *w = calloc(1, sizeof *w);
    if (!w) abort();
    w->r = r;
    w->data = e->data;   /* handed on: the event's piece */
    w->n = e->n;
    e->data = NULL;
    r->writing += w->n;
    r->writes++;
    char key[48];
    yc_snprintf(key, sizeof key, "net-file-%llu", (unsigned long long)r->id);
    yc_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .serial = key };
    yc_sched(&o, file_write_work, file_write_after, w);
}

/* ---- deadlines ---- */

static void on_timer(uv_timer_t *t);

static void arm(nreq *r) {
    uint64_t due = r->total_due;
    if (r->state == ST_RUNNING && r->last_byte + r->idle_ms < due) due = r->last_byte + r->idle_ms;
    uint64_t now = now_ms();
    uv_timer_start(&r->timer, on_timer, due > now ? due - now : 0, 0);
    r->timer_on = true;
}

static void on_timer(uv_timer_t *t) {
    nreq *r = t->data;
    r->timer_on = false;
    if (r->state == ST_DONE || r->state == ST_ENDING) return;
    if (r->refused) { char *why = r->end_why; r->end_why = NULL; end(r, r->end_err, 0, why); free(why); return; }
    uint64_t now = now_ms();
    if (now >= r->total_due || (r->state == ST_RUNNING && now >= r->last_byte + r->idle_ms)) { end(r, YC_NET_TIMEOUT, 0, NULL); return; }
    arm(r);
}

/* ---- which URLs go, through which proxy ---- */

static const char *env_any(const char *a, const char *b) {
    const char *v = yc_env_get(a);
    if (!v || !*v) v = yc_env_get(b);
    return v && *v ? v : NULL;
}

/* N6: NULL the system's way; "" none; else a proxy (malloc'd into *own) */
static const char *proxy_for(nreq *r, char **own) { return yc_net_proxy_choice(&r->pu, r->proxy_own, r->proxy, own); }

const char *yc_net_proxy_choice(const yc_url *u, bool has_own, const char *own_proxy, char **own) {
    *own = NULL;
    if (yc_host_loopback(u->host)) return "";
    if (has_own) return own_proxy;
    if (N.proxy && *N.proxy) return N.proxy;
    if (!yc_env_ready()) return NULL;
    const char *np = env_any("no_proxy", "NO_PROXY");
    if (np && yc_no_proxy_match(np, u->host)) return "";
    const char *p = yc_url_secure(u) ? env_any("https_proxy", "HTTPS_PROXY") : env_any("http_proxy", "HTTP_PROXY");
    if (!p) p = env_any("all_proxy", "ALL_PROXY");
    if (!p) return NULL;
    if (!strstr(p, "://")) { *own = yc_printf("http://%s", p); return *own; }   /* "host:port", as curl takes it */
    return p;
}

/* the URL may go (scheme, where http points); "" ok, a YC_T id why not, NULL: a name to look up first */
static const char *url_check(nreq *r, const yc_url *u) {
    if (strcmp(u->scheme, "https") && strcmp(u->scheme, "http")) return YC_T("core-net-bad-url");
    if (yc_url_secure(u) || yc_host_loopback(u->host)) return "";
    if (!r->allow_lan) return YC_T("core-net-http-refused");
    if (yc_ip_literal(u->host)) return yc_ip_private(u->host) ? "" : YC_T("core-net-http-refused");
    return NULL;
}

static void start_attempt(nreq *r);

static void on_resolved(uv_getaddrinfo_t *g, int status, struct addrinfo *res) {
    nreq *r = g->data;
    r->resolving = false;
    if (r->state == ST_DONE) { if (res) uv_freeaddrinfo(res); uv_close((uv_handle_t *)&r->timer, req_closed); return; }
    bool ok = status == 0 && res;
    for (struct addrinfo *a = res; a && ok; a = a->ai_next) {
        char ip[64] = "";
        if (a->ai_family == AF_INET) uv_ip4_name((struct sockaddr_in *)a->ai_addr, ip, sizeof ip);
        else if (a->ai_family == AF_INET6) uv_ip6_name((struct sockaddr_in6 *)a->ai_addr, ip, sizeof ip);
        else continue;
        char *pct = strchr(ip, '%');   /* (a zone: fe80::1%en0) */
        if (pct) *pct = 0;
        ok = yc_ip_private(ip);
    }
    if (res) uv_freeaddrinfo(res);
    if (r->state != ST_RESOLVING) return;   /* (ended meanwhile: a timeout, a cancel) */
    r->state = ST_RUNNING;
    if (status != 0) { end(r, YC_NET_DNS, status, uv_strerror(status)); return; }
    if (!ok) { end(r, YC_NET_PROTOCOL, 0, YC_T("core-net-http-refused")); return; }
    start_attempt(r);
}

/* http to a name on a private network: every address it has must be private (N5) */
static void resolve(nreq *r) {
    r->state = ST_RESOLVING;
    r->gai.data = r;
    char port[8];
    yc_snprintf(port, sizeof port, "%d", r->pu.port);
    struct addrinfo hints = { 0 };
    hints.ai_socktype = SOCK_STREAM;
    r->resolving = true;
    if (uv_getaddrinfo(N.loop, &r->gai, on_resolved, r->pu.host, port, &hints) != 0) {
        r->resolving = false;
        r->state = ST_RUNNING;
        end(r, YC_NET_DNS, 0, NULL);
    }
}

static void start_attempt(nreq *r) {
    natt *a = calloc(1, sizeof *a);
    if (!a) abort();
    a->r = r;
    a->impl = r->impl;
    r->att = a;
    r->last_byte = now_ms();
    char *own;
    yc_http_request q = { 0 };
    q.method = r->method;
    q.url = r->url;
    q.headers = r->hdrs;
    q.nheaders = r->nhdrs;
    q.body = r->body;
    q.nbody = r->nbody;
    q.proxy = proxy_for(r, &own);
    q.connect_ms = r->connect_ms;
    uint64_t left = r->total_due > now_ms() ? r->total_due - now_ms() : 1;
    q.max_ms = (int)(left + 5000);   /* (a backstop: ours comes first) */
    a->h = a->impl->start(&q, &WAY_CB, a);
    free(own);
    arm(r);
}

/* a request takes its place in the running ones */
static void run(nreq *r) {
    N.waiting--;
    N.running++;
    const char *why = url_check(r, &r->pu);
    if (!why) { resolve(r); return; }
    r->state = ST_RUNNING;
    if (*why) { end(r, YC_NET_PROTOCOL, 0, why); return; }
    start_attempt(r);
}

static void admit(void) {
    if (!N.env_ok || N.stopping) return;
    for (nreq *r = N.all; r && N.running < YC_NET_RUNNING_MAX; r = r->next) {
        if (r->state != ST_WAITING) continue;
        if (host_running(r->hostkey) >= YC_NET_PER_HOST) continue;
        run(r);
    }
}

/* ---- the events, on the loop ---- */

static void resume_maybe(nreq *r) {
    natt *a = r->att;
    if (!a || a->done) return;
    bool resume = false;
    uv_mutex_lock(&ev_lock);
    if (a->paused && a->queued + r->writing < YC_NET_CREDIT / 2) { a->paused = false; resume = true; }
    uv_mutex_unlock(&ev_lock);
    if (resume) a->impl->pause(a->h, false);
}

static bool is_redirect(int s) { return s == 301 || s == 302 || s == 303 || s == 307 || s == 308; }

/* a 3xx with a Location: the next attempt, or the end it makes. true: handled */
static bool redirect(nreq *r, const char *head, size_t n, int status) {
    if (r->no_redirect || !is_redirect(status)) return false;
    size_t nl;
    const char *loc = yc_http_head_get(head, n, "Location", &nl);
    if (!loc || !nl) return false;
    if (r->redirects >= YC_NET_REDIRECTS) { end(r, YC_NET_PROTOCOL, status, YC_T("core-net-redirects")); return true; }
    char *to = yc_url_resolve(r->url, loc, nl);
    yc_url nu;
    if (!to || !yc_url_parse(to, &nu)) { free(to); end(r, YC_NET_PROTOCOL, status, YC_T("core-net-bad-url")); return true; }
    if (yc_url_secure(&r->pu) && !yc_url_secure(&nu)) { free(to); end(r, YC_NET_PROTOCOL, status, YC_T("core-net-downgrade")); return true; }
    const char *why = url_check(r, &nu);
    if (!why || *why) { free(to); end(r, YC_NET_PROTOCOL, status, why ? why : YC_T("core-net-http-refused")); return true; }
    r->redirects++;
    N.st.redirects++;
    if (!yc_url_same_origin(&r->pu, &nu)) {   /* another host: its keys stay behind */
        int k = 0;
        for (int i = 0; i < r->nhdrs; i++) {
            if (r->hdrs[i].secret) {
                memset((char *)r->hdrs[i].value, 0, strlen(r->hdrs[i].value));
                free((char *)r->hdrs[i].name);
                free((char *)r->hdrs[i].value);
            } else r->hdrs[k++] = r->hdrs[i];
        }
        r->nhdrs = k;
    }
    if (status == 303 || ((status == 301 || status == 302) && !strcmp(r->method, "POST"))) {
        yc_replace(&r->method, "GET");
        free(r->body);
        r->body = NULL;
        r->nbody = 0;
    }
    free(r->url);
    r->url = to;
    r->pu = nu;
    drop_att(r);
    start_attempt(r);
    return true;
}

static void on_event(ev *e) {
    natt *a = e->a;
    nreq *r = a->r;
    if (e->kind == EV_DONE) {
        a->done = true;
        a->impl->release(a->h);
        if (r) {
            r->att = NULL;
            if (e->err == YC_NET_OK && !r->head) end(r, YC_NET_PROTOCOL, e->code, e->data);
            else end(r, e->err, e->code, e->data);
        }
        free(a);
        return;
    }
    if (!r || r->state != ST_RUNNING) return;
    r->last_byte = now_ms();
    if (e->kind == EV_HEAD) {
        if (e->n > YC_HTTP_HEAD_LIMIT) { end(r, YC_NET_TOO_LARGE, 0, NULL); return; }   /* (a way that takes any head: ours does not) */
        if (redirect(r, e->data, e->n, e->status)) return;
        r->status = e->status;
        r->head = e->data;
        r->nhead = e->n;
        e->data = NULL;
        if (r->cb.on_head && !r->silent) r->cb.on_head(r->u, r->id, r->status, r->head, r->nhead);
        return;
    }
    /* EV_DATA */
    if (r->bytes + e->n > r->max_body) { end(r, YC_NET_TOO_LARGE, 0, NULL); return; }
    r->bytes += e->n;
    N.st.bytes_in += e->n;
    if (r->collect) yc_buf_append(&r->acc, e->data, e->n);
    else if (r->file) to_file(r, e);
    else if (r->cb.on_data && !r->silent) r->cb.on_data(r->u, r->id, e->data, e->n);
    if (r->cb.on_progress && !r->silent && r->state == ST_RUNNING) r->cb.on_progress(r->u, r->id, r->bytes);
}

static void on_async(uv_async_t *h) {
    (void)h;
    uv_mutex_lock(&ev_lock);
    ev *e = ev_head;
    ev_head = ev_tail = NULL;
    uv_mutex_unlock(&ev_lock);
    while (e) {
        ev *nx = e->next;
        if (e->kind == EV_DATA) {
            uv_mutex_lock(&ev_lock);
            e->a->queued -= e->n;
            uv_mutex_unlock(&ev_lock);
        }
        natt *a = e->a;
        nreq *r = a->r;
        on_event(e);   /* (may free a: EV_DONE) */
        if (e->kind == EV_DATA && r && r->att == a && r->state == ST_RUNNING) resume_maybe(r);
        free(e->data);
        free(e);
        e = nx;
    }
}

/* ---- the interface ---- */

void yc_net_setup(uv_loop_t *loop) {
    if (N.made) return;
    N.made = true;
    N.loop = loop;
    uv_mutex_init(&ev_lock);
    uv_async_init(loop, &ev_async, on_async);
    yc_http_setup(loop);
    N.env_ok = yc_env_ready();
    uv_once(&fq_once, fq_init);
    uv_async_init(loop, &fq_async, on_fq);
    fq_made = true;
}

uv_loop_t *yc_net_loop(void) { return N.loop; }

void yc_net_env_ready(void) {
    N.env_ok = true;
    admit();
}

void yc_net_set_proxy(const char *proxy) { yc_replace(&N.proxy, proxy && *proxy ? proxy : NULL); }

bool yc_net_header_ok(const char *s, bool name) {
    if (!s || (name && !*s)) return false;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\r' || c == '\n' || c == 0x7f || (c < 0x20 && c != '\t')) return false;
        if (name && (c <= 0x20 || c == ':')) return false;
    }
    return true;
}

/* the self tests' own servers in place of the real ones: YCODE_NET_TEST_MAP="https://example.test=http://[::1]:5000"
 * (a URL starting with the first part gets the second instead); only in a self test (YCODE_SELFTEST set) */
char *yc_net_test_map(const char *url) {
    const char *map = getenv("YCODE_NET_TEST_MAP"), *st = getenv("YCODE_SELFTEST");
    const char *eq = map ? strchr(map, '=') : NULL;
    if (!eq || !st || !*st || strncmp(url, map, (size_t)(eq - map))) return yc_strdup(url);
    return yc_printf("%s%s", eq + 1, url + (eq - map));
}

uint64_t yc_net_start(const yc_net_req *q, const yc_net_cb *cb, void *u) {
    nreq *r = calloc(1, sizeof *r);
    if (!r) abort();
    r->id = ++N.next_id;
    r->owner = q->owner;
    r->secret_path = q->secret_path;
    r->cb = *cb;
    r->u = u;
    r->method = yc_strdup(q->method && *q->method ? q->method : "GET");
    r->url = yc_net_test_map(q->url ? q->url : "");
    if (q->body) { r->body = malloc(q->nbody + 1); if (!r->body) abort(); memcpy(r->body, q->body, q->nbody); r->body[q->nbody] = 0; r->nbody = q->nbody; }
    r->hdrs = calloc((size_t)q->nheaders + 1, sizeof *r->hdrs);
    if (!r->hdrs) abort();
    int bad = 0;
    bool ua = false;
    for (int i = 0; i < q->nheaders; i++) {
        if (!yc_net_header_ok(q->headers[i].name, true) || !yc_net_header_ok(q->headers[i].value, false)) { bad = 1; continue; }
        if (same_ci(q->headers[i].name, "User-Agent")) ua = true;
        yc_http_header *h = &r->hdrs[r->nhdrs++];
        h->name = yc_strdup(q->headers[i].name);
        h->value = yc_strdup(q->headers[i].value);
        h->secret = q->headers[i].secret;
    }
    if (!ua) {
        yc_http_header *h = &r->hdrs[r->nhdrs++];
        h->name = yc_strdup("User-Agent");
        h->value = yc_strdup("ycode/" YCODE_VERSION_TEXT " (" NET_PLATFORM ")");
    }
    r->proxy_own = q->proxy != NULL;
    r->proxy = yc_strdup(q->proxy);
    r->allow_lan = q->allow_lan_http;
    r->no_redirect = q->no_redirect;
    r->collect = q->collect;
    r->file = yc_strdup(q->to_file);
    r->fd = -1;
    r->impl = q->impl ? q->impl : yc_http_default();
    r->connect_ms = q->connect_ms > 0 ? q->connect_ms : YC_NET_CONNECT_MS;
    r->max_body = q->max_body;
    if (r->collect && r->max_body > YC_NET_MEM_MAX) r->max_body = YC_NET_MEM_MAX;
    r->t0 = now_ms();
    r->total_due = r->t0 + (uint64_t)(q->total_ms > 0 ? q->total_ms : 1);
    r->idle_ms = (uint64_t)(q->idle_ms > 0 ? q->idle_ms : q->total_ms > 0 ? q->total_ms : 1);
    uv_timer_init(N.loop, &r->timer);
    r->timer.data = r;
    r->state = ST_WAITING;
    r->next = NULL;
    nreq **tail = &N.all;   /* (in order: the queue is first come, first served) */
    while (*tail) tail = &(*tail)->next;
    *tail = r;
    N.waiting++;
    N.st.started++;
    if (N.waiting > N.st.waiting_peak) N.st.waiting_peak = N.waiting;
    /* refused at once: said on the next turn, never from inside this call */
    const char *why = NULL;
    int err = 0;
    if (N.stopping) { err = YC_NET_CANCELLED; }
    else if (bad || !yc_url_parse(r->url, &r->pu) || q->total_ms <= 0 || !q->max_body || (r->collect && r->file)) { err = YC_NET_PROTOCOL; why = YC_T("core-net-bad-request"); }
    else if (N.waiting > YC_NET_QUEUE_MAX) err = YC_NET_BUSY;
    if (!err) {
        yc_snprintf(r->hostkey, sizeof r->hostkey, "%s:%d", r->pu.host, r->pu.port);
        arm(r);
        admit();
        return r->id;
    }
    r->end_err = err;
    r->end_why = yc_strdup(why);
    r->refused = true;
    uv_timer_start(&r->timer, on_timer, 0, 0);
    r->timer_on = true;
    return r->id;
}

void yc_net_cancel(uint64_t id) {
    nreq *r = find(id);
    if (!r) return;
    r->silent = true;
    if (r->state != ST_ENDING) end(r, YC_NET_CANCELLED, 0, NULL);
}

void yc_net_cancel_owner(uint64_t owner) {
    if (!owner) return;
    for (nreq *r = N.all; r; r = r->next)
        if (r->owner == owner && r->state != ST_DONE) { r->silent = true; if (r->state != ST_ENDING) end(r, YC_NET_CANCELLED, 0, NULL); }
}

void yc_net_shutdown(void) {
    if (!N.made || N.stopping) return;
    N.stopping = true;
    for (nreq *r = N.all; r; r = r->next)
        if (r->state != ST_DONE) { r->silent = true; if (r->state != ST_ENDING) end(r, YC_NET_CANCELLED, 0, NULL); }
    /* the ways' late words go nowhere; the attempts still out are left to the process's end */
    uv_mutex_lock(&ev_lock);
    ev_closed = true;
    ev *e = ev_head;
    ev_head = ev_tail = NULL;
    uv_mutex_unlock(&ev_lock);
    while (e) { ev *nx = e->next; free(e->data); free(e); e = nx; }
    uv_close((uv_handle_t *)&ev_async, NULL);
    uv_mutex_lock(&fq_lock);   /* jobs handed over and not taken: their waiters time out by themselves */
    fq_made = false;
    uv_mutex_unlock(&fq_lock);
    uv_close((uv_handle_t *)&fq_async, NULL);
}

void yc_net_get_stats(yc_net_stats *out) {
    *out = N.st;
    out->running = N.running;
    out->waiting = N.waiting;
}

/* ---- the bridge for the pool (yc_net_fetch) ---- */

static void fjob_unref(fjob *j) {   /* (lock held; released here) */
    bool last = --j->refs == 0;
    uv_mutex_unlock(&j->lock);
    if (!last) return;
    uv_mutex_destroy(&j->lock);
    uv_cond_destroy(&j->cond);
    free(j);
}

static void fj_done(void *u, uint64_t id, const yc_net_result *r) {
    (void)id;
    fjob *j = u;
    uv_mutex_lock(&j->lock);
    j->rep.err = r->err;
    j->rep.status = r->status;
    j->rep.os_code = r->os_code;
    j->rep.why = yc_strdup(r->why);
    j->rep.url = yc_strdup(r->url);
    if (r->head) { j->rep.head = yc_strndup(r->head, r->nhead); j->rep.nhead = r->nhead; }
    if (r->body) { j->rep.body = yc_strndup(r->body, r->nbody); j->rep.nbody = r->nbody; }
    j->done = true;
    uv_cond_signal(&j->cond);
    fjob_unref(j);
}
static const yc_net_cb FJ_CB = { NULL, NULL, fj_done };

static void on_fq(uv_async_t *a) {
    (void)a;
    uv_mutex_lock(&fq_lock);
    fjob *j = fq;
    fq = NULL;
    uv_mutex_unlock(&fq_lock);
    while (j) {
        fjob *nx = j->next;
        uv_mutex_lock(&j->lock);
        if (j->abandoned && !j->started) { fjob_unref(j); j = nx; continue; }   /* given up before it went */
        if (j->abandoned) {   /* its waiter gave up after it went: back for its cancel (this trip's ref, and the loop's unless it ended) */
            if (!j->done) { yc_net_cancel(j->id); j->refs--; }
            fjob_unref(j);
            j = nx;
            continue;
        }
        j->started = true;
        yc_net_req q = *j->req;
        if (!q.to_file) q.collect = true;
        j->id = yc_net_start(&q, &FJ_CB, j);   /* (copies what it needs: the caller's memory is let go after) */
        uv_mutex_unlock(&j->lock);
        j = nx;
    }
}

static bool fq_push(fjob *j) {
    uv_mutex_lock(&fq_lock);
    bool ok = fq_made;   /* (after the shutdown the async handle is gone) */
    if (ok) {
        j->next = fq;
        fq = j;
        uv_async_send(&fq_async);
    }
    uv_mutex_unlock(&fq_lock);
    return ok;
}

int yc_net_fetch(const yc_net_req *r, yc_net_reply *out) {
    memset(out, 0, sizeof *out);
    uv_once(&fq_once, fq_init);
    if (!fq_made || N.stopping || yc_on_loop_thread()) { out->err = YC_NET_UNAVAILABLE; out->why = yc_strdup(yc_net_why_id(YC_NET_UNAVAILABLE)); return out->err; }
    fjob *j = calloc(1, sizeof *j);
    if (!j) abort();
    uv_mutex_init(&j->lock);
    uv_cond_init(&j->cond);
    j->req = r;
    j->refs = 2;
    if (!fq_push(j)) {
        uv_mutex_destroy(&j->lock);
        uv_cond_destroy(&j->cond);
        free(j);
        out->err = YC_NET_CANCELLED;
        out->why = yc_strdup(yc_net_why_id(out->err));
        return out->err;
    }
    yc_cancel *cancel = yc_run_limits_now().cancel;
    uint64_t wait_ns = 200 * 1000000ull;
    double until = yc_now() + (r->total_ms > 0 ? r->total_ms : 1) / 1000.0 + 10;   /* (core/net's own deadline comes first) */
    uv_mutex_lock(&j->lock);
    while (!j->done) {
        if (yc_cancel_is_set(cancel) || yc_now() > until) break;
        uv_cond_timedwait(&j->cond, &j->lock, wait_ns);
    }
    if (j->done) {
        *out = j->rep;
        memset(&j->rep, 0, sizeof j->rep);
        j->req = NULL;
        fjob_unref(j);
        return out->err;
    }
    /* given up: the loop cancels it (or never starts it) and lets it go; nothing of it touched here after */
    j->abandoned = true;
    j->req = NULL;
    bool cancel_set = yc_cancel_is_set(cancel);
    if (j->started) {   /* the waiter's ref becomes the trip's: back to the loop for its cancel */
        uv_mutex_unlock(&j->lock);
        if (!fq_push(j)) { uv_mutex_lock(&j->lock); fjob_unref(j); }   /* (shut down meanwhile: left as it is) */
    } else fjob_unref(j);
    out->err = cancel_set ? YC_NET_CANCELLED : YC_NET_TIMEOUT;
    out->why = yc_strdup(yc_net_why_id(out->err));
    return out->err;
}

void yc_net_reply_free(yc_net_reply *r) {
    free(r->why); free(r->head); free(r->body); free(r->url);
    memset(r, 0, sizeof *r);
}

const char *yc_net_reply_why(const yc_net_reply *r) {
    if (r->why && *r->why) return r->why;
    return yc_net_why_id(r->err);
}
