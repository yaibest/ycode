/* Search's matching (searchmatch.h): a literal, ASCII case folded unless
 * YC_SEARCH_CASE, optionally whole words; or a regular expression (text/rx.c),
 * every match in a line with its place, folded the same way. Apart from files
 * and threads, so the unit tests and the fuzzer call it. */
#include "text/searchmatch.h"
#include "text/rx.h"
#include "base/util.h"   /* yc_snprintf */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct yc_search_pat {
    int flags;
    char *lit;                              /* the literal, folded when case does not matter */
    size_t n;
    yc_rx *re;
};

static unsigned char fold(unsigned char c) { return c >= 'A' && c <= 'Z' ? (unsigned char)(c + 32) : c; }
static bool word_char(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80; }

yc_search_pat *yc_search_pat_new(const char *query, int flags) {
    if (!query || !*query) return NULL;
    yc_search_pat *p = calloc(1, sizeof *p);
    p->flags = flags;
    if (flags & YC_SEARCH_REGEX) {
        size_t cap = strlen(query) + 5;
        char *pat = malloc(cap);
        bool fold = !(flags & YC_SEARCH_CASE) && strncmp(query, "(?i)", 4);   /* (?i) leads, once */
        yc_snprintf(pat, cap, "%s%s", fold ? "(?i)" : "", query);
        p->re = yc_rx_new(pat);
        free(pat);
        if (!p->re) { free(p); return NULL; }
        return p;
    }
    p->n = strlen(query);
    p->lit = malloc(p->n + 1);
    for (size_t i = 0; i <= p->n; i++) p->lit[i] = (char)((flags & YC_SEARCH_CASE) ? (unsigned char)query[i] : fold((unsigned char)query[i]));
    return p;
}

void yc_search_pat_free(yc_search_pat *p) {
    if (!p) return;
    free(p->lit);
    yc_rx_free(p->re);
    free(p);
}

static bool lit_at(const yc_search_pat *p, const char *s) {
    if (p->flags & YC_SEARCH_CASE) return !memcmp(s, p->lit, p->n);
    for (size_t k = 0; k < p->n; k++) if (fold((unsigned char)s[k]) != (unsigned char)p->lit[k]) return false;
    return true;
}

int yc_search_buffer(const yc_search_pat *p, const char *buf, size_t n, yc_search_hit_fn hit, void *user) {
    if (!p) return 0;
    int hits = 0, line = 0;
    for (size_t ls = 0; ls <= n;) {
        const char *nl = memchr(buf + ls, '\n', n - ls);
        size_t le = nl ? (size_t)(nl - buf) : n;
        const char *s = buf + ls;
        size_t len = le - ls;
        if (len && s[len - 1] == '\r') len--;
        if (p->re) {
            yc_rx_match m;
            bool any = false;   /* an empty match (^$, a*) counts once in a line */
            for (size_t from = 0; from <= len && yc_rx_find(p->re, s, len, from, &m);) {
                size_t at = (size_t)m.start[0], mlen = (size_t)(m.end[0] - m.start[0]);
                if (mlen || !any) {
                    any = true;
                    hits++;
                    if (!hit(user, line, s, len, at, mlen)) return hits;
                }
                from = mlen ? at + mlen : at + 1;
            }
        } else {
            for (size_t i = 0; i + p->n <= len;) {
                if (!lit_at(p, s + i) ||
                    ((p->flags & YC_SEARCH_WORD) && ((i > 0 && word_char((unsigned char)s[i - 1])) ||
                                                     (i + p->n < len && word_char((unsigned char)s[i + p->n]))))) { i++; continue; }
                hits++;
                if (!hit(user, line, s, len, i, p->n)) return hits;
                i += p->n;
            }
        }
        if (!nl) break;
        ls = le + 1;
        line++;
    }
    return hits;
}


/* ---- replacing ---- */

typedef struct { char *v; size_t n, cap; } out_buf;

static void put(out_buf *o, const char *s, size_t n) {
    if (o->n + n + 1 > o->cap) {
        while (o->n + n + 1 > o->cap) o->cap = o->cap ? o->cap * 2 : 4096;
        o->v = realloc(o->v, o->cap);
    }
    memcpy(o->v + o->n, s, n);
    o->n += n;
    o->v[o->n] = 0;
}

static void put_repl(out_buf *o, const char *repl, const char *line, const yc_rx_match *m, int groups) {
    for (const char *r = repl; *r; r++) {
        if (m && r[0] == '$' && r[1] == '$') { put(o, "$", 1); r++; continue; }
        if (m && r[0] == '$' && r[1] >= '0' && r[1] <= '9' && r[1] - '0' < groups) {
            int g = r[1] - '0';
            if (m->start[g] >= 0) put(o, line + m->start[g], (size_t)(m->end[g] - m->start[g]));
            r++;
            continue;
        }
        put(o, r, 1);
    }
}

char *yc_search_replace_buffer(const yc_search_pat *p, const char *buf, size_t n, const char *repl, size_t *out_n, int *count) {
    *count = 0;
    *out_n = 0;
    if (!p || !repl) return NULL;
    out_buf o = { 0 };
    size_t done = 0;   /* buf up to here is in o */
    int groups = p->re ? yc_rx_groups(p->re) : 0;
    if (groups > 10) groups = 10;
    for (size_t ls = 0; ls <= n;) {
        const char *nl = memchr(buf + ls, '\n', n - ls);
        size_t le = nl ? (size_t)(nl - buf) : n, len = le - ls;
        const char *s = buf + ls;
        if (len && s[len - 1] == '\r') len--;
        if (p->re) {
            yc_rx_match m;
            for (size_t from = 0; from <= len && yc_rx_find(p->re, s, len, from, &m);) {
                size_t at = (size_t)m.start[0], mlen = (size_t)(m.end[0] - m.start[0]);
                if (mlen) {
                    put(&o, buf + done, ls + at - done);
                    put_repl(&o, repl, s, &m, groups);
                    done = ls + at + mlen;
                    ++*count;
                }
                from = mlen ? at + mlen : at + 1;
            }
        } else if (p->n) {
            for (size_t i = 0; i + p->n <= len;) {
                if (!lit_at(p, s + i) ||
                    ((p->flags & YC_SEARCH_WORD) && ((i > 0 && word_char((unsigned char)s[i - 1])) ||
                                                     (i + p->n < len && word_char((unsigned char)s[i + p->n]))))) { i++; continue; }
                put(&o, buf + done, ls + i - done);
                put_repl(&o, repl, NULL, NULL, 0);
                done = ls + i + p->n;
                ++*count;
                i += p->n;
            }
        }
        if (!nl) break;
        ls = le + 1;
    }
    if (!*count) { free(o.v); return NULL; }
    put(&o, buf + done, n - done);
    *out_n = o.n;
    return o.v;
}

/* ---- Include and Exclude: globs over paths ---- */

/* p against s: `*` any run without '/', `**` any run, `?` one character but '/'. A step budget
 * keeps a pattern full of stars from taking long: past it, no match. */
static bool glob_at(const char *p, size_t pn, const char *s, size_t sn, int *budget) {
    while (pn) {
        if (--*budget < 0) return false;
        if (*p == '*') {
            bool deep = pn > 1 && p[1] == '*';
            size_t skip = deep ? 2 : 1;
            if (deep && pn > 2 && p[2] == '/') skip = 3;   /* "**" + "/": any parts, or none */
            for (size_t k = 0;; k++) {
                if (glob_at(p + skip, pn - skip, s + k, sn - k, budget)) return true;
                if (k == sn || (!deep && s[k] == '/') || *budget < 0) return false;
            }
        }
        if (!sn) return false;
        if (*p == '?' ? *s == '/' : *p != *s) return false;
        p++; pn--; s++; sn--;
    }
    return sn == 0;
}

bool yc_glob_match(const char *pat, size_t pn, const char *s, size_t sn) {
    int budget = 20000;
    return glob_at(pat, pn, s, sn, &budget);
}

/* one pattern (trimmed, not empty) against a path */
static bool pattern_matches(const char *p, size_t pn, const char *path) {
    while (pn && (*p == '/' || (*p == '.' && pn > 1 && p[1] == '/'))) { size_t k = *p == '/' ? 1 : 2; p += k; pn -= k; }
    while (pn && p[pn - 1] == '/') pn--;
    if (!pn) return false;
    size_t len = strlen(path);
    if (memchr(p, '/', pn)) {   /* from the path's start: the path itself, or a folder above it */
        for (size_t end = 0; end <= len; end++)
            if ((end == len || path[end] == '/') && yc_glob_match(p, pn, path, end)) return true;
        return false;
    }
    for (size_t at = 0; at < len;) {   /* any one part */
        const char *slash = strchr(path + at, '/');
        size_t end = slash ? (size_t)(slash - path) : len;
        if (yc_glob_match(p, pn, path + at, end - at)) return true;
        at = end + 1;
    }
    return false;
}

/* whether one of the comma-separated patterns in list matches; *any: the list had one */
static bool list_matches(const char *list, const char *path, bool *any) {
    *any = false;
    for (const char *at = list; at && *at;) {
        const char *comma = strchr(at, ',');
        size_t n = comma ? (size_t)(comma - at) : strlen(at);
        const char *p = at;
        while (n && (*p == ' ' || *p == '\t')) { p++; n--; }
        while (n && (p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
        if (n) {
            *any = true;
            if (pattern_matches(p, n, path)) return true;
        }
        if (!comma) break;
        at = comma + 1;
    }
    return false;
}

bool yc_search_path_ok(const char *path, const char *include, const char *exclude) {
    bool any;
    if (exclude && list_matches(exclude, path, &any)) return false;
    if (include && !list_matches(include, path, &any) && any) return false;
    return true;
}

/* ---- RK_SEARCH's spec ---- */

static void put_part(char *out, size_t *k, const char *s) {
    for (; s && *s; s++) if (*s != '\x1f') out[(*k)++] = *s;
    out[(*k)++] = '\x1f';
}

char *yc_search_spec(const char *include, const char *exclude, const char *nav, const char *query) {
    size_t n = (include ? strlen(include) : 0) + (exclude ? strlen(exclude) : 0) + (nav ? strlen(nav) : 0) + (query ? strlen(query) : 0) + 4;
    char *out = malloc(n);
    if (!out) abort();
    size_t k = 0;
    put_part(out, &k, include);
    put_part(out, &k, exclude);
    put_part(out, &k, nav);
    size_t q = query ? strlen(query) : 0;
    if (q) memcpy(out + k, query, q);
    out[k + q] = 0;
    return out;
}

static char *part(const char *s, size_t n) {
    if (!n) return NULL;
    char *p = malloc(n + 1);
    if (!p) abort();
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

bool yc_search_spec_split(const char *spec, char **include, char **exclude, char **nav, char **query) {
    *include = *exclude = *nav = *query = NULL;
    const char *at[3], *s = spec;
    for (int i = 0; i < 3; i++) {
        const char *sep = s ? strchr(s, '\x1f') : NULL;
        if (!sep) return false;
        at[i] = s;
        s = sep + 1;
    }
    *include = part(at[0], (size_t)(strchr(at[0], '\x1f') - at[0]));
    *exclude = part(at[1], (size_t)(strchr(at[1], '\x1f') - at[1]));
    *nav = part(at[2], (size_t)(strchr(at[2], '\x1f') - at[2]));
    *query = part(s, strlen(s));
    if (!*query) { *query = malloc(1); if (!*query) abort(); **query = 0; }
    return true;
}
