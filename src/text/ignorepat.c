/* gitignore's patterns (ignorepat.h). The matcher works on bytes; a pattern's '*' never crosses a '/', a "**" alone
 * between slashes ("**" then "/" first, "/" then "**" last, or "/", "**", "/" in the middle) does. The way it prunes the stars' tries (the
 * M_* reasons below) is the one git's wildmatch uses; the code is ycode's own. */
#include "text/ignorepat.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

void yc_ignore_free(yc_ignore *ig) {
    for (int i = 0; i < ig->n; i++) free(ig->p[i].pat);
    free(ig->p);
    ig->p = NULL;
    ig->n = 0;
}

void yc_ignore_parse(yc_ignore *ig, const char *text, size_t n) {
    ig->p = NULL;
    ig->n = 0;
    ig->dropped = 0;
    if (!text) return;
    if (n > YC_IGNORE_TEXT_MAX) { n = YC_IGNORE_TEXT_MAX; ig->dropped++; }
    int cap = 0;
    for (size_t at = 0; at < n;) {
        const char *line = text + at;
        const char *nl = memchr(line, '\n', n - at);
        size_t len = nl ? (size_t)(nl - line) : n - at;
        at += len + (nl ? 1 : 0);
        while (len && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) {
            if (line[len - 1] == ' ' && len >= 2 && line[len - 2] == '\\') break;   /* "\ " keeps its space */
            len--;
        }
        if (!len || line[0] == '#') continue;
        if (memchr(line, 0, len)) { ig->dropped++; continue; }   /* a NUL: not a pattern */
        if (len > YC_IGNORE_LINE_MAX || ig->n == YC_IGNORE_PATTERNS) { ig->dropped++; continue; }
        yc_ignore_pat p = { 0 };
        if (line[0] == '!') { p.negate = true; line++; len--; }
        else if (line[0] == '\\' && len > 1 && (line[1] == '#' || line[1] == '!')) { line++; len--; }
        if (len && line[len - 1] == '/') { p.dir_only = true; len--; }
        if (len && line[0] == '/') { p.anchored = true; line++; len--; }
        if (!len) continue;
        if (memchr(line, '/', len)) p.anchored = true;   /* a '/' inside: from the root */
        p.pat = yc_strndup(line, len);
        if (ig->n == cap) {
            cap = cap ? cap * 2 : 16;
            ig->p = realloc(ig->p, sizeof *ig->p * (size_t)cap);
            if (!ig->p) abort();   /* small: fatal when it fails */
        }
        ig->p[ig->n++] = p;
    }
}

/* a '[...]' at p (just past '['): whether c is in it; *end at its ']' (NULL: none, the pattern cannot match) */
static bool in_class(const char *p, char c, const char **end) {
    bool neg = *p == '!' || *p == '^', hit = false;
    if (neg) p++;
    const char *q = p;
    if (*q == ']') q++;   /* a ']' first is itself */
    while (*q && *q != ']') q++;
    if (!*q) { *end = NULL; return false; }
    for (const char *s = p; s < q; s++) {
        if (s + 2 < q && s[1] == '-') { if ((unsigned char)c >= (unsigned char)s[0] && (unsigned char)c <= (unsigned char)s[2]) hit = true; s += 2; }
        else if (*s == c) hit = true;
    }
    *end = q;
    return hit != neg;
}

/* MATCH, NO (this way fails), or a reason no later place can match: ALL (the path ran out: nothing later will
 * either), TO_STARSTAR (a '*' would have to cross a '/': only an outer "**" may go on). These prune the stars'
 * tries, so a pattern of k stars costs about k passes over the path, not n to the k */
enum { M_NO = 0, M_YES = 1, M_ALL = -1, M_TO_STARSTAR = -2 };

static int wild(const char *pat, const char *p, const char *s) {
    for (; *p; p++, s++) {
        char c = *s;
        if (!c && *p != '*') return M_ALL;
        switch (*p) {
        case '\\':
            if (!p[1]) return M_NO;
            p++;
            if (c != *p) return M_NO;
            continue;
        case '?':
            if (c == '/') return M_NO;
            continue;
        case '[': {
            const char *end;
            bool hit = in_class(p + 1, c, &end);
            if (!end) return M_ALL;
            if (!hit || c == '/') return M_NO;
            p = end;
            continue;
        }
        case '*': {
            bool cross = false;   /* a "**" alone between slashes (or at an end) goes across folders */
            if (p[1] == '*') {
                const char *before = p - 1;
                while (p[1] == '*') p++;
                if ((before < pat || *before == '/') && (!p[1] || p[1] == '/')) {
                    if (p[1] == '/' && wild(pat, p + 2, s) == M_YES) return M_YES;   /* "a", "**", "b": no folder between */
                    cross = true;
                }
            }
            p++;   /* past the stars */
            if (!*p) return cross || !strchr(s, '/') ? M_YES : M_NO;
            if (!cross && *p == '/') {   /* "*\/": the rest of this name, then the '/' */
                const char *slash = strchr(s, '/');
                if (!slash) return M_NO;
                s = slash;
                break;   /* the loop steps both past the '/' */
            }
            for (;; s++) {
                int r = wild(pat, p, s);
                if (r != M_NO && (!cross || r != M_TO_STARSTAR)) return r;
                if (r == M_NO && !cross && *s == '/') return M_TO_STARSTAR;
                if (!*s) return M_ALL;
            }
        }
        default:
            if (c != *p) return M_NO;
            continue;
        }
    }
    return *s ? M_NO : M_YES;
}

bool yc_ignore_glob(const char *pat, const char *s) { return wild(pat, pat, s) == M_YES; }

/* one pattern on one path (a file, or one of the folders it is in) */
static bool pat_hits(const yc_ignore_pat *p, const char *path, bool is_dir) {
    if (p->dir_only && !is_dir) return false;
    if (p->anchored) return yc_ignore_glob(p->pat, path);
    const char *base = strrchr(path, '/');
    return yc_ignore_glob(p->pat, base ? base + 1 : path);
}

bool yc_ignore_match(const yc_ignore *ig, const char *path, bool is_dir) {
    if (!ig->n || !path || !*path) return false;
    bool in = false;
    /* the folders it is in first (outer to inner), then itself: a folder taken takes what is in it */
    char buf[4096];
    size_t len = strlen(path);
    if (len >= sizeof buf) return false;   /* a path this long: not matched (left out) */
    memcpy(buf, path, len + 1);
    for (size_t i = 0; i <= len; i++) {
        if (buf[i] != '/' && buf[i]) continue;
        char was = buf[i];
        buf[i] = 0;
        bool dir = was == '/' || is_dir;
        for (int k = 0; k < ig->n; k++)
            if (pat_hits(&ig->p[k], buf, dir)) in = !ig->p[k].negate;
        buf[i] = was;
        if (was == '/' && in) {   /* gitignore: a folder taken is taken whole; a '!' inside cannot take back a file */
            bool back = false;
            for (int k = 0; k < ig->n; k++) back |= ig->p[k].negate;
            if (!back) return true;
        }
    }
    return in;
}
