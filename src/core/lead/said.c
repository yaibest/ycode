/* Whose words are they (lead.h, docs/design/lead/worklist.md WL2): an item says which words of the person's ask for it, and
 * the program looks them up in what they wrote. White space, punctuation and symbols are left out of both first, capitals
 * made small, full width forms made plain: an agent copies "加个标签筛选。" without its full stop. Pure. */
#include "core/lead/lead.h"
#include "base/util.h"
#include <string.h>

/* the character at s (n bytes left), its length in *len; -1: no character there, one byte to be left out */
static int32_t one(const unsigned char *s, size_t n, size_t *len) {
    static const unsigned char most[] = { 0x7f, 0x1f, 0x0f, 0x07 };
    static const int32_t least[] = { 0, 0x80, 0x800, 0x10000 };
    int k = s[0] < 0x80 ? 0 : (s[0] & 0xe0) == 0xc0 ? 1 : (s[0] & 0xf0) == 0xe0 ? 2 : (s[0] & 0xf8) == 0xf0 ? 3 : -1;
    *len = 1;
    if (k < 0 || (size_t)k >= n) return -1;
    int32_t c = s[0] & most[k];
    for (int i = 1; i <= k; i++) { if ((s[i] & 0xc0) != 0x80) return -1; c = c << 6 | (s[i] & 0x3f); }
    if (c < least[k] || (c >= 0xd800 && c <= 0xdfff) || c > 0x10ffff) return -1;   /* (written too long, half of a pair) */
    *len = (size_t)k + 1;
    return c;
}

typedef struct { int32_t from, to; } range;
static const range LEFT_OUT[] = {   /* above ASCII: white space, punctuation, symbols, what joins or colours the character before */
    { 0x80, 0xa9 }, { 0xab, 0xb4 }, { 0xb6, 0xb9 }, { 0xbb, 0xbf }, { 0xd7, 0xd7 }, { 0xf7, 0xf7 }, { 0x2000, 0x206f }, { 0x20a0, 0x20cf },
    { 0x2190, 0x2bff }, { 0x2e00, 0x2e7f }, { 0x3000, 0x3004 }, { 0x3008, 0x3020 }, { 0x3030, 0x3030 }, { 0x303d, 0x303f }, { 0x30fb, 0x30fb },
    { 0xfe00, 0xfe1f }, { 0xfe30, 0xfe6f }, { 0xfeff, 0xfeff }, { 0xff5f, 0xff65 }, { 0xffe0, 0xffff }, { 0x1f000, 0x1faff }, { 0xe0000, 0xe0fff },
};

static int32_t plain(int32_t c) {   /* as it is compared, 0 left out */
    if (c >= 0xff01 && c <= 0xff5e) c -= 0xfee0;
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : 0;
    for (size_t i = 0; i < sizeof LEFT_OUT / sizeof LEFT_OUT[0] && LEFT_OUT[i].from <= c; i++) if (c <= LEFT_OUT[i].to) return 0;
    if ((c >= 0xc0 && c <= 0xde) || (c >= 0x391 && c <= 0x3a9) || (c >= 0x410 && c <= 0x42f)) return c + 32;   /* (these keep their length in UTF-8) */
    return c;
}

char *yc_said_fold(const char *s, size_t n, size_t *len, int *chars) {
    char *out = yb_malloc(n + 1);
    size_t w = 0;
    int k = 0;
    for (size_t at = 0, step; at < n; at += step) {
        int32_t c = one((const unsigned char *)s + at, n - at, &step), p = c < 0 ? 0 : plain(c);
        if (!p) continue;
        if (p < 0x80) out[w++] = (char)p;
        else if (p < 0x800) { out[w++] = (char)(0xc0 | p >> 6); out[w++] = (char)(0x80 | (p & 0x3f)); }
        else if (p < 0x10000) { out[w++] = (char)(0xe0 | p >> 12); out[w++] = (char)(0x80 | (p >> 6 & 0x3f)); out[w++] = (char)(0x80 | (p & 0x3f)); }
        else { out[w++] = (char)(0xf0 | p >> 18); out[w++] = (char)(0x80 | (p >> 12 & 0x3f)); out[w++] = (char)(0x80 | (p >> 6 & 0x3f)); out[w++] = (char)(0x80 | (p & 0x3f)); }
        k++;
    }
    out[w] = 0;
    *len = w;
    if (chars) *chars = k;
    return out;
}

const char *yc_said_find(const char *all, size_t n, const char *folded, size_t nfolded) {
    if (!nfolded) return NULL;
    for (const char *p = all, *end = all + n; (size_t)(end - p) >= nfolded && (p = memchr(p, folded[0], (size_t)(end - p) - nfolded + 1)); p++)
        if (!memcmp(p, folded, nfolded)) return p;
    return NULL;
}

bool yc_said_in(const char *folded, size_t nfolded, const char *message, size_t n) {
    if (!nfolded || nfolded > n) return false;   /* (folding never makes one longer) */
    size_t m;
    char *all = yc_said_fold(message, n, &m, NULL);
    const bool found = yc_said_find(all, m, folded, nfolded) != NULL;
    free(all);
    return found;
}
