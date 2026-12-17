/* The core's network host (docs/design/os/network.md N5, N6, N8): every outgoing HTTP(S) request goes through here.
 * It keeps, once for every way of making requests (os/http.h):
 *   - which URLs may go: https; http only to this computer, or a private network when the request allows it (a
 *     name looked up first, every address it has private); no user info; headers without line breaks
 *   - the queue: YC_NET_RUNNING_MAX at once, YC_NET_PER_HOST to one host, YC_NET_QUEUE_MAX waiting, past it BUSY;
 *     nothing starts before the login shell's environment is there (its proxies)
 *   - deadlines: the whole request (from yc_net_start, the wait in the queue too) and silence (no byte for idle_ms)
 *   - redirects: followed here, YC_NET_REDIRECTS at most, never https to http, a secret header dropped when the host
 *     changes, a POST turned into a GET for 301/302/303
 *   - limits: the body's (max_body; in memory at most YC_NET_MEM_MAX), YC_NET_CREDIT bytes in flight a request
 *     (the way paused past it)
 *   - the proxy (N6): the request's own, the setting's (yc_net_set_proxy), the environment's (NO_PROXY honoured), else
 *     the system's; this computer never through one
 *   - a line on stderr for a failure (YCODE_TRACE_NET=1: for every request): method, host, path without its query,
 *     status, how it ended, ms, bytes, the way. No header is ever written.
 * Everything here is on the loop: calls, and the callbacks it makes. */
#ifndef YC_NET_H
#define YC_NET_H

#include "os/http.h"
#include "base/url.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <uv.h>

#define YC_NET_RUNNING_MAX 32          /* requests at once; more wait */
#define YC_NET_PER_HOST 6              /* to one host and port at once; more wait */
#define YC_NET_QUEUE_MAX 256           /* waiting; past it a new one ends BUSY */
#define YC_NET_CREDIT (256u << 10)     /* a request's bytes come but not yet taken (queued, being written); past it the way pauses */
#define YC_NET_MEM_MAX (64u << 20)     /* a body gathered in memory (collect); a larger one only to a file */
#define YC_NET_REDIRECTS 3
#define YC_NET_CONNECT_MS 15000

enum { YC_NET_FILE = YC_NET_ERRS };    /* the body could not be written to its file (to_file) */

typedef struct {
    const char *method;                /* NULL: GET */
    const char *url;
    const yc_http_header *headers;     /* copied */
    int nheaders;
    const char *body;                  /* copied */
    size_t nbody;
    uint64_t owner;                    /* a thread's id, a feature's: yc_net_cancel_owner by it; 0 none */
    int total_ms, idle_ms;             /* both required (> 0) */
    int connect_ms;                    /* 0: YC_NET_CONNECT_MS */
    size_t max_body;                   /* required: past it, TOO_LARGE */
    bool collect;                      /* the body gathered and handed whole to on_done (no on_data) */
    const char *to_file;               /* the body written there (IO lane; 0600, made afresh; removed when it fails); no on_data */
    bool allow_lan_http;               /* http to a private network too (a provider's switch: N5) */
    bool no_redirect;                  /* a 3xx is the answer */
    bool secret_path;                  /* its path holds a key (Telegram's token): never logged, "/..." instead */
    const char *proxy;                 /* NULL: N6's choice; "": none; else that one */
    const yc_http_impl *impl;          /* NULL: yc_http_default() (tests choose) */
} yc_net_req;

typedef struct {
    int err;                           /* YC_NET_* (YC_NET_FILE) */
    int status;                        /* the final response's, 0 none */
    long os_code;
    const char *why;                   /* the outside words (curl's, the system's), or a YC_T id; NULL none */
    const char *head;                  /* the final response's head (status line, headers) */
    size_t nhead;
    const char *body;                  /* collect's */
    size_t nbody;
    const char *url;                   /* the final URL (after redirects) */
    size_t bytes;                      /* the body's bytes */
    double ms;
} yc_net_result;

typedef struct {
    void (*on_head)(void *u, uint64_t id, int status, const char *head, size_t n);   /* the final response's; optional */
    void (*on_data)(void *u, uint64_t id, const char *p, size_t n);                  /* neither collect nor to_file; optional */
    void (*on_done)(void *u, uint64_t id, const yc_net_result *r);                    /* exactly once (not after a cancel); required */
    void (*on_progress)(void *u, uint64_t id, size_t bytes);                          /* the body's bytes so far, as they come (to_file
                                                                                         and collect too); optional */
} yc_net_cb;

void yc_net_setup(uv_loop_t *loop);
uv_loop_t *yc_net_loop(void);                /* the one given to yc_net_setup */
/* a request; its id (never 0). Every end (a refusal too) comes to on_done, never from inside this call */
uint64_t yc_net_start(const yc_net_req *r, const yc_net_cb *cb, void *u);
void yc_net_cancel(uint64_t id);             /* ended; no callback after this, not even on_done */
void yc_net_cancel_owner(uint64_t owner);    /* every one of that owner's, the same way */
void yc_net_env_ready(void);                 /* the core: the environment is there, the queue may go */
void yc_net_set_proxy(const char *proxy);    /* the setting network.proxy: "" or NULL automatic */
void yc_net_shutdown(void);                  /* every request ended without a word; none taken after */

/* On a pool thread only (a task's work, never the loop): yc_net_start's request, waited for. For the work written as
 * steps on the pool (a quota's probes, a picture's fetch, the update); it holds its thread while it waits, as the curl
 * it replaced did; new code uses yc_net_start. The request goes as collect (or to_file); it ends early when the task's
 * cancel flag is set (proc.h's run limits) or past total_ms and a little. *out: its result's copies (yc_net_reply_free) */
typedef struct {
    int err, status;
    long os_code;
    char *why, *head, *body, *url;   /* malloc'd; body NUL-ended (nbody its bytes) */
    size_t nhead, nbody;
} yc_net_reply;
int yc_net_fetch(const yc_net_req *r, yc_net_reply *out);   /* out->err */
void yc_net_reply_free(yc_net_reply *r);
/* the reply in one line for a person: the outside words, else the class's id */
const char *yc_net_reply_why(const yc_net_reply *r);

typedef struct {
    unsigned long started, redirects, pauses;
    unsigned long ends[YC_NET_ERRS + 1];     /* by how they ended (YC_NET_FILE last) */
    unsigned long long bytes_in;
    int running, waiting, waiting_peak;
} yc_net_stats;
void yc_net_get_stats(yc_net_stats *out);
const char *yc_net_why_id(int err);          /* a YC_T id saying the class to a person ("core-net-dns" ...) */

/* shared with ws.c: N6's proxy for a URL (NULL the system's, "" none; a malloc'd one in *own); a header's name or value
 * fit to send (no line breaks, no control characters); the self tests' YCODE_NET_TEST_MAP applied (malloc'd) */
const char *yc_net_proxy_choice(const yc_url *u, bool has_own, const char *own_proxy, char **own);
bool yc_net_header_ok(const char *s, bool name);
char *yc_net_test_map(const char *url);

#endif
