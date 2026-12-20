/* A response's head (base/httphead.c): any bytes, whole or a prefix at a time; a head found lies within the bytes and
 * within the limit, a header's value within the head. */
#include "base/httphead.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    const char *p = (const char *)data;
    size_t step = size ? (size_t)(data[0] % 7) + 1 : 1;
    for (size_t n = 0; n <= size; n += step) {
        int status = 0;
        size_t hl = 0;
        int got = yb_http_head_parse(p, n, &status, &hl);
        if (got == 1) {
            if (hl > n || hl > YB_HTTP_HEAD_LIMIT || status < 100 || status > 999) abort();
            size_t vl;
            const char *v = yb_http_head_get(p, hl, "Location", &vl);
            if (v && (v < p || v + vl > p + hl)) abort();
            break;
        }
        if (got < 0) break;
    }
    size_t vl;
    const char *v = yb_http_head_get(p, size, "content-type", &vl);
    if (v && (v < p || v + vl > p + size)) abort();
    return 0;
}
