/* A worktree's branch named from the thread's first message (core/git/worktree.c). Pure: the unit test calls it. */
#include "core/core_internal.h"
#include <stdio.h>
#include <string.h>

/* the branch's name from the first message (docs/design/worktree/model-create.md): its first English words, at most
 * 24 characters of them, then the thread; none: t<thread> */
/* worktree step 3: a branch prefix that git takes: letters, digits, - _ . /, not starting with - / or ., no "..", "//",
 * "@{", at most 40 bytes; "" (the default "ycode/") counts as fine */
bool yc_wt_prefix_ok(const char *p) {
    size_t n = p ? strlen(p) : 0;
    if (n > 40) return false;
    if (n && (p[0] == '-' || p[0] == '/' || p[0] == '.')) return false;
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '/';
        if (!ok || (i && ((c == '.' && p[i - 1] == '.') || (c == '/' && p[i - 1] == '/')))) return false;
    }
    return !(n >= 5 && !strcmp(p + n - 5, ".lock"));
}

void yc_wt_branch_name(const char *prefix, const char *message, int64_t thread, char *out, size_t cap) {
    if (!prefix || !*prefix || !yc_wt_prefix_ok(prefix)) prefix = "ycode/";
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
    if (n) yc_snprintf(out, cap, "%s%s-%lld", prefix, slug, (long long)thread);
    else yc_snprintf(out, cap, "%st%lld", prefix, (long long)thread);
}
