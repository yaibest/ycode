/* Search's matching (text/searchmatch.c) over any file bytes and any query:
 * byte 0 the flags, then the query up to a NUL, then the file. Every hit
 * lies inside its line, lines come in order, and a literal hit is the query.
 * Replacing (yc_search_replace_buffer) with the query itself, or "$1$0$$x":
 * a literal query put back gives the file back; nothing replaced gives NULL.
 * The query is also taken as Include and Exclude globs (yc_search_path_ok) over the file's
 * first line as a path: a pattern that is the whole path matches it, and it ends. */
#include "text/searchmatch.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *q; size_t nq; int flags, last_line; } check;

static unsigned char fold(unsigned char c) { return c >= 'A' && c <= 'Z' ? (unsigned char)(c + 32) : c; }

static bool hit(void *user, int line, const char *text, size_t n, size_t col, size_t len) {
    check *c = user;
    if (line < c->last_line) abort();
    c->last_line = line;
    if (col > n || len > n - col) abort();
    if (memchr(text, '\n', n)) abort();
    if (!(c->flags & YC_SEARCH_REGEX)) {
        if (len != c->nq) abort();
        for (size_t i = 0; i < len; i++) {
            unsigned char a = (unsigned char)text[col + i], b = (unsigned char)c->q[i];
            if ((c->flags & YC_SEARCH_CASE) ? a != b : fold(a) != fold(b)) abort();
        }
    }
    return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (n < 2) return 0;
    int flags = d[0] & 7;
    const char *rest = (const char *)d + 1;
    size_t left = n - 1;
    const char *nul = memchr(rest, 0, left < 64 ? left : 64);
    if (!nul) return 0;
    size_t nq = (size_t)(nul - rest);
    char *q = malloc(nq + 1);
    memcpy(q, rest, nq);
    q[nq] = 0;
    size_t nb = left - nq - 1;
    char *buf = malloc(nb ? nb : 1);
    memcpy(buf, nul + 1, nb);
    yc_search_pat *p = yc_search_pat_new(q, flags);
    check c = { q, nq, flags, 0 };
    if (p) yc_search_buffer(p, buf, nb, hit, &c);
    if (p) {
        size_t on = 0;
        int count = -1;
        bool regex = flags & YC_SEARCH_REGEX;
        char *out = yc_search_replace_buffer(p, buf, nb, regex ? "$1$0$$x" : q, &on, &count);
        if ((out == NULL) != (count == 0) || count < 0) abort();
        /* a literal match is the query except in its case: put back in the file's case only when it is matched by case */
        if (out && !regex && (flags & YC_SEARCH_CASE) && !memchr(q, 0, nq) && (on != nb || memcmp(out, buf, nb))) abort();
        free(out);
    }
    yc_search_pat_free(p);
    /* the globs: any pattern over any path ends (the step budget), and a path always matches itself */
    char path[256];
    size_t pn = 0;
    while (pn < nb && pn < sizeof path - 1 && buf[pn] && buf[pn] != '\n') { path[pn] = buf[pn]; pn++; }
    path[pn] = 0;
    (void)yc_search_path_ok(path, q, NULL);
    (void)yc_search_path_ok(path, NULL, q);
    (void)yc_glob_match(q, nq, path, pn);
    if (pn && !strchr(path, ',') && !strchr(path, '*') && !strchr(path, '?') && path[0] != ' ' && path[pn - 1] != ' ' && path[0] != '\t' &&
        path[pn - 1] != '\t' && path[0] != '/' && path[pn - 1] != '/' && strncmp(path, "./", 2) && !strstr(path, "//") && !yc_search_path_ok(path, path, NULL))
        abort();
    free(buf);
    free(q);
    return 0;
}
