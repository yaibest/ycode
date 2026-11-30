/* A worktree's .worktreeinclude (text/ignorepat.c): any bytes as the file, the first line of them also as paths
 * to match; the patterns kept within their limits, every match quick. */
#include "text/ignorepat.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    yc_ignore ig;
    yc_ignore_parse(&ig, (const char *)data, size);
    if (ig.n > YC_IGNORE_PATTERNS) abort();
    for (int i = 0; i < ig.n; i++) if (strlen(ig.p[i].pat) > YC_IGNORE_LINE_MAX) abort();
    char path[512];   /* paths from the input's bytes, NULs and newlines as '/' */
    size_t n = size < sizeof path - 1 ? size : sizeof path - 1;
    for (size_t i = 0; i < n; i++) path[i] = data[i] && data[i] != '\n' ? (char)data[i] : '/';
    path[n] = 0;
    (void)yc_ignore_match(&ig, path, false);
    (void)yc_ignore_match(&ig, path, true);
    for (int i = 0; i < ig.n && i < 8; i++) (void)yc_ignore_glob(ig.p[i].pat, path);
    yc_ignore_free(&ig);
    return 0;
}
