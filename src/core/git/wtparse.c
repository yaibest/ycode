/* wtparse.h: git's list of worktrees, and an agent's commands about them. */
#include "core/git/wtparse.h"
#include "base/util.h"
#include <string.h>

int yc_wt_parse_list(char *out, size_t n, yc_wt_listed *e, int max) {
    int k = 0;
    yc_wt_listed cur = { 0 };
    for (char *p = out, *end = out + n; p && p <= end;) {
        char *nl = p < end ? memchr(p, '\n', (size_t)(end - p)) : NULL;
        char *stop = nl ? nl : end;
        *stop = 0;
        if (stop > p && stop[-1] == '\r') stop[-1] = 0;
        if (!strncmp(p, "worktree ", 9)) {
            if (cur.path && k < max) e[k++] = cur;   /* (no blank line between: still two) */
            memset(&cur, 0, sizeof cur);
            cur.path = p[9] ? p + 9 : NULL;
        }
        else if (!strncmp(p, "HEAD ", 5)) cur.head = p + 5;
        else if (!strncmp(p, "branch ", 7)) cur.branch = !strncmp(p + 7, "refs/heads/", 11) ? p + 18 : p + 7;
        else if (!strcmp(p, "bare")) cur.bare = true;
        else if (!strncmp(p, "locked", 6)) cur.locked = true;
        else if (!strncmp(p, "prunable", 8)) cur.prunable = true;
        if ((!*p || !nl) && cur.path) {
            if (k < max) e[k++] = cur;
            memset(&cur, 0, sizeof cur);
        }
        p = nl ? nl + 1 : NULL;
    }
    return k;
}

static const char *find(const char *s, size_t n, const char *what) {
    size_t w = strlen(what);
    for (size_t i = 0; i + w <= n; i++) if (s[i] == what[0] && !memcmp(s + i, what, w)) return s + i;
    return NULL;
}

bool yc_wt_cmd_about(const char *cmd, size_t n) { return cmd && find(cmd, n, "worktree") != NULL; }

static bool name_char(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.' || (unsigned char)c >= 0x80;
}

bool yc_wt_cmd_adds(const char *cmd, size_t n, const char *name) {
    if (!cmd || !name || !*name) return false;
    const char *end = cmd + n;
    bool adds = false;
    for (const char *p = cmd; !adds && (p = find(p, (size_t)(end - p), "worktree")) != NULL; p += 8) {
        const char *q = p + 8;
        while (q < end && (*q == ' ' || *q == '\t' || *q == '"' || *q == ',' || *q == '\'')) q++;   /* ("worktree","add" of an argv) */
        adds = q > p + 8 && end - q >= 3 && !memcmp(q, "add", 3) && (end - q == 3 || !name_char(q[3]));
    }
    if (!adds) return false;
    size_t w = strlen(name);
    for (const char *p = cmd; (p = find(p, (size_t)(end - p), name)) != NULL; p++)
        if ((p == cmd || !name_char(p[-1])) && (p + w == end || !name_char(p[w]))) return true;
    return false;
}

bool yc_wt_within(const char *path, const char *dir) {
    size_t n = dir ? strlen(dir) : 0;
    while (n > 1 && dir[n - 1] == '/') n--;
    return n && path && !strncmp(path, dir, n) && (!path[n] || path[n] == '/' || dir[n - 1] == '/');
}

/* what may stand beside a path in a sentence, a list, a quote (or a character that is not ASCII: they are written without a blank) */
static bool beside(char c) { return !c || (unsigned char)c >= 0x80 || strchr(" \t\r\n\"'`()<>[]{},;:=", c) != NULL; }

/* the folder's bytes at s when the path that begins there is the folder or in it */
static size_t folder_at(const char *s, const char *dir) {
    const size_t n = dir ? strlen(dir) : 0;
    if (!n || strncmp(s, dir, n)) return 0;
    return s[n] == '/' || s[n] == '\\' || beside(s[n]) || (s[n] == '.' && beside(s[n + 1])) ? n : 0;   /* (a sentence's end) */
}

char *yc_wt_seen_from(const char *text, const char *dir, const char *rel) {
    yb_buf b = { 0 };
    bool any = false;
    for (const char *s = text; s && *s;) {
        size_t n = s == text || beside(s[-1]) ? folder_at(s, dir) : 0;
        if (!n && (s == text || beside(s[-1]))) n = folder_at(s, rel);
        if (!n) { yb_buf_append(&b, s++, 1); continue; }
        any = true;
        s += n;
        while (*s == '/' || *s == '\\') s++;
        if (beside(*s) || (*s == '.' && beside(s[1]))) yb_buf_puts(&b, "./");
    }
    yb_buf_append(&b, "", 1);
    char *out = any ? yb_buf_take(&b) : NULL;
    yb_buf_free(&b);
    return out;
}
