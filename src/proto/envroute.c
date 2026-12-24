#include "proto/envroute.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

bool yc_route_direct(const char *route, char *host, size_t cap, int *port, uint8_t psk[32]) {
    if (!route || strncmp(route, "direct:", 7)) return false;
    const char *s = route + 7, *k = strrchr(s, ':');
    if (!k || strlen(k + 1) != 64) return false;
    const char *p = k - 1;
    while (p > s && *p != ':') p--;
    if (p <= s || *p != ':') return false;
    for (const char *d = p + 1; d < k; d++) if (*d < '0' || *d > '9') return false;
    if (k - p - 1 < 1 || k - p - 1 > 5) return false;
    int pt = atoi(p + 1);
    if (pt <= 0 || pt > 65535 || (size_t)(p - s) >= cap) return false;
    uint8_t key[32];
    for (int i = 0; i < 32; i++) {
        int hi = hexval(k[1 + i * 2]), lo = hexval(k[2 + i * 2]);
        if (hi < 0 || lo < 0) return false;
        key[i] = (uint8_t)(hi * 16 + lo);
    }
    *port = pt;
    yb_snprintf(host, cap, "%.*s", (int)(p - s), s);
    memcpy(psk, key, 32);
    memset(key, 0, sizeof key);
    return true;
}

int yc_route_offline(const char *direct, char host[YC_OFFLINE_ADDRS][64], int *port, uint8_t psk[32]) {
    const char *bar = direct ? strchr(direct, '|') : NULL;
    if (!bar) return 0;
    char tail[96], h[4];   /* its port and key are a direct route's: read as one */
    int n = 0;
    if (strlen(bar + 1) >= sizeof tail - 9) return 0;
    yb_snprintf(tail, sizeof tail, "direct:-:%s", bar + 1);
    char *k = strchr(tail, '|');
    if (!k) return 0;
    *k = ':';
    bool ok = yc_route_direct(tail, h, sizeof h, port, psk) && !strcmp(h, "-");
    memset(tail, 0, sizeof tail);
    if (!ok) return 0;
    for (const char *p = direct; p < bar && n < YC_OFFLINE_ADDRS;) {
        size_t len = strcspn(p, ",|");
        if (len && len < sizeof host[0]) { memcpy(host[n], p, len); host[n++][len] = 0; }
        p += len + 1;
    }
    return n;
}

/* 16 lower-case hex digits at s, then the character end (or NUL when end is 0) */
static bool platform_id(const char *s, char end, char out[17]) {
    for (int i = 0; i < 16; i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    if (s[16] != end) return false;
    memcpy(out, s, 16);
    out[16] = 0;
    return true;
}

/* digits from *s up to end (NUL when end is 0), at most 20, not all zero: false when not */
static bool number_at(const char **s, char end, unsigned long long *out) {
    const char *p = *s;
    unsigned long long v = 0;
    int n = 0;
    for (; *p >= '0' && *p <= '9'; p++, n++) {
        if (n == 20 || v > (~0ull - 9) / 10) return false;
        v = v * 10 + (unsigned)(*p - '0');
    }
    if (!n || *p != end || !v) return false;
    *out = v;
    *s = p;
    return true;
}

bool yc_route_npf(const char *route, char platform[17], unsigned long long *number) {
    if (!route || strncmp(route, "npf:", 4) || strlen(route + 4) < 18) return false;
    if (!platform_id(route + 4, ':', platform)) return false;
    const char *p = route + 4 + 17;
    return number_at(&p, 0, number);
}

bool yc_pair_link(const char *link, char platform[17], unsigned long long *number, char code[32]) {
    static const char pre[] = "ycode://pair/";
    if (!link || strncmp(link, pre, sizeof pre - 1) || strlen(link + sizeof pre - 1) < 19) return false;
    const char *p = link + sizeof pre - 1;
    if (!platform_id(p, '/', platform)) return false;
    p += 17;
    if (!number_at(&p, '/', number)) return false;
    p++;
    size_t n = 0;
    for (; p[n] && n < 32; n++) {
        char c = p[n];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-')) break;
    }
    if (!n || n > 31) return false;
    if (p[n] && p[n] != '?' && p[n] != '#') return false;   /* (what a browser or a scanner adds after it is let be) */
    memcpy(code, p, n);
    code[n] = 0;
    return true;
}
