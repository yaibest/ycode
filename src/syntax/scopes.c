/* The blocks of a file (scopes.h).
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc),
 * crates/winc-editor/src/editing/scopes.rs (fold_ranges, heading_ranges,
 * is_comment, heading_level, is_fence), Apache-2.0. Modified: C over bytes;
 * lines inside strings are not told apart (Winc asks the highlighter). */
#include "base/util.h"
#include "syntax/scopes.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE_BYTES 4096   /* what is looked at of a line: its indent and its start */

typedef struct { yc_fold *v; int n, cap; } folds;

static void push(folds *f, int start, int end, int level) {
    if (f->n == f->cap) { f->cap = f->cap ? f->cap * 2 : 64; f->v = realloc(f->v, sizeof *f->v * (size_t)f->cap); }
    f->v[f->n++] = (yc_fold){ start, end, level };
}

static int cmp_start(const void *a, const void *b) {
    const yc_fold *x = a, *y = b;
    return x->start != y->start ? x->start - y->start : y->end - x->end;
}

static bool blank(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r') return false;
    return true;
}

static int indent_cells(const char *s, size_t n, int tab) {
    int cells = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == ' ') cells++;
        else if (s[i] == '\t') cells += tab - cells % tab;
        else break;
    }
    return cells;
}

/* a comment line, or a preprocessor line: # or * or /x first (Winc's is_comment) */
static bool is_comment(const char *t, size_t n, const yc_language *l) {
    for (const char *const *c = l->line_comments; c && *c; c++) {
        size_t k = strlen(*c);
        if (n >= k && !memcmp(t, *c, k)) return true;
    }
    return n && (t[0] == '#' || t[0] == '*' || (n >= 2 && t[0] == '/' && t[1] == '*'));
}

static int heading_level(const char *s, size_t n) {
    int hashes = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '#') return (s[i] == ' ' || s[i] == '\t') && hashes ? hashes : 0;
        if (++hashes > 6) return 0;
    }
    return hashes;   /* only #s: a heading without text */
}

static bool is_fence(const char *s, size_t n) {
    size_t i = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
    return i + 3 <= n && (s[i] == '`' || s[i] == '~') && s[i + 1] == s[i] && s[i + 2] == s[i];
}

typedef struct { const char *s; size_t n; } line_t;

static int split(const char *text, size_t n, line_t **out) {
    int count = 0, cap = 256;
    line_t *v = malloc(sizeof *v * (size_t)cap);
    size_t at = 0;
    for (;;) {
        const char *nl = memchr(text + at, '\n', n - at);
        size_t len = nl ? (size_t)(nl - (text + at)) : n - at;
        if (count == cap) { cap *= 2; v = realloc(v, sizeof *v * (size_t)cap); }
        v[count++] = (line_t){ text + at, len < MAX_LINE_BYTES ? len : MAX_LINE_BYTES };
        if (!nl) break;
        at += len + 1;
    }
    *out = v;
    return count;
}

static int heading_ranges(const line_t *L, int count, yc_fold **out) {
    folds f = { 0 };
    struct heading_open { int level, start; } open[8];
    int no = 0, last = 0;
    bool fenced = false;
    for (int line = 0; line < count; line++) {
        if (is_fence(L[line].s, L[line].n)) fenced = !fenced;
        else if (!fenced) {
            int level = heading_level(L[line].s, L[line].n);
            if (level) {
                while (no && open[no - 1].level >= level) { no--; if (last > open[no].start) push(&f, open[no].start, last, no + 1); }
                if (no < 8) open[no++] = (struct heading_open){ level, line };
            }
        }
        if (!blank(L[line].s, L[line].n)) last = line;
    }
    while (no) { no--; if (last > open[no].start) push(&f, open[no].start, last, no + 1); }
    yc_qsort(f.v, (size_t)f.n, sizeof *f.v, cmp_start);
    *out = f.v;
    return f.n;
}

int yc_fold_ranges(const char *text, size_t n, const yc_language *lang, int tab_width, yc_fold **out) {
    *out = NULL;
    if (!lang || tab_width <= 0) return 0;
    line_t *L;
    int count = split(text, n, &L);
    if (!strcmp(lang->id, "markdown")) {
        int k = heading_ranges(L, count, out);
        free(L);
        return k;
    }
    folds f = { 0 };
    struct open { int start, indent, end; } *open = NULL;
    int no = 0, capo = 0;
    for (int line = 0; line < count; line++) {
        const char *s = L[line].s;
        size_t len = L[line].n;
        if (blank(s, len)) continue;
        int indent = indent_cells(s, len, tab_width);
        size_t lead = 0;
        while (lead < len && (s[lead] == ' ' || s[lead] == '\t')) lead++;
        if (is_comment(s + lead, len - lead, lang)) {   /* a comment extends the blocks around it, and opens and ends none */
            for (int i = 0; i < no; i++) if (open[i].indent < indent && open[i].end >= 0) open[i].end = line;
            continue;
        }
        while (no && open[no - 1].indent >= indent) {
            no--;
            if (open[no].end >= 0) push(&f, open[no].start, open[no].end, no + 1);
        }
        for (int i = 0; i < no; i++) open[i].end = line;
        if (no == capo) { capo = capo ? capo * 2 : 32; open = realloc(open, sizeof *open * (size_t)capo); }
        open[no++] = (struct open){ line, indent, -1 };
    }
    while (no) { no--; if (open[no].end >= 0) push(&f, open[no].start, open[no].end, no + 1); }
    free(open);
    free(L);
    yc_qsort(f.v, (size_t)f.n, sizeof *f.v, cmp_start);
    *out = f.v;
    return f.n;
}
