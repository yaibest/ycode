/* Version numbers (version.h). */
#include "base/version.h"
#include <string.h>

#define PART_MAX 999999999UL

static bool number(const char *s, size_t n, unsigned long *out) {   /* digits, no leading 0 (but "0"), not too big */
    if (!n || n > 9 || (n > 1 && s[0] == '0')) return false;
    unsigned long v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (unsigned long)(s[i] - '0');
    }
    *out = v;
    return v <= PART_MAX;
}

static bool idents(const char *s, size_t n, bool numbers_strict) {   /* dot-separated, none empty, [0-9A-Za-z-] */
    if (!n) return false;
    size_t start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || s[i] == '.') {
            size_t len = i - start;
            if (!len) return false;
            if (numbers_strict) {   /* a numeric identifier has no leading 0 */
                bool digits = true;
                for (size_t k = start; k < i; k++) digits = digits && s[k] >= '0' && s[k] <= '9';
                if (digits && len > 1 && s[start] == '0') return false;
            }
            start = i + 1;
            continue;
        }
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-')) return false;
    }
    return true;
}

bool yc_version_parse(const char *s, size_t n, yc_version *out) {
    memset(out, 0, sizeof *out);
    if (!s || !n || n > YC_VERSION_MAX) return false;
    if (s[0] == 'v') { s++; n--; }   /* a tag's "v0.3.0" */
    const char *end = s + n, *p = s;
    unsigned long *part[3] = { &out->major, &out->minor, &out->patch };
    for (int k = 0; k < 3; k++) {
        const char *q = p;
        while (q < end && *q >= '0' && *q <= '9') q++;
        if (!number(p, (size_t)(q - p), part[k])) return false;
        p = q;
        if (k < 2) {
            if (p == end || *p != '.') return false;
            p++;
        }
    }
    const char *plus = memchr(p, '+', (size_t)(end - p));
    const char *core_end = plus ? plus : end;
    if (p < core_end) {
        if (*p != '-') return false;
        p++;
        if (!idents(p, (size_t)(core_end - p), true)) return false;
        out->pre = p;
        out->npre = (size_t)(core_end - p);
    }
    if (plus && !idents(plus + 1, (size_t)(end - plus - 1), false)) return false;
    return true;
}

static int cmp_ul(unsigned long a, unsigned long b) { return a < b ? -1 : a > b; }

static bool all_digits(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (s[i] < '0' || s[i] > '9') return false;
    return n > 0;
}

int yc_version_cmp(const yc_version *a, const yc_version *b) {
    int c = cmp_ul(a->major, b->major);
    if (!c) c = cmp_ul(a->minor, b->minor);
    if (!c) c = cmp_ul(a->patch, b->patch);
    if (c) return c;
    if (!a->npre || !b->npre) return a->npre ? -1 : b->npre ? 1 : 0;   /* a prerelease comes before its release */
    size_t i = 0, j = 0;
    while (i < a->npre && j < b->npre) {
        size_t ie = i, je = j;
        while (ie < a->npre && a->pre[ie] != '.') ie++;
        while (je < b->npre && b->pre[je] != '.') je++;
        const char *x = a->pre + i, *y = b->pre + j;
        size_t nx = ie - i, ny = je - j;
        bool dx = all_digits(x, nx), dy = all_digits(y, ny);
        if (dx && dy) c = nx != ny ? (nx < ny ? -1 : 1) : memcmp(x, y, nx);   /* (no leading 0: longer is bigger) */
        else if (dx || dy) c = dx ? -1 : 1;                                     /* numbers before words */
        else {
            c = memcmp(x, y, nx < ny ? nx : ny);
            if (!c) c = nx < ny ? -1 : nx > ny;
        }
        if (c) return c < 0 ? -1 : 1;
        i = ie + 1; j = je + 1;
    }
    bool more_a = i < a->npre, more_b = j < b->npre;   /* the one with more identifiers comes after */
    return more_a ? 1 : more_b ? -1 : 0;
}

int yc_version_cmp_text(const char *a, const char *b) {
    yc_version x, y;
    bool okx = a && yc_version_parse(a, strlen(a), &x), oky = b && yc_version_parse(b, strlen(b), &y);
    if (!okx || !oky) return okx ? 1 : oky ? -1 : 0;
    return yc_version_cmp(&x, &y);
}
