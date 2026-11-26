/* Go to definition and find usages (definition.h).
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc),
 * crates/winc-editor/src/navigation/definition.rs (forms, Finder, checks,
 * in_enum) and usages.rs (token_kinds, Filter), Apache-2.0. Modified: C over
 * text/rx.c; each form is its own pattern and the leftmost match among them
 * wins (an earlier form on a tie), as Winc's one alternation does; columns in
 * bytes. */
#include "syntax/definition.h"
#include "text/rx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CHECK_NONE, CHECK_STATEMENT, CHECK_CDECL, CHECK_ENUM };

typedef struct { const char *pattern; yc_def_kind kind; int check; bool local_only; } form;

static const form FORMS[] = {
#include "syntax/definition_forms.inc"
};
#define NFORMS ((int)(sizeof FORMS / sizeof FORMS[0]))

/* the words before a name that make word name(...) { a statement, not a method */
static const char *const NOT_RETURN_TYPES[] = {
    "return", "new", "else", "throw", "await", "yield", "case", "go", "defer", "puts", "print", "echo", "not", "and", "or", "in", "of",
    "typeof", "delete", "raise", "do", "then", "when", "if", "while", "for", "switch", "catch", "using", "lock", "sizeof", "default",
    "export", "try", "co_await", "co_return", "co_yield", NULL };
/* words before a name that make the line a statement, any case: return x;, SQL's FROM users; */
static const char *const NOT_TYPES[] = {
    "return", "goto", "break", "continue", "throw", "delete", "new", "else", "case", "default", "import", "export", "package", "use", "using",
    "await", "yield", "typeof", "sizeof", "echo", "print", "puts", "from", "into", "table", "join", "as", "in", "of", "and", "or", "not", "do",
    "then", "set", "where", "on", "when", "update", "select", "by", NULL };

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
static bool word_byte(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80; }

bool yc_def_is_local(const yc_definition *d) { return d->kind == YC_DEF_PARAMETER || (d->indented && d->kind != YC_DEF_DECLARATION); }

/* ---- the patterns ---- */

static void buf_add(char **b, size_t *n, size_t *cap, const char *s, size_t k) {
    if (*n + k + 1 > *cap) { *cap = (*n + k + 1) * 2; *b = realloc(*b, *cap); }
    memcpy(*b + *n, s, k);
    *n += k;
    (*b)[*n] = 0;
}

/* name with every regex metacharacter escaped */
static char *escape(const char *name) {
    char *b = NULL;
    size_t n = 0, cap = 0;
    buf_add(&b, &n, &cap, "", 0);
    for (const char *p = name; *p; p++) {
        if (strchr("\\.+*?()|[]{}^$#&-~", *p)) buf_add(&b, &n, &cap, "\\", 1);
        buf_add(&b, &n, &cap, p, 1);
    }
    return b;
}

/* a form's pattern with its placeholders filled in */
static char *expand(const char *pattern, const char *escaped, const char *after) {
    static const char *const SIGIL = "[$@%&]?";
    static const char *const QUALIFIER = "(?:[\\w$]+(?:\\.|::|:))*";
    static const char *const CTYPE = "(?:[A-Za-z_]\\w*[\\s*&]+)+";
    static const char *const TYPE = "[A-Za-z_][\\w.:]*(?:<[^;(){}=]*>)?(?:\\[\\])*[?*&]*";
    static const char *const DIMS = "(?:\\s*\\[[^\\]]*\\])*";
    char *b = NULL;
    size_t n = 0, cap = 0;
    buf_add(&b, &n, &cap, "", 0);
    for (const char *p = pattern; *p;) {
        if (p[0] == '@' && p[1] && p[2] == '@') {
            const char *r = NULL;
            switch (p[1]) {
            case 'N': r = escaped; break;
            case 'Q': r = QUALIFIER; break;
            case 'S': r = SIGIL; break;
            case 'A': r = after; break;
            case 'C': r = CTYPE; break;
            case 'T': r = TYPE; break;
            case 'D': r = DIMS; break;
            }
            if (r) { buf_add(&b, &n, &cap, r, strlen(r)); p += 3; continue; }
        }
        buf_add(&b, &n, &cap, p, 1);
        p++;
    }
    return b;
}

struct yc_def_finder {
    char *name;
    bool ignore_case;
    yc_rx *rx[NFORMS];         /* NULL: not used (a local only form) or did not compile */
};

yc_def_finder *yc_def_finder_new(const char *name, bool local, bool ignore_case) {
    if (!name || !*name) return NULL;
    for (const char *p = name; *p; p++) if (is_space(*p)) return NULL;
    yc_def_finder *f = calloc(1, sizeof *f);
    f->name = malloc(strlen(name) + 1);
    strcpy(f->name, name);
    f->ignore_case = ignore_case;
    /* after the name no name byte; after a name ending in punctuation (valid?) no word byte */
    unsigned char last = (unsigned char)name[strlen(name) - 1];
    const char *after = word_byte(last) ? "(?:[^\\w$'?!-]|$)" : "(?:[^\\w]|$)";
    char *escaped = escape(name);
    for (int i = 0; i < NFORMS; i++) {
        if (FORMS[i].local_only && !local) continue;
        char *p = expand(FORMS[i].pattern, escaped, after);
        if (ignore_case) {
            char *q = malloc(strlen(p) + 5);
            strcpy(q, "(?i)");
            strcat(q, p);
            free(p);
            p = q;
        }
        f->rx[i] = yc_rx_new(p);
        free(p);
    }
    free(escaped);
    return f;
}

void yc_def_finder_free(yc_def_finder *f) {
    if (!f) return;
    for (int i = 0; i < NFORMS; i++) yc_rx_free(f->rx[i]);
    free(f->name);
    free(f);
}

char *yc_def_query(const char *name, bool ignore_case) {
    if (!name || !*name) return NULL;
    unsigned char last = (unsigned char)name[strlen(name) - 1];
    const char *after = word_byte(last) ? "(?:[^\\w$'?!-]|$)" : "(?:[^\\w]|$)";
    char *escaped = escape(name), *b = NULL;
    size_t n = 0, cap = 0;
    buf_add(&b, &n, &cap, ignore_case ? "(?i)" : "", ignore_case ? 4 : 0);
    bool first = true;
    for (int i = 0; i < NFORMS; i++) {
        if (FORMS[i].local_only) continue;
        char *p = expand(FORMS[i].pattern, escaped, after);
        /* the groups need not be named: the hits are checked again line by line */
        for (char *g; (g = strstr(p, "(?P<NAME>"));) memmove(g + 1, g + 9, strlen(g + 9) + 1), g[0] = '(';
        if (!first) buf_add(&b, &n, &cap, "|", 1);
        buf_add(&b, &n, &cap, p, strlen(p));
        first = false;
        free(p);
    }
    free(escaped);
    return b;
}

/* ---- the checks ---- */

static bool in_list_ci(const char *w, size_t n, const char *const *list, bool ci) {
    for (int i = 0; list[i]; i++) {
        if (strlen(list[i]) != n) continue;
        bool same = true;
        for (size_t k = 0; k < n && same; k++) {
            char a = w[k], b = list[i][k];
            if (ci) { if (a >= 'A' && a <= 'Z') a = (char)(a + 32); }
            same = a == b;
        }
        if (same) return true;
    }
    return false;
}

/* the last word of before, its blanks, * and & left off */
static void last_word(const char *before, size_t n, size_t *at, size_t *len, size_t *words_end) {
    size_t e = n;
    while (e && (is_space(before[e - 1]) || before[e - 1] == '*' || before[e - 1] == '&')) e--;
    size_t s = e;
    while (s && word_byte((unsigned char)before[s - 1])) s--;
    *at = s;
    *len = e - s;
    *words_end = e;
}

/* the word before the name is a statement's keyword: word name(...) { is no method */
static bool returns_nothing(const char *before, size_t n) {
    size_t at, len, e;
    last_word(before, n, &at, &len, &e);
    return in_list_ci(before + at, len, NOT_RETURN_TYPES, false);
}

/* before the name: a statement's keyword, or a single word then " * " or " & " (a product, a bitwise and) */
static bool not_a_type(const char *before, size_t n) {
    size_t at, len, e;
    last_word(before, n, &at, &len, &e);
    if (in_list_ci(before + at, len, NOT_TYPES, true)) return true;
    const char *op = before + e;
    size_t opn = n - e;
    size_t s = 0;
    while (s < e && !word_byte((unsigned char)before[s])) s++;
    int words = 0;
    for (size_t i = s; i < e;) {
        while (i < e && is_space(before[i])) i++;
        if (i >= e) break;
        words++;
        while (i < e && !is_space(before[i])) i++;
    }
    if (words != 1) return false;
    for (int k = 0; k < 2; k++) {
        const char *o = k ? " & " : " * ";
        if (opn >= 3 && !memcmp(op, o, 3)) {
            bool only = true;   /* the operator, and blanks */
            for (size_t i = 0; i < opn && only; i++) only = is_space(op[i]) || op[i] == o[1];
            int marks = 0;
            for (size_t i = 0; i < opn; i++) marks += op[i] == o[1];
            if (only && marks == 1) return true;
        }
    }
    return false;
}

/* the leftmost definition in the line among the forms, an earlier form on a tie; its check in *check */
static bool matched(const yc_def_finder *f, const char *line, size_t n, yc_definition *d, int *check) {
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) n--;
    long best = -1, best_end = 0;
    int which = -1;
    yc_rx_match m;
    for (int i = 0; i < NFORMS; i++) {
        if (!f->rx[i] || !yc_rx_find(f->rx[i], line, n, 0, &m)) continue;
        if (which < 0 || m.start[0] < best) {
            int g = yc_rx_group(f->rx[i], "NAME");
            if (g < 0 || m.start[g] < 0) continue;
            best = m.start[0];
            best_end = m.start[g];
            which = i;
        }
    }
    if (which < 0) return false;
    size_t col = (size_t)best_end;
    int c = FORMS[which].check;
    if ((c == CHECK_STATEMENT && returns_nothing(line, col)) || (c == CHECK_CDECL && not_a_type(line, col))) return false;
    d->col = (int)col;
    d->kind = FORMS[which].kind;
    d->indented = n && is_space(line[0]);
    d->line = 0;
    *check = c;
    return true;
}

bool yc_def_in_line(const yc_def_finder *f, const char *line, size_t n, yc_definition *d) {
    int check;
    return f && matched(f, line, n, d, &check);
}

/* ---- a document's lines ---- */

typedef struct { const char *text; size_t n; size_t *at; int count; } lines_t;

static void index_lines(lines_t *L, const char *text, size_t n) {
    L->text = text;
    L->n = n;
    int cap = 64;
    L->at = malloc(sizeof *L->at * (size_t)cap);
    L->count = 0;
    L->at[L->count++] = 0;
    for (size_t i = 0; i < n; i++)
        if (text[i] == '\n') {
            if (L->count + 1 >= cap) { cap *= 2; L->at = realloc(L->at, sizeof *L->at * (size_t)cap); }
            L->at[L->count++] = i + 1;
        }
    L->at[L->count] = n + 1;   /* one past the last line's end */
}

static const char *line_of(const lines_t *L, int i, size_t *len) {
    size_t a = L->at[i], b = i + 1 < L->count ? L->at[i + 1] - 1 : L->n;
    *len = b > a ? b - a : 0;
    return L->text + a;
}

#define ENUM_SCAN_LINES 4096

/* inside an enum block: before the first open { above (on its line, or the line before) is "enum".
 * Only // comments are skipped; braces in strings and block comments count too. */
static bool in_enum(const lines_t *L, int line) {
    int depth = 0, first = line > ENUM_SCAN_LINES ? line - ENUM_SCAN_LINES : 0;
    for (int index = line - 1; index >= first; index--) {
        size_t len;
        const char *s = line_of(L, index, &len);
        for (size_t k = 0; k + 1 < len; k++) if (s[k] == '/' && s[k + 1] == '/') { len = k; break; }
        for (size_t k = len; k-- > 0;) {
            if (s[k] == '}') depth++;
            else if (s[k] == '{' && depth > 0) depth--;
            else if (s[k] == '{') {
                const char *head = s;
                size_t hn = k;
                while (hn && is_space(head[hn - 1])) hn--;
                size_t hs = 0;
                while (hs < hn && is_space(head[hs])) hs++;
                if (hs >= hn && index > 0) head = line_of(L, index - 1, &hn), hs = 0;
                for (size_t i = hs; i + 4 <= hn; i++)
                    if (!memcmp(head + i, "enum", 4) && (i == 0 || !word_byte((unsigned char)head[i - 1])) && (i + 4 == hn || !word_byte((unsigned char)head[i + 4])))
                        return true;
                return false;
            }
        }
    }
    return false;
}

static bool definition_at(const yc_def_finder *f, const lines_t *L, int index, yc_definition *d) {
    size_t len;
    const char *s = line_of(L, index, &len);
    int check;
    if (!matched(f, s, len, d, &check)) return false;
    d->line = index;
    if (check == CHECK_ENUM) return in_enum(L, index);
    if (d->kind == YC_DEF_ASSIGNMENT && d->indented && in_enum(L, index)) d->kind = YC_DEF_DECLARATION;
    return true;
}

/* ---- tokens: what kind of token stands at a place (comments and strings are text, not code) ---- */

/* for each (line, col) sorted by line: the token kind there, -1 none */
static void token_kinds(const lines_t *L, const yc_language *lang, const int *lines, const int *cols, int count, int *kinds) {
    yc_line_state st = { 0 };
    int at = 0;
    uint32_t *cp = NULL, *off = NULL;
    size_t capcp = 0;
    yc_token tok[512];
    for (int line = 0; line < L->count && at < count; line++) {
        size_t len;
        const char *s = line_of(L, line, &len);
        while (len && s[len - 1] == '\r') len--;
        if (len + 1 > capcp) { capcp = len + 1; cp = realloc(cp, sizeof *cp * capcp); off = realloc(off, sizeof *off * (capcp + 1)); }
        size_t ncp = yc_syn_decode(s, len, cp, off, capcp);
        if (lines[at] != line) { st = yc_syn_scan(lang, cp, ncp, st); continue; }
        size_t nt = 0;
        yc_line_state next = yc_syn_line(lang, cp, ncp, st, tok, 512, &nt);
        for (; at < count && lines[at] == line; at++) {
            kinds[at] = -1;
            for (size_t t = 0; t < nt; t++) {
                size_t a = off[tok[t].start], b = off[tok[t].end < ncp ? tok[t].end : ncp];
                if ((size_t)cols[at] >= a && (size_t)cols[at] < b) { kinds[at] = (int)tok[t].kind; break; }
            }
        }
        st = next;
    }
    for (; at < count; at++) kinds[at] = -1;
    free(cp);
    free(off);
}

static bool is_text_kind(int k) { return k == YC_TOK_COMMENT || k == YC_TOK_STRING; }

static bool contains_name(const char *s, size_t n, const char *name, bool ci) {
    size_t k = strlen(name);
    for (size_t i = 0; i + k <= n; i++) {
        size_t j = 0;
        for (; j < k; j++) {
            char a = s[i + j], b = name[j];
            if (ci) { if (a >= 'A' && a <= 'Z') a = (char)(a + 32); if (b >= 'A' && b <= 'Z') b = (char)(b + 32); }
            if (a != b) break;
        }
        if (j == k) return true;
    }
    return false;
}

int yc_def_in_text(const yc_def_finder *f, const char *text, size_t n, const yc_language *lang, yc_definition **out) {
    *out = NULL;
    if (!f) return 0;
    lines_t L;
    index_lines(&L, text, n);
    int count = 0, cap = 0;
    yc_definition *found = NULL;
    for (int i = 0; i < L.count; i++) {
        size_t len;
        const char *s = line_of(&L, i, &len);
        if (!contains_name(s, len, f->name, f->ignore_case)) continue;   /* no name: no pattern to run */
        yc_definition d;
        if (!definition_at(f, &L, i, &d)) continue;
        if (count == cap) { cap = cap ? cap * 2 : 16; found = realloc(found, sizeof *found * (size_t)cap); }
        found[count++] = d;
    }
    if (count && lang) {   /* those in comments and strings are text */
        int *lines = malloc(sizeof(int) * (size_t)count), *cols = malloc(sizeof(int) * (size_t)count), *kinds = malloc(sizeof(int) * (size_t)count);
        for (int i = 0; i < count; i++) { lines[i] = found[i].line; cols[i] = found[i].col; }
        token_kinds(&L, lang, lines, cols, count, kinds);
        int w = 0;
        for (int i = 0; i < count; i++) if (!is_text_kind(kinds[i])) found[w++] = found[i];
        count = w;
        free(lines); free(cols); free(kinds);
    }
    free(L.at);
    *out = found;
    return count;
}

/* ---- usages ---- */

struct yc_usage_filter {
    char *name;
    const yc_language *origin;
    bool ignore_case;
    yc_def_finder *finder;   /* other definitions of the same name */
};

static bool in_chars(const uint32_t *list, uint32_t c) {
    for (const uint32_t *p = list; p && *p; p++) if (*p == c) return true;
    return false;
}

bool yc_usage_ignores_case(const char *name, const yc_language *l) {
    return l->ignore_case && !(name[0] && in_chars(l->name_sigils, (unsigned char)name[0]));
}

yc_usage_filter *yc_usage_filter_new(const char *name, const yc_language *origin) {
    if (!name || !origin || !yc_syn_is_name(origin, name, strlen(name))) return NULL;
    yc_usage_filter *u = calloc(1, sizeof *u);
    u->name = malloc(strlen(name) + 1);
    strcpy(u->name, name);
    u->origin = origin;
    u->ignore_case = yc_usage_ignores_case(name, origin);
    u->finder = yc_def_finder_new(name, false, u->ignore_case);
    if (!u->finder) { yc_usage_filter_free(u); return NULL; }
    return u;
}

void yc_usage_filter_free(yc_usage_filter *u) {
    if (!u) return;
    yc_def_finder_free(u->finder);
    free(u->name);
    free(u);
}

/* the name itself at byte col of s: the same bytes, no name byte or sigil just before, no name byte or suffix just after */
static bool is_name_at(const yc_usage_filter *u, const char *s, size_t n, size_t col) {
    size_t k = strlen(u->name), end = col + k;
    if (end > n) return false;
    for (size_t i = 0; i < k; i++) {
        char a = s[col + i], b = u->name[i];
        if (u->ignore_case) { if (a >= 'A' && a <= 'Z') a = (char)(a + 32); if (b >= 'A' && b <= 'Z') b = (char)(b + 32); }
        if (a != b) return false;
    }
    if (col > 0) {
        unsigned char c = (unsigned char)s[col - 1];
        if (yc_syn_is_name_char(u->origin, c) || in_chars(u->origin->name_sigils, c)) return false;
    }
    if (end < n) {
        unsigned char c = (unsigned char)s[end];
        if (yc_syn_is_name_char(u->origin, c) || in_chars(u->origin->name_suffixes, c)) return false;
    }
    return true;
}

int yc_usage_occurrences(const yc_usage_filter *u, const char *text, size_t n, int **lines, int **cols) {
    lines_t L;
    index_lines(&L, text, n);
    int count = 0, cap = 0;
    *lines = NULL;
    *cols = NULL;
    for (int i = 0; i < L.count; i++) {
        size_t len;
        const char *s = line_of(&L, i, &len);
        while (len && s[len - 1] == '\r') len--;
        for (size_t c = 0; c < len; c++)
            if (is_name_at(u, s, len, c)) {
                if (count == cap) { cap = cap ? cap * 2 : 32; *lines = realloc(*lines, sizeof(int) * (size_t)cap); *cols = realloc(*cols, sizeof(int) * (size_t)cap); }
                (*lines)[count] = i;
                (*cols)[count] = (int)c;
                count++;
            }
    }
    free(L.at);
    return count;
}

void yc_usages(const yc_usage_filter *u, const yc_language *lang, const char *text, size_t n, const int *lines, const int *cols, int count,
               bool *out) {
    if (!yc_syn_is_related(u->origin, lang)) { for (int i = 0; i < count; i++) out[i] = false; return; }
    /* stylesheets' class names live in HTML's attribute values: in these, names in strings are uses */
    bool strings_count = u->origin->stylesheet || u->origin->markup != YC_MARKUP_NONE;
    lines_t L;
    index_lines(&L, text, n);
    /* token kinds want the hits by line: an order to visit them in */
    int *order = malloc(sizeof(int) * (size_t)(count ? count : 1)), *sl = malloc(sizeof(int) * (size_t)(count ? count : 1));
    int *sc = malloc(sizeof(int) * (size_t)(count ? count : 1)), *kinds = malloc(sizeof(int) * (size_t)(count ? count : 1));
    for (int i = 0; i < count; i++) order[i] = i;
    for (int i = 1; i < count; i++) {   /* insertion sort by (line, col): hits come mostly in order */
        int v = order[i], j = i;
        while (j > 0 && (lines[order[j - 1]] > lines[v] || (lines[order[j - 1]] == lines[v] && cols[order[j - 1]] > cols[v]))) { order[j] = order[j - 1]; j--; }
        order[j] = v;
    }
    for (int i = 0; i < count; i++) { sl[i] = lines[order[i]]; sc[i] = cols[order[i]]; }
    token_kinds(&L, lang, sl, sc, count, kinds);
    for (int i = 0; i < count; i++) {
        int h = order[i];
        if (lines[h] < 0 || lines[h] >= L.count) { out[h] = false; continue; }
        size_t len;
        const char *s = line_of(&L, lines[h], &len);
        while (len && s[len - 1] == '\r') len--;
        bool in_text = kinds[i] == YC_TOK_COMMENT || (kinds[i] == YC_TOK_STRING && !strings_count);
        yc_definition d;
        bool elsewhere = definition_at(u->finder, &L, lines[h], &d) && d.col == cols[h];
        out[h] = is_name_at(u, s, len, (size_t)cols[h]) && !in_text && !elsewhere;
    }
    free(order); free(sl); free(sc); free(kinds);
    free(L.at);
}
