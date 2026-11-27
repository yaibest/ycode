/* The MCP service's HTTP requests (core/mcp/http.c), any bytes, fed in pieces whose sizes come from the
 * input: each request whole and within its limits, the buffer never past them, a refusal final. */
#include "core/mcp/http.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!size) return 0;
    size_t step = (size_t)(data[0] % 64) + 1;
    yc_http_conn c = { 0 };
    for (size_t at = 1; at < size;) {
        size_t n = size - at < step ? size - at : step;
        yc_http_req r;
        int got = yc_http_feed(&c, (const char *)data + at, n, &r);
        at += n;
        while (got == 1) {
            if (r.nbody > YC_HTTP_BODY_MAX || !r.method[0] || !r.path[0]) abort();
            if (r.nbody && (r.body < c.in.p || r.body + r.nbody > c.in.p + c.in.len)) abort();
            got = yc_http_feed(&c, NULL, 0, &r);
        }
        if (c.in.len > YC_HTTP_HEAD_MAX + YC_HTTP_BODY_MAX) abort();
        if (got < 0) break;
    }
    yc_http_free(&c);
    return 0;
}
