/* csv.h: RFC 4180 as found in the wild: a field in double quotes may hold the separator, "\r\n" or "\n" and "" for a
 * quote; a quote in an unquoted field is a character; the last row may have no newline. */
#include "text/csv.h"
#include <string.h>

char yc_csv_sep(const char *path) {
    size_t n = path ? strlen(path) : 0;
    return n >= 4 && !strcmp(path + n - 4, ".tsv") ? '\t' : ',';
}

int yc_csv_rows(const char *text, size_t n, char sep, uint32_t *rows, int cap, bool *more) {
    (void)sep;
    int k = 0;
    *more = false;
    size_t i = 0;
    if (n > UINT32_MAX) n = UINT32_MAX;
    while (i < n) {
        if (k == cap) { *more = true; break; }
        rows[k++] = (uint32_t)i;
        bool quoted = false, field_start = true;
        while (i < n) {
            char c = text[i];
            if (quoted) {
                if (c == '"') { if (i + 1 < n && text[i + 1] == '"') i++; else quoted = false; }
                i++;
                continue;
            }
            if (c == '"' && field_start) { quoted = true; i++; field_start = false; continue; }
            if (c == '\n') { i++; break; }
            field_start = c == sep;
            i++;
        }
    }
    return k;
}

int yc_csv_cell(const char *text, size_t start, size_t end, char sep, int col, char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    int c = 0;
    size_t i = start, w = 0;
    while (end > start && (text[end - 1] == '\n' || text[end - 1] == '\r')) end--;
    if (start >= end) return 0;
    for (;;) {
        bool want = c == col && out && cap;
        if (i < end && text[i] == '"') {   /* quoted */
            i++;
            while (i < end) {
                if (text[i] == '"') { if (i + 1 < end && text[i + 1] == '"') { if (want && w + 1 < cap) out[w++] = '"'; i += 2; continue; } i++; break; }
                if (want && w + 1 < cap) out[w++] = text[i] == '\n' || text[i] == '\r' ? ' ' : text[i];
                i++;
            }
            while (i < end && text[i] != sep) { if (want && w + 1 < cap) out[w++] = text[i]; i++; }   /* (after the quote: kept) */
        } else {
            while (i < end && text[i] != sep) { if (want && w + 1 < cap) out[w++] = text[i] == '\r' ? ' ' : text[i]; i++; }
        }
        if (want) out[w] = 0;
        c++;
        if (i >= end || c >= YC_CSV_COLS) break;
        i++;   /* the separator */
        if (i == end) { c++; break; }   /* a trailing separator: an empty last cell */
    }
    return c;
}
