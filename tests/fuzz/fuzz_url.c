/* URLs (base/url.c): any bytes as a URL, a Location against a fixed base, a NO_PROXY list and a host; whatever comes
 * out parses again, no read past the input. */
#include "base/url.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > 2 * YC_URL_MAX) return 0;
    char *s = malloc(size + 1);
    if (!s) return 0;
    memcpy(s, data, size);
    s[size] = 0;
    yc_url u;
    if (yc_url_parse(s, &u)) {
        if (u.port < 1 || u.port > 65535 || !u.host[0]) abort();
        const char *p = yc_url_path(s, &u);
        if (!p || (p != s + u.path_at && strcmp(p, "/"))) abort();
        (void)yc_host_loopback(u.host);
        (void)yc_ip_private(u.host);
    }
    char *r = yc_url_resolve("https://a.example:8443/x/y?z=1", s, size);
    if (r) { yc_url v; if (!yc_url_parse(r, &v)) abort(); free(r); }
    char *nl = memchr(s, '\n', size);
    if (nl) { *nl = 0; (void)yc_no_proxy_match(s, nl + 1); }
    (void)yc_ip_literal(s);
    free(s);
    return 0;
}
