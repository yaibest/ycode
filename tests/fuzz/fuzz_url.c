/* URLs (base/url.c): any bytes as a URL, a Location against a fixed base, a NO_PROXY list and a host; whatever comes
 * out parses again, no read past the input. */
#include "base/url.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > 2 * YB_URL_MAX) return 0;
    char *s = malloc(size + 1);
    if (!s) return 0;
    memcpy(s, data, size);
    s[size] = 0;
    yb_url u;
    if (yb_url_parse(s, &u)) {
        if (u.port < 1 || u.port > 65535 || !u.host[0]) abort();
        const char *p = yb_url_path(s, &u);
        if (!p || (p != s + u.path_at && strcmp(p, "/"))) abort();
        (void)yb_host_loopback(u.host);
        (void)yb_ip_private(u.host);
    }
    char *r = yb_url_resolve("https://a.example:8443/x/y?z=1", s, size);
    if (r) { yb_url v; if (!yb_url_parse(r, &v)) abort(); free(r); }
    char *nl = memchr(s, '\n', size);
    if (nl) { *nl = 0; (void)yb_no_proxy_match(s, nl + 1); }
    (void)yb_ip_literal(s);
    free(s);
    return 0;
}
