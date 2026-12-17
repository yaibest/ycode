/* media/unxz.c: any bytes as an .xz (XZ Embedded's decoder): nothing read past the end, never more out than the limit,
 * a NUL after what came out; refused with a reason, never a crash. */
#include "media/unxz.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char *in = malloc(size ? size : 1);   /* exactly size bytes */
    memcpy(in, data, size);
    char *out = NULL;
    size_t n = 0;
    const char *why = NULL;
    size_t limit = (size_t)1 << 20;
    if (yc_unxz(in, size, limit, &out, &n, &why)) {
        if (why || !out || n > limit || out[n]) abort();
    } else if (!why || out) abort();
    free(out);
    free(in);
    return 0;
}
