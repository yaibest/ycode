/* bridgeline.h */
#include "proto/bridgeline.h"
#include "proto/msg.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char WORD[] = "ycode-bridge ";

char *yc_bridge_line(const char *build, const char *machine, const char *token, size_t *n) {
    char text[YC_BRIDGE_LINE_MAX];
    yc_snprintf(text, sizeof text, "%s1 %d %d %s %s %s\n", WORD, YC_PROTO_MIN, YC_PROTO_VERSION, build, machine, token);
    size_t len = strlen(text);
    char *out = malloc(len + 1);
    if (!out) abort();
    out[0] = 0;
    memcpy(out + 1, text, len);
    *n = len + 1;
    return out;
}

static bool field(const char **p, const char *end, char *out, size_t cap) {
    size_t k = 0;
    while (*p < end && **p != ' ' && **p != '\n') {
        unsigned char c = (unsigned char)**p;
        if (c < 0x21 || c > 0x7e || k + 1 >= cap) return false;
        out[k++] = (char)c;
        (*p)++;
    }
    out[k] = 0;
    return k > 0;
}

static bool number(const char **p, const char *end, int *out) {
    char t[12];
    if (!field(p, end, t, sizeof t)) return false;
    char *e = NULL;
    long v = strtol(t, &e, 10);
    if (!e || *e || v < 0 || v > 1000000) return false;
    *out = (int)v;
    return true;
}

int yc_bridge_find(const char *buf, size_t n, yc_bridge_hello *out, size_t *junk, size_t *used) {
    size_t wl = sizeof WORD - 1;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] != 0) continue;
        size_t have = n - i - 1;
        if (memcmp(buf + i + 1, WORD, have < wl ? have : wl)) continue;   /* a NUL that is not ours */
        if (i > YC_BRIDGE_JUNK_MAX) return -1;
        if (have < wl) return 0;
        const char *p = buf + i + 1 + wl, *end = buf + n;
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) return (size_t)(end - (buf + i)) > YC_BRIDGE_LINE_MAX ? -1 : 0;
        if ((size_t)(nl + 1 - (buf + i)) > YC_BRIDGE_LINE_MAX) return -1;
        yc_bridge_hello h;
        memset(&h, 0, sizeof h);
        int fmt = 0;
        bool ok = number(&p, nl, &fmt) && fmt == 1 && p < nl && *p++ == ' '
               && number(&p, nl, &h.proto_min) && p < nl && *p++ == ' '
               && number(&p, nl, &h.proto_max) && p < nl && *p++ == ' '
               && field(&p, nl, h.build, sizeof h.build) && p < nl && *p++ == ' '
               && field(&p, nl, h.machine, sizeof h.machine) && p < nl && *p++ == ' '
               && field(&p, nl, h.token, sizeof h.token) && p == nl && h.proto_min <= h.proto_max;
        if (!ok) return -1;
        *out = h;
        *junk = i;
        *used = (size_t)(nl + 1 - buf);
        return 1;
    }
    return n > YC_BRIDGE_JUNK_MAX ? -1 : 0;
}

static const char NEED[] = "ycode-need ";

int yc_bridge_find_need(const char *buf, size_t n, char *os, size_t os_cap, char *arch, size_t arch_cap, int *xz, size_t *at, size_t *used) {
    *xz = 0;
    size_t wl = sizeof NEED - 1;
    for (size_t i = 0; i < n && i <= YC_BRIDGE_JUNK_MAX; i++) {
        if (buf[i] != 0) continue;
        size_t have = n - i - 1;
        if (memcmp(buf + i + 1, NEED, have < wl ? have : wl)) continue;
        if (have < wl) return 0;
        const char *p = buf + i + 1 + wl, *end = buf + n;
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) return (size_t)(end - (buf + i)) > YC_BRIDGE_LINE_MAX ? -1 : 0;
        char s[YC_BRIDGE_FIELD], m[YC_BRIDGE_FIELD], t[YC_BRIDGE_FIELD];
        if (!(field(&p, nl, s, sizeof s) && p < nl && *p++ == ' ' && field(&p, nl, m, sizeof m))) return -1;
        if (p < nl) {   /* the tools it has: "xz=5.4.6" ("xz=-" none) */
            if (!(*p++ == ' ' && field(&p, nl, t, sizeof t) && p == nl)) return -1;
            if (!strncmp(t, "xz=", 3) && t[3] >= '0' && t[3] <= '9') {
                const char *q = t + 3;
                int major = 0, minor = 0;
                while (*q >= '0' && *q <= '9' && major < 1000) major = major * 10 + (*q++ - '0');
                if (*q == '.') { q++; while (*q >= '0' && *q <= '9' && minor < 100) minor = minor * 10 + (*q++ - '0'); }
                *xz = (major > 999 ? 999 : major) * 100 + (minor > 99 ? 99 : minor);
            }
        }
        const char *o = !strcmp(s, "Linux") ? "linux" : !strcmp(s, "Darwin") ? "macos" : s;
        const char *a = !strcmp(m, "x86_64") || !strcmp(m, "amd64") ? "x64" : !strcmp(m, "aarch64") || !strcmp(m, "arm64") ? "arm64" : m;
        yc_snprintf(os, os_cap, "%s", o);
        yc_snprintf(arch, arch_cap, "%s", a);
        *at = i;
        *used = (size_t)(nl + 1 - buf);
        return 1;
    }
    return 0;
}
