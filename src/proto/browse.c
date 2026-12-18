/* RK_BROWSE's lines (proto/browse.h) */
#include "proto/browse.h"
#include <string.h>

/* the decimal number at the start, up to a tab: its length with the tab, 0 none */
static size_t lead_number(const char *s, size_t n, int64_t *v) {
    size_t k = 0;
    int64_t x = 0;
    while (k < n && k < 18 && s[k] >= '0' && s[k] <= '9') { x = x * 10 + (s[k] - '0'); k++; }
    if (!k || k >= n || s[k] != '\t') return 0;
    *v = x;
    return k + 1;
}

void yc_browse_parse(const char *blob, size_t n, const yc_browse_sink *sink, void *u) {
    if (!blob || !sink) return;
    const char *p = blob, *end = blob + n;
    bool first = true, hidden = false;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t len = nl ? (size_t)(nl - p) : (size_t)(end - p);
        const char *l = p;
        p = nl ? nl + 1 : end;
        if (first) { first = false; if (sink->dir) sink->dir(u, l, len); continue; }
        if (!len) continue;
        if (len == 1 && l[0] == '.') { hidden = true; continue; }
        if (len > 2 && l[0] == 'm' && l[1] == '\t') {
            int64_t v = 0;
            size_t k = 2;
            while (k < len && k < 12 && l[k] >= '0' && l[k] <= '9') v = v * 10 + (l[k++] - '0');
            if (sink->more) sink->more(u, (int)v);
            continue;
        }
        if (len > 2 && l[0] == 'f' && l[1] == '\t') {   /* f \t modified \t bytes \t name */
            int64_t when = 0, bytes = 0;
            size_t a = lead_number(l + 2, len - 2, &when);
            size_t b = a ? lead_number(l + 2 + a, len - 2 - a, &bytes) : 0;
            size_t at = 2 + a + b;
            if (a && b && at < len && sink->file) sink->file(u, l + at, len - at, when, (uint64_t)bytes, hidden);
            continue;
        }
        if (len > 4 && l[0] == 'p' && l[1] == '\t' && l[3] == '\t') {   /* p \t kind \t path \t name */
            const char *path = l + 4, *le = l + len;
            const char *tab = memchr(path, '\t', (size_t)(le - path));
            size_t pn = tab ? (size_t)(tab - path) : (size_t)(le - path);
            const char *name = tab ? tab + 1 : le;
            if (pn && sink->place) sink->place(u, (unsigned char)l[2], path, pn, name, (size_t)(le - name));
            continue;
        }
        int64_t when = 0;
        size_t skip = lead_number(l, len, &when);
        if (skip == len) continue;   /* (a time and no name) */
        if (sink->folder) sink->folder(u, l + skip, len - skip, when, hidden);
    }
}

void yc_browse_put_folder(yc_buf *b, const char *name, int64_t modified, bool with_time) {
    if (!name || !*name || strchr(name, '\n')) return;
    if (with_time) {
        char t[24];
        yc_snprintf(t, sizeof t, "%lld\t", (long long)(modified > 0 ? modified : 0));
        yc_buf_puts(b, t);
    }
    yc_buf_puts(b, name);
    yc_buf_append(b, "\n", 1);
}

void yc_browse_put_file(yc_buf *b, const char *name, int64_t modified, uint64_t bytes) {
    if (!name || !*name || strchr(name, '\n')) return;
    char t[64];
    yc_snprintf(t, sizeof t, "f\t%lld\t%llu\t", (long long)(modified > 0 ? modified : 0), (unsigned long long)(bytes < 999999999999999999ull ? bytes : 999999999999999999ull));
    yc_buf_puts(b, t);
    yc_buf_puts(b, name);
    yc_buf_append(b, "\n", 1);
}

void yc_browse_put_place(yc_buf *b, int kind, const char *path, const char *name) {
    if (!path || !*path || strpbrk(path, "\t\n")) return;
    char head[4] = { 'p', '\t', (char)kind, '\t' };
    yc_buf_append(b, head, 4);
    yc_buf_puts(b, path);
    yc_buf_append(b, "\t", 1);
    for (const char *c = name ? name : ""; *c; c++) if (*c != '\t' && *c != '\n') yc_buf_append(b, c, 1);
    yc_buf_append(b, "\n", 1);
}
