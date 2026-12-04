/* git's printed paths (text/gitpath.c): any bytes as `git check-ignore`'s answer and as one quoted path; nothing read
 * past the end, an unquoted path always shorter than its buffer and NUL ended, marks only on paths asked; the same for an ls-files --ignored answer against a folder's entries. */
#include "text/gitpath.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char *in = malloc(size ? size : 1);   /* exactly size bytes: nothing to read past */
    memcpy(in, data, size);
    char out[64];
    int k = yc_git_unquote(in, size, out, sizeof out);
    if (k >= (int)sizeof out || (k >= 0 && strlen(out) != (size_t)k)) abort();
    const char *paths[] = { "a", "b\tc", "d/e", "\xc3\xa9x", NULL, "a" };
    bool ign[6] = { 0 };
    int n = yc_git_ignored_parse(in, size, paths, 6, ign);
    int set = 0;
    for (int i = 0; i < 6; i++) set += ign[i];
    if (n != set || ign[4]) abort();
    /* ls-files --ignored's answer for a folder's entries: marks only entries, counted once each */
    bool ig[6] = { 0 }, whole;
    const char *rels[] = { "", "d", "a/b" };
    for (int r = 0; r < 3; r++) {
        memset(ig, 0, sizeof ig);
        int m = yc_git_ignored_list(in, size, rels[r], paths, 6, ig, &whole);
        int marked = 0;
        for (int i = 0; i < 6; i++) marked += ig[i];
        if (m != marked || ig[4]) abort();
    }
    free(in);
    return 0;
}
