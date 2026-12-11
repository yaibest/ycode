/* URLs for the network layer (url.h). */
#include "base/url.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool host_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_';
}

bool yc_url_parse(const char *url, yc_url *out) {
    memset(out, 0, sizeof *out);
    if (!url) return false;
    size_t len = strlen(url);
    if (!len || len > YC_URL_MAX) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c == 0x7f) return false;   /* control characters and spaces: never in a URL we send */
    }
    const char *sep = strstr(url, "://");
    if (!sep || sep == url || (size_t)(sep - url) >= sizeof out->scheme) return false;
    size_t ns = (size_t)(sep - url);
    for (size_t i = 0; i < ns; i++) out->scheme[i] = lower(url[i]);
    int dport;
    if (!strcmp(out->scheme, "https") || !strcmp(out->scheme, "wss")) dport = 443;
    else if (!strcmp(out->scheme, "http") || !strcmp(out->scheme, "ws")) dport = 80;
    else return false;
    const char *a = sep + 3;
    const char *end = a;
    while (*end && *end != '/' && *end != '?' && *end != '#') end++;
    for (const char *p = a; p < end; p++)
        if (*p == '@') return false;   /* user info */
    const char *hs = a, *he;
    const char *ps = NULL;
    if (*a == '[') {
        hs = a + 1;
        he = memchr(hs, ']', (size_t)(end - hs));
        if (!he) return false;
        out->ipv6 = true;
        if (he + 1 < end) {
            if (he[1] != ':') return false;
            ps = he + 2;
        }
    } else {
        he = memchr(a, ':', (size_t)(end - a));
        if (he) ps = he + 1;
        else he = end;
    }
    size_t nh = (size_t)(he - hs);
    if (!nh || nh > YC_HOST_MAX) return false;
    for (size_t i = 0; i < nh; i++) {
        char c = hs[i];
        if (out->ipv6 ? !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == ':' || c == '.') : !host_char(c)) return false;
        out->host[i] = lower(c);
    }
    if (out->ipv6 && !yc_ip_literal(out->host)) return false;
    if (!out->ipv6 && (out->host[0] == '.' || out->host[0] == '-')) return false;
    out->port = dport;
    if (ps) {
        if (ps == end) return false;
        long v = 0;
        for (const char *p = ps; p < end; p++) {
            if (*p < '0' || *p > '9') return false;
            v = v * 10 + (*p - '0');
            if (v > 65535) return false;
        }
        if (v == 0) return false;
        out->port = (int)v;
        out->port_given = true;
    }
    out->path_at = (size_t)(end - url);
    return true;
}

const char *yc_url_path(const char *url, const yc_url *u) {
    const char *p = url + u->path_at;
    if (*p == '/' ) return p;
    return "/";   /* ("?q" with no path, or nothing: the root; a query alone is rare enough to drop) */
}

bool yc_url_secure(const yc_url *u) { return !strcmp(u->scheme, "https") || !strcmp(u->scheme, "wss"); }

bool yc_url_same_origin(const yc_url *a, const yc_url *b) {
    return !strcmp(a->scheme, b->scheme) && !strcmp(a->host, b->host) && a->port == b->port;
}

/* ---- addresses ---- */

static bool parse_v4(const char *s, unsigned char out[4]) {
    int part = 0;
    long v = -1;
    for (const char *p = s;; p++) {
        if (*p >= '0' && *p <= '9') {
            if (v == 0 && p > s && p[-1] == '0') return false;   /* a leading 0 (octal in some parsers): refused */
            v = (v < 0 ? 0 : v) * 10 + (*p - '0');
            if (v > 255) return false;
        } else if (*p == '.' || !*p) {
            if (v < 0 || part > 3) return false;
            out[part++] = (unsigned char)v;
            v = -1;
            if (!*p) break;
        } else return false;
    }
    return part == 4;
}

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* RFC 4291 text: groups of up to 4 hex digits, one "::", an IPv4 tail; a zone ("%en0") refused */
static bool parse_v6(const char *s, unsigned char out[16]) {
    unsigned short g[8];
    int n = 0, gap = -1;
    const char *p = s;
    if (p[0] == ':') {
        if (p[1] != ':') return false;
        gap = 0;
        p += 2;
        if (!*p) { memset(out, 0, 16); return true; }
    }
    while (*p) {
        if (n >= 8) return false;
        /* an IPv4 tail */
        const char *dot = NULL;
        for (const char *q = p; *q && *q != ':'; q++) if (*q == '.') { dot = q; break; }
        if (dot) {
            unsigned char v4[4];
            if (n > 6 || !parse_v4(p, v4)) return false;
            g[n++] = (unsigned short)(v4[0] << 8 | v4[1]);
            g[n++] = (unsigned short)(v4[2] << 8 | v4[3]);
            p += strlen(p);
            break;
        }
        int v = 0, k = 0;
        while (*p && *p != ':') {
            int h = hexv(*p);
            if (h < 0 || ++k > 4) return false;
            v = v * 16 + h;
            p++;
        }
        if (!k) return false;
        g[n++] = (unsigned short)v;
        if (*p == ':') {
            p++;
            if (*p == ':') {
                if (gap >= 0) return false;
                gap = n;
                p++;
                if (!*p) break;
            } else if (!*p) return false;
        }
    }
    if (gap < 0 && n != 8) return false;
    if (gap >= 0 && n > 7) return false;
    unsigned short full[8] = { 0 };
    if (gap < 0) memcpy(full, g, sizeof full);
    else {
        for (int i = 0; i < gap; i++) full[i] = g[i];
        int tail = n - gap;
        for (int i = 0; i < tail; i++) full[8 - tail + i] = g[gap + i];
    }
    for (int i = 0; i < 8; i++) { out[2 * i] = (unsigned char)(full[i] >> 8); out[2 * i + 1] = (unsigned char)full[i]; }
    return true;
}

bool yc_ip_literal(const char *host) {
    unsigned char b[16];
    return host && (parse_v4(host, b) || parse_v6(host, b));
}

static bool v4_private(const unsigned char a[4]) {
    return a[0] == 10 || a[0] == 127 || (a[0] == 172 && (a[1] & 0xf0) == 16) || (a[0] == 192 && a[1] == 168) || (a[0] == 169 && a[1] == 254);
}

bool yc_ip_private(const char *ip) {
    unsigned char b[16];
    if (!ip) return false;
    if (parse_v4(ip, b)) return v4_private(b);
    if (!parse_v6(ip, b)) return false;
    static const unsigned char loop6[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    if (!memcmp(b, loop6, 16)) return true;
    if ((b[0] & 0xfe) == 0xfc) return true;                  /* fc00::/7 */
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) return true;  /* fe80::/10 */
    static const unsigned char mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
    if (!memcmp(b, mapped, 12)) return v4_private(b + 12);
    return false;
}

bool yc_host_loopback(const char *host) {
    if (!host) return false;
    if (!strcmp(host, "localhost")) return true;
    unsigned char b[16];
    if (parse_v4(host, b)) return b[0] == 127;
    if (parse_v6(host, b)) {
        static const unsigned char loop6[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
        static const unsigned char mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
        return !memcmp(b, loop6, 16) || (!memcmp(b, mapped, 12) && b[12] == 127);
    }
    return false;
}

/* ---- a redirect's Location ---- */

char *yc_url_resolve(const char *base, const char *loc, size_t n) {
    yc_url bu, ru;
    if (!yc_url_parse(base, &bu) || !loc || !n || n > YC_URL_MAX) return NULL;
    while (n && (loc[n - 1] == ' ' || loc[n - 1] == '\t')) n--;
    while (n && (*loc == ' ' || *loc == '\t')) { loc++; n--; }
    if (!n) return NULL;
    char *out = NULL;
    size_t k = 0;   /* a scheme ("https:", "javascript:"): the Location is absolute, taken or refused as it is */
    if ((loc[0] >= 'a' && loc[0] <= 'z') || (loc[0] >= 'A' && loc[0] <= 'Z'))
        while (k < n && ((loc[k] >= 'a' && loc[k] <= 'z') || (loc[k] >= 'A' && loc[k] <= 'Z') || (loc[k] >= '0' && loc[k] <= '9') || loc[k] == '+' || loc[k] == '-' || loc[k] == '.')) k++;
    if (k && k < n && loc[k] == ':') {
        out = yc_strndup(loc, n);
    } else if (n >= 2 && loc[0] == '/' && loc[1] == '/') {
        out = yc_printf("%s:%.*s", bu.scheme, (int)n, loc);
    } else {
        size_t origin = bu.path_at;   /* "scheme://host:port" */
        if (loc[0] == '/') out = yc_printf("%.*s%.*s", (int)origin, base, (int)n, loc);
        else {
            /* relative: beside the base's last segment (its query left out) */
            const char *path = base + origin;
            size_t np = strcspn(path, "?#");
            size_t keep = np;
            while (keep && path[keep - 1] != '/') keep--;
            if (!keep) out = yc_printf("%.*s/%.*s", (int)origin, base, (int)n, loc);
            else out = yc_printf("%.*s%.*s%.*s", (int)origin, base, (int)keep, path, (int)n, loc);
        }
    }
    if (!out) return NULL;
    char *hash = strchr(out, '#');   /* a fragment is never sent */
    if (hash) *hash = 0;
    if (!yc_url_parse(out, &ru)) { free(out); return NULL; }
    return out;
}

/* ---- NO_PROXY ---- */

bool yc_no_proxy_match(const char *list, const char *host) {
    if (!list || !host || !*host) return false;
    size_t hl = strlen(host);
    const char *p = list;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '\t') p++;
        const char *s = p;
        while (*p && *p != ',') p++;
        const char *e = p;
        while (e > s && (e[-1] == ' ' || e[-1] == '\t')) e--;
        if (e == s) continue;
        if (e - s == 1 && *s == '*') return true;
        /* "name:port": the port ignored (not for an IPv6 address, whose colons are its own) */
        const char *c = memchr(s, ':', (size_t)(e - s));
        if (c && !memchr(c + 1, ':', (size_t)(e - c - 1)) && *s != '[') e = c;
        if (*s == '[') { s++; if (e > s && e[-1] == ']') e--; }
        if (*s == '.') s++;
        size_t n = (size_t)(e - s);
        if (!n || n > hl) continue;
        bool same = true;
        for (size_t i = 0; i < n && same; i++) same = lower(s[i]) == lower(host[hl - n + i]);
        if (!same) continue;
        if (n == hl) return true;
        if (host[hl - n - 1] == '.' && !yc_ip_literal(host)) return true;   /* a domain under it */
    }
    return false;
}
