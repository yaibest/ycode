/* HTTP(S) requests on this platform (docs/design/os/network.md N3, N4): one request out, its response's head and body
 * back as they come. Three ways, one interface:
 *   http_mac.m   NSURLSession: the system's proxies (PAC too) and certificate trust (the keychain)
 *   http_win.c   WinHTTP, asynchronous: the system's proxies (PAC, WPAD), its certificate store, its logon for a proxy
 *   http_curl.c  a curl process, read through libuv: Linux's way; built everywhere (YCODE_HTTP=curl, the tests)
 * The core uses it only through core/net (net.h), which keeps the rules every way must follow the same and does once
 * what is the same for all: deadlines, redirects, limits, logs, the queue. What each way must do:
 *   - never follow a redirect: a 3xx comes back as the response (core/net decides);
 *   - no cookies, no cache, no stored credentials, no server authentication; a proxy's only by the system's own logon;
 *   - the system's certificate trust only, nothing that skips it; TLS 1.2 at least;
 *   - callbacks may come on any thread, one at a time for a request, in order: on_head once (when a response came),
 *     on_data zero or more times, on_done exactly once; nothing after on_done; none from inside start, pause, cancel;
 *   - pause stops on_data soon (a read already under way may still come); cancel ends it with on_done(CANCELLED), unless
 *     another end was already on its way;
 *   - the handle stays valid until release, which the owner calls once after on_done (pause, cancel there: no-ops);
 *   - the request's strings and body are the caller's until on_done. */
#ifndef YB_OS_HTTP_H
#define YB_OS_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <uv.h>

/* how a request ended (N7). HTTP statuses are not errors: a 404 is an OK end with its status */
enum {
    YB_NET_OK,
    YB_NET_DNS,           /* the name could not be resolved (transient) */
    YB_NET_CONNECT,       /* refused, unreachable, the connection lost (transient) */
    YB_NET_PROXY,         /* the proxy could not be reached or would not let it through */
    YB_NET_TLS,           /* the certificate not trusted, a wrong name, the handshake failed */
    YB_NET_TIMEOUT,       /* connecting, the whole request, or nothing heard for too long (transient) */
    YB_NET_TOO_LARGE,     /* the head or the body past its limit */
    YB_NET_PROTOCOL,      /* a malformed answer, too many redirects, https to http, a URL not allowed */
    YB_NET_CANCELLED,
    YB_NET_UNAVAILABLE,   /* no way to make requests here (no curl, too old a curl) */
    YB_NET_BUSY,          /* core/net's queue full */
    YB_NET_ERRS
};
const char *yb_net_err_name(int err);   /* "ok", "dns" ...: logs and the tests */
bool yb_net_err_transient(int err);

typedef struct {
    const char *name, *value;   /* NUL-ended */
    bool secret;                /* its value never in a log or an error (a key) */
} yb_http_header;

typedef struct {
    const char *method;         /* "GET", "POST" ... */
    const char *url;            /* absolute, checked by core/net */
    const yb_http_header *headers;
    int nheaders;
    const char *body;           /* NULL: none */
    size_t nbody;
    const char *proxy;          /* NULL: the platform's way (the system's; curl: its environment); "": none; else "http://host:port" */
    int connect_ms;             /* until connected */
    int max_ms;                 /* a backstop past core/net's own deadlines */
} yb_http_request;

typedef struct {
    /* the head: the status line, "Name: value\r\n" lines, a blank line (each way writes it so) */
    void (*on_head)(void *u, int status, const char *head, size_t n);
    void (*on_data)(void *u, const char *p, size_t n);
    /* why: the outside words (curl's stderr, the system's error text), NULL none; os_code the way's own number */
    void (*on_done)(void *u, int err, long os_code, const char *why);
} yb_http_callbacks;

typedef struct yb_http yb_http;

typedef struct {
    const char *name;   /* "nsurlsession", "winhttp", "curl" */
    yb_http *(*start)(const yb_http_request *r, const yb_http_callbacks *cb, void *u);   /* never NULL */
    void (*pause)(yb_http *h, bool paused);
    void (*cancel)(yb_http *h);
    void (*release)(yb_http *h);
} yb_http_impl;

void yb_http_setup(uv_loop_t *loop);       /* once, on the loop's thread: curl's processes run on it */
const yb_http_impl *yb_http_curl(void);
const yb_http_impl *yb_http_native(void);  /* the platform's own (Linux: curl) */
const yb_http_impl *yb_http_default(void); /* native, or curl when YCODE_HTTP=curl */

#endif
