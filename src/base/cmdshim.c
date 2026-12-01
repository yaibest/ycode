/* base/cmdshim.h: npm's .cmd shims, parsed (only libc). */
#include "base/cmdshim.h"
#include <string.h>

static bool starts_ci(const char *s, const char *end, const char *w) {
    for (; *w; s++, w++) {
        if (s >= end) return false;
        char a = *s, b = *w;
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

static bool ends_ci(const char *s, size_t n, const char *w) {
    size_t wl = strlen(w);
    return n >= wl && starts_ci(s + n - wl, s + n, w);
}

/* the shim's own folder at s: "%dp0%" or "%~dp0", its length (0 none) */
static size_t dp0(const char *s, const char *end) {
    if (starts_ci(s, end, "%dp0%")) return 5;
    if (starts_ci(s, end, "%~dp0")) return 5;
    return 0;
}

static bool has_ci(const char *s, size_t n, const char *w) {
    for (size_t i = 0; i < n; i++) if (starts_ci(s + i, s + n, w)) return true;
    return false;
}

int yc_cmdshim_parse(const char *text, size_t len, char *target, size_t cap, bool *own_node) {
    if (target && cap) target[0] = 0;
    if (own_node) *own_node = false;
    if (!text || !target || cap < 2 || len > YC_SHIM_MAX) return YC_SHIM_NONE;
    /* the last line that passes its arguments on (%*) */
    const char *line = NULL, *line_end = NULL;
    for (const char *p = text, *end = text + len; p < end;) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        for (const char *q = p; q + 1 < le; q++) if (q[0] == '%' && q[1] == '*') { line = p; line_end = le; break; }
        p = nl ? nl + 1 : end;
    }
    if (!line) return YC_SHIM_NONE;
    /* its last quoted word under the shim's folder that is not node.exe itself */
    const char *best = NULL;
    size_t best_n = 0;
    for (const char *q = line; q < line_end; q++) {
        if (*q != '"') continue;
        const char *close = memchr(q + 1, '"', (size_t)(line_end - q - 1));
        if (!close) break;
        const char *w = q + 1;
        size_t d = dp0(w, close);
        if (d) {
            const char *r = w + d;
            if (r < close && (*r == '\\' || *r == '/')) r++;
            size_t rn = (size_t)(close - r);
            if (rn && !(rn == 8 && starts_ci(r, close, "node.exe"))) { best = r; best_n = rn; }
        }
        q = close;
    }
    if (!best || best_n >= cap) return YC_SHIM_NONE;
    for (size_t i = 0; i < best_n; i++) {   /* a plain path: no more variables, quotes, cmd.exe's operators or controls */
        unsigned char c = (unsigned char)best[i];
        if (c < 0x20 || c == 0x7f || c == '%' || c == '"' || c == '&' || c == '|' || c == '<' || c == '>' || c == '^' || c == '!') return YC_SHIM_NONE;
    }
    int kind = ends_ci(best, best_n, ".js") || ends_ci(best, best_n, ".cjs") || ends_ci(best, best_n, ".mjs") ? YC_SHIM_NODE
             : ends_ci(best, best_n, ".exe") ? YC_SHIM_EXE : YC_SHIM_NONE;
    if (!kind) return YC_SHIM_NONE;
    memcpy(target, best, best_n);
    target[best_n] = 0;
    if (own_node) *own_node = has_ci(text, len, "%dp0%\\node.exe") || has_ci(text, len, "%~dp0\\node.exe");
    return kind;
}
