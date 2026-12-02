/* git's printed paths read back (gitpath.h) */
#include "text/gitpath.h"
#include <string.h>

int yc_git_unquote(const char *s, size_t n, char *out, size_t cap) {
    if (!cap) return -1;
    size_t k = 0;
    if (!n || s[0] != '"') {   /* as it is */
        if (n >= cap || memchr(s, 0, n)) return -1;
        memcpy(out, s, n);
        out[n] = 0;
        return (int)n;
    }
    if (n < 2 || s[n - 1] != '"') return -1;
    for (size_t i = 1; i + 1 < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == 0) return -1;
        if (c == '\\') {
            if (++i + 1 >= n) return -1;   /* a backslash before the closing quote */
            c = (unsigned char)s[i];
            switch (c) {
            case 'a': c = '\a'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'v': c = '\v'; break;
            case '"': case '\\': break;
            default:
                if (c < '0' || c > '3' || i + 3 >= n) return -1;   /* \ooo: three octal digits, at most \377 */
                if (s[i + 1] < '0' || s[i + 1] > '7' || s[i + 2] < '0' || s[i + 2] > '7') return -1;
                c = (unsigned char)((c - '0') * 64 + (s[i + 1] - '0') * 8 + (s[i + 2] - '0'));
                if (!c) return -1;   /* no NUL in a path */
                i += 2;
            }
        }
        if (k + 1 >= cap) return -1;
        out[k++] = (char)c;
    }
    out[k] = 0;
    return (int)k;
}

int yc_git_ignored_parse(const char *out, size_t n, const char *const *paths, int count, bool *ignored) {
    char path[YC_GITPATH_MAX + 1];
    int found = 0, next = 0;   /* git answers in the order asked: each line is looked for from after the last match */
    for (size_t i = 0; i < n && next < count;) {
        const char *nl = memchr(out + i, '\n', n - i);
        size_t end = nl ? (size_t)(nl - out) : n, len = end - i;
        if (!nl) break;   /* cut short: the last line may be part of a path */
        int k = yc_git_unquote(out + i, len, path, sizeof path);
        if (k >= 0)
            for (int j = next; j < count; j++)
                if (paths[j] && !strcmp(paths[j], path)) {
                    if (!ignored[j]) { ignored[j] = true; found++; }
                    next = j + 1;
                    break;
                }
        i = end + 1;
    }
    return found;
}
