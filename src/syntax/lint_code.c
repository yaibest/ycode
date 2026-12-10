/* Lint step 4 (docs/design/editor/lint.md): code.
 *   a name defined twice in one scope (warning, on the second): functions, methods and types of yc_symbols with the
 *   same name, kind and container; only languages without overloading, and never when something between the two may
 *   make them alternatives: a line indented less than the first (an else, a closing brace: another block), a
 *   preprocessor branch, a decorator or a cfg attribute, a declaration without a body (a prototype, an overload)
 *   hints (YC_LINT_HINTS):
 *   code after return    a line starting with return / break / continue / throw / raise, complete on its line, and
 *                        the next line of code at the same indentation that is not a block's end or another branch
 *   a local never used   let / const / var / local / := / Python's name = inside a function whose name appears
 *                        nowhere else in that function (strings counted: templates and f-strings use names there);
 *                        "_" names left out
 * Both work on the text with comments (and for statements, strings) blanked by the lexer's classes. */
#include "base/util.h"
#include "syntax/lint_internal.h"
#include "syntax/symbols.h"
#include "syntax/scopes.h"
#include <stdlib.h>
#include <string.h>

#define LINES_MAX 200000          /* a file's lines indexed; past it the code rules do not run */
#define DECLS_MAX 4000            /* locals looked at */
#define COUNT_BUDGET (48u << 20)  /* bytes scanned counting names, the whole file; past it the rule stops */

typedef struct {
    const char *t;
    size_t n;
    const unsigned char *cls;
    uint32_t *start;   /* each line's first byte; start[nlines] = n + 1 */
    int nlines;
    int16_t *paren;    /* each line's start: the ( and [ open there (code only; { not counted) */
    const char *id;
} src;

static bool lang_is(const src *x, const char *const *ids) { for (; *ids; ids++) if (!strcmp(x->id, *ids)) return true; return false; }

static size_t line_len(const src *x, int l) {
    size_t e = x->start[l + 1] - 1;   /* (the '\n' or n) */
    size_t b = x->start[l];
    if (e > b && x->t[e - 1] == '\r') e--;
    return e - b;
}

/* a line's code: comments (and strings, if asked) as blanks, into buf (cap), its length */
static size_t code_of(const src *x, int l, bool strings, char *buf, size_t cap) {
    size_t b = x->start[l], len = line_len(x, l);
    if (len >= cap) len = cap - 1;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = x->cls[b + i];
        buf[i] = c == YC_LC_COMMENT || (strings && c == YC_LC_STRING) ? ' ' : x->t[b + i];
    }
    while (len && (buf[len - 1] == ' ' || buf[len - 1] == '\t')) len--;
    buf[len] = 0;
    return len;
}

static int indent_of(const char *s) { int i = 0; while (s[i] == ' ' || s[i] == '\t') i++; return i; }
static bool idc(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$' || (unsigned char)c >= 0x80; }
static bool starts_word(const char *s, const char *w) { size_t n = strlen(w); return !strncmp(s, w, n) && !idc(s[n]); }

/* ---- a name defined twice ---- */
static const char *const DUP_LANGS[] = { "c", "go", "rust", "python", "javascript", "typescript", NULL };

static int sym_cmp(const void *a, const void *b) {
    const yc_symbol *x = *(yc_symbol *const *)a, *y = *(yc_symbol *const *)b;
    int c = strcmp(x->name, y->name);
    if (c) return c;
    if (x->kind != y->kind) return (int)x->kind - (int)y->kind;
    c = strcmp(x->container ? x->container : "", y->container ? y->container : "");
    return c ? c : x->line - y->line;
}

static bool same_scope(const yc_symbol *a, const yc_symbol *b) {
    return !strcmp(a->name, b->name) && a->kind == b->kind && a->depth == b->depth && !strcmp(a->container ? a->container : "", b->container ? b->container : "");
}

/* the line before l with code (blank and comment lines skipped), -1 none */
static int prev_code(const src *x, int l, char *buf, size_t cap) {
    for (int k = l - 1; k >= 0 && k >= l - 8; k--) if (code_of(x, k, true, buf, cap) && buf[indent_of(buf)]) return k;
    return -1;
}

/* a symbol with a body: from its name, a { or : (Python) comes before a ; at the same depth of ( [ (a TypeScript
 * overload's signature over lines, a prototype: no body) */
static bool has_body(const src *x, const yc_symbol *y) {
    if (!strcmp(x->id, "python")) return true;
    size_t at = x->start[y->line] + (size_t)y->col;
    if (at >= x->n || x->cls[at] != YC_LC_CODE) return false;   /* (a name inside a string: not a definition) */
    int d = 0;
    char prev = 0;   /* the last code character before this one (blanks skipped) */
    for (size_t i = at, end = at + 8192 < x->n ? at + 8192 : x->n; i < end; i++) {
        if (x->cls[i] != YC_LC_CODE) continue;
        char c = x->t[i];
        if (c == '(' || c == '[') d++;
        else if (c == ')' || c == ']' || (c == '}' && d > 0)) d--;
        else if (c == '{') {
            if (d || (prev && strchr(":<|&,=", prev))) d++;   /* a type's braces (a return type { a: T }) */
            else return true;
        } else if (!d && c == ';') return false;
        else if (!d && c == '\n' && i > at) {   /* a line ends outside brackets: the next must go on with it */
            size_t j = i + 1;
            int ind = 0;
            while (j < x->n && (x->t[j] == ' ' || x->t[j] == '\t')) { j++; ind++; }
            int own = 0;
            for (size_t k = x->start[y->line]; x->t[k] == ' ' || x->t[k] == '\t'; k++) own++;
            if (j < x->n && x->t[j] != '\n' && ind <= own && !strchr("{)]}>:|&=.", x->t[j])) return false;   /* (an overload without ;) */
        }
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') prev = c;
    }
    return false;
}

/* nothing that could make the two alternatives or not definitions at all */
static bool surely_twice(const src *x, const yc_symbol *a, const yc_symbol *b, char *buf, size_t cap) {
    const yc_symbol *both[2] = { a, b };
    for (int i = 0; i < 2; i++) {
        const yc_symbol *y = both[i];
        if (y->line < 0 || y->line >= x->nlines || !has_body(x, y)) return false;
        size_t n = code_of(x, y->line, true, buf, cap);
        if (n && buf[n - 1] == ';') return false;   /* a prototype, an overload's signature, a declaration */
        const char *p = buf + indent_of(buf);
        if (starts_word(p, "declare") || starts_word(p, "extern") || strstr(buf, "static ") || strstr(buf, " get ") || strstr(buf, " set ") || starts_word(p, "get") || starts_word(p, "set")) return false;
        int pl = prev_code(x, y->line, buf, cap);
        if (pl >= 0) {
            const char *q = buf + indent_of(buf);
            if (*q == '@' || !strncmp(q, "#[", 2) || !strncmp(q, "#if", 3) || !strncmp(q, "#el", 3)) return false;   /* decorated; cfg; a branch */
        }
    }
    code_of(x, b->line, true, buf, cap);
    int ind_b = indent_of(buf);
    code_of(x, a->line, true, buf, cap);
    int ind = indent_of(buf);
    if (ind != ind_b) return false;   /* (an object literal's method beside a function: not one scope) */
    for (int l = a->line + 1; l < b->line; l++) {
        size_t n = code_of(x, l, true, buf, cap);
        if (!n) continue;
        int i = indent_of(buf);
        if (!buf[i]) continue;
        if (i < ind) return false;                    /* another block between */
        if (buf[i] == '#' && !strcmp(x->id, "c")) return false;   /* a preprocessor line between */
        if (!strcmp(x->id, "python") && i == ind && (starts_word(buf + i, "else") || starts_word(buf + i, "elif") || starts_word(buf + i, "except"))) return false;
    }
    return true;
}

static void dup_defs(const src *x, const yc_language *lang, yc_lint_sink *s) {
    if (!lang_is(x, DUP_LANGS)) return;
    yc_symbol *sy = NULL;
    int ns = yc_symbols(x->t, x->n, lang, &sy);
    if (ns <= 1) { yc_symbols_free(sy, ns); return; }
    yc_symbol **v = malloc(sizeof *v * (size_t)ns);
    char *buf = malloc(4096);
    if (!v || !buf) abort();
    int nv = 0;
    for (int i = 0; i < ns; i++) {
        yc_symbol *y = &sy[i];
        if (!y->name || !*y->name || !strcmp(y->name, "_") || y->kind == YC_SYM_VARIABLE || y->kind == YC_SYM_HEADING || y->kind == YC_SYM_SECTION || y->kind == YC_SYM_MODULE) continue;
        if (!strcmp(x->id, "go") && !strcmp(y->name, "init")) continue;   /* Go: init may be many */
        if (y->kind == YC_SYM_TYPE && (!strcmp(x->id, "typescript") || !strcmp(x->id, "javascript"))) continue;   /* declaration merging */
        if (!strcmp(x->id, "c") && (y->col > 0 && y->line < x->nlines && (x->t[x->start[y->line]] == ' ' || x->t[x->start[y->line]] == '\t')))
            continue;   /* C: only the top level defines (inside a function: a macro's block, cui_row(...) { }) */
        v[nv++] = y;
    }
    yc_qsort(v, (size_t)nv, sizeof *v, sym_cmp);
    for (int i = 1; i < nv; i++) {
        if (!same_scope(v[i - 1], v[i])) continue;
        if (!surely_twice(x, v[i - 1], v[i], buf, 4096)) continue;
        const yc_symbol *y = v[i];
        yc_lint_add(s, (uint32_t)y->line, (uint32_t)y->col, (uint32_t)strlen(y->name), YC_PROB_WARNING, YC_RULE_DUP_DEF, y->name, strlen(y->name));
    }
    free(v);
    free(buf);
    yc_symbols_free(sy, ns);
}

/* ---- code after return ---- */
static const char *const AFTER_LANGS[] = { "c", "cpp", "objc", "java", "csharp", "kotlin", "go", "rust", "javascript", "typescript", "python", NULL };

static int balance(const char *s) {
    int d = 0;
    for (; *s; s++) d += (*s == '(' || *s == '[' || *s == '{') - (*s == ')' || *s == ']' || *s == '}');
    return d;
}

static bool is_label(const char *p) {   /* "name:" alone */
    if (!idc(*p)) return false;
    while (idc(*p)) p++;
    return *p == ':' && !p[1];
}

static void after_return(const src *x, yc_lint_sink *s) {
    if (!lang_is(x, AFTER_LANGS)) return;
    bool py = !strcmp(x->id, "python"), go = !strcmp(x->id, "go"), js = !strcmp(x->id, "javascript") || !strcmp(x->id, "typescript");
    static const char *const KW[] = { "return", "break", "continue", "throw", "raise", NULL };
    char a[4096], b[4096];
    for (int l = 0; l < x->nlines; l++) {
        size_t n = code_of(x, l, true, a, sizeof a);
        if (!n) continue;
        int ia = indent_of(a);
        const char *p = a + ia;
        const char *kw = NULL;
        for (int k = 0; KW[k] && !kw; k++) if (starts_word(p, KW[k])) kw = KW[k];
        if (!kw || (!py && !strcmp(kw, "raise")) || (py && !strcmp(kw, "throw"))) continue;
        if (balance(p)) continue;
        char last = a[n - 1];
        if (py) { if (last == '\\' || last == ':' || last == ',') continue; }
        else if (go) { if (strchr("+-*/%&|^<>=,.(", last)) continue; }
        else if (last != ';') continue;
        if (p[strlen(kw)] && p[strlen(kw)] != ' ' && p[strlen(kw)] != ';' && p[strlen(kw)] != '(') continue;
        int m = l + 1;
        while (m < x->nlines && (!code_of(x, m, true, b, sizeof b) || !b[indent_of(b)])) m++;
        if (m >= x->nlines) break;
        int ib = indent_of(b);
        if (ib != ia || strncmp(a, b, (size_t)ia)) continue;   /* (the same indentation, the same characters) */
        const char *q = b + ib;
        if (*q == '}' || *q == ')' || *q == ']' || *q == '#' || *q == '@' || is_label(q)) continue;
        if (starts_word(q, "case") || starts_word(q, "default") || starts_word(q, "else") || starts_word(q, "elif") || starts_word(q, "except") ||
            starts_word(q, "finally") || starts_word(q, "catch") || (js && (starts_word(q, "function") || starts_word(q, "async"))) ||
            (py && (starts_word(q, "def") || starts_word(q, "class"))))
            continue;
        yc_lint_add(s, (uint32_t)m, (uint32_t)ib, (uint32_t)strlen(q), YC_PROB_HINT, YC_RULE_UNREACHABLE, kw, strlen(kw));
        l = m - 1;
    }
}

/* ---- a local never used ---- */
static const char *const UNUSED_LANGS[] = { "python", "javascript", "typescript", "go", "rust", "lua", NULL };

/* the name a line declares (at most one: a, b := ... and destructuring are left out), its column; 0 none */
static size_t declared(const src *x, const char *p, size_t *col) {
    const char *base = p;
    p += indent_of(p);
    const char *name = NULL;
    if (!strcmp(x->id, "rust")) { if (starts_word(p, "let")) { p += 3; while (*p == ' ') p++; if (starts_word(p, "mut")) { p += 3; while (*p == ' ') p++; } name = p; } }
    else if (!strcmp(x->id, "lua")) { if (starts_word(p, "local") && !strstr(p, "function")) { p += 5; while (*p == ' ') p++; name = p; } }
    else if (!strcmp(x->id, "go")) {
        if (starts_word(p, "var")) { p += 3; while (*p == ' ') p++; name = p; }
        else { const char *e = p; while (idc(*e)) e++; const char *f = e; while (*f == ' ') f++; if (e > p && f[0] == ':' && f[1] == '=') name = p; }
    } else if (!strcmp(x->id, "python")) {
        const char *e = p;
        while (idc(*e)) e++;
        const char *f = e;
        while (*f == ' ') f++;
        if (e > p && f[0] == '=' && f[1] != '=' && !starts_word(p, "self")) name = p;
    } else {
        for (int i = 0; i < 3 && !name; i++) {
            static const char *const W[] = { "let", "const", "var" };
            if (starts_word(p, W[i])) { p += strlen(W[i]); while (*p == ' ') p++; name = p; }
        }
    }
    if (!name || !idc(*name) || (*name >= '0' && *name <= '9') || *name == '_') return 0;
    size_t n = 0;
    while (idc(name[n])) n++;
    const char *after = name + n;
    while (*after == ' ') after++;
    if (*after == ',' || *after == '(' || *after == '{' || *after == '[' || (after[0] == ':' && after[1] == ':') || starts_word(after, "extends")) return 0;   /* several names, a pattern, a type parameter */
    static const char *const KEYWORDS[] = { "enum", "mut", "function", "async", "await", "new", "self", "None", NULL };
    for (int i = 0; KEYWORDS[i]; i++) if (strlen(KEYWORDS[i]) == n && !strncmp(name, KEYWORDS[i], n)) return 0;
    *col = (size_t)(name - base);
    return n;
}

/* a brace language's function from line l: the line of the } that closes its first { (code only); -1 none */
static int brace_end(const src *x, int l) {
    size_t i = x->start[l], end = x->n;
    size_t first_by = x->start[l + 1];   /* its { on its line, or the next line is only "{" */
    if (l + 1 < x->nlines) {
        size_t j = x->start[l + 1];
        while (j < x->n && (x->t[j] == ' ' || x->t[j] == '\t')) j++;
        if (j < x->n && x->t[j] == '{') first_by = j + 1;
    }
    int d = 0, paren = 0;
    bool open = false;
    for (; i < end; i++) {
        if (x->cls[i] != YC_LC_CODE) continue;
        char c = x->t[i];
        if (!open) {
            if (i >= first_by || c == ';') return -1;   /* no body (an arrow's expression, a declaration) */
            if (c == '(' || c == '[') paren++;
            else if (c == ')' || c == ']') paren--;
            else if (c == '{' && paren <= 0) { d = 1; open = true; }
            continue;
        }
        if (c == '{') d++;
        else if (c == '}' && --d == 0) break;
    }
    if (i >= end) return -1;
    int lo = l, hi = x->nlines - 1;   /* the line holding byte i */
    while (lo < hi) { int mid = (lo + hi + 1) / 2; if (x->start[mid] <= i) lo = mid; else hi = mid - 1; }
    return lo;
}

static int fold_cmp(const void *a, const void *b) { const yc_fold *x = a, *y = b; return x->start - y->start; }

static void unused_locals(const src *x, const yc_language *lang, yc_lint_sink *s) {
    if (!lang_is(x, UNUSED_LANGS)) return;
    bool py = !strcmp(x->id, "python");
    yc_symbol *sy = NULL;
    int ns = yc_symbols(x->t, x->n, lang, &sy);
    yc_fold *fr = NULL;
    int nf = yc_fold_ranges(x->t, x->n, lang, 4, &fr);
    if (nf > 0) yc_qsort(fr, (size_t)nf, sizeof *fr, fold_cmp);
    /* each function's lines: the fold that starts on its line (or the next two: a brace below) */
    int *fs = malloc(sizeof *fs * (size_t)(ns + 1)), *fe = malloc(sizeof *fe * (size_t)(ns + 1));
    if (!fs || !fe) abort();
    int nfun = 0;
    for (int i = 0; i < ns; i++) {
        if (sy[i].kind != YC_SYM_FUNCTION && sy[i].kind != YC_SYM_METHOD) continue;
        if (!py) {   /* braces: matched in the code (a fold ends early at a string's text in the first column) */
            int e = brace_end(x, sy[i].line);
            if (e > sy[i].line) { fs[nfun] = sy[i].line; fe[nfun] = e; nfun++; }
            continue;
        }
        /* the widest fold starting on its line (not its parameters' when they go over lines), or on the next when that
         * line is only its "{" */
        int best = -1, at = sy[i].line;
        if (at + 1 < x->nlines) {
            char nb[64];
            code_of(x, at + 1, true, nb, sizeof nb);
            if (!strcmp(nb + indent_of(nb), "{")) {
                bool any = false;
                for (int k = 0; k < nf; k++) any |= fr[k].start == at;
                if (!any) at++;
            }
        }
        for (int k = 0; k < nf && fr[k].start <= at; k++)
            if (fr[k].start == at && (best < 0 || fr[k].end > fr[best].end)) best = k;
        if (best >= 0) {
            fs[nfun] = sy[i].line;
            fe[nfun] = fr[best].end < x->nlines ? fr[best].end : x->nlines - 1;
            nfun++;
        }
    }
    char a[4096];
    size_t budget = COUNT_BUDGET;
    int decls = 0;
    for (int l = 0; l < x->nlines && decls < DECLS_MAX && budget; l++) {
        if (x->paren[l] || !code_of(x, l, true, a, sizeof a)) continue;   /* (inside a call's or a list's brackets: an argument) */
        size_t col = 0, nn = declared(x, a, &col);
        if (!nn) continue;
        int f = -1;   /* the innermost function around it */
        for (int k = 0; k < nfun; k++) if (fs[k] < l && fe[k] >= l && (f < 0 || fs[k] >= fs[f])) f = k;
        if (f < 0) continue;
        decls++;
        /* (Python: a function that reaches its names in other ways, or declares them global, is not judged) */
        size_t b0 = x->start[fs[f]], b1 = x->start[fe[f] + 1 < x->nlines ? fe[f] + 1 : x->nlines] - 1;
        if (b1 > x->n) b1 = x->n;
        const char *name = x->t + x->start[l] + col;
        int count = 0;
        bool reach = false;
        if (b1 - b0 > budget) { budget = 0; break; }
        budget -= b1 - b0;
        for (size_t i = b0; i + nn <= b1 && count < 2; i++) {
            if (x->cls[i] == YC_LC_COMMENT) continue;
            if (py && ((x->t[i] == 'l' && !strncmp(x->t + i, "locals()", 8)) || (x->t[i] == 'v' && !strncmp(x->t + i, "vars()", 6)))) reach = true;
            if (x->t[i] != name[0] || memcmp(x->t + i, name, nn) || (i > b0 && idc(x->t[i - 1])) || (i + nn < b1 && idc(x->t[i + nn]))) continue;
            if (py && i >= 7 && (!strncmp(x->t + i - 7, "global ", 7) || (i >= 9 && !strncmp(x->t + i - 9, "nonlocal ", 9)))) reach = true;
            count++;
        }
        if (count == 1 && !reach) yc_lint_add(s, (uint32_t)l, (uint32_t)col, (uint32_t)nn, YC_PROB_HINT, YC_RULE_UNUSED, name, nn);
    }
    free(fs);
    free(fe);
    free(fr);
    yc_symbols_free(sy, ns);
}

void yc_lint_code_rules(const char *text, size_t n, const yc_language *lang, unsigned flags, yc_lint_sink *s) {
    if (!lang || !lang->id || !n) return;
    bool hints = flags & YC_LINT_HINTS;
    if (!lang_is(&(src){ .id = lang->id }, DUP_LANGS) && !(hints && (lang_is(&(src){ .id = lang->id }, AFTER_LANGS) || lang_is(&(src){ .id = lang->id }, UNUSED_LANGS)))) return;
    src x = { .t = text, .n = n, .id = lang->id };
    int lines = 1;
    for (size_t i = 0; i < n; i++) lines += text[i] == '\n';
    if (lines > LINES_MAX) return;
    x.start = malloc(sizeof *x.start * (size_t)(lines + 1));
    if (!x.start) abort();
    x.start[0] = 0;
    for (size_t i = 0; i < n; i++) if (text[i] == '\n') x.start[++x.nlines] = (uint32_t)i + 1;
    x.nlines++;
    x.start[x.nlines] = (uint32_t)n + 1;
    unsigned char *cls = yc_lint_classes(text, n, lang);
    x.cls = cls;
    x.paren = malloc(sizeof *x.paren * (size_t)(x.nlines + 1));
    if (!x.paren) abort();
    int d = 0;
    for (int l = 0; l < x.nlines; l++) {
        x.paren[l] = (int16_t)(d > 30000 ? 30000 : d < 0 ? 0 : d);
        for (size_t i = x.start[l]; i + 1 < x.start[l + 1]; i++) {
            if (cls[i] != YC_LC_CODE) continue;
            char c = text[i];
            d += (c == '(' || c == '[') - (c == ')' || c == ']');
        }
        if (d < 0) d = 0;
    }
    dup_defs(&x, lang, s);
    if (hints) {
        after_return(&x, s);
        unused_locals(&x, lang, s);
    }
    free(x.paren);
    free(cls);
    free(x.start);
}
