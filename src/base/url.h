/* URLs for the network layer (docs/design/os/network.md N2, N5): taking one apart, where it points (this computer, a
 * private network), a redirect's Location against the URL it came from, NO_PROXY. Pure: the URLs come from outside
 * (a profile, a server's redirect), so tests/fuzz/fuzz_url.c runs all of it. */
#ifndef YC_URL_H
#define YC_URL_H

#include <stdbool.h>
#include <stddef.h>

#define YC_URL_MAX 8192   /* bytes: a longer URL is refused */
#define YC_HOST_MAX 255

typedef struct {
    char scheme[8];              /* "http", "https", "ws", "wss" (lower case); nothing else is taken */
    char host[YC_HOST_MAX + 1];  /* lower case; an IPv6 address without its brackets */
    int port;                    /* the one given, else the scheme's */
    bool port_given, ipv6;
    size_t path_at;              /* where the path (with its query) starts in the URL parsed; "/" when there is none */
} yc_url;

/* false: not an absolute http(s)/ws(s) URL, too long, a user or password in it ("user@host": refused, a key in a URL
 * leaks into logs), a control character, a space, a bad port, an empty or bad host */
bool yc_url_parse(const char *url, yc_url *out);
/* the path with its query ("/v1/models?x=1"), "/" when the URL has none; into url */
const char *yc_url_path(const char *url, const yc_url *u);
bool yc_url_secure(const yc_url *u);                 /* https or wss */
bool yc_url_same_origin(const yc_url *a, const yc_url *b);   /* scheme, host, port */

/* the host names this computer: "localhost", 127.0.0.0/8, ::1 (an address in its text form, or the name) */
bool yc_host_loopback(const char *host);
/* an address (its text form) on a private network: 10/8, 172.16/12, 192.168/16, 169.254/16, 127/8, ::1, fc00::/7,
 * fe80::/10, an IPv4-mapped one of those. A name is not an address: false */
bool yc_ip_private(const char *ip);
bool yc_ip_literal(const char *host);   /* an IPv4 or IPv6 address in text form */

/* Location (n bytes) against the URL it came with: an absolute URL, "//host/…", "/path", or a relative path.
 * malloc'd; NULL when the result is not a URL yc_url_parse takes */
char *yc_url_resolve(const char *base, const char *loc, size_t n);

/* NO_PROXY's list ("a.com,.b.org,10.0.0.1,*", spaces allowed, a port after a name ignored) names host: "*" all, a name
 * itself or a domain under it ("b.org" and ".b.org" both take "x.b.org"), an address exactly */
bool yc_no_proxy_match(const char *list, const char *host);

#endif
