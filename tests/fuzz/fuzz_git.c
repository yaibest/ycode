/* git's output parsers (core/git/gitops.c: -z lists, blame's porcelain): output cut short or malformed
 * must never be read past its end, and every path returned must lie inside it. */
#include "core/git/gitops.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void check(const char *out, size_t n, const yc_git_entry *e, int count) {
    for (int i = 0; i < count; i++) {
        if (e[i].path < out || e[i].path >= out + n) abort();
        size_t len = strlen(e[i].path);   /* NUL terminated inside out */
        if (e[i].path + len >= out + n) abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char *out = malloc(size ? size : 1);   /* exactly size bytes: nothing to read past */
    memcpy(out, data, size);
    yc_git_entry e[64];
    int k = yc_git_parse_status(out, size, e, 64);
    check(out, size, e, k);
    for (int i = 0; i < k; i++) if (!e[i].change || !strchr("DUARM!", e[i].change)) abort();   /* the tree's letter */
    check(out, size, e, yc_git_parse_name_status(out, size, e, 64));
    yc_buf b = { 0 };   /* git blame --porcelain: lines and runs within the limits, each output line a c or an r */
    int lines = yc_git_parse_blame(out, size, &b);
    if (lines < 0 || lines > YC_BLAME_LINES) abort();
    for (size_t i = 0; i < b.len; i++) if ((i == 0 || b.p[i - 1] == '\n') && b.p[i] != 'c' && b.p[i] != 'r') abort();
    yc_buf_free(&b);
    free(out);
    return 0;
}
