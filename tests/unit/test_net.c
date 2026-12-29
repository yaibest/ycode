/* The network layer (docs/design/os/network.md N11): the pure parts (URLs, a response's head, server-sent events),
 * then the same cases through every way this platform has (curl; NSURLSession on macOS, WinHTTP on Windows) against
 * tests/mock_net.py, through core/net. The ways must agree: a case that one passes and another fails is a bug in
 * that way. YCODE_TEST_NET=0 leaves the second part out (no python3: it is left out too, said so). */
#include "unit.h"
#include "base/httphead.h"
#include "base/sha256.h"
#include "base/url.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/net.h"
#include "text/sse.h"
#include "os/ws.h"
#include "llm/llm.h"
#include "core/lanes.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

/* ---- pure ---- */

static void test_urls(void) {
    yb_url u;
    CHECK(yb_url_parse("https://Api.Example.com/v1/chat?x=1", &u) && !strcmp(u.host, "api.example.com") && u.port == 443 && !u.port_given);
    CHECK(!strcmp(yb_url_path("https://Api.Example.com/v1/chat?x=1", &u), "/v1/chat?x=1"));
    CHECK(yb_url_parse("http://[::1]:11434", &u) && u.ipv6 && !strcmp(u.host, "::1") && u.port == 11434 && !strcmp(yb_url_path("http://[::1]:11434", &u), "/"));
    CHECK(!yb_url_parse("https://user:pw@example.com/", &u));
    CHECK(!yb_url_parse("ftp://example.com/", &u));
    CHECK(!yb_url_parse("https://exa mple.com/", &u));
    CHECK(!yb_url_parse("https://example.com:0/", &u) && !yb_url_parse("https://example.com:70000/", &u) && !yb_url_parse("https://:80/", &u));
    CHECK(yb_host_loopback("localhost") && yb_host_loopback("127.0.0.5") && yb_host_loopback("::1") && !yb_host_loopback("10.0.0.1"));
    CHECK(yb_ip_private("10.1.2.3") && yb_ip_private("172.20.0.1") && !yb_ip_private("172.32.0.1") && yb_ip_private("192.168.1.9"));
    CHECK(yb_ip_private("fd00::1") && yb_ip_private("fe80::1") && yb_ip_private("::ffff:192.168.0.1") && !yb_ip_private("2001:db8::1"));
    CHECK(!yb_ip_private("8.8.8.8") && !yb_ip_private("nas.local") && !yb_ip_private("010.0.0.1"));
    char *r = yb_url_resolve("https://a.com/x/y?q", "/z", 2);
    CHECK(r && !strcmp(r, "https://a.com/z"));
    free(r);
    r = yb_url_resolve("https://a.com/x/y?q", "w#f", 3);
    CHECK(r && !strcmp(r, "https://a.com/x/w"));
    free(r);
    r = yb_url_resolve("https://a.com/x", "//b.com/p", 9);
    CHECK(r && !strcmp(r, "https://b.com/p"));
    free(r);
    r = yb_url_resolve("https://a.com/x", "http://c.com/", 13);
    CHECK(r && !strcmp(r, "http://c.com/"));
    free(r);
    CHECK(!yb_url_resolve("https://a.com/x", "javascript:x", 12));
    CHECK(yb_no_proxy_match("localhost, .corp.com ,10.0.0.1", "git.corp.com") && yb_no_proxy_match("corp.com", "corp.com"));
    CHECK(!yb_no_proxy_match("corp.com", "notcorp.com") && yb_no_proxy_match("*", "x") && yb_no_proxy_match("a.com:8080", "a.com"));
    CHECK(!yb_no_proxy_match("0.0.1", "10.0.0.1"));
}

static void test_heads(void) {
    const char *h = "HTTP/1.1 302 Found\r\nLocation:  /next \r\nX-A: b\r\n\r\nbody";
    int st = 0;
    size_t hl = 0;
    CHECK(yb_http_head_parse(h, strlen(h), &st, &hl) == 1 && st == 302 && hl == strlen(h) - 4);
    CHECK(yb_http_head_parse(h, 20, &st, &hl) == 0);
    size_t vl;
    const char *v = yb_http_head_get(h, hl, "location", &vl);
    CHECK(v && vl == 5 && !memcmp(v, "/next", 5));
    CHECK(!yb_http_head_get(h, hl, "X-Missing", &vl));
    CHECK(yb_http_head_parse("HTTP/2 200\n\n", 12, &st, &hl) == 1 && st == 200 && hl == 12);
    CHECK(yb_http_head_parse("garbage\r\n\r\n", 11, &st, &hl) == -1);
    CHECK(yb_http_head_parse("HTTP/1.1 200 OK\r\nBad Header\r\n\r\n", 31, &st, &hl) == -1);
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
        yb_sse s = { 0 };
        sse_seen seen = { 0 };
        size_t n = strlen(in);
        if (!pass) yb_sse_feed(&s, in, n, sse_take, &seen);
        else for (size_t i = 0; i < n; i++) yb_sse_feed(&s, in + i, 1, sse_take, &seen);
        CHECK(seen.n == 2 && !strcmp(seen.got, "a\nb|[DONE]|"));
        yb_sse_free(&s);
    }
    yb_sse s = { 0 };
    s.max = 8;
    sse_seen seen = { 0 };
    CHECK(yb_sse_feed(&s, "data: 0123456789\n", 17, sse_take, &seen) == -1 && yb_sse_feed(&s, "\n", 1, sse_take, &seen) == -1);
    yb_sse_free(&s);
    /* CR alone ends a line; CR LF split across two pieces is one end */
    yb_sse t = { 0 };
    sse_seen ts = { 0 };
    yb_sse_feed(&t, "data: 1\r", 8, sse_take, &ts);
    yb_sse_feed(&t, "\n\r", 2, sse_take, &ts);
    yb_sse_feed(&t, "data: 2\r\r", 9, sse_take, &ts);
    CHECK(ts.n == 2 && !strcmp(ts.got, "1|2|"));
    yb_sse_free(&t);
}

/* ---- through the ways, against tests/mock_net.py ---- */

static uv_loop_t loop;
static int P_HTTP, P_PROXY, P_TLS;
static char HOST[64] = "127.0.0.1";   /* the mock's address as a URL has it: "[::1]" or "127.0.0.1" */

typedef struct {
    bool done, headed;
    yb_net_result r;
    char *body, *why, *url;
    size_t nbody;
    yb_buf stream;
    uint64_t first_data, at_done;
    int datas;
    bool cancel_after_first;
    uint64_t id;
} res;

static void on_head(void *u, uint64_t id, int status, const char *head, size_t n) { (void)id; (void)status; (void)head; (void)n; ((res *)u)->headed = true; }
static void on_data(void *u, uint64_t id, const char *p, size_t n) {
    res *x = u;
    if (!x->datas++) x->first_data = uv_now(&loop);
    yb_buf_append(&x->stream, p, n);
    if (x->cancel_after_first) { yb_net_cancel(id); x->done = true; }
}
static void on_done(void *u, uint64_t id, const yb_net_result *r) {
    (void)id;
    res *x = u;
    if (x->done) { x->r.err = -99; return; }   /* (after a cancel: never) */
    x->done = true;
    x->r = *r;
    x->at_done = uv_now(&loop);
    x->body = r->body ? yb_strndup(r->body, r->nbody) : NULL;
    x->nbody = r->nbody;
    x->why = yb_strdup(r->why);
    x->url = yb_strdup(r->url);
}
static const yb_net_cb CB = { on_head, on_data, on_done };

static void res_free(res *x) { free(x->body); free(x->why); free(x->url); yb_buf_free(&x->stream); memset(x, 0, sizeof *x); }

static void wait_done(res *x, int max_ms) {
    uint64_t until = uv_now(&loop) + (uint64_t)max_ms;
    while (!x->done && uv_now(&loop) < until) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); uv_update_time(&loop); }
}

static char *url(const char *path) { return yb_printf("http://%s:%d%s", HOST, P_HTTP, path); }

/* runs one request through impl; *x its result */
static void get(const yb_http_impl *impl, yb_net_req q, res *x) {
    memset(x, 0, sizeof *x);
    q.impl = impl;
    if (!q.total_ms) q.total_ms = 10000;
    if (!q.idle_ms) q.idle_ms = 10000;
    if (!q.max_body) q.max_body = 4u << 20;
    x->id = yb_net_start(&q, &CB, x);
    wait_done(x, q.total_ms + 3000);
}

static bool has(const res *x, const char *s) { return x->body && strstr(x->body, s); }

static bool name_resolves(const char *host) {
    uv_getaddrinfo_t g;
    int rc = uv_getaddrinfo(&loop, &g, NULL, host, "443", NULL);
    if (rc == 0 && g.addrinfo) uv_freeaddrinfo(g.addrinfo);
    return rc == 0;
}

static void cases(const yb_http_impl *impl, const char *dir) {
    printf("  net: %s\n", impl->name);
    res x;
    char *u;

    /* a GET: its status, our User-Agent */
    u = url("/echo");
    get(impl, (yb_net_req){ .url = u, .collect = true }, &x);
    bool echoed = x.done && x.r.err == YB_NET_OK && x.r.status == 200 && has(&x, "\"method\": \"GET\"") && has(&x, "ycode/");
    if (!echoed) printf("  net: GET /echo: done %d, err %d (%s), status %d, %.0f ms, %zu bytes: %.200s\n", x.done, x.r.err, x.why ? x.why : "-", x.r.status, x.r.ms, x.nbody, x.body ? x.body : "-");
    CHECK(echoed);
    res_free(&x);

    /* a POST with a body and a secret header */
    yb_http_header hs[] = { { "X-Key", "sk-secret", true }, { "Content-Type", "application/json", false } };
    get(impl, (yb_net_req){ .method = "POST", .url = u, .headers = hs, .nheaders = 2, .body = "{\"a\":\"é\"}", .nbody = strlen("{\"a\":\"é\"}"), .collect = true }, &x);
    CHECK(x.r.err == YB_NET_OK && has(&x, "sk-secret") && has(&x, "\\u00e9") && has(&x, "\"POST\""));
    res_free(&x);
    free(u);

    /* a body from a file: whole, its length said (not in chunks), a name with odd characters; not there: an end, no wait;
     * after a redirect to a GET it stays behind; with a body too: refused */
    char *up = yb_printf("%s/up [1] {a,b} \"q\".bin", dir);
#ifdef _WIN32
    free(up);
    up = yb_printf("%s/up [1] {a,b}.bin", dir);
#endif
    size_t nup = 3000001;
    char *bytes = malloc(nup);
    if (!bytes) abort();
    for (size_t i = 0; i < nup; i++) bytes[i] = (char)(i * 31 + (i >> 8));
    CHECK(yb_fs_write_atomic(up, bytes, nup, 0600, NULL));
    char sha[65];
    unsigned char dig[32];
    yb_sha256_of(bytes, nup, dig);
    for (int i = 0; i < 32; i++) yb_snprintf(sha + i * 2, 3, "%02x", dig[i]);
    yb_http_header uh[] = { { "Content-Type", "multipart/form-data; boundary=x", false } };
    const char *ways[] = { "/upload", "/upload/" };
    for (int i = 0; i < 2; i++) {
        u = url(ways[i]);
        get(impl, (yb_net_req){ .method = "POST", .url = u, .headers = uh, .nheaders = 1, .from_file = up, .collect = true }, &x);
        CHECK(x.r.err == YB_NET_OK && has(&x, "\"POST\"") && has(&x, "3000001") && has(&x, sha) && has(&x, "boundary=x") && has(&x, "\"te\": \"\""));
        CHECK(has(&x, i ? "\"path\": \"/upload/\"" : "\"path\": \"/upload\""));
        res_free(&x);
        free(u);
    }
    u = url("/redirect?to=/echo&code=303");
    get(impl, (yb_net_req){ .method = "POST", .url = u, .from_file = up, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_OK && has(&x, "\"GET\"") && has(&x, "\"body\": \"\""));
    res_free(&x);
    get(impl, (yb_net_req){ .method = "POST", .url = u, .from_file = up, .body = "a", .nbody = 1, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_PROTOCOL);
    res_free(&x);
    remove(up);
    free(u);
    u = url("/upload");
    get(impl, (yb_net_req){ .method = "POST", .url = u, .from_file = up, .collect = true }, &x);
    CHECK(x.done && x.r.err == YB_NET_PROTOCOL && x.r.ms < 5000);
    res_free(&x);
    free(u);
    free(up);
    free(bytes);

    /* events as they come, not at the end */
    u = url("/sse?n=5&ms=60");
    get(impl, (yb_net_req){ .url = u }, &x);
    CHECK(x.r.err == YB_NET_OK && x.datas >= 2 && x.at_done >= x.first_data + 150);
    yb_sse s = { 0 };
    sse_seen seen = { 0 };
    yb_sse_feed(&s, x.stream.p, x.stream.len, sse_take, &seen);
    CHECK(seen.n == 5 && !strcmp(seen.got, "0|1|2|3|4|") && !strcmp(seen.ev, "tick"));
    yb_sse_free(&s);
    res_free(&x);
    free(u);

    /* a status is not an error; its body comes */
    u = url("/status/429");
    get(impl, (yb_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_OK && x.r.status == 429 && has(&x, "status 429"));
    res_free(&x);
    free(u);

    /* redirects: followed; to another host the secret header stays behind; a loop ends */
    u = url("/redirect?to=/echo");
    get(impl, (yb_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_OK && x.r.status == 200 && x.url && strstr(x.url, "/echo"));
    res_free(&x);
    free(u);
    char *to = yb_printf("/redirect?to=http://localhost:%d/echo", P_HTTP);
    u = url(to);
    yb_http_header hs2[] = { { "X-Key", "sk-secret", true }, { "X-Plain", "kept", false } };
    get(impl, (yb_net_req){ .url = u, .headers = hs2, .nheaders = 2, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_OK && has(&x, "\"x-plain\": \"kept\"") && !has(&x, "sk-secret"));
    res_free(&x);
    free(u);
    free(to);
    u = url("/loop");
    get(impl, (yb_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_PROTOCOL);
    res_free(&x);
    free(u);
    u = url("/redirect?to=/echo");
    get(impl, (yb_net_req){ .url = u, .collect = true, .no_redirect = true }, &x);
    CHECK(x.r.err == YB_NET_OK && x.r.status == 302);
    res_free(&x);
    free(u);

    /* limits: in memory; to a file (past the credit: the way paused and resumed) */
    u = url("/big?n=200000");
    get(impl, (yb_net_req){ .url = u, .collect = true, .max_body = 100000 }, &x);
    CHECK(x.r.err == YB_NET_TOO_LARGE);
    res_free(&x);
    free(u);
    u = url("/big?n=3000000");
    char *file = yb_printf("%s/big.bin", dir);
    get(impl, (yb_net_req){ .url = u, .to_file = file, .max_body = 8u << 20 }, &x);
    size_t flen = 0;
    char *fdata = yb_fs_read(file, 16u << 20, &flen);
    CHECK(x.r.err == YB_NET_OK && x.r.bytes == 3000000 && fdata && flen == 3000000);
    free(fdata);
    remove(file);
    res_free(&x);
    free(u);
    u = url("/big?n=300000");
    get(impl, (yb_net_req){ .url = u, .to_file = file, .max_body = 100000 }, &x);
    CHECK(x.r.err == YB_NET_TOO_LARGE && !yb_fs_exists(file));
    res_free(&x);
    free(u);
    free(file);

    /* deadlines: silence, the whole */
    u = url("/idle?ms=3000");
    get(impl, (yb_net_req){ .url = u, .idle_ms = 500 }, &x);
    CHECK(x.r.err == YB_NET_TIMEOUT && x.r.ms < 2500);
    res_free(&x);
    free(u);
    u = url("/slowhead?ms=3000");
    get(impl, (yb_net_req){ .url = u, .total_ms = 500 }, &x);
    CHECK(x.r.err == YB_NET_TIMEOUT && x.r.ms < 2500);
    res_free(&x);
    free(u);

    /* a connection cut short, a compressed body, a head too large */
    u = url("/drop");
    get(impl, (yb_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.done && x.r.err != YB_NET_OK);
    res_free(&x);
    free(u);
    u = url("/gzip");
    get(impl, (yb_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_OK && x.nbody == 1200 && has(&x, "hello hello"));
    res_free(&x);
    free(u);
    u = url("/hugehead");
    get(impl, (yb_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.done && x.r.err != YB_NET_OK);
    res_free(&x);
    free(u);

    /* refused before anything goes: http off this computer, a header with a line break, a bad URL */
    get(impl, (yb_net_req){ .url = "http://8.8.8.8/", .collect = true }, &x);
    CHECK(x.r.err == YB_NET_PROTOCOL && x.why && strstr(x.why, "core-net-http-refused"));
    res_free(&x);
    get(impl, (yb_net_req){ .url = "http://8.8.8.8/", .allow_lan_http = true, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_PROTOCOL);
    res_free(&x);
    yb_http_header bad[] = { { "X-A", "a\r\nX-Injected: 1", false } };
    u = url("/echo");
    get(impl, (yb_net_req){ .url = u, .headers = bad, .nheaders = 1, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_PROTOCOL);
    res_free(&x);
    get(impl, (yb_net_req){ .url = "https://user@x.com/", .collect = true }, &x);
    CHECK(x.r.err == YB_NET_PROTOCOL);
    res_free(&x);

    /* the network refusing: nothing listening, no such name, a certificate nobody signed, a proxy saying no */
    char *refused = yb_printf("http://%s:9/", HOST);
    get(impl, (yb_net_req){ .url = refused, .collect = true }, &x);
    free(refused);
    CHECK(x.r.err == YB_NET_CONNECT);
    res_free(&x);
    if (name_resolves("no-such-host.invalid")) printf("  net: this computer's DNS answers for any name (a fake-IP proxy?): the DNS case left out\n");
    else {
        get(impl, (yb_net_req){ .url = "https://no-such-host.invalid/", .proxy = "", .collect = true }, &x);
        CHECK(x.r.err == YB_NET_DNS);
        res_free(&x);
    }
    if (P_TLS) {
        char *t = yb_printf("https://%s:%d/echo", HOST, P_TLS);
        get(impl, (yb_net_req){ .url = t, .collect = true }, &x);
        CHECK(x.r.err == YB_NET_TLS);
        res_free(&x);
        free(t);
    }
    char *px = yb_printf("http://%s:%d", HOST, P_PROXY);
    get(impl, (yb_net_req){ .url = "https://example.invalid/x", .proxy = px, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_PROXY);
    res_free(&x);
    char *seen_url = yb_printf("http://%s:%d/seen", HOST, P_PROXY);
    get(impl, (yb_net_req){ .url = seen_url, .collect = true }, &x);
    CHECK(has(&x, "example.invalid:443"));
    res_free(&x);
    free(seen_url);
    free(px);

    /* cancelled while it streams: not a word after, and the next one goes */
    free(u);
    u = url("/sse?n=50&ms=50");
    memset(&x, 0, sizeof x);
    x.cancel_after_first = true;
    yb_net_start(&(yb_net_req){ .url = u, .impl = impl, .total_ms = 10000, .idle_ms = 10000, .max_body = 1 << 20 }, &CB, &x);
    wait_done(&x, 5000);
    for (int i = 0; i < 50; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(4); }
    CHECK(x.done && x.r.err != -99 && x.datas >= 1);
    res_free(&x);
    free(u);
    u = url("/echo");
    get(impl, (yb_net_req){ .url = u, .collect = true }, &x);
    CHECK(x.r.err == YB_NET_OK);
    res_free(&x);
    free(u);
}

/* the pool's bridge (yb_net_fetch): a thread waits while this one runs the loop */
typedef struct { char *url; int total_ms; yb_net_reply rep; volatile bool done; } fetch_arg;
static void fetch_thread(void *p) {
    fetch_arg *f = p;
    yb_net_fetch(&(yb_net_req){ .url = f->url, .total_ms = f->total_ms, .idle_ms = f->total_ms, .max_body = 1 << 20 }, &f->rep);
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
    CHECK(f.rep.err == YB_NET_OK && f.rep.status == 200 && f.rep.body && strstr(f.rep.body, "\"GET\""));
    yb_net_reply_free(&f.rep);
    free(f.url);
    /* a deadline the request misses: the waiter comes back, the loop cancels it */
    memset(&f, 0, sizeof f);
    f.url = url("/slowhead?ms=2000");
    f.total_ms = 300;
    uv_thread_create(&t, fetch_thread, &f);
    for (int i = 0; i < 3000 && !f.done; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); }
    uv_thread_join(&t);
    CHECK(f.rep.err == YB_NET_TIMEOUT);
    yb_net_reply_free(&f.rep);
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
    yb_ws_end end;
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
static void ws_on_closed(void *u, uint64_t id, const yb_ws_end *e) {
    (void)id;
    wsr *x = u;
    if (x->closed) x->after_close = true;
    x->closed = true;
    x->end = *e;
    yb_snprintf(x->reason, sizeof x->reason, "%s", e->reason ? e->reason : "");
    x->end.reason = NULL;
    x->end.why = NULL;
}
static const yb_ws_cb WSCB = { ws_on_open, ws_on_msg, ws_on_closed };

static void ws_wait(wsr *x, bool *flag, int max_ms) {
    uint64_t until = uv_now(&loop) + (uint64_t)max_ms;
    while (!*flag && !x->closed && uv_now(&loop) < until) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); uv_update_time(&loop); }
}
static void ws_pump(int ms) { for (int i = 0; i < ms / 4; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(4); } }

/* sends text, waits for the next message */
static bool ws_ask(wsr *x, uint64_t id, const char *text) {
    int before = x->nmsg;
    if (!yb_ws_send(id, text, strlen(text), false)) return false;
    uint64_t until = uv_now(&loop) + 5000;
    while (x->nmsg == before && !x->closed && uv_now(&loop) < until) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); uv_update_time(&loop); }
    return x->nmsg > before;
}

static void ws_cases(const yb_wss_impl *impl) {
    printf("  ws: %s\n", impl->name);
    char *u = yb_printf("ws://%s:%d/ws", HOST, P_HTTP);
    yb_http_header hs[] = { { "X-Key", "sk-ws", true } };
    wsr x = { 0 };
    uint64_t id = yb_ws_open(&(yb_ws_req){ .url = u, .headers = hs, .nheaders = 1, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    CHECK(x.opened && !x.closed);
    CHECK(ws_ask(&x, id, "hello") && !strcmp(x.last, "hello") && !x.last_binary);
    int before = x.nmsg;
    CHECK(yb_ws_send(id, "\x01\x02\x00", 3, true));
    bool got = false;
    for (int i = 0; i < 2500 && !got; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); got = x.nmsg > before; }
    CHECK(got && x.last_binary && x.last_n == 3 && x.last[2] == 0);
    CHECK(ws_ask(&x, id, "hdr") && !strcmp(x.last, "sk-ws"));
    CHECK(ws_ask(&x, id, "frag") && !strcmp(x.last, "abc"));
    CHECK(ws_ask(&x, id, "ping") && !strcmp(x.last, "pong:p1"));
    CHECK(ws_ask(&x, id, "big:200000") && x.last_n == 200000);
    char *huge = malloc(YB_WSS_QUEUE + 1000);
    memset(huge, 'y', YB_WSS_QUEUE + 1000);
    CHECK(!yb_ws_send(id, huge, YB_WSS_QUEUE + 1000, true));   /* past the send queue */
    free(huge);
    CHECK(!yb_ws_send(id, "\xff\xfe", 2, false));   /* text that is not UTF-8 */
    yb_ws_send(id, "close", 5, false);
    ws_wait(&x, &x.closed, 5000);
    CHECK(x.closed && x.end.err == YB_NET_OK && x.end.code == 4000 && !strcmp(x.reason, "bye"));
    ws_pump(100);
    CHECK(!x.after_close);

    /* our own close, answered */
    memset(&x, 0, sizeof x);
    id = yb_ws_open(&(yb_ws_req){ .url = u, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    yb_ws_close(id, 1000, "done");
    ws_wait(&x, &x.closed, 7000);
    CHECK(x.closed && x.end.err == YB_NET_OK && x.end.code == 1000);

    /* a message past the limit; the connection cut; silence */
    memset(&x, 0, sizeof x);
    id = yb_ws_open(&(yb_ws_req){ .url = u, .impl = impl, .max_message = 1000 }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    yb_ws_send(id, "big:5000", 8, false);
    ws_wait(&x, &x.closed, 5000);
    CHECK(x.closed && x.end.err == YB_NET_TOO_LARGE);
    memset(&x, 0, sizeof x);
    id = yb_ws_open(&(yb_ws_req){ .url = u, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    yb_ws_send(id, "drop", 4, false);
    ws_wait(&x, &x.closed, 5000);
    CHECK(x.closed && x.end.err != YB_NET_OK);
    memset(&x, 0, sizeof x);
    id = yb_ws_open(&(yb_ws_req){ .url = u, .impl = impl, .idle_ms = 300 }, &WSCB, &x);
    ws_wait(&x, &x.closed, 3000);
    CHECK(x.closed && x.end.err == YB_NET_TIMEOUT && x.end.ms < 2000);

    /* cancelled: never a word after */
    memset(&x, 0, sizeof x);
    id = yb_ws_open(&(yb_ws_req){ .url = u, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.opened, 5000);
    yb_ws_cancel(id);
    ws_pump(200);
    CHECK(x.opened && !x.closed);

    /* refused, failing: ws off this computer, nothing listening, a certificate nobody signed, a proxy saying no */
    memset(&x, 0, sizeof x);
    yb_ws_open(&(yb_ws_req){ .url = "ws://8.8.8.8/ws", .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.closed, 1000);
    CHECK(x.closed && x.end.err == YB_NET_PROTOCOL);
    memset(&x, 0, sizeof x);
    char *nothing = yb_printf("ws://%s:9/ws", HOST);
    yb_ws_open(&(yb_ws_req){ .url = nothing, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.closed, 8000);
    CHECK(x.closed && !x.opened && (x.end.err == YB_NET_CONNECT || x.end.err == YB_NET_PROTOCOL));
    free(nothing);
    if (P_TLS) {
        memset(&x, 0, sizeof x);
        char *t = yb_printf("wss://%s:%d/ws", HOST, P_TLS);
        yb_ws_open(&(yb_ws_req){ .url = t, .impl = impl }, &WSCB, &x);
        ws_wait(&x, &x.closed, 5000);
        CHECK(x.closed && !x.opened && x.end.err == YB_NET_TLS);
        free(t);
    }
    memset(&x, 0, sizeof x);
    char *px = yb_printf("http://%s:%d", HOST, P_PROXY);
    yb_ws_open(&(yb_ws_req){ .url = "wss://example.invalid/ws", .proxy = px, .impl = impl }, &WSCB, &x);
    ws_wait(&x, &x.closed, 5000);
    CHECK(x.closed && !x.opened && x.end.err == YB_NET_PROXY);
    free(px);
    free(u);
}


/* ---- the model API runner (core/llm/llm.c) against tests/mock_net.py's endpoints ---- */

typedef struct { bool done; int err, finish, status; bool cut; yb_buf text; int64_t in, out; char why[300]; int events; } llr;

static void llm_ev(void *u, const ya_llm_event *e) {
    llr *x = u;
    x->events++;
    if (e->kind == YA_LLM_TEXT) yb_buf_append(&x->text, e->text, e->n);
    if (e->kind == YA_LLM_USAGE) { if (e->in) x->in = e->in; if (e->out) x->out = e->out; }
    if (e->kind == YA_LLM_DONE) { x->done = true; x->finish = e->finish; x->cut = e->cut; }
    if (e->kind == YA_LLM_ERROR) { x->done = true; x->err = e->err; x->status = e->status; yb_snprintf(x->why, sizeof x->why, "%.*s", (int)e->n, e->text ? e->text : ""); }
}

static void llm_run(int api, const char *model, const char *key, size_t max_text, llr *x) {
    memset(x, 0, sizeof *x);
    char *base = yb_printf("http://%s:%d/%s", HOST, P_HTTP, api == YA_LLM_CHAT ? "v1" : "anthropic");
    ya_llm_msg m[] = { { "user", "ping" } };
    ya_llm_req r = { .api = api, .base_url = base, .key = key, .model = model, .system = "sys", .msgs = m, .nmsgs = 1, .max_tokens = 50,
                     .think = YA_LLM_THINK_OFF, .temperature = -1, .total_ms = 10000, .idle_ms = 5000, .max_text = max_text };
    ya_llm_start(&r, llm_ev, x);
    uint64_t until = uv_now(&loop) + 12000;
    while (!x->done && uv_now(&loop) < until) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(2); uv_update_time(&loop); }
    free(base);
}

static bool text_is(const llr *x, const char *want) { return x->text.p && !strcmp(x->text.p, want); }

static void llm_cases(void) {
    printf("  llm: the runner\n");
    llr x;
    llm_run(YA_LLM_CHAT, "echo", "sk-test", 0, &x);
    CHECK(x.done && !x.err && text_is(&x, "Hello, ping") && x.in == 7 && x.out == 3 && x.finish == YA_LLM_STOP);
    yb_buf_free(&x.text);
    llm_run(YA_LLM_CHAT, "echo-req", "sk-test", 0, &x);
    CHECK(x.done && !x.err && x.text.p && strstr(x.text.p, "Bearer sk-test") && strstr(x.text.p, "text/event-stream")
          && strstr(x.text.p, "\"stream\": true") && strstr(x.text.p, "\"content\": \"sys\""));
    yb_buf_free(&x.text);
    llm_run(YA_LLM_CHAT, "auth", "bad", 0, &x);
    CHECK(x.done && x.err == YA_LLM_E_AUTH && x.status == 401 && !strcmp(x.why, "Invalid API key"));
    yb_buf_free(&x.text);
    llm_run(YA_LLM_CHAT, "server", "k", 0, &x);   /* tried three times (two waits), then said */
    CHECK(x.done && x.err == YA_LLM_E_SERVER && x.status == 500);
    yb_buf_free(&x.text);
    llm_run(YA_LLM_CHAT, "rate-once", "k", 0, &x);   /* 429, Retry-After 1, then the answer */
    CHECK(x.done && !x.err && text_is(&x, "Hello, ping"));
    yb_buf_free(&x.text);
    llm_run(YA_LLM_CHAT, "streamopts", "k", 0, &x);   /* refused stream_options: sent again without */
    CHECK(x.done && !x.err && text_is(&x, "Hello, ping") && x.out == 0);
    yb_buf_free(&x.text);
    llm_run(YA_LLM_CHAT, "nostream", "k", 0, &x);
    CHECK(x.done && !x.err && text_is(&x, "whole") && x.out == 1);
    yb_buf_free(&x.text);
    llm_run(YA_LLM_CHAT, "long", "k", 2500, &x);   /* past max_text: cut, ended */
    CHECK(x.done && !x.err && x.cut && x.text.len == 2500 && x.finish == YA_LLM_LENGTH);
    yb_buf_free(&x.text);
    llm_run(YA_LLM_CHAT, "drop", "k", 0, &x);   /* cut off after the first words: an error, not tried again */
    CHECK(x.done && x.err && x.text.p && !strcmp(x.text.p, "Hello, "));
    yb_buf_free(&x.text);
    llm_run(YA_LLM_MESSAGES, "echo", "sk-ant", 0, &x);
    CHECK(x.done && !x.err && text_is(&x, "bearer:sys:ping") && x.in == 9 && x.out == 4);
    yb_buf_free(&x.text);
    llm_run(YA_LLM_MESSAGES, "auth", "bad", 0, &x);
    CHECK(x.done && x.err == YA_LLM_E_AUTH && !strcmp(x.why, "invalid x-api-key"));
    yb_buf_free(&x.text);
    ya_llm_stats st;
    ya_llm_get_stats(&st);
    CHECK(st.running == 0 && st.retries >= 3);
}

static bool start_mock(uv_process_t *proc, uv_pipe_t *in, const char *portfile) {
    char *script = yb_printf("%s/tests/mock_net.py", YCODE_SOURCE_DIR);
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
    uint64_t t0 = uv_hrtime();
    for (int i = 0; i < 300 && !yb_fs_exists(portfile); i++) uv_sleep(50);
    /* The loop did not turn meanwhile and still has the time from before. A request's deadline is counted from the loop's
     * time: after a start slower than the deadline (macOS CI: 36 s against 10 s) the first request was over as it began. */
    uv_update_time(&loop);
    uint64_t took = (uv_hrtime() - t0) / 1000000;
    if (took > 5000) printf("  net: tests/mock_net.py took %llu ms to start\n", (unsigned long long)took);
    size_t n;
    char *js = yb_fs_read(portfile, 4096, &n);
    if (!js) return false;
    const char *h = strstr(js, "\"http\": "), *p = strstr(js, "\"proxy\": "), *t = strstr(js, "\"tls\": ");
    P_HTTP = h ? atoi(h + 8) : 0;
    P_PROXY = p ? atoi(p + 9) : 0;
    P_TLS = t ? atoi(t + 7) : 0;
    if (strstr(js, "\"host\": \"::1\"")) yb_snprintf(HOST, sizeof HOST, "[::1]");
    if (getenv("YCODE_TEST_NET_SAY")) printf("  net: mock ports %d %d %d (%s)\n", P_HTTP, P_PROXY, P_TLS, js);
    free(js);
    return P_HTTP && P_PROXY;
}

static void count_timer(uv_handle_t *h, void *u) { if (h->type == UV_TIMER && uv_is_active(h)) ++*(int *)u; }
static int timers_on(void) { int n = 0; uv_walk(&loop, count_timer, &n); return n; }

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
    yb_net_setup(&loop, YC_LANE_IO);
    yb_ws_setup(&loop);
    yb_net_env_ready();
    char *portfile = yb_printf("%s/ports.json", dir);
    uv_process_t proc;
    uv_pipe_t in;
    if (!start_mock(&proc, &in, portfile)) {
        printf("  net: no python3 or tests/mock_net.py did not start: the requests left out\n");
    } else {
        cases(yb_http_curl(), dir);
        test_bridge();
        llm_cases();
        if (yb_http_native() != yb_http_curl()) cases(yb_http_native(), dir);
        if (yb_ws_available()) {
            ws_cases(yb_wss_native());
            /* the shutdown with one open: nothing of it left running (its idle time kept a loop from ending) */
            wsr x = { 0 };
            char *u = yb_printf("ws://%s:%d/ws", HOST, P_HTTP);
            int before = timers_on();
            yb_ws_open(&(yb_ws_req){ .url = u, .idle_ms = 600000 }, &WSCB, &x);
            ws_wait(&x, &x.opened, 5000);
            CHECK(x.opened && timers_on() == before + 1);
            yb_ws_shutdown();
            CHECK(timers_on() == before);
            ws_pump(100);
            CHECK(!x.closed);
            free(u);
        }
        else {
            wsr x = { 0 };
            yb_ws_open(&(yb_ws_req){ .url = "wss://example.test/" }, &WSCB, &x);
            ws_wait(&x, &x.closed, 1000);
            CHECK(x.closed && x.end.err == YB_NET_UNAVAILABLE);
            printf("  ws: none on this platform\n");
        }
        uv_process_kill(&proc, SIGTERM);
        uv_close((uv_handle_t *)&in, NULL);
        uv_close((uv_handle_t *)&proc, NULL);
    }
    yb_net_stats st;
    yb_net_get_stats(&st);
    CHECK(st.running == 0 && st.waiting == 0);
    for (int i = 0; i < 20; i++) { uv_run(&loop, UV_RUN_NOWAIT); uv_sleep(5); }
    free(portfile);
    unit_rmtree(dir);
    /* (the loop stays: core/net's handle in it; test_sched makes its own) */
}
