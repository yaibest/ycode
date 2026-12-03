/* The completion list's pure part (suggest.h): what the caret is in, read from its line alone (fast enough for every
 * key: a line, no state from the lines above; a string or comment opened on an earlier line is not seen).
 *   Markdown       (path  [id]: path  -> a path (LINK); with # -> an anchor; in `code` or elsewhere -> a word
 *   C, C++, ObjC   #include "x -> a path (INCLUDE: ./ ../ or bare); #include <x -> nothing
 *   JS, TS         import ... from './x, import('./x, require('./x, import './x -> a path (MODULE); a package -> nothing
 *   Python         from .pkg.mod -> a path (PYMOD)
 *   any code       a string starting ./ or ../ -> a path (PLAIN); in a string or a comment -> a word (only words)
 *   anywhere else  the word before the caret (starting with a digit: nothing) */
#include "syntax/suggest.h"
#include <string.h>

#define LINE_MAX_SCAN 4096   /* a caret further into its line than this: nothing offered (a minified file) */

static bool wordc(unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c >= 0x80; }
static bool space(char c) { return c == ' ' || c == '\t'; }
static bool lang_is(const yc_language *l, const char *id) { return l && l->id && !strcmp(l->id, id); }
static bool c_like(const yc_language *l) { return lang_is(l, "c") || lang_is(l, "cpp") || lang_is(l, "objc"); }
static bool js_like(const yc_language *l) { return lang_is(l, "javascript") || lang_is(l, "typescript"); }
static bool rel_start(const char *s, size_t n) { return (n >= 2 && s[0] == '.' && s[1] == '/') || (n >= 3 && s[0] == '.' && s[1] == '.' && s[2] == '/'); }
static bool has_at(const char *s, size_t n, size_t i, const char *w) { size_t k = strlen(w); return i + k <= n && !memcmp(s + i, w, k); }

/* the word before the caret: its start; false when none can be offered (it starts with a digit) */
static bool word_at(const char *line, size_t caret, yc_suggest_ctx *out) {
    size_t b = caret;
    while (b > 0 && caret - b < YC_SUG_PREFIX_MAX - 1 && wordc((unsigned char)line[b - 1])) b--;
    if (b > 0 && wordc((unsigned char)line[b - 1])) return false;   /* longer than a prefix may be */
    if (b < caret && line[b] >= '0' && line[b] <= '9') return false;
    out->kind = YC_SUG_WORD;
    out->start = (uint32_t)b;
    memcpy(out->prefix, line + b, caret - b);
    out->prefix[caret - b] = 0;
    return true;
}

/* s[0, n) a path being typed from line byte `at`: dir and prefix split at its last / */
static bool path_at(const char *s, size_t n, size_t at, int style, yc_suggest_ctx *out) {
    if (n >= YC_SUG_PATH_MAX) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20 || s[i] == '\\') return false;
    size_t slash = n;
    while (slash > 0 && s[slash - 1] != '/') slash--;
    if (n - slash >= YC_SUG_PREFIX_MAX) return false;
    out->kind = YC_SUG_PATH;
    out->style = style;
    out->bare = !rel_start(s, n) && !(n && s[0] == '/');
    out->rooted = n && s[0] == '/';
    memcpy(out->dir, s, slash);
    out->dir[slash] = 0;
    memcpy(out->prefix, s + slash, n - slash);
    out->prefix[n - slash] = 0;
    out->start = (uint32_t)(at + slash);
    return true;
}

static bool md_context(const char *line, size_t caret, yc_suggest_ctx *out) {
    int ticks = 0;
    for (size_t i = 0; i < caret; i++) ticks += line[i] == '`';
    if (ticks % 2) { out->in_string = true; return word_at(line, caret, out); }   /* in `code` */
    size_t t = 0;
    bool found = false;
    for (size_t j = caret; j > 0; j--) {   /* back to a "](" with no space or bracket between */
        if (j >= 2 && line[j - 1] == '(' && line[j - 2] == ']') { t = j; found = true; break; }
        char c = line[j - 1];
        if (c == ')' || c == '(' || space(c) || c == '<' || c == '>') break;
    }
    if (!found) {   /* [id]: path */
        size_t i = 0;
        while (i < caret && i < 3 && line[i] == ' ') i++;
        if (i < caret && line[i] == '[') {
            size_t k = i + 1;
            while (k < caret && line[k] != ']') k++;
            if (k > i + 1 && k + 1 < caret && line[k + 1] == ':') {
                k += 2;
                while (k < caret && space(line[k])) k++;
                bool plain = true;
                for (size_t m = k; m < caret; m++) if (space(line[m])) plain = false;
                if (plain) { t = k; found = true; }
            }
        }
    }
    if (!found) return word_at(line, caret, out);
    const char *s = line + t;
    size_t n = caret - t;
    for (size_t i = 0; i + 2 < n; i++) if (s[i] == ':' && s[i + 1] == '/' && s[i + 2] == '/') return false;   /* an URL */
    if (has_at(s, n, 0, "mailto:")) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20) return false;
    const char *hash = memchr(s, '#', n);
    if (hash) {
        size_t f = (size_t)(hash - s), an = n - f - 1;
        if (f >= YC_SUG_PATH_MAX || an >= YC_SUG_PREFIX_MAX) return false;
        out->kind = YC_SUG_ANCHOR;
        memcpy(out->dir, s, f);
        out->dir[f] = 0;
        memcpy(out->prefix, hash + 1, an);
        out->prefix[an] = 0;
        out->start = (uint32_t)(t + f + 1);
        return true;
    }
    return path_at(s, n, t, YC_PATH_LINK, out);
}

/* the text before a string's quote, right-trimmed, ends with the word w (whole) */
static bool ends_with_word(const char *s, size_t n, const char *w) {
    while (n > 0 && space(s[n - 1])) n--;
    size_t k = strlen(w);
    return n >= k && !memcmp(s + n - k, w, k) && (n == k || !wordc((unsigned char)s[n - k - 1]));
}

static bool js_import(const char *line, size_t q) {
    if (ends_with_word(line, q, "from")) return true;
    size_t i = 0;
    while (i < q && space(line[i])) i++;
    if (has_at(line, q, i, "import")) {   /* import './x' (only that before it) */
        size_t k = i + 6;
        while (k < q && space(line[k])) k++;
        if (k == q) return true;
    }
    size_t n = q;
    while (n > 0 && space(line[n - 1])) n--;
    if (n == 0 || line[n - 1] != '(') return false;
    return ends_with_word(line, n - 1, "import") || ends_with_word(line, n - 1, "require");
}

static bool c_directive(const char *line, size_t n, size_t *after) {   /* ^\s*#\s*(include|import)\s* */
    size_t i = 0;
    while (i < n && space(line[i])) i++;
    if (i >= n || line[i] != '#') return false;
    i++;
    while (i < n && space(line[i])) i++;
    if (has_at(line, n, i, "include")) i += 7;
    else if (has_at(line, n, i, "import")) i += 6;
    else return false;
    while (i < n && space(line[i])) i++;
    *after = i;
    return true;
}

static bool py_from(const char *line, size_t caret, yc_suggest_ctx *out) {   /* ^\s*from\s+(\.+)([\w.]*)$ */
    size_t i = 0;
    while (i < caret && space(line[i])) i++;
    if (!has_at(line, caret, i, "from")) return false;
    i += 4;
    if (i >= caret || !space(line[i])) return false;
    while (i < caret && space(line[i])) i++;
    size_t dots = 0;
    while (i < caret && line[i] == '.') { dots++; i++; }
    if (!dots) return false;
    size_t m = i;
    for (size_t k = m; k < caret; k++) if (!wordc((unsigned char)line[k]) && line[k] != '.') return false;
    size_t last = caret;
    while (last > m && line[last - 1] != '.') last--;
    if (caret - last >= YC_SUG_PREFIX_MAX) return false;
    char dir[YC_SUG_PATH_MAX];
    size_t dn = 0;
    for (size_t d = 1; d < dots && dn + 3 < sizeof dir; d++) { memcpy(dir + dn, "../", 3); dn += 3; }
    for (size_t k = m; k < last && dn + 1 < sizeof dir; k++) dir[dn++] = line[k] == '.' ? '/' : line[k];
    if (dn + 1 >= sizeof dir) return false;
    dir[dn] = 0;
    out->kind = YC_SUG_PATH;
    out->style = YC_PATH_PYMOD;
    memcpy(out->dir, dir, dn + 1);
    memcpy(out->prefix, line + last, caret - last);
    out->prefix[caret - last] = 0;
    out->start = (uint32_t)last;
    return true;
}

bool yc_suggest_context(const char *line, size_t n, size_t caret, const yc_language *lang, yc_suggest_ctx *out) {
    memset(out, 0, sizeof *out);
    if (caret > n) caret = n;
    if (caret > LINE_MAX_SCAN) return false;
    if (lang && (lang->markdown || lang_is(lang, "markdown"))) { if (md_context(line, caret, out)) return true; memset(out, 0, sizeof *out); return false; }
    if (lang && py_from(line, caret, out)) return true;
    memset(out, 0, sizeof *out);
    /* the strings and comments of the line up to the caret */
    char q = 0;
    size_t qs = 0;
    bool comment = false;
    for (size_t i = 0; lang && i < caret; i++) {
        char c = line[i];
        if (q) {
            if (c == '\\') { i++; continue; }
            if (c == q) q = 0;
            continue;
        }
        bool lc = false;
        for (const char *const *p = lang->line_comments; p && *p && !lc; p++) lc = has_at(line, caret, i, *p);
        if (lc) { comment = true; break; }
        const yc_comment_pair *bc = NULL;
        for (const yc_comment_pair *p = lang->block_comments; p && p->open && !bc; p++) if (has_at(line, caret, i, p->open)) bc = p;
        if (bc) {
            size_t k = i + strlen(bc->open);
            while (k < caret && !has_at(line, caret, k, bc->close)) k++;
            if (k >= caret) { comment = true; break; }
            i = k + strlen(bc->close) - 1;
            continue;
        }
        if ((c == '"' && lang->double_quote_string) || (c == '\'' && lang->single_quote_string) || (c == '`' && lang->backtick_string)) { q = c; qs = i; }
    }
    if (comment) { out->in_comment = true; return word_at(line, caret, out); }
    if (c_like(lang)) {
        size_t after;
        if (c_directive(line, caret, &after)) {
            if (q == '"' && qs == after) return path_at(line + qs + 1, caret - qs - 1, qs + 1, YC_PATH_INCLUDE, out);
            if (after < caret && line[after] == '<') return false;   /* a system header */
        }
    }
    if (!q) return word_at(line, caret, out);
    const char *s = line + qs + 1;
    size_t sn = caret - qs - 1;
    if (js_like(lang) && q != '`' && js_import(line, qs)) return rel_start(s, sn) && path_at(s, sn, qs + 1, YC_PATH_MODULE, out);
    if (rel_start(s, sn)) return path_at(s, sn, qs + 1, YC_PATH_PLAIN, out);
    out->in_string = true;
    return word_at(line, caret, out);
}

/* a quoted string starting at or after s[i] (spaces skipped): into out; its length, 0 none */
static size_t quoted_at(const char *s, size_t n, size_t i, char *out, size_t cap) {
    while (i < n && space(s[i])) i++;
    if (i >= n || (s[i] != '"' && s[i] != '\'')) return 0;
    char q = s[i++];
    size_t k = 0;
    while (i < n && s[i] != q && k + 1 < cap) out[k++] = s[i++];
    if (i >= n || s[i] != q) return 0;
    out[k] = 0;
    return k;
}

void yc_suggest_habits_of(const char *text, size_t n, const yc_language *lang, yc_suggest_habits *h) {
    memset(h, 0, sizeof *h);
    bool c = c_like(lang), js = js_like(lang);
    if (!c && !js) return;
    size_t at = 0;
    for (int line = 0; line < YC_SUG_HABIT_LINES && at < n; line++) {
        const char *nl = memchr(text + at, '\n', n - at);
        size_t e = nl ? (size_t)(nl - text) : n, len = e - at;
        const char *s = text + at;
        char str[256];
        if (c) {
            size_t after;
            if (h->nincludes < YC_SUG_HABIT_INCLUDES && c_directive(s, len, &after) && quoted_at(s, len, after, str, sizeof str) &&
                str[0] != '.' && !strstr(str, "..") && strlen(str) < sizeof h->includes[0])
                strcpy(h->includes[h->nincludes++], str);
        } else {
            for (size_t i = 0; i < len; i++) {   /* from '...', require('...'), import('...') */
                size_t k = 0;
                if (has_at(s, len, i, "from") && (i == 0 || !wordc((unsigned char)s[i - 1]))) k = i + 4;
                else if (has_at(s, len, i, "require(")) k = i + 8;
                else if (has_at(s, len, i, "import(")) k = i + 7;
                if (!k || !quoted_at(s, len, k, str, sizeof str)) continue;
                size_t sl = strlen(str);
                if (!rel_start(str, sl)) continue;
                const char *last = strrchr(str, '/');
                last = last ? last + 1 : str;
                if (sl > 3 && !strcmp(str + sl - 3, ".js")) h->js_ext++;
                else if (!strchr(last, '.')) h->js_bare++;
            }
        }
        at = e + 1;
    }
}

/* full-width punctuation (U+3000..303F, U+FF00..FF0F, FF1A..FF20, FF3B..FF40, FF5B..FF65): dropped as ASCII's is */
static size_t wide_punct(const unsigned char *s) {
    if (s[0] == 0xE3 && s[1] == 0x80 && s[2] >= 0x80 && s[2] <= 0xBF) return 3;
    if (s[0] == 0xEF && s[1] == 0xBC && ((s[2] >= 0x80 && s[2] <= 0x8F) || (s[2] >= 0x9A && s[2] <= 0xA0) || (s[2] >= 0xBB))) return 3;
    if (s[0] == 0xEF && s[1] == 0xBD && (s[2] == 0x80 ||(s[2] >= 0x9B && s[2] <= 0xA5))) return 3;
    return 0;
}

size_t yc_md_slug(const char *heading, char *out, size_t cap) {
    size_t k = 0;
    if (!cap) return 0;
    for (const unsigned char *p = (const unsigned char *)heading; *p && k + 1 < cap;) {
        unsigned char c = *p;
        if (c >= 0x80) {
            size_t w = p[1] && p[2] ? wide_punct(p) : 0;
            if (w) { p += w; continue; }
            size_t len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
            size_t have = 0;
            while (have < len && p[have]) have++;
            if (k + have >= cap) break;
            memcpy(out + k, p, have);
            k += have;
            p += have;
            continue;
        }
        if (c >= 'A' && c <= 'Z') out[k++] = (char)(c + 32);
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') out[k++] = (char)c;
        else if (c == ' ') out[k++] = '-';
        p++;
    }
    out[k] = 0;
    return k;
}
