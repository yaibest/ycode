/* A worktree's branch named from the thread's first message (core/git/worktree.c). Pure: the unit test calls it. */
#include "core/core_internal.h"
#include <stdio.h>

/* the branch's name from the first message (docs/design/worktree/model-create.md): its first English words, at most
 * 24 characters of them, then the thread; none: t<thread> */
void yc_wt_branch_name(const char *message, int64_t thread, char *out, size_t cap) {
    char slug[32] = "";
    size_t n = 0;
    for (const char *p = message ? message : ""; *p && n < 24;) {
        while (*p && !((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9'))) {
            if ((unsigned char)*p >= 0x80) { while (*p && (unsigned char)*p >= 0x80) p++; continue; }   /* other scripts left out */
            p++;
        }
        const char *w = p;
        while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')) p++;
        size_t len = (size_t)(p - w);
        if (!len) break;
        if (n + (n ? 1 : 0) + len > 24) break;   /* whole words only */
        if (n) slug[n++] = '-';
        for (size_t i = 0; i < len; i++) slug[n++] = (char)(w[i] >= 'A' && w[i] <= 'Z' ? w[i] + 32 : w[i]);
        slug[n] = 0;
    }
    if (n) snprintf(out, cap, "ycode/%s-%lld", slug, (long long)thread);
    else snprintf(out, cap, "ycode/t%lld", (long long)thread);
}
