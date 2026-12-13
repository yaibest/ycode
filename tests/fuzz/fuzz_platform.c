/* A platform's config (proto/platform.h): any bytes, as JSON and as a link; a parsed one has a 16-digit id, 1 or 2
 * roots, a list within its bound, strings ended. */
#include "proto/platform.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    yc_platform p;
    const char *why = NULL;
    if (yc_platform_parse((const char *)d, n, &p, &why)) {
        if (strlen(p.id) != 16 || p.nroots < 1 || p.nroots > 2 || !p.serverlist_len || p.serverlist_len > YC_PLATFORM_LIST_MAX) abort();
        if (strlen(p.name) >= sizeof p.name || strlen(p.model_cred) >= sizeof p.model_cred) abort();
        yc_platform_free(&p);
    } else if (!why) abort();
    uint8_t out[64];
    size_t k = 0;
    if (yc_b64url_decode((const char *)d, n, out, sizeof out, &k) && k > sizeof out) abort();
    return 0;
}
