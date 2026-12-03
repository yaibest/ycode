/* Lint step 5 (docs/design/editor/lint.md): what a file points at by a relative path. Pure: it only finds them; the
 * core says whether each is there (core/fs/checkers.c: it may stat). Same-file Markdown anchors are judged here.
 *   C, C++, Objective-C   #include "./x.h", "../x.h" (only those: a plain "x.h" is found through -I, not known here)
 *   JavaScript, TypeScript import / export ... from './x', import('./x'), require('./x')
 *   Python                from .mod import x, from ..pkg.mod import y (not "from . import x": x may be a name)
 *   Markdown              [text](path), ![alt](path), [id]: path; outside code. #anchor alone: a heading here */
#include "syntax/lint_internal.h"
#include <stdlib.h>
#include <string.h>

#define ANCHORS_MAX 2000   /* a Markdown file's anchors kept to compare; past them: not judged */

static bool rel_path(const char *s, size_t n) {
    return (n >= 2 && s[0] == '.' && s[1] == '/') || (n >= 3 && s[0] == '.' && s[1] == '.' && s[2] == '/');
}

static int put(yc_lint_ref *out, int cap, int k, uint32_t line, uint32_t col, int kind, const char *s, size_t n) {
    if (k >= cap || !n || n >= sizeof out[0].target) return k;
    yc_lint_ref *r = &out[k];
    r->line = line;
    r->col = col;
    r->len = (uint32_t)n;
    r->kind = (uint8_t)kind;
    memcpy(r->target, s, n);
    r->target[n] = 0;
    return k + 1;
}

/* a quoted string from s[i] (its quote): its end, or 0 when not closed on the line */
static size_t quoted_end(const char *s, size_t n, size_t i) {
    char q = s[i];
    for (size_t j = i + 1; j < n; j++) { if (s[j] == '\\') { j++; continue; } if (s[j] == q) return j; }
    return 0;
}

static int code_refs(const char *t, size_t n, const unsigned char *cls, const char *id, yc_lint_ref *out, int cap) {
    bool c_like = !strcmp(id, "c") || !strcmp(id, "cpp") || !strcmp(id, "objc");
    bool js = !strcmp(id, "javascript") || !strcmp(id, "typescript");
    bool py = !strcmp(id, "python");
    int k = 0;
    uint32_t line = 0;
    for (size_t at = 0; at < n && k < cap; line++) {
        const char *ls = t + at;
        const char *nl = memchr(ls, '\n', n - at);
        size_t len = nl ? (size_t)(nl - ls) : n - at;
        size_t i = 0;
        while (i < len && (ls[i] == ' ' || ls[i] == '\t')) i++;
        if (cls[at + i] == YC_LC_COMMENT) goto next;
        if (c_like && i < len && ls[i] == '#') {
            size_t j = i + 1;
            while (j < len && (ls[j] == ' ' || ls[j] == '\t')) j++;
            if (len - j > 7 && !strncmp(ls + j, "include", 7)) {
                j += 7;
                while (j < len && (ls[j] == ' ' || ls[j] == '\t')) j++;
                size_t e = j < len && ls[j] == '"' ? quoted_end(ls, len, j) : 0;
                if (e && rel_path(ls + j + 1, e - j - 1)) k = put(out, cap, k, line, (uint32_t)j + 1, YC_REF_FILE, ls + j + 1, e - j - 1);
            }
        } else if (js) {   /* each string on the line after from / import( / require( */
            for (size_t j = i; j < len && k < cap; j++) {
                if ((ls[j] != '\'' && ls[j] != '"' && ls[j] != '`') || cls[at + j] != YC_LC_STRING) continue;
                size_t e = quoted_end(ls, len, j);
                if (!e) break;
                size_t b = j;
                while (b > i && (ls[b - 1] == ' ' || ls[b - 1] == '(')) b--;
                bool lead = (b >= i + 4 && !strncmp(ls + b - 4, "from", 4)) || (b >= i + 6 && !strncmp(ls + b - 6, "import", 6)) ||
                            (b >= i + 7 && !strncmp(ls + b - 7, "require", 7));
                if (lead && rel_path(ls + j + 1, e - j - 1)) k = put(out, cap, k, line, (uint32_t)j + 1, YC_REF_MODULE, ls + j + 1, e - j - 1);
                j = e;
            }
        } else if (py && len - i > 6 && !strncmp(ls + i, "from .", 6)) {
            size_t b = i + 5, e = b;
            while (e < len && (ls[e] == '.' || ls[e] == '_' || (ls[e] >= 'a' && ls[e] <= 'z') || (ls[e] >= 'A' && ls[e] <= 'Z') || (ls[e] >= '0' && ls[e] <= '9') || (unsigned char)ls[e] >= 0x80)) e++;
            size_t dots = 0;
            while (b + dots < e && ls[b + dots] == '.') dots++;
            if (e > b + dots) k = put(out, cap, k, line, (uint32_t)b, YC_REF_PYMOD, ls + b, e - b);   /* (".": the form with a module) */
        }
    next:
        if (!nl) break;
        at += len + 1;
    }
    return k;
}

/* ---- Markdown ---- */
static bool md_target_ok(const char *s, size_t n) {   /* relative: not a scheme, not /absolute, not empty */
    if (!n || s[0] == '/' || s[0] == '<') return false;
    for (size_t i = 0; i < n && i < 12; i++) {
        if (s[i] == ':') return false;   /* http:, mailto:, data: ... */
        if (s[i] == '/' || s[i] == '#' || s[i] == '.') break;
    }
    return true;
}

static int md_refs(const char *t, size_t n, yc_lint_ref *out, int cap) {
    int k = 0;
    uint32_t line = 0;
    bool fence = false;
    char fch = 0;
    for (size_t at = 0; at < n && k < cap; line++) {
        const char *ls = t + at;
        const char *nl = memchr(ls, '\n', n - at);
        size_t full = nl ? (size_t)(nl - ls) : n - at, len = full;
        if (len && ls[len - 1] == '\r') len--;
        size_t i = 0;
        while (i < len && ls[i] == ' ') i++;
        if (i < 4 && len - i >= 3 && (ls[i] == '`' || ls[i] == '~') && ls[i + 1] == ls[i] && ls[i + 2] == ls[i]) {
            if (!fence) { fence = true; fch = ls[i]; } else if (ls[i] == fch) fence = false;
            goto next;
        }
        if (fence || i >= 4 || i >= len) goto next;   /* code; a blank line */
        if (ls[i] == '[') {   /* [id]: target */
            size_t j = i + 1;
            while (j < len && ls[j] != ']') j++;
            if (j + 1 < len && ls[j + 1] == ':' && j > i + 1 && ls[i + 1] != '^') {
                size_t b = j + 2;
                while (b < len && ls[b] == ' ') b++;
                size_t e = b;
                while (e < len && ls[e] != ' ') e++;
                if (md_target_ok(ls + b, e - b)) k = put(out, cap, k, line, (uint32_t)b, YC_REF_LINK, ls + b, e - b);
                goto next;
            }
        }
        for (size_t j = i; j + 1 < len && k < cap; j++) {
            if (ls[j] == '`') {   /* a code span */
                size_t e = j + 1;
                while (e < len && ls[e] != '`') e++;
                j = e;
                continue;
            }
            if (ls[j] != ']' || ls[j + 1] != '(') continue;
            size_t b = j + 2, e = b;
            int depth = 0;
            if (b < len && ls[b] == '<') {   /* <a path with spaces> */
                e = b + 1;
                while (e < len && ls[e] != '>') e++;
                if (e < len && md_target_ok(ls + b + 1, e - b - 1)) k = put(out, cap, k, line, (uint32_t)b + 1, YC_REF_LINK, ls + b + 1, e - b - 1);
                j = e;
                continue;
            }
            while (e < len && ls[e] != ' ' && !(ls[e] == ')' && depth == 0)) { depth += (ls[e] == '(') - (ls[e] == ')'); e++; }
            if (e > b && md_target_ok(ls + b, e - b)) k = put(out, cap, k, line, (uint32_t)b, YC_REF_LINK, ls + b, e - b);
            j = e;
        }
    next:
        if (!nl) break;
        at += full + 1;
    }
    return k;
}

int yc_lint_refs(const char *text, size_t n, const yc_language *lang, yc_lint_ref *out, int cap) {
    if (!text || !lang || !lang->id || n > YC_LINT_MAX_BYTES || cap <= 0) return 0;
    if (!strcmp(lang->id, "markdown")) return md_refs(text, n, out, cap);
    static const char *const CODE[] = { "c", "cpp", "objc", "javascript", "typescript", "python", NULL };
    bool code = false;
    for (int i = 0; CODE[i]; i++) code |= !strcmp(CODE[i], lang->id);
    if (!code) return 0;
    unsigned char *cls = yc_lint_classes(text, n, lang);
    int k = code_refs(text, n, cls, lang->id, out, cap);
    free(cls);
    return k;
}

/* ---- anchors ---- */
/* an anchor or a heading's text compared loosely: ASCII letters and digits lowercased, other bytes above 0x7f kept,
 * except the common CJK punctuation (GitHub drops punctuation; which characters exactly is not worth knowing here:
 * a link written by hand or by GitHub's own rule both match) */
static size_t anchor_norm(const char *s, size_t n, char *out, size_t cap) {
    static const char *const CJK_PUNCT[] = { "\xef\xbc\x8c", "\xe3\x80\x82", "\xef\xbc\x9a", "\xef\xbc\x9b", "\xef\xbc\x81", "\xef\xbc\x9f", "\xef\xbc\x88", "\xef\xbc\x89",
                                             "\xe3\x80\x81", "\xe2\x80\x9c", "\xe2\x80\x9d", "\xe2\x80\x98", "\xe2\x80\x99", "\xe3\x80\x8a", "\xe3\x80\x8b", "\xe3\x80\x90",
                                             "\xe3\x80\x91", "\xe2\x80\x94", "\xe2\x80\xa6", "\xc2\xb7", "\xe2\x86\x92", NULL };
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 < cap;) {
        unsigned char c = (unsigned char)s[i];
        if (c == '%' && i + 2 < n) {   /* (a link's %E4%B8%AD) */
            int v = 0;
            bool hex = true;
            for (int h = 1; h <= 2; h++) {
                char d = s[i + h];
                v = v * 16 + (d >= '0' && d <= '9' ? d - '0' : (d | 32) >= 'a' && (d | 32) <= 'f' ? (d | 32) - 'a' + 10 : (hex = false, 0));
            }
            if (hex && v >= 0x80) { out[o++] = (char)v; i += 3; continue; }
        }
        if (c >= 0x80) {
            bool punct = false;
            for (int p = 0; CJK_PUNCT[p] && !punct; p++) { size_t pl = strlen(CJK_PUNCT[p]); if (i + pl <= n && !memcmp(s + i, CJK_PUNCT[p], pl)) { i += pl; punct = true; } }
            if (!punct) out[o++] = s[i++];
            continue;
        }
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[o++] = (char)c;
        else if (c >= 'A' && c <= 'Z') out[o++] = (char)(c | 32);
        i++;
    }
    out[o] = 0;
    return o;
}

typedef struct { char *text; size_t len, cap; uint32_t *off, *line; int n; } anchor_list;   /* line: each one's, from 0 */

static void anchor_add(anchor_list *a, const char *s, size_t n, uint32_t line) {
    if (a->n >= ANCHORS_MAX) return;
    char norm[512];
    size_t k = anchor_norm(s, n, norm, sizeof norm);
    if (a->len + k + 1 > a->cap) {
        a->cap = (a->len + k + 1) * 2 + 1024;
        a->text = realloc(a->text, a->cap);
        if (!a->text) abort();
    }
    if (!a->off && !(a->off = malloc(sizeof *a->off * ANCHORS_MAX))) abort();
    if (!a->line && !(a->line = malloc(sizeof *a->line * ANCHORS_MAX))) abort();
    a->line[a->n] = line;
    a->off[a->n++] = (uint32_t)a->len;
    memcpy(a->text + a->len, norm, k + 1);
    a->len += k + 1;
}

/* a Markdown text's anchors: its headings (ATX and setext) and id="..." / name="..." in its HTML */
static void anchors_of(const char *t, size_t n, anchor_list *a) {
    bool fence = false;
    const char *prev = NULL;
    size_t prev_len = 0;
    uint32_t line = 0;
    for (size_t at = 0; at < n; line++) {
        const char *ls = t + at;
        const char *nl = memchr(ls, '\n', n - at);
        size_t full = nl ? (size_t)(nl - ls) : n - at, len = full;
        if (len && ls[len - 1] == '\r') len--;
        size_t i = 0;
        while (i < len && ls[i] == ' ') i++;
        if (len - i >= 3 && (ls[i] == '`' || ls[i] == '~') && ls[i + 1] == ls[i] && ls[i + 2] == ls[i]) fence = !fence;
        else if (!fence) {
            if (i < len && ls[i] == '#') {
                size_t h = i;
                while (h < len && ls[h] == '#') h++;
                if (h - i <= 6 && (h == len || ls[h] == ' ')) {
                    size_t e = len;
                    while (e > h && (ls[e - 1] == '#' || ls[e - 1] == ' ')) e--;
                    anchor_add(a, ls + h, e > h ? e - h : 0, line);
                }
            } else if (prev && prev_len && len - i >= 2 && (ls[i] == '=' || ls[i] == '-')) {   /* a setext heading's underline */
                size_t j = i;
                while (j < len && ls[j] == ls[i]) j++;
                if (j == len) anchor_add(a, prev, prev_len, line ? line - 1 : 0);
            }
            for (size_t j = 0; j + 4 < len; j++) {   /* id="x", name="x" */
                size_t w = !strncmp(ls + j, "id=\"", 4) ? 4 : j + 6 < len && !strncmp(ls + j, "name=\"", 6) ? 6 : 0;
                if (!w || (j && ls[j - 1] != ' ')) continue;
                size_t b = j + w, e = b;
                while (e < len && ls[e] != '"') e++;
                anchor_add(a, ls + b, e - b, line);
                j = e;
            }
        }
        prev = len - i ? ls + i : NULL;
        prev_len = len - i;
        if (!nl) break;
        at += full + 1;
    }
}

/* the anchor's index among a's, -1 none (-2: empty, or too many to know) */
static int anchor_find(const anchor_list *a, const char *anchor, size_t n) {
    char norm[512];
    size_t k = anchor_norm(anchor, n, norm, sizeof norm);
    if (!k) return -2;
    for (int i = 0; i < a->n; i++) if (!strcmp(a->text + a->off[i], norm)) return i;
    size_t d = n;   /* a heading's second time: "-1", "-2" (normalized: the digits at its end) */
    while (d && anchor[d - 1] >= '0' && anchor[d - 1] <= '9') d--;
    if (d < n && d && anchor[d - 1] == '-') {
        int nth = 0;
        for (size_t i = d; i < n; i++) nth = nth * 10 + (anchor[i] - '0');
        k = anchor_norm(anchor, d - 1, norm, sizeof norm);
        int seen = 0, first = -1;
        for (int i = 0; i < a->n; i++)
            if (!strcmp(a->text + a->off[i], norm)) { if (first < 0) first = i; if (seen++ == nth) return i; }
        if (first >= 0) return first;
    }
    return a->n >= ANCHORS_MAX ? -2 : -1;
}

static bool anchor_in(const anchor_list *a, const char *anchor, size_t n) {
    if (a->n >= ANCHORS_MAX) return true;   /* (too many to know) */
    return anchor_find(a, anchor, n) != -1;
}

bool yc_md_has_anchor(const char *text, size_t n, const char *anchor) {
    anchor_list a = { 0 };
    anchors_of(text, n, &a);
    bool in = anchor_in(&a, anchor, strlen(anchor));
    free(a.text);
    free(a.off);
    free(a.line);
    return in;
}

int yc_md_anchor_line(const char *text, size_t n, const char *anchor) {
    anchor_list a = { 0 };
    anchors_of(text, n, &a);
    int i = anchor_find(&a, anchor, strlen(anchor));
    int line = i >= 0 ? (int)a.line[i] : -1;
    free(a.text);
    free(a.off);
    free(a.line);
    return line;
}

/* the rule within one Markdown file: [x](#anchor) with no such heading here (warning) */
void yc_lint_md_anchors(const char *text, size_t n, const yc_language *lang, yc_lint_sink *s) {
    if (!lang || !lang->id || strcmp(lang->id, "markdown")) return;
    yc_lint_ref *refs = malloc(sizeof *refs * 256);
    if (!refs) abort();
    int k = md_refs(text, n, refs, 256);   /* (relative targets; "#x" alone among them) */
    anchor_list a = { 0 };
    bool built = false;
    for (int i = 0; i < k; i++) {
        if (refs[i].target[0] != '#' || !refs[i].target[1]) continue;
        if (!built) { anchors_of(text, n, &a); built = true; }
        if (!anchor_in(&a, refs[i].target + 1, strlen(refs[i].target + 1)))
            yc_lint_add(s, refs[i].line, refs[i].col, refs[i].len, YC_PROB_WARNING, YC_RULE_MISSING_ANCHOR, refs[i].target, strlen(refs[i].target));
    }
    free(a.text);
    free(a.off);
    free(a.line);
    free(refs);
}
