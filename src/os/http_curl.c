/* HTTP through a curl process (os/http.h; docs/design/os/network.md N4): Linux's way, built on every platform for
 * the tests and YCODE_HTTP=curl. Everything runs on the loop (yc_http_setup's): the process started by libuv, its
 * stdout read as it comes, nothing waited on.
 *
 * Its whole configuration goes in on stdin (`-K -`): the URL, the headers with the key, the body (data-raw, which
 * never reads a file for "@"), so the key is in no command line and no file. `include` puts the head before the body
 * on stdout; httphead.c finds its end (1xx heads, "100 Continue", are dropped; CONNECT's are not written,
 * suppress-connect-headers). No `compressed`: Windows' curl has no zlib, and the option would fail it. Only options
 * curl 7.54 has (Windows 10 1803's is 7.55); an older one stops at an option it does not know (exit 2: UNAVAILABLE).
 * Where curl is: macOS /usr/bin/curl; Windows System32's (Schannel: the system's certificate store), else the PATH's;
 * elsewhere the PATH's. YCODE_HTTP_CURL names another (tests). */
#include "os/http.h"
#include "base/app.h"
#include "os/env.h"
#include "base/httphead.h"
#include "base/util.h"
#include "os/fs.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include "os/win32.h"
#endif

#define CURL_READ (64u << 10)    /* one read of its stdout */
#define CURL_ERR_TAIL 1024       /* the end of its stderr kept, for why it failed */

static uv_loop_t *g_loop;

struct yc_http {
    uv_process_t proc;
    uv_pipe_t in, out, err;
    uv_timer_t later;            /* an end found before the process ran (it could not start): said on the next turn */
    uv_write_t wr;
    int open;                    /* handles not closed yet */
    yc_http_callbacks cb;
    void *u;
    char *cfg;                   /* what goes in on stdin (the key in it): wiped once written */
    size_t ncfg;
    yc_buf head;                 /* the head while it comes */
    char *rbuf;
    char errtail[CURL_ERR_TAIL];
    size_t nerr;
    int64_t exit_status;
    int fail;                    /* an end of our own (TOO_LARGE, PROTOCOL, UNAVAILABLE), 0 none */
    char *fail_why;
    bool spawned, exited, out_eof, err_eof, head_done, done, released, paused, cancelled, killed, closing, proxied;
#ifdef _WIN32
    HANDLE job;
#endif
};

static const char *curl_path(void) {
    static char *path;
    static bool tried;
    const char *own = yc_app_env("HTTP_CURL");
    if (own && *own) return own;
    if (tried && path) return path;
    tried = true;
#if defined(__APPLE__)
    path = yc_strdup("/usr/bin/curl");
#elif defined(_WIN32)
    const char *root = getenv("SystemRoot");
    char *sys = yc_printf("%s\\System32\\curl.exe", root && *root ? root : "C:\\Windows");
    if (yc_fs_exists(sys)) path = sys;
    else {
        free(sys);
        path = yc_env_ready() ? yc_env_which("curl") : NULL;
        if (path) fprintf(stderr, "%s net: no curl in System32, using %s\n", YC_APP.id, path);
    }
#else
    path = yc_env_ready() ? yc_env_which("curl") : NULL;
    if (!path && yc_fs_exists("/usr/bin/curl")) path = yc_strdup("/usr/bin/curl");
#endif
    if (!path) { tried = yc_env_ready(); return "curl"; }   /* (the environment not there yet: looked up again later) */
    return path;
}

/* a value in a curl config file: quoted, its \ " and line ends escaped */
static void cfg_str(yc_buf *b, const char *s, size_t n) {
    yc_buf_append(b, "\"", 1);
    size_t run = 0;
    for (size_t i = 0; i < n; i++) {
        const char *esc = NULL;
        switch (s[i]) {
        case '\\': esc = "\\\\"; break;
        case '"': esc = "\\\""; break;
        case '\n': esc = "\\n"; break;
        case '\r': esc = "\\r"; break;
        case '\t': esc = "\\t"; break;
        case '\v': esc = "\\v"; break;
        default: break;
        }
        if (!esc) continue;
        yc_buf_append(b, s + run, i - run);
        yc_buf_puts(b, esc);
        run = i + 1;
    }
    yc_buf_append(b, s + run, n - run);
    yc_buf_append(b, "\"\n", 2);
}

static void cfg_opt(yc_buf *b, const char *name, const char *v) {
    yc_buf_puts(b, name);
    yc_buf_puts(b, " = ");
    cfg_str(b, v, strlen(v));
}

static char *make_cfg(const yc_http_request *r, size_t *n, bool *proxied) {
    yc_buf b = { 0 };
    yc_buf_puts(&b, "silent\nshow-error\ninclude\nno-buffer\nsuppress-connect-headers\n");
    cfg_opt(&b, "proto", "=https,http");
    char num[32];
    yc_snprintf(num, sizeof num, "%.3f", (r->connect_ms > 0 ? r->connect_ms : 15000) / 1000.0);
    cfg_opt(&b, "connect-timeout", num);
    if (r->max_ms > 0) {
        yc_snprintf(num, sizeof num, "%.3f", r->max_ms / 1000.0);
        cfg_opt(&b, "max-time", num);
    }
    cfg_opt(&b, "request", r->method && *r->method ? r->method : "GET");
    cfg_opt(&b, "url", r->url);
    for (int i = 0; i < r->nheaders; i++) {
        char *h = yc_printf("%s: %s", r->headers[i].name, r->headers[i].value);
        cfg_opt(&b, "header", h);
        memset(h, 0, strlen(h));   /* (a key's: not left in freed memory) */
        free(h);
    }
    cfg_opt(&b, "header", "Expect:");   /* no "100 Continue" wait */
    *proxied = false;
    if (r->proxy && !*r->proxy) cfg_opt(&b, "noproxy", "*");
    else if (r->proxy) { cfg_opt(&b, "proxy", r->proxy); *proxied = true; }
    else *proxied = (yc_env_get("https_proxy") || yc_env_get("HTTPS_PROXY") || yc_env_get("http_proxy") || yc_env_get("ALL_PROXY"));
    const char *ca = yc_app_env("HTTP_CACERT");   /* (tests only: a local https server's own certificate, tools/test-update.sh) */
    if (ca && *ca) cfg_opt(&b, "cacert", ca);
    if (r->body) {
        yc_buf_puts(&b, "data-raw = ");
        cfg_str(&b, r->body, r->nbody);
    }
    *n = b.len;
    return yc_buf_take(&b);
}

/* ---- the end ---- */

static void maybe_free(yc_http *h) {
    if (!h->released || h->open) return;
    yc_buf_free(&h->head);
    if (h->cfg) { memset(h->cfg, 0, h->ncfg); free(h->cfg); }
    free(h->rbuf);
    free(h->fail_why);
#ifdef _WIN32
    if (h->job) CloseHandle(h->job);
#endif
    free(h);
}

static void on_closed(uv_handle_t *x) {
    yc_http *h = x->data;
    h->open--;
    maybe_free(h);
}

static void close_one(uv_handle_t *x) {
    if (!uv_is_closing(x)) uv_close(x, on_closed);
}

static void close_all(yc_http *h) {
    if (h->closing) return;
    h->closing = true;
    close_one((uv_handle_t *)&h->in);
    close_one((uv_handle_t *)&h->out);
    close_one((uv_handle_t *)&h->err);
    close_one((uv_handle_t *)&h->later);
    close_one((uv_handle_t *)&h->proc);
}

static void kill_it(yc_http *h) {
    if (!h->spawned || h->exited || h->killed) return;
    h->killed = true;
#ifdef _WIN32
    if (h->job) TerminateJobObject(h->job, 1);
    uv_process_kill(&h->proc, SIGTERM);
#else
    if (h->proc.pid > 0) kill(-h->proc.pid, SIGKILL);   /* its own group (detached): all of it */
    uv_process_kill(&h->proc, SIGKILL);
#endif
}

/* curl's exit code as a class (its man page, EXIT CODES) */
static int class_of(int64_t code, bool proxied) {
    switch (code) {
    case 2: case 4: return YC_NET_UNAVAILABLE;          /* an option it does not know, a feature not built in */
    case 5: return YC_NET_PROXY;                         /* the proxy's name */
    case 6: return YC_NET_DNS;
    case 7: case 55: case 56: case 18:
        return proxied && code != 18 ? YC_NET_PROXY : YC_NET_CONNECT;   /* (with a proxy, to it is the connection) */
    case 28: return YC_NET_TIMEOUT;
    case 35: case 51: case 53: case 54: case 58: case 59: case 60: case 64: case 66: case 77: case 80: case 82: case 83: case 90: case 91:
        return YC_NET_TLS;
    case 97: return YC_NET_PROXY;                        /* the proxy's handshake */
    case 63: return YC_NET_TOO_LARGE;
    default: return YC_NET_PROTOCOL;
    }
}

static void finish(yc_http *h) {
    if (h->done) return;
    h->done = true;
    int err;
    long code = (long)h->exit_status;
    char *why = NULL;
    if (h->fail) { err = h->fail; why = h->fail_why; h->fail_why = NULL; }
    else if (h->cancelled) err = YC_NET_CANCELLED;
    else if (h->exit_status == 0) {
        err = h->head_done ? YC_NET_OK : YC_NET_PROTOCOL;
        if (!h->head_done) why = yc_strdup("curl: no response head");
    } else {
        err = class_of(h->exit_status, h->proxied);
        size_t n = h->nerr;
        while (n && (h->errtail[n - 1] == '\n' || h->errtail[n - 1] == '\r')) n--;
        why = n ? yc_strndup(h->errtail, yc_utf8_trim(h->errtail, n)) : yc_printf("curl %ld", code);
    }
    close_all(h);
    h->cb.on_done(h->u, err, code, why);
    free(why);
}

static void maybe_finish(yc_http *h) {
    if (h->done) return;
    if (h->exited && ((h->out_eof && h->err_eof) || h->cancelled || h->fail)) finish(h);
}

static void fail(yc_http *h, int err, const char *why) {
    if (h->fail || h->done) return;
    h->fail = err;
    h->fail_why = yc_strdup(why);
    uv_read_stop((uv_stream_t *)&h->out);
    kill_it(h);
    maybe_finish(h);
}

/* ---- its output ---- */

static void alloc_cb(uv_handle_t *x, size_t suggested, uv_buf_t *buf) {
    (void)suggested;
    yc_http *h = x->data;
    if (!h->rbuf) { h->rbuf = malloc(CURL_READ); if (!h->rbuf) abort(); }
    *buf = uv_buf_init(h->rbuf, CURL_READ);   /* (one read at a time: stdout's and stderr's never overlap on the loop) */
}

static void take_head(yc_http *h, const char *p, size_t n) {
    yc_buf_append(&h->head, p, n);
    for (;;) {
        int status = 0;
        size_t hl = 0;
        int got = yc_http_head_parse(h->head.p, h->head.len, &status, &hl);
        if (got == 0) return;
        if (got < 0) {
            fail(h, h->head.len >= YC_HTTP_HEAD_LIMIT ? YC_NET_TOO_LARGE : YC_NET_PROTOCOL, "curl: not an HTTP response head");
            return;
        }
        if (status < 200) {   /* "100 Continue", "103 Early Hints": the real one follows */
            memmove(h->head.p, h->head.p + hl, h->head.len - hl);
            h->head.len -= hl;
            continue;
        }
        h->head_done = true;
        size_t rest = h->head.len - hl;
        h->cb.on_head(h->u, status, h->head.p, hl);
        if (rest && !h->done && !h->cancelled && !h->fail) h->cb.on_data(h->u, h->head.p + hl, rest);
        yc_buf_free(&h->head);
        return;
    }
}

static void on_stdout(uv_stream_t *s, ssize_t nread, const uv_buf_t *buf) {
    yc_http *h = s->data;
    if (nread > 0) {
        if (h->done || h->cancelled || h->fail) return;
        if (!h->head_done) take_head(h, buf->base, (size_t)nread);
        else h->cb.on_data(h->u, buf->base, (size_t)nread);
    } else if (nread < 0) {
        uv_read_stop(s);
        h->out_eof = true;
        maybe_finish(h);
    }
}

static void on_stderr(uv_stream_t *s, ssize_t nread, const uv_buf_t *buf) {
    yc_http *h = s->data;
    if (nread > 0) {
        size_t n = (size_t)nread;
        const char *p = buf->base;
        if (n >= CURL_ERR_TAIL) { p += n - CURL_ERR_TAIL; n = CURL_ERR_TAIL; h->nerr = 0; }
        if (h->nerr + n > CURL_ERR_TAIL) {
            size_t drop = h->nerr + n - CURL_ERR_TAIL;
            memmove(h->errtail, h->errtail + drop, h->nerr - drop);
            h->nerr -= drop;
        }
        memcpy(h->errtail + h->nerr, p, n);
        h->nerr += n;
    } else if (nread < 0) {
        uv_read_stop(s);
        h->err_eof = true;
        maybe_finish(h);
    }
}

static void on_exit_cb(uv_process_t *p, int64_t status, int sig) {
    yc_http *h = p->data;
    h->exited = true;
    h->exit_status = sig && !status ? -sig : status;
    maybe_finish(h);
}

static void on_written(uv_write_t *w, int status) {
    yc_http *h = w->data;
    (void)status;   /* (a failed write: curl ends with an error of its own) */
    memset(h->cfg, 0, h->ncfg);
    free(h->cfg);
    h->cfg = NULL;
    close_one((uv_handle_t *)&h->in);   /* EOF: the configuration is whole */
}

static void on_later(uv_timer_t *t) { finish(t->data); }

/* ---- the interface ---- */

static yc_http *curl_start(const yc_http_request *r, const yc_http_callbacks *cb, void *u) {
    yc_http *h = calloc(1, sizeof *h);
    if (!h) abort();
    h->cb = *cb;
    h->u = u;
    uv_pipe_init(g_loop, &h->in, 0);
    uv_pipe_init(g_loop, &h->out, 0);
    uv_pipe_init(g_loop, &h->err, 0);
    uv_timer_init(g_loop, &h->later);
    h->in.data = h->out.data = h->err.data = h->later.data = h->proc.data = h;
    h->wr.data = h;
    h->open = 4;
    h->cfg = make_cfg(r, &h->ncfg, &h->proxied);

    uv_stdio_container_t stdio[3];
    stdio[0].flags = UV_CREATE_PIPE | UV_READABLE_PIPE;
    stdio[0].data.stream = (uv_stream_t *)&h->in;
    stdio[1].flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE;
    stdio[1].data.stream = (uv_stream_t *)&h->out;
    stdio[2].flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE;
    stdio[2].data.stream = (uv_stream_t *)&h->err;
    const char *exe = curl_path();
    char *args[] = { (char *)exe, "-K", "-", NULL };
    uv_process_options_t o;
    memset(&o, 0, sizeof o);
    o.file = exe;
    o.args = args;
    o.env = yc_env_ready() ? yc_env_list() : NULL;   /* the proxies the person's shell sets (N6) */
    o.exit_cb = on_exit_cb;
    o.stdio_count = 3;
    o.stdio = stdio;
    o.flags = UV_PROCESS_DETACHED | UV_PROCESS_WINDOWS_HIDE;   /* its own group: a cancel ends all of it */
#ifdef _WIN32
    h->job = yc_kill_job();
    uv_win_spawn_job(h->job);
#endif
    int rc = uv_spawn(g_loop, &h->proc, &o);
#ifdef _WIN32
    uv_win_spawn_job(NULL);
#endif
    h->open++;   /* (the process handle: closed either way) */
    if (rc != 0) {
        h->exited = true;
        h->fail = YC_NET_UNAVAILABLE;
        h->fail_why = yc_printf("curl (%s): %s", exe, uv_strerror(rc));
        uv_timer_start(&h->later, on_later, 0, 0);
        return h;
    }
    h->spawned = true;
    uv_buf_t b = uv_buf_init(h->cfg, (unsigned)h->ncfg);
    if (uv_write(&h->wr, (uv_stream_t *)&h->in, &b, 1, on_written) != 0) { kill_it(h); close_one((uv_handle_t *)&h->in); }
    uv_read_start((uv_stream_t *)&h->out, alloc_cb, on_stdout);
    uv_read_start((uv_stream_t *)&h->err, alloc_cb, on_stderr);
    return h;
}

static void curl_pause(yc_http *h, bool paused) {
    if (h->done || h->paused == paused) return;
    h->paused = paused;
    if (h->out_eof || h->cancelled || h->fail) return;
    if (paused) uv_read_stop((uv_stream_t *)&h->out);
    else uv_read_start((uv_stream_t *)&h->out, alloc_cb, on_stdout);
}

static void curl_cancel(yc_http *h) {
    if (h->done || h->cancelled) return;
    h->cancelled = true;
    uv_read_stop((uv_stream_t *)&h->out);
    kill_it(h);
    maybe_finish(h);
}

static void curl_release(yc_http *h) {
    h->released = true;
    if (!h->done) { h->cancelled = true; kill_it(h); }   /* (released early: the owner is gone; nothing said to it) */
    if (!h->done) { h->done = true; close_all(h); }
    maybe_free(h);
}

static const yc_http_impl CURL_IMPL = { "curl", curl_start, curl_pause, curl_cancel, curl_release };

void yc_http_setup(uv_loop_t *loop) { g_loop = loop; }
const yc_http_impl *yc_http_curl(void) { return &CURL_IMPL; }
