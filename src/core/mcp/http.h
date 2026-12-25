/* Just enough HTTP/1.1 for the local MCP service (mcp.c) and the bots' hooks (bot/hook.c): requests read from a connection's bytes as they
 * come, a Content-Length body each (chunked bodies are refused), several on one connection. No I/O here;
 * outside input (any local process can connect): tests/fuzz/fuzz_http.c. */
#ifndef YC_HTTP_H
#define YC_HTTP_H
#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>

#define YC_HTTP_HEAD_MAX (16u << 10)   /* a request line and headers; longer: refused */
#define YC_HTTP_BODY_MAX (1u << 20)    /* a body; longer: refused */

typedef struct {
    yb_buf in;              /* bytes not yet a whole request */
    size_t used;            /* of them, the last request's (dropped on the next call) */
    size_t body_max;        /* a body's most here; 0: YC_HTTP_BODY_MAX */
} yc_http_conn;

typedef struct {
    char method[16];
    char path[256];
    char auth[256];         /* the Authorization header's value, "" none */
    bool origin;            /* an Origin header: a web page's script sent it */
    const char *body;       /* into the connection's buffer: valid until the next yc_http_next */
    size_t nbody;
} yc_http_req;

/* Feeds n bytes (n 0: none, only the next request looked for): 1 a whole request is in *req, 0 more bytes are
 * needed, -1 the peer sent something not taken (too long, malformed, chunked): answer 400 and close; -2 its body is
 * longer than taken here: 413. */
int yc_http_feed(yc_http_conn *c, const char *data, size_t n, yc_http_req *req);
void yc_http_free(yc_http_conn *c);

/* a response: status line, Content-Type (NULL: none), Content-Length, the body; malloc'd, *len its length */
char *yc_http_response(int status, const char *content_type, const char *body, size_t nbody, size_t *len);

#endif
