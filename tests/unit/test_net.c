/* The network layer (docs/design/os/network.md N11): the pure parts (URLs, a response's head, server-sent events),
 * then the same cases through every way this platform has (curl; NSURLSession on macOS, WinHTTP on Windows) against
 * tests/mock_net.py, through core/net. The ways must agree: a case that one passes and another fails is a bug in
 * that way. YCODE_TEST_NET=0 leaves the second part out (no python3: it is left out too, said so). */
#include "unit.h"
#include "base/httphead.h"
#include "base/url.h"
#include "base/util.h"
#include "os/fs.h"
#include "core/net/net.h"
#include "core/net/sse.h"
#include "core/net/ws.h"
#include "core/llm/llm.h"
#include "core/lanes.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

/* ---- pure ---- */

static void test_urls(void) {
    yc_url u;
    CHECK(yc_url_parse("https://Api.Example.com/v1/chat?x=1", &u) && !strcmp(u.host, "api.example.com") && u.port == 443 && !u.port_given);
    CHECK(!strcmp(yc_url_path("https://Api.Example.com/v1/chat?x=1", &u), "/v1/chat?x=1"));
    CHECK(yc_url_parse("http://[::1]:11434", &u) && u.ipv6 && !strcmp(u.host, "::1") && u.port == 11434 && !strcmp(yc_url_path("http://[::1]:11434", &u), "/"));
    CHECK(!yc_url_parse("https://user:pw@example.com/", &u));
    CHECK(!yc_url_parse("ftp://example.com/", &u));
    CHECK(!yc_url_parse("https://exa mple.com/", &u));
    CHECK(!yc_url_parse("https://example.com:0/", &u) && !yc_url_parse("https://example.com:70000/", &u) && !yc_url_parse("https://:80/", &u));
    CHECK(yc_host_loopback("localhost") && yc_host_loopback("127.0.0.5") && yc_host_loopback("::1") && !yc_host_loopback("10.0.0.1"));
    CHECK(yc_ip_private("10.1.2.3") && yc_ip_private("172.20.0.1") && !yc_ip_private("172.32.0.1") && yc_ip_private("192.168.1.9"));
    CHECK(yc_ip_private("fd00::1") && yc_ip_private("fe80::1") && yc_ip_private("::ffff:192.168.0.1") && !yc_ip_private("2001:db8::1"));
    CHECK(!yc_ip_private("8.8.8.8") && !yc_ip_private("nas.local") && !yc_ip_private("010.0.0.1"));
    char *r = yc_url_resolve("https://a.com/x/y?q", "/z", 2);
    CHECK(r && !strcmp(r, "https://a.com/z"));
    free(r);
    r = yc_url_resolve("https://a.com/x/y?q", "w#f", 3);
    CHECK(r && !strcmp(r, "https://a.com/x/w"));
    free(r);
    r = yc_url_resolve("https://a.com/x", "//b.com/p", 9);
    CHECK(r && !strcmp(r, "https://b.com/p"));
    free(r);
    r = yc_url_resolve("https://a.com/x", "http://c.com/", 13);
    CHECK(r && !strcmp(r, "http://c.com/"));
    free(r);
    CHECK(!yc_url_resolve("https://a.com/x", "javascript:x", 12));
    CHECK(yc_no_proxy_match("localhost, .corp.com ,10.0.0.1", "git.corp.com") && yc_no_proxy_match("corp.com", "corp.com"));
    CHECK(!yc_no_proxy_match("corp.com", "notcorp.com") && yc_no_proxy_match("*", "x") && yc_no_proxy_match("a.com:8080", "a.com"));
    CHECK(!yc_no_proxy_match("0.0.1", "10.0.0.1"));
}

static void test_heads(void) {
    const char *h = "HTTP/1.1 302 Found\r\nLocation:  /next \r\nX-A: b\r\n\r\nbody";
    int st = 0;
    size_t hl = 0;
    CHECK(yc_http_head_parse(h, strlen(h), &st, &hl) == 1 && st == 302 && hl == strlen(h) - 4);
    CHECK(yc_http_head_parse(h, 20, &st, &hl) == 0);
    size_t vl;
    const char *v = yc_http_head_get(h, hl, "location", &vl);
    CHECK(v && vl == 5 && !memcmp(v, "/next", 5));
    CHECK(!yc_http_head_get(h, hl, "X-Missing", &vl));
    CHECK(yc_http_head_parse("HTTP/2 200\n\n", 12, &st, &hl) == 1 && st == 200 && hl == 12);
    CHECK(yc_http_head_parse("garbage\r\n\r\n", 11, &st, &hl) == -1);
    CHECK(yc_http_head_parse("HTTP/1.1 200 OK\r\nBad Header\r\n\r\n", 31, &st, &hl) == -1);
}

typedef struct { int n; char got[256]; size_t len; char ev[32]; } sse_seen;
static void sse_take(void *u, const char *ev, size_t nev, const char *data, size_t nd) {
    sse_seen *s = u;
    s->n++;
    if (s->len + nd + 1 < sizeof s->got) { memcpy(s->got + s->len, data, nd); s->len += nd; s->got[s->len++] = '|'; s->got[s->len] = 0; }
    if (nev < sizeof s->ev) { memcpy(s->ev, ev, nev); s->ev[nev] = 0; }
}

static void test_sse(void) {
    /* one stream fed whole, then a byte at a time: the same events */
    const char *in = "\xef\xbb\xbf: hello\r\nevent: delta\r\ndata: a\r\ndata:b\r\n\r\ndata: [DONE]\n\nevent: x\n\ndata: tail";
    for (int pass = 0; pass < 2; pass++) {
        yc_sse s = { 0 };
        sse_seen seen = { 0 };
        size_t n = strlen(in);
        if (!pass) yc_sse_feed(&s, in, n, sse_take, &seen);
        else for (size_t i = 0; i < n; i++) yc_sse_feed(&s, in + i, 1, sse_take, &seen);
        CHECK(seen.n == 2 && !strcmp(seen.got, "a\nb|[DONE]|"));
        yc_sse_free(&s);
    }
    yc_sse s = { 0 };
    s.max = 8;
    sse_seen seen = { 0 };
    CHECK(yc_sse_feed(&s, "data: 0123456789\n", 17, sse_take, &seen) == -1 && yc_sse_feed(&s, "\n", 1, sse_take, &seen) == -1);
    yc_sse_free(&s);
    /* CR alone ends a line; CR LF split across two pieces is one end */
    yc_sse t = { 0 };
    sse_seen ts = { 0 };
    yc_sse_feed(&t, "data: 1\r", 8, sse_take, &ts);
    yc_sse_feed(&t, "\n\r", 2, sse_take, &ts);
    yc_sse_feed(&t, "data: 2\r\r", 9, sse_take, &ts);
    CHECK(ts.n == 2 && !strcmp(ts.got, "1|2|"));
    yc_sse_free(&t);
}

/* ---- through the ways, against tests/mock_net.py ---- */

static uv_loop_t loop;
static int P_HTTP, P_PROXY, P_TLS;
static char HOST[64] = "127.0.0.1";   /* the mock's address as a URL has it: "[::1]" or "127.0.0.1" */

typedef struct {
    bool done, headed;
    yc_net_result r;
    char *body, *why, *url;
    size_t nbody;
    yc_buf stream;
    uint64_t first_data, at_done;
    int datas;
    bool cancel_after_first;
    uint64_t id;
} res;

static void on_head(void *u, uint64_t id, int status, const char *head, size_t n) { (void)id; (void)status; (void)head; (void)n; ((res *)u)->headed = true; }
static void on_data(void *u, uint64_t id, const char *p, size_t n) {
    res *x = u;
    if (!x->datas++) x->first_data = uv_now(&loop);
    yc_buf_append(&x->stream, p, n);
    if (x->cancel_after_first) { yc_net_cancel(id); x->done = true; }
}
static void on_done(void *u, uint64_t id, const yc_net_result *r) {
    (void)id;
    res *x = u;
    if (x->done) { x->r.err = -99; return; }   /* (after a cancel: never) */
    x->done = true;
    x->r = *r;
    x->at_done = uv_now(&loop);
    x->body = r->body ? yc_strndup(r->body, r->nbody) : NULL;
    x->nbody = r->nbody;
    x->why = yc_strdup(r->why);
    x->url = yc_strdup(r->url);
}
static const yc_net_cb CB = { on_head, on_data, on_done };

static void res_free(res *x) { free(x->body); free(x->why); free(x->url); yc_buf_free(&x->stream); memset(x, 0, sizeof *x); }

static void wait_done(res *x, int max_ms) {
    uint64_t until = uv_now(&loop) + (uint64_t)max_ms;
    while (!x->done && uv_now(&loop) < until) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); uv_update_time(&loop); }
}

static char *url(const char *path) { return yc_printf("http://%s:%d%s", HOST, P_HTTP, path); }

/* runs one request through impl; *x its result */
static void get(const yc_http_impl *impl, yc_net_req q, res *x) {
    memset(x, 0, sizeof *x);
    q.impl = impl;
    if (!q.total_ms) q.total_ms = 10000;
    if (!q.idle_ms) q.idle_ms = 10000;
    if (!q.max_body) q.max_body = 4u << 20;
    x->id = yc_net_start(&q, &CB, x);
    wait_done(x, q.total_ms + 3000);
}

static bool has(const res *x, const char *s) { return x->body && strstr(x->body, s); }

static bool name_resolves(const char *host) {
    uv_getaddrinfo_t g;
    int rc = uv_getaddrinfo(&loop, &g, NULL, host, "443", NULL);
    if (rc == 0 && g.addrinfo) uv_freeaddrinfo(g.addrinfo);
    return rc == 0;
}

static void cases(const yc_http_impl *impl, const char *dir) {
    printf("  net: %s\n", impl->name);
    res x;
    char *u;

    /* a GET: its status, our User-Agent */
    u = url("/echo");
    get(impl, (yc_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.done && x.r.err == YC_NET_OK && x.r.status == 200 && has(&x, "\"method\": \"GET\"") && has(&x, "ycode/"));
    res_free(&x);

    /* a POST with a body and a secret header */
    yc_http_header hs[] = { { "X-Key", "sk-secret", true }, { "Content-Type", "application/json", false } };
    get(impl, (yc_net_req){ .method = "POST", .url = u, .headers = hs, .nheaders = 2, .body = "{\"a\":\"é\"}", .nbody = strlen("{\"a\":\"é\"}"), .collect = true }, &x);
    CHECK(x.r.err == YC_NET_OK && has(&x, "sk-secret") && has(&x, "\\u00e9") && has(&x, "\"POST\""));
    res_free(&x);
    free(u);

    /* events as they come, not at the end */
    u = url("/sse?n=5&ms=60");
    get(impl, (yc_net_req){ .url = u }, &x);
    CHECK(x.r.err == YC_NET_OK && x.datas >= 2 && x.at_done >= x.first_data + 150);
    yc_sse s = { 0 };
    sse_seen seen = { 0 };
    yc_sse_feed(&s, x.stream.p, x.stream.len, sse_take, &seen);
    CHECK(seen.n == 5 && !strcmp(seen.got, "0|1|2|3|4|") && !strcmp(seen.ev, "tick"));
    yc_sse_free(&s);
    res_free(&x);
    free(u);

    /* a status is not an error; its body comes */
    u = url("/status/429");
    get(impl, (yc_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YC_NET_OK && x.r.status == 429 && has(&x, "status 429"));
    res_free(&x);
    free(u);

    /* redirects: followed; to another host the secret header stays behind; a loop ends */
    u = url("/redirect?to=/echo");
    get(impl, (yc_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YC_NET_OK && x.r.status == 200 && x.url && strstr(x.url, "/echo"));
    res_free(&x);
    free(u);
    char *to = yc_printf("/redirect?to=http://localhost:%d/echo", P_HTTP);
    u = url(to);
    yc_http_header hs2[] = { { "X-Key", "sk-secret", true }, { "X-Plain", "kept", false } };
    get(impl, (yc_net_req){ .url = u, .headers = hs2, .nheaders = 2, .collect = true }, &x);
    CHECK(x.r.err == YC_NET_OK && has(&x, "\"x-plain\": \"kept\"") && !has(&x, "sk-secret"));
    res_free(&x);
    free(u);
    free(to);
    u = url("/loop");
    get(impl, (yc_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YC_NET_PROTOCOL);
    res_free(&x);
    free(u);
    u = url("/redirect?to=/echo");
    get(impl, (yc_net_req){ .url = u, .collect = true, .no_redirect = true }, &x);
    CHECK(x.r.err == YC_NET_OK && x.r.status == 302);
    res_free(&x);
    free(u);

    /* limits: in memory; to a file (past the credit: the way paused and resumed) */
    u = url("/big?n=200000");
    get(impl, (yc_net_req){ .url = u, .collect = true, .max_body = 100000 }, &x);
    CHECK(x.r.err == YC_NET_TOO_LARGE);
    res_free(&x);
    free(u);
    u = url("/big?n=3000000");
    char *file = yc_printf("%s/big.bin", dir);
    get(impl, (yc_net_req){ .url = u, .to_file = file, .max_body = 8u << 20 }, &x);
    size_t flen = 0;
    char *fdata = yc_fs_read(file, 16u << 20, &flen);
    CHECK(x.r.err == YC_NET_OK && x.r.bytes == 3000000 && fdata && flen == 3000000);
    free(fdata);
    remove(file);
    res_free(&x);
    free(u);
    u = url("/big?n=300000");
    get(impl, (yc_net_req){ .url = u, .to_file = file, .max_body = 100000 }, &x);
    CHECK(x.r.err == YC_NET_TOO_LARGE && !yc_fs_exists(file));
    res_free(&x);
    free(u);
    free(file);

    /* deadlines: silence, the whole */
    u = url("/idle?ms=3000");
    get(impl, (yc_net_req){ .url = u, .idle_ms = 500 }, &x);
    CHECK(x.r.err == YC_NET_TIMEOUT && x.r.ms < 2500);
    res_free(&x);
    free(u);
    u = url("/slowhead?ms=3000");
    get(impl, (yc_net_req){ .url = u, .total_ms = 500 }, &x);
    CHECK(x.r.err == YC_NET_TIMEOUT && x.r.ms < 2500);
    res_free(&x);
    free(u);

    /* a connection cut short, a compressed body, a head too large */
    u = url("/drop");
    get(impl, (yc_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.done && x.r.err != YC_NET_OK);
    res_free(&x);
    free(u);
    u = url("/gzip");
    get(impl, (yc_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YC_NET_OK && x.nbody == 1200 && has(&x, "hello hello"));
    res_free(&x);
    free(u);
    u = url("/hugehead");
    get(impl, (yc_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.done && x.r.err != YC_NET_OK);
    res_free(&x);
    free(u);

    /* refused before anything goes: http off this computer, a header with a line break, a bad URL */
    get(impl, (yc_net_req){ .url = "http://8.8.8.8/", .collect = true }, &x);
    CHECK(x.r.err == YC_NET_PROTOCOL && x.why && strstr(x.why, "core-net-http-refused"));
    res_free(&x);
    get(impl, (yc_net_req){ .url = "http://8.8.8.8/", .allow_lan_http = true, .collect = true }, &x);
    CHECK(x.r.err == YC_NET_PROTOCOL);
    res_free(&x);
    yc_http_header bad[] = { { "X-A", "a\r\nX-Injected: 1", false } };
    u = url("/echo");
    get(impl, (yc_net_req){ .url = u, .headers = bad, .nheaders = 1, .collect = true }, &x);
    CHECK(x.r.err == YC_NET_PROTOCOL);
    res_free(&x);
    get(impl, (yc_net_req){ .url = "https://user@x.com/", .collect = true }, &x);
    CHECK(x.r.err == YC_NET_PROTOCOL);
    res_free(&x);

    /* the network refusing: nothing listening, no such name, a certificate nobody signed, a proxy saying no */
    char *refused = yc_printf("http://%s:9/", HOST);
    get(impl, (yc_net_req){ .url = refused, .collect = true }, &x);
    free(refused);
    CHECK(x.r.err == YC_NET_CONNECT);
    res_free(&x);
    if (name_resolves("no-such-host.invalid")) printf("  net: this computer's DNS answers for any name (a fake-IP proxy?): the DNS case left out\n");
    else {
        get(impl, (yc_net_req){ .url = "https://no-such-host.invalid/", .proxy = "", .collect = true }, &x);
        CHECK(x.r.err == YC_NET_DNS);
        res_free(&x);
    }
    if (P_TLS) {
        char *t = yc_printf("https://%s:%d/echo", HOST, P_TLS);
        get(impl, (yc_net_req){ .url = t, .collect = true }, &x);
        CHECK(x.r.err == YC_NET_TLS);
        res_free(&x);
        free(t);
    }
    char *px = yc_printf("http://%s:%d", HOST, P_PROXY);
    get(impl, (yc_net_req){ .url = "https://example.invalid/x", .proxy = px, .collect = true }, &x);
    CHECK(x.r.err == YC_NET_PROXY);
    res_free(&x);
    char *seen_url = yc_printf("http://%s:%d/seen", HOST, P_PROXY);
    get(impl, (yc_net_req){ .url = seen_url, .collect = true }, &x);
    CHECK(has(&x, "example.invalid:443"));
    res_free(&x);
    free(seen_url);
    free(px);

    /* cancelled while it streams: not a word after, and the next one goes */
    free(u);
    u = url("/sse?n=50&ms=50");
    memset(&x, 0, sizeof x);
    x.cancel_after_first = true;
    yc_net_start(&(yc_net_req){ .url = u, .impl = impl, .total_ms = 10000, .idle_ms = 10000, .max_body = 1 << 20 }, &CB, &x);
    wait_done(&x, 5000);
    for (int i = 0; i < 50; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(4); }
    CHECK(x.done && x.r.err != -99 && x.datas >= 1);
    res_free(&x);
    free(u);
    u = url("/echo");
    get(impl, (yc_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YC_NET_OK);
    res_free(&x);
    free(u);
}

/* the pool's bridge (yc_net_fetch): a thread waits while this one runs the loop */
typedef struct { char *url; int total_ms; yc_net_reply rep; volatile bool done; } fetch_arg;
static void fetch_thread(void *p) {
    fetch_arg *f = p;
    yc_net_fetch(&(yc_net_req){ .url = f->url, .total_ms = f->total_ms, .idle_ms = f->total_ms, .max_body = 1 << 20 }, &f->rep);
    f->done = true;
}
static void test_bridge(void) {
    fetch_arg f = { 0 };
    f.url = url("/echo");
    f.total_ms = 5000;
    uv_thread_t t;
    uv_thread_create(&t, fetch_thread, &f);
    for (int i = 0; i < 2000 && !f.done; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); }
    uv_thread_join(&t);
    CHECK(f.rep.err == YC_NET_OK && f.rep.status == 200 && f.rep.body && strstr(f.rep.body, "\"GET\""));
    yc_net_reply_free(&f.rep);
    free(f.url);
    /* a deadline the request misses: the waiter comes back, the loop cancels it */
    memset(&f, 0, sizeof f);
    f.url = url("/slowhead?ms=2000");
    f.total_ms = 300;
    uv_thread_create(&t, fetch_thread, &f);
    for (int i = 0; i < 3000 && !f.done; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); }
    uv_thread_join(&t);
    CHECK(f.rep.err == YC_NET_TIMEOUT);
    yc_net_reply_free(&f.rep);
    free(f.url);
}

static void mock_exit(uv_process_t *p, int64_t status, int sig) {
    (void)p;
    printf("  net: tests/mock_net.py ended (status %lld, signal %d)\n", (long long)status, sig);
}


/* ---- WebSocket (core/net/ws.c over os/wss_*), against tests/mock_net.py's /ws ---- */

typedef struct {
    bool opened, closed, after_close;
    int nmsg;
    char last[64];
    size_t last_n;
    bool last_binary;
    yc_ws_end end;
    char reason[64];
} wsr;

static void ws_on_open(void *u, uint64_t id) { (void)id; ((wsr *)u)->opened = true; }
static void ws_on_msg(void *u, uint64_t id, const char *p, size_t n, bool binary) {
    (void)id;
    wsr *x = u;
    if (x->closed) x->after_close = true;
    x->nmsg++;
    x->last_n = n;
    x->last_binary = binary;
    size_t k = n < sizeof x->last - 1 ? n : sizeof x->last - 1;
    memcpy(x->last, p, k);
    x->last[k] = 0;
}
static void ws_on_closed(void *u, uint64_t id, const yc_ws_end *e) {
    (void)id;
    wsr *x = u;
    if (x->closed) x->after_close = true;
    x->closed = true;
    x->end = *e;
    yc_snprintf(x->reason, sizeof x->reason, "%s", e->reason ? e->reason : "");
    x->end.reason = NULL;
    x->end.why = NULL;
}
static const yc_ws_cb WSCB = { ws_on_open, ws_on_msg, ws_on_closed };

static void ws_wait(wsr *x, bool *flag, int max_ms) {
    uint64_t until = uv_now(&loop) + (uint64_t)max_ms;
    while (!*flag && !x->closed && uv_now(&loop) < until) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); uv_update_time(&loop); }
}
static void ws_pump(int ms) { for (int i = 0; i < ms / 4; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(4); } }

/* sends text, waits for the next message */
static bool ws_ask(wsr *x, uint64_t id, const char *text) {
    int before = x->nmsg;
    if (!yc_ws_send(id, text, strlen(text), false)) return false;
    uint64_t until = uv_now(&loop) + 5000;
    while (x->nmsg == before && !x->closed && uv_now(&loop) < until) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); uv_update_time(&loop); }
    return x->nmsg > before;
}

static void ws_cases(const yc_wss_impl *impl) {
    printf("  ws: %s\n", impl->name);
    char *u = yc_printf("ws://%s:%d/ws", HOST, P_HTTP);
    yc_http_header hs[] = { { "X-Key", "sk-ws", true } };
    wsr x = { 0 };
    uint64_t id = yc_ws_open(&(yc_ws_req){ .url = u, .headers = hs, .nheaders = 1, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    CHECK(x.opened && !x.closed);
    CHECK(ws_ask(&x, id, "hello") && !strcmp(x.last, "hello") && !x.last_binary);
    int before = x.nmsg;
    CHECK(yc_ws_send(id, "\x01\x02\x00", 3, true));
    bool got = false;
    for (int i = 0; i < 2500 && !got; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); got = x.nmsg > before; }
    CHECK(got && x.last_binary && x.last_n == 3 && x.last[2] == 0);
    CHECK(ws_ask(&x, id, "hdr") && !strcmp(x.last, "sk-ws"));
    CHECK(ws_ask(&x, id, "frag") && !strcmp(x.last, "abc"));
    CHECK(ws_ask(&x, id, "ping") && !strcmp(x.last, "pong:p1"));
    CHECK(ws_ask(&x, id, "big:200000") && x.last_n == 200000);
    char *huge = malloc(YC_WSS_QUEUE + 1000);
    memset(huge, 'y', YC_WSS_QUEUE + 1000);
    CHECK(!yc_ws_send(id, huge, YC_WSS_QUEUE + 1000, true));   /* past the send queue */
    free(huge);
    CHECK(!yc_ws_send(id, "\xff\xfe", 2, false));   /* text that is not UTF-8 */
    yc_ws_send(id, "close", 5, false);
    ws_wait(&x, &x.closed, 5000);
    CHECK(x.closed && x.end.err == YC_NET_OK && x.end.code == 4000 && !strcmp(x.reason, "bye"));
    ws_pump(100);
    CHECK(!x.after_close);

    /* our own close, answered */
    memset(&x, 0, sizeof x);
    id = yc_ws_open(&(yc_ws_req){ .url = u, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    yc_ws_close(id, 1000, "done");
    ws_wait(&x, &x.closed, 7000);
    CHECK(x.closed && x.end.err == YC_NET_OK && x.end.code == 1000);

    /* a message past the limit; the connection cut; silence */
    memset(&x, 0, sizeof x);
    id = yc_ws_open(&(yc_ws_req){ .url = u, .impl = impl, .max_message = 1000 }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    yc_ws_send(id, "big:5000", 8, false);
    ws_wait(&x, &x.closed, 5000);
    CHECK(x.closed && x.end.err == YC_NET_TOO_LARGE);
    memset(&x, 0, sizeof x);
    id = yc_ws_open(&(yc_ws_req){ .url = u, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    yc_ws_send(id, "drop", 4, false);
    ws_wait(&x, &x.closed, 5000);
    CHECK(x.closed && x.end.err != YC_NET_OK);
    memset(&x, 0, sizeof x);
    id = yc_ws_open(&(yc_ws_req){ .url = u, .impl = impl, .idle_ms = 300 }, &WSCB, &x);
    ws_wait(&x, &x.closed, 3000);
    CHECK(x.closed && x.end.err == YC_NET_TIMEOUT && x.end.ms < 2000);

    /* cancelled: never a word after */
    memset(&x, 0, sizeof x);
    id = yc_ws_open(&(yc_ws_req){ .url = u, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    yc_ws_cancel(id);
    ws_pump(200);
    CHECK(x.opened && !x.closed);

    /* refused, failing: ws off this computer, nothing listening, a certificate nobody signed, a proxy saying no */
    memset(&x, 0, sizeof x);
    yc_ws_open(&(yc_ws_req){ .url = "ws://8.8.8.8/ws", .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.closed, 1000);
    CHECK(x.closed && x.end.err == YC_NET_PROTOCOL);
    memset(&x, 0, sizeof x);
    char *nothing = yc_printf("ws://%s:9/ws", HOST);
    yc_ws_open(&(yc_ws_req){ .url = nothing, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.closed, 8000);
    CHECK(x.closed && !x.opened && (x.end.err == YC_NET_CONNECT || x.end.err == YC_NET_PROTOCOL));
    free(nothing);
    if (P_TLS) {
        memset(&x, 0, sizeof x);
        char *t = yc_printf("wss://%s:%d/ws", HOST, P_TLS);
        yc_ws_open(&(yc_ws_req){ .url = t, .impl = impl }, &WSCB, &x);
        ws_wait(&x, &x.closed, 5000);
        CHECK(x.closed && !x.opened && x.end.err == YC_NET_TLS);
        free(t);
    }
    memset(&x, 0, sizeof x);
    char *px = yc_printf("http://%s:%d", HOST, P_PROXY);
    yc_ws_open(&(yc_ws_req){ .url = "wss://example.invalid/ws", .proxy = px, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.closed, 5000);
    CHECK(x.closed && !x.opened && x.end.err == YC_NET_PROXY);
    free(px);
    free(u);
}


/* ---- the model API runner (core/llm/llm.c) against tests/mock_net.py's endpoints ---- */

typedef struct { bool done; int err, finish, status; bool cut; yc_buf text; int64_t in, out; char why[300]; int events; } llr;

static void llm_ev(void *u, const yc_llm_event *e) {
    llr *x = u;
    x->events++;
    if (e->kind == YC_LLM_TEXT) yc_buf_append(&x->text, e->text, e->n);
    if (e->kind == YC_LLM_USAGE) { if (e->in) x->in = e->in; if (e->out) x->out = e->out; }
    if (e->kind == YC_LLM_DONE) { x->done = true; x->finish = e->finish; x->cut = e->cut; }
    if (e->kind == YC_LLM_ERROR) { x->done = true; x->err = e->err; x->status = e->status; yc_snprintf(x->why, sizeof x->why, "%.*s", (int)e->n, e->text ? e->text : ""); }
}

static void llm_run(int api, const char *model, const char *key, size_t max_text, llr *x) {
    memset(x, 0, sizeof *x);
    char *base = yc_printf("http://%s:%d/%s", HOST, P_HTTP, api == YC_LLM_CHAT ? "v1" : "anthropic");
    yc_llm_msg m[] = { { "user", "ping" } };
    yc_llm_req r = { .api = api, .base_url = base, .key = key, .model = model, .system = "sys", .msgs = m, .nmsgs = 1, .max_tokens = 50,
                     .think = YC_LLM_THINK_OFF, .temperature = -1, .total_ms = 10000, .idle_ms = 5000, .max_text = max_text };
    yc_llm_start(&r, llm_ev, x);
    uint64_t until = uv_now(&loop) + 12000;
    while (!x->done && uv_now(&loop) < until) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); uv_update_time(&loop); }
    free(base);
}

static bool text_is(const llr *x, const char *want) { return x->text.p && !strcmp(x->text.p, want); }

static void llm_cases(void) {
    printf("  llm: the runner\n");
    llr x;
    llm_run(YC_LLM_CHAT, "echo", "sk-test", 0, &x);
    CHECK(x.done && !x.err && text_is(&x, "Hello, ping") && x.in == 7 && x.out == 3 && x.finish == YC_LLM_STOP);
    yc_buf_free(&x.text);
    llm_run(YC_LLM_CHAT, "echo-req", "sk-test", 0, &x);
    CHECK(x.done && !x.err && x.text.p && strstr(x.text.p, "Bearer sk-test") && strstr(x.text.p, "text/event-stream")
          && strstr(x.text.p, "\"stream\": true") && strstr(x.text.p, "\"content\": \"sys\""));
    yc_buf_free(&x.text);
    llm_run(YC_LLM_CHAT, "auth", "bad", 0, &x);
    CHECK(x.done && x.err == YC_LLM_E_AUTH && x.status == 401 && !strcmp(x.why, "Invalid API key"));
    yc_buf_free(&x.text);
    llm_run(YC_LLM_CHAT, "server", "k", 0, &x);   /* tried three times (two waits), then said */
    CHECK(x.done && x.err == YC_LLM_E_SERVER && x.status == 500);
    yc_buf_free(&x.text);
    llm_run(YC_LLM_CHAT, "rate-once", "k", 0, &x);   /* 429, Retry-After 1, then the answer */
    CHECK(x.done && !x.err && text_is(&x, "Hello, ping"));
    yc_buf_free(&x.text);
    llm_run(YC_LLM_CHAT, "streamopts", "k", 0, &x);   /* refused stream_options: sent again without */
    CHECK(x.done && !x.err && text_is(&x, "Hello, ping") && x.out == 0);
    yc_buf_free(&x.text);
    llm_run(YC_LLM_CHAT, "nostream", "k", 0, &x);
    CHECK(x.done && !x.err && text_is(&x, "whole") && x.out == 1);
    yc_buf_free(&x.text);
    llm_run(YC_LLM_CHAT, "long", "k", 2500, &x);   /* past max_text: cut, ended */
    CHECK(x.done && !x.err && x.cut && x.text.len == 2500 && x.finish == YC_LLM_LENGTH);
    yc_buf_free(&x.text);
    llm_run(YC_LLM_CHAT, "drop", "k", 0, &x);   /* cut off after the first words: an error, not tried again */
    CHECK(x.done && x.err && x.text.p && !strcmp(x.text.p, "Hello, "));
    yc_buf_free(&x.text);
    llm_run(YC_LLM_MESSAGES, "echo", "sk-ant", 0, &x);
    CHECK(x.done && !x.err && text_is(&x, "bearer:sys:ping") && x.in == 9 && x.out == 4);
    yc_buf_free(&x.text);
    llm_run(YC_LLM_MESSAGES, "auth", "bad", 0, &x);
    CHECK(x.done && x.err == YC_LLM_E_AUTH && !strcmp(x.why, "invalid x-api-key"));
    yc_buf_free(&x.text);
    yc_llm_stats st;
    yc_llm_get_stats(&st);
    CHECK(st.running == 0 && st.retries >= 3);
}

static bool start_mock(uv_process_t *proc, uv_pipe_t *in, const char *portfile) {
    char *script = yc_printf("%s/tests/mock_net.py", YCODE_SOURCE_DIR);
#ifdef _WIN32
    char *py = "python";
#else
    char *py = "python3";
#endif
    if (getenv("YCODE_TEST_PYTHON") && *getenv("YCODE_TEST_PYTHON")) py = getenv("YCODE_TEST_PYTHON");   /* (tests/run.sh's: Windows' Miniconda) */
    char *args[] = { py, "-I", script, (char *)portfile, "--stdin", NULL };
    uv_pipe_init(&loop, in, 0);
    uv_stdio_container_t io[3];
    io[0].flags = UV_CREATE_PIPE | UV_READABLE_PIPE;
    io[0].data.stream = (uv_stream_t *)in;
    io[1].flags = UV_IGNORE;
    io[2].flags = UV_INHERIT_FD;
    io[2].data.fd = 2;
    uv_process_options_t o = { 0 };
    o.file = py;
    o.args = args;
    o.stdio_count = 3;
    o.stdio = io;
    o.exit_cb = mock_exit;
    int rc = uv_spawn(&loop, proc, &o);
    free(script);
    if (rc) { uv_close((uv_handle_t *)in, NULL); return false; }
    for (int i = 0; i < 300 && !yc_fs_exists(portfile); i++) uv_sleep(50);
    size_t n;
    char *js = yc_fs_read(portfile, 4096, &n);
    if (!js) return false;
    const char *h = strstr(js, "\"http\": "), *p = strstr(js, "\"proxy\": "), *t = strstr(js, "\"tls\": ");
    P_HTTP = h ? atoi(h + 8) : 0;
    P_PROXY = p ? atoi(p + 9) : 0;
    P_TLS = t ? atoi(t + 7) : 0;
    if (strstr(js, "\"host\": \"::1\"")) yc_snprintf(HOST, sizeof HOST, "[::1]");
    if (getenv("YCODE_TEST_NET_SAY")) printf("  net: mock ports %d %d %d (%s)\n", P_HTTP, P_PROXY, P_TLS, js);
    free(js);
    return P_HTTP && P_PROXY;
}

void test_net(void) {
    test_urls();
    test_heads();
    test_sse();
    const char *want = getenv("YCODE_TEST_NET");
    if (want && !strcmp(want, "0")) return;
    char dir[512];
    if (!unit_tmpdir(dir, sizeof dir, "ycode-net")) { CHECK(0); return; }
    uv_loop_init(&loop);
    yc_core_sched_init(&loop);
    yc_net_setup(&loop);
    yc_ws_setup(&loop);
    yc_net_env_ready();
    char *portfile = yc_printf("%s/ports.json", dir);
    uv_process_t proc;
    uv_pipe_t in;
    if (!start_mock(&proc, &in, portfile)) {
        printf("  net: no python3 or tests/mock_net.py did not start: the requests left out\n");
    } else {
        cases(yc_http_curl(), dir);
        test_bridge();
        llm_cases();
        if (yc_http_native() != yc_http_curl()) cases(yc_http_native(), dir);
        if (yc_ws_available()) ws_cases(yc_wss_native());
        else {
            wsr x = { 0 };
            yc_ws_open(&(yc_ws_req){ .url = "wss://example.test/" }, &WSCB, &x);
            ws_wait(&x, &x.closed, 1000);
            CHECK(x.closed && x.end.err == YC_NET_UNAVAILABLE);
            printf("  ws: none on this platform\n");
        }
        uv_process_kill(&proc, SIGTERM);
        uv_close((uv_handle_t *)&in, NULL);
        uv_close((uv_handle_t *)&proc, NULL);
    }
    yc_net_stats st;
    yc_net_get_stats(&st);
    CHECK(st.running == 0 && st.waiting == 0);
    for (int i = 0; i < 20; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(5); }
    free(portfile);
    unit_rmtree(dir);
    /* (the loop stays: core/net's handle in it; test_sched makes its own) */
}
