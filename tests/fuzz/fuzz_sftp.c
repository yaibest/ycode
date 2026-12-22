/* core/ssh/sftp.h: what a server sends as SFTP. The stream in pieces (their sizes from the input) gives the packets it gives
 * whole; an answer's parts stay in it. */
#include "core/ssh/sftp.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t h; size_t n; } seen;

static void in_it(yc_sftp_str s, const char *p, size_t n) { if (s.n && (s.p < p || s.p + s.n > p + n)) abort(); }

static bool got(void *u, const char *p, size_t n) {
    seen *k = u;
    if (n < 5 || n > YC_SFTP_PACKET) abort();
    for (size_t i = 0; i < n; i++) k->h = (k->h ^ (unsigned char)p[i]) * 1099511628211u;
    k->n++;
    yc_sftp_msg m;
    if (yc_sftp_read_msg(p, n, &m)) {
        in_it(m.text, p, n);
        yc_sftp_str it = m.text, name;
        yc_sftp_attrs a;
        size_t names = 0;
        if (m.type == YC_SFTP_NAME) while (yc_sftp_next_name(&it, &name, &a)) { in_it(name, p, n); if (++names > n / 12) abort(); }
        if (m.type == YC_SFTP_VERSION) (void)yc_sftp_has_posix_rename(&m);
        if (m.type == YC_SFTP_ATTRS && yc_sftp_is_dir(&m.attrs) + yc_sftp_is_link(&m.attrs) + yc_sftp_is_file(&m.attrs) > 1) abort();
    }
    return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (!n) return 0;
    size_t step = (size_t)(d[0] % 61) + 1;
    const char *b = (const char *)d + 1;
    n--;
    seen a = { 14695981039346656037u, 0 }, c = a;
    yc_sftp_in one = { 0 }, two = { 0 };
    bool x = yc_sftp_feed(&one, b, n, got, &a), y = true;
    for (size_t at = 0; at < n && y; at += step) {
        size_t k = n - at < step ? n - at : step;
        char *e = malloc(k);   /* (exact: a read past it is seen) */
        if (!e) abort();
        memcpy(e, b + at, k);
        y = yc_sftp_feed(&two, e, k, got, &c);
        free(e);
    }
    if (x != y || a.h != c.h || a.n != c.n) abort();
    yc_sftp_in_free(&one);
    yc_sftp_in_free(&two);
    return 0;
}
