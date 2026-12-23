/* ownssh.h: the words of a command line, a simple command at a time. */
#include "core/ssh/ownssh.h"
#include <string.h>

#define WORD 300   /* a longer word is not a host's: cut */

/* the next word into w (quotes taken off); 0 the end, 1 a word, 2 the end of a simple command */
static int next(const char *s, size_t n, size_t *at, char *w) {
    size_t i = *at, k = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i >= n) { *at = i; return 0; }
    if (strchr(";&|\n(){}`", s[i]) && s[i]) { *at = i + 1; return 2; }
    char q = 0;
    for (; i < n; i++) {
        char c = s[i];
        if (q) { if (c == q) q = 0; else if (k < WORD - 1) w[k++] = c; continue; }
        if (c == '\'' || c == '"') { q = c; continue; }
        if (c == '\\' && i + 1 < n) { i++; if (k < WORD - 1) w[k++] = s[i]; continue; }
        if (c == ' ' || c == '\t' || (c && strchr(";&|\n(){}`", c))) break;
        if (k < WORD - 1) w[k++] = c;
    }
    w[k] = 0;
    for (size_t x = 0; x < k; x++) if (!w[x]) w[x] = '?';
    *at = i;
    return 1;
}

static const char *base(const char *w) { const char *s = strrchr(w, '/'); return s ? s + 1 : w; }

bool yc_ownssh_hosts(const char *cmd, size_t n, bool (*found)(void *u, const char *host), void *u) {
    static const char SSH_VALUES[] = "BbcDEeFIiJLlmOopQRSWw", COPY_VALUES[] = "cDFiJloPSXeT";
    char w[WORD];
    size_t at = 0;
    int tool = 0;        /* 0 its name is next, 1 ssh or sftp, 2 scp or rsync, 3 something else */
    bool value = false;
    for (int r; (r = next(cmd, n, &at, w)) != 0;) {
        if (r == 2) { tool = 0; value = false; continue; }
        if (tool == 0) {
            const char *b = base(w);
            if (strchr(w, '=') || !strcmp(b, "sudo") || !strcmp(b, "env") || !strcmp(b, "time") || !strcmp(b, "exec") || !strcmp(b, "nohup") || !strcmp(b, "command")) continue;
            tool = !strcmp(b, "ssh") || !strcmp(b, "sftp") ? 1 : !strcmp(b, "scp") || !strcmp(b, "rsync") ? 2 : 3;
            continue;
        }
        if (tool == 3) continue;
        if (value) { value = false; continue; }
        if (w[0] == '-' && w[1]) { value = w[1] != '-' && !w[2] && strchr(tool == 1 ? SSH_VALUES : COPY_VALUES, w[1]); continue; }
        char *h = w;
        if (!strncmp(h, "ssh://", 6) || !strncmp(h, "scp://", 6)) h += strcspn(h, "/") + 2;
        else if (tool == 2 && !strchr(h, ':')) continue;   /* (a local path) */
        char *sl = strchr(h, '/'), *user = strchr(h, '@');
        if (user && (!sl || user < sl)) h = user + 1;
        if (*h == '[') { h++; h[strcspn(h, "]")] = 0; }
        else if (strchr(h, ':') == strrchr(h, ':') || tool == 2) h[strcspn(h, ":/")] = 0;
        if (*h && found(u, h)) return true;
        if (tool == 1) tool = 3;   /* (the rest is what it runs there) */
    }
    return false;
}
