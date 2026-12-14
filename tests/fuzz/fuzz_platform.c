/* A platform's config (proto/platform.h): any bytes, as JSON and as a link; a parsed one has a 16-digit id, 1 or 2
 * roots, a list within its bound, strings ended. The same bytes as a typed address: its URL ends in the config's path. */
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
    char in[512], url[300];
    size_t m = n < sizeof in - 1 ? n : sizeof in - 1;
    memcpy(in, d, m);
    in[m] = 0;
    if (yc_platform_address(in, url, sizeof url)) {
        static const char tail[] = "/.well-known/ycode-platform.json";
        size_t l = strlen(url);
        if (l < sizeof tail || strcmp(url + l - (sizeof tail - 1), tail) || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)) || strchr(url, '@')) abort();
    }
    return 0;
}
