/* Items' index, pages and cut outputs (items.h). Little endian, fixed widths. */
#include "proto/items.h"
#include "base/util.h"   /* yb_snprintf */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONE 0xFFFFFFFFu   /* a page string that is not there */

static void put32(yb_buf *b, uint32_t v) {
    unsigned char c[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) };
    yb_buf_append(b, (const char *)c, 4);
}

static uint32_t get32(const char *p) {
    const unsigned char *u = (const unsigned char *)p;
    return (uint32_t)u[0] | (uint32_t)u[1] << 8 | (uint32_t)u[2] << 16 | (uint32_t)u[3] << 24;
}

/* a cut at most `at`, moved back to the start of a character, and to a line's end when one is near */
static size_t head_end(const char *s, size_t at) {
    while (at > 0 && ((unsigned char)s[at] & 0xC0) == 0x80) at--;
    for (size_t k = at; k > at / 2; k--) if (s[k - 1] == '\n') return k;
    return at;
}

/* a start at least `at`, moved on to a character's start, and past a line's end when one is near */
static size_t tail_start(const char *s, size_t n, size_t at) {
    while (at < n && ((unsigned char)s[at] & 0xC0) == 0x80) at++;
    for (size_t k = at; k < n && k < at + YC_OUT_TAIL / 2; k++) if (s[k] == '\n') return k + 1;
    return at;
}

char *yc_out_cut(const char *s, size_t n) {
    if (!s || n <= YC_OUT_KEEP) return NULL;
    size_t h = head_end(s, YC_OUT_HEAD), t = tail_start(s, n, n - YC_OUT_TAIL);
    if (t < h) t = h;
    char mid[96];
    yb_snprintf(mid, sizeof mid, "%s\xe2\x8b\xaf %zu bytes not shown \xe2\x8b\xaf\n", h && s[h - 1] != '\n' ? "\n" : "", t - h);
    size_t m = strlen(mid);
    char *out = malloc(h + m + (n - t) + 1);
    if (!out) abort();
    memcpy(out, s, h);
    memcpy(out + h, mid, m);
    memcpy(out + h + m, s + t, n - t);
    out[h + m + (n - t)] = 0;
    return out;
}

#define WOKE_MOST 127
static uint32_t few(int n) { return n < 0 ? 0 : n > WOKE_MOST ? WOKE_MOST : (uint32_t)n; }
int yc_woke_put(const yc_woke *w) {
    return w->woke ? (int)(1u | (w->says ? 2u : 0) | few(w->came) << 2 | few(w->passed) << 9 | few(w->back) << 16 | few(w->off) << 23) : 0;
}
yc_woke yc_woke_get(int resolved) {
    const uint32_t r = resolved > 0 ? (uint32_t)resolved : 0;
    if (!(r & 1)) return (yc_woke){ 0 };
    return (yc_woke){ true, (r & 2) != 0, (int)(r >> 2 & WOKE_MOST), (int)(r >> 9 & WOKE_MOST), (int)(r >> 16 & WOKE_MOST), (int)(r >> 23 & WOKE_MOST) };
}

void yc_index_put(yb_buf *b, const yc_index_entry *e) {
    const uint32_t r = e->resolved > 0 ? (uint32_t)e->resolved : 0;
    put32(b, (uint32_t)e->seq);
    unsigned char k[4] = { (unsigned char)e->kind, (unsigned char)e->status, (unsigned char)r, 0 };
    yb_buf_append(b, (const char *)k, 4);
    put32(b, (uint32_t)e->ver);
    put32(b, (uint32_t)(e->ver >> 32));
    put32(b, e->text_len);
    put32(b, e->lines);
    put32(b, e->out_full);
    put32(b, r >> 8);   /* (its other bits: one that reads only the byte sees no less than before there were any) */
}

static void entry_at(const char *p, yc_index_entry *e) {
    e->seq = (int)get32(p);
    e->kind = (unsigned char)p[4];
    e->status = (unsigned char)p[5];
    e->resolved = (int)((uint32_t)(unsigned char)p[6] | (get32(p + 28) & 0x7fffffu) << 8);
    e->ver = (uint64_t)get32(p + 8) | (uint64_t)get32(p + 12) << 32;
    e->text_len = get32(p + 16);
    e->lines = get32(p + 20);
    e->out_full = get32(p + 24);
}

bool yc_index_get(const char *data, size_t n, int i, yc_index_entry *e) {
    if (!data || i < 0 || (size_t)i >= n / YC_INDEX_ENTRY) return false;
    entry_at(data + (size_t)i * YC_INDEX_ENTRY, e);
    return true;
}

static void put_str(yb_buf *b, const char *s, size_t n) {
    if (!s) return;
    yb_buf_append(b, s, n);
    yb_buf_append(b, "", 1);   /* the NUL: the reader's pointer is a C string */
}

#define PAGE_STRS 5   /* an item's strings in a page: text, title, input, output, detail */

void yc_page_put(yb_buf *b, const yc_index_entry *e, const char *text, size_t text_n, const char *title, const char *input, const char *output,
                 const char *detail) {
    yc_index_put(b, e);
    size_t ln[PAGE_STRS] = { text_n, title ? strlen(title) : 0, input ? strlen(input) : 0, output ? strlen(output) : 0, detail ? strlen(detail) : 0 };
    const char *s[PAGE_STRS] = { text, title, input, output, detail };
    for (int i = 0; i < PAGE_STRS; i++) put32(b, s[i] ? (uint32_t)ln[i] : NONE);
    for (int i = 0; i < PAGE_STRS; i++) put_str(b, s[i], ln[i]);
}

bool yc_page_next(const char *data, size_t n, size_t *at, yc_page_item *it) {
    size_t p = *at;
    if (!data || p > n || n - p < YC_INDEX_ENTRY + 4 * PAGE_STRS) return false;
    memset(it, 0, sizeof *it);
    entry_at(data + p, &it->e);
    p += YC_INDEX_ENTRY;
    uint32_t ln[PAGE_STRS];
    for (int i = 0; i < PAGE_STRS; i++) ln[i] = get32(data + p + (size_t)i * 4);
    p += 4 * PAGE_STRS;
    const char **s[PAGE_STRS] = { &it->text, &it->title, &it->input, &it->output, &it->detail };
    for (int i = 0; i < PAGE_STRS; i++) {
        if (ln[i] == NONE) continue;
        if (n - p < (size_t)ln[i] + 1 || data[p + ln[i]] != 0) return false;   /* past the end, or not ended */
        *s[i] = data + p;
        if (i == 0) it->text_n = ln[i];
        p += (size_t)ln[i] + 1;
    }
    *at = p;
    return true;
}

uint32_t yc_count_lines(const char *s, size_t n) {
    uint32_t k = 0;
    for (const char *p = s, *end = s ? s + n : NULL; p && p < end && (p = memchr(p, '\n', (size_t)(end - p))); p++) k++;
    return k;
}

void yc_review_put(char *out, size_t cap, const yc_review *r) {
    if (!cap) return;
    if (!r || r->turn <= 0) { out[0] = 0; return; }
    if (r->problems > 0) yb_snprintf(out, cap, "%d %d %d %d %d", r->turn, r->files, r->added, r->removed, r->problems);
    else yb_snprintf(out, cap, "%d %d %d %d", r->turn, r->files, r->added, r->removed);
}

bool yc_review_get(const char *s, yc_review *r) {
    memset(r, 0, sizeof *r);
    if (!s || !*s) return false;
    long v[4];
    const char *p = s;
    for (int i = 0; i < 4; i++) {
        char *end;
        while (*p == ' ') p++;
        if (*p < '0' || *p > '9') { memset(r, 0, sizeof *r); return false; }
        v[i] = strtol(p, &end, 10);
        if (end == p || v[i] < 0 || v[i] > 1000000000L) { memset(r, 0, sizeof *r); return false; }
        p = end;
    }
    while (*p == ' ') p++;
    long problems = 0;   /* a fifth count (lint step 3), optional */
    if (*p >= '0' && *p <= '9') {
        char *end;
        problems = strtol(p, &end, 10);
        if (problems < 0 || problems > 1000000000L) { memset(r, 0, sizeof *r); return false; }
        p = end;
        while (*p == ' ') p++;
    }
    if ((*p && *p != '\n') || v[0] <= 0) { memset(r, 0, sizeof *r); return false; }
    r->turn = (int)v[0]; r->files = (int)v[1]; r->added = (int)v[2]; r->removed = (int)v[3]; r->problems = (int)problems;
    return true;
}

const char *yc_review_list(const char *s) {
    const char *nl = s ? strchr(s, '\n') : NULL;
    return nl ? nl + 1 : "";
}
