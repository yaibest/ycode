/* conflict.h: marker lines at a line's start, seven of the character, then the end of the line or a space. */
#include "text/conflict.h"
#include <stdlib.h>
#include <string.h>

static bool marker(const char *text, size_t n, size_t at, char c) {
    if (at + 7 > n) return false;
    for (int k = 0; k < 7; k++) if (text[at + k] != c) return false;
    return at + 7 == n || text[at + 7] == '\n' || text[at + 7] == '\r' || text[at + 7] == ' ';
}

static size_t next_line(const char *text, size_t n, size_t at) {
    const char *nl = memchr(text + at, '\n', n - at);
    return nl ? (size_t)(nl - text) + 1 : n;
}

int yc_conflicts(const char *text, size_t n, yc_conflict *out, int cap) {
    int k = 0, line = 0;
    size_t at = 0;
    while (at < n && k < cap) {
        if (!marker(text, n, at, '<')) { at = next_line(text, n, at); line++; continue; }
        yc_conflict c = { at, 0, 0, 0, 0, 0, line };
        size_t p = next_line(text, n, at);
        int l = line + 1, state = 0;   /* 0 ours, 1 base, 2 theirs */
        c.ours = p;
        bool done = false;
        while (p < n && !done) {
            if (state < 2 && marker(text, n, p, '|') && state == 0) { c.ours_end = p; state = 1; }
            else if (state < 2 && marker(text, n, p, '=')) { if (state == 0) c.ours_end = p; c.theirs = next_line(text, n, p); state = 2; }
            else if (state == 2 && marker(text, n, p, '>')) { c.theirs_end = p; c.end = next_line(text, n, p); done = true; }
            else if (marker(text, n, p, '<')) break;   /* another one before this ended: this one is not well formed */
            p = next_line(text, n, p);
            l++;
        }
        if (done) { out[k++] = c; at = c.end; line = l; }
        else { at = next_line(text, n, at); line++; }
    }
    return k;
}

char *yc_conflict_take(const char *text, size_t n, int which, int how, size_t *out_n) {
    yc_conflict c[YC_CONFLICTS_MAX];
    int count = yc_conflicts(text, n, c, YC_CONFLICTS_MAX);
    if (which < 0 || which >= count || how < YC_TAKE_OURS || how > YC_TAKE_BOTH) return NULL;
    const yc_conflict *b = &c[which];
    size_t on = b->ours_end - b->ours, tn = b->theirs_end - b->theirs;
    size_t keep = how == YC_TAKE_OURS ? on : how == YC_TAKE_THEIRS ? tn : on + tn;
    size_t total = b->start + keep + (n - b->end);
    char *r = malloc(total + 1);
    if (!r) return NULL;
    memcpy(r, text, b->start);
    size_t at = b->start;
    if (how != YC_TAKE_THEIRS) { memcpy(r + at, text + b->ours, on); at += on; }
    if (how != YC_TAKE_OURS) { memcpy(r + at, text + b->theirs, tn); at += tn; }
    memcpy(r + at, text + b->end, n - b->end);
    r[total] = 0;
    *out_n = total;
    return r;
}
