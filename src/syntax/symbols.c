/* The symbols of a file (symbols.h).
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc),
 * crates/winc-editor/src/navigation/symbols.rs, Apache-2.0. Modified: C over
 * text/rx.c (the patterns as written for Rust's regex crate); columns in
 * bytes; the patterns compile once, on the UI thread. */
#include "syntax/symbols.h"
#include "base/util.h"   /* yc_snprintf */
#include "text/rx.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *sym_dup(const char *s) {
    size_t n = strlen(s);
    char *d = malloc(n + 1);
    memcpy(d, s, n + 1);
    return d;
}

/* ---- the patterns ---- */

#define IDENT "[\\w$--\\d][\\w$]*"
/* annotations or decorators before a declaration on its line: @Name, @Name(args), several */
#define ANNOTATIONS "(?:@" IDENT "(?:\\." IDENT ")*(?:\\([^()]*\\))?\\s+)*"

enum {
    P_DECLARATION, P_GO_METHOD, P_RUST_IMPL, P_ARROW, P_METHOD, P_C_MEMBER_START, P_C_FUNCTION, P_C_DEFINE, P_C_BARE_FUNCTION,
    P_C_TYPE_LINE, P_C_GLOBAL, P_C_TYPEDEF, P_C_TYPEDEF_POINTER, P_C_CLOSE, P_C_ATTRIBUTE, P_TOP_VARIABLE, P_PY_ASSIGN,
    P_SHELL_FUNCTION, P_MAKE_TARGET, P_HEADING, P_SECTION, P_YAML_KEY, P_SQL_CREATE, P_COUNT
};

static const char *const PATTERNS[P_COUNT] = {
    /* a declaration: a keyword (fn, def, class, struct...) then the name, modifiers and annotations before it */
    [P_DECLARATION] = "^\\s*" ANNOTATIONS "(?:(?:pub(?:\\s*\\([^)]*\\))?|export|default|declare|abstract|final|sealed|open|data|inline|value|private|public|protected|internal|static|async|unsafe|extern(?:\\s+\"[^\"]*\")?|const|override|suspend|partial|enum|annotation|companion)\\s+)*(?P<kw>fn|def|func|function\\*?|fun|class|struct|enum|trait|interface|type|union|mod|module|namespace|protocol|extension|object|record|macro_rules!)\\s+(?:<[^>]*>\\s*)?(?:" IDENT "\\.)*(?P<name>" IDENT ")",
    /* Go's methods: func (s *Server) Name( */
    [P_GO_METHOD] = "^func\\s*\\(\\s*(?:" IDENT "\\s+)?\\*?\\s*(?P<recv>" IDENT ")(?:\\[[^\\]]*\\])?\\s*\\)\\s*(?P<name>" IDENT ")",
    /* Rust's impl Trait for Type, impl<T> Type<T>: what follows impl, up to where or { */
    [P_RUST_IMPL] = "^\\s*(?:unsafe\\s+)?impl\\b\\s*(?:<[^{]*?>)?\\s*(?P<name>[^{;<\\s][^{;]*?)\\s*(?:\\bwhere\\b.*|\\{.*)?$",
    /* JS and TS: a function or an arrow function assigned */
    [P_ARROW] = "^\\s*(?:export\\s+)?(?:const|let|var)\\s+(?P<name>" IDENT ")\\s*(?::[^=]+)?=\\s*(?:async\\s+)?(?:function\\b|\\([^()]*\\)\\s*(?::[^=]+)?=>|" IDENT "\\s*=>)",
    /* a method in a class (JS, TS, Java, C++...): indented name(a, b) {; no quotes in the arguments */
    [P_METHOD] = "^\\s+" ANNOTATIONS "(?:(?:public|private|protected|static|async|override|abstract|final|synchronized|virtual|internal|open|readonly|get|set)\\s+)*(?:[\\w<>\\[\\],.?*&:]+\\s+)?(?P<name>" IDENT ")\\s*(?:<[^>]*>)?\\s*\\([^;()\"'`]*\\)\\s*(?::\\s*[^{;=]+)?(?:throws\\s+[\\w., ]+)?(?:const\\s*)?\\{\\s*$",
    /* an indented C++ function's start: [[attributes]], a return type, the name (~ for a destructor), ( */
    [P_C_MEMBER_START] = "^\\s+(?:\\[\\[[^\\]]*\\]\\]\\s*)*(?P<head>[A-Za-z_][\\w:<>,*&\\s]*[\\s*&])?(?P<name>~?" IDENT ")\\s*\\(",
    /* a C or C++ function definition at the line's start: return type, name, (, no ; */
    [P_C_FUNCTION] = "^(?P<head>[A-Za-z_][\\w:<>,*&\\s]*[\\s*&])(?P<name>[A-Za-z_~][\\w:~]*)\\s*\\([^;]*$",
    [P_C_DEFINE] = "^\\s*#\\s*define\\s+(?P<name>" IDENT ")",
    /* a C function whose return type is on the line before */
    [P_C_BARE_FUNCTION] = "^(?P<name>[A-Za-z_]\\w*)\\s*\\([^;]*$",
    /* a line of a type only: static void, uint8_t * */
    [P_C_TYPE_LINE] = "^[A-Za-z_][\\w\\s*&]*$",
    /* C globals and extern declarations: type, name, dimensions, then ; , or = */
    [P_C_GLOBAL] = "^(?P<head>(?:[A-Za-z_]\\w*[\\s*&]+)+)(?P<name>[A-Za-z_]\\w*)\\s*(?:\\[[^\\]]*\\]\\s*)*[;,=]",
    [P_C_TYPEDEF] = "^typedef\\b[^;(]*[\\s*](?P<name>[A-Za-z_]\\w*)\\s*(?:\\[[^\\]]*\\]\\s*)*;",
    [P_C_TYPEDEF_POINTER] = "^typedef\\b[^;]*\\(\\s*\\*\\s*(?P<name>[A-Za-z_]\\w*)\\s*\\)\\s*\\(",
    /* the name after a } at the line's start: } app_state_t; */
    [P_C_CLOSE] = "^\\}\\s*(?P<name>[A-Za-z_]\\w*)\\s*(?:\\[[^\\]]*\\]\\s*)*[,;=]",
    [P_C_ATTRIBUTE] = "__attribute__\\s*\\(\\((?:[^()]|\\([^()]*\\))*\\)\\)",
    /* top level constants and variables: const X, static mut Y, let z, var w */
    [P_TOP_VARIABLE] = "^(?:export\\s+)?(?:pub(?:\\s*\\([^)]*\\))?\\s+)?(?:const|static|let|var|val)\\s+(?:mut\\s+)?(?P<name>" IDENT ")",
    /* Python assignments at the module's top; == is a comparison */
    [P_PY_ASSIGN] = "^(?P<name>" IDENT ")\\s*(?::[^=]*)?=(?:[^=]|$)",
    [P_SHELL_FUNCTION] = "^\\s*(?:function\\s+(?P<name>[\\w.:-]+)|(?P<bare>[\\w.:-]+)\\s*\\(\\))",
    /* a Makefile's targets; := is an assignment */
    [P_MAKE_TARGET] = "^(?P<name>[\\w./%$(){}-]+)\\s*::?(?:[^=]|$)",
    [P_HEADING] = "^(?P<hashes>#{1,6})\\s+(?P<name>.*?)\\s*#*\\s*$",
    [P_SECTION] = "^\\s*\\[\\[?\\s*(?P<name>[^\\]]+?)\\s*\\]\\]?",
    [P_YAML_KEY] = "^(?P<name>[\\w.-]+|\"[^\"]+\"|'[^']+')\\s*:(?:\\s|$)",
    [P_SQL_CREATE] = "(?i)^\\s*create\\s+(?:or\\s+replace\\s+)?(?:temp(?:orary)?\\s+)?(?P<kw>table|view|function|procedure|index|trigger|type|schema|sequence)\\s+(?:if\\s+not\\s+exists\\s+)?(?P<name>[\\w.\"`\\[\\]]+)",
};

static yc_rx *RX[P_COUNT];

static void compile_once(void) {
    static bool done;
    if (done) return;
    done = true;
    for (int i = 0; i < P_COUNT; i++) RX[i] = yc_rx_new(PATTERNS[i]);
}

/* ---- matching ---- */

typedef struct {
    yc_rx_match m;
    const char *s;
    int p;
} caps;

static bool cap(int p, const char *s, size_t n, caps *c) {
    if (!RX[p]) return false;
    c->s = s;
    c->p = p;
    return yc_rx_find(RX[p], s, n, 0, &c->m);
}

static bool group(const caps *c, const char *name, size_t *at, size_t *len) {
    int g = yc_rx_group(RX[c->p], name);
    if (g < 0 || c->m.start[g] < 0) return false;
    *at = (size_t)c->m.start[g];
    *len = (size_t)(c->m.end[g] - c->m.start[g]);
    return true;
}

static bool group_is(const caps *c, const char *name, const char *want) {
    size_t at, len;
    return group(c, name, &at, &len) && len == strlen(want) && !memcmp(c->s + at, want, len);
}

static bool in_list(const char *s, size_t n, const char *const *list) {
    for (int i = 0; list[i]; i++) if (strlen(list[i]) == n && !memcmp(list[i], s, n)) return true;
    return false;
}

/* C's statements: a line beginning with one is not a declaration */
static const char *const C_STATEMENTS[] = { "return", "else", "if", "while", "for", "switch", "case", "default", "typedef", "goto",
                                             "break", "continue", "do", "sizeof", NULL };
/* keywords that are no method's name: if (x) {, while (y) { are statements or calls */
static const char *const NOT_NAMES[] = { "if", "for", "while", "switch", "catch", "with", "return", "else", "do", "try", "new", "function",
                                          "synchronized", "foreach", "using", "lock", "fixed", "when", "sizeof", "typeof", NULL };

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

/* the leading blank's width in columns, a tab as 4 */
static int indent_width(const char *s, size_t n) {
    int w = 0;
    for (size_t i = 0; i < n && is_space(s[i]); i++) w += s[i] == '\t' ? 4 : 1;
    return w;
}

static bool starts(const char *s, size_t n, const char *prefix) { size_t k = strlen(prefix); return n >= k && !memcmp(s, prefix, k); }
static bool contains(const char *s, size_t n, const char *what) {
    size_t k = strlen(what);
    for (size_t i = 0; k <= n && i + k <= n; i++) if (!memcmp(s + i, what, k)) return true;
    return false;
}

/* the first run of letters, digits and _ at the start (C's split on anything else) */
static size_t first_word(const char *s, size_t n) {
    size_t i = 0;
    while (i < n && (((unsigned char)s[i] >= 0x80) || (s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_')) i++;
    return i;
}

/* the first whitespace separated token */
static void first_token(const char *s, size_t n, size_t *at, size_t *len) {
    size_t i = 0;
    while (i < n && is_space(s[i])) i++;
    size_t j = i;
    while (j < n && !is_space(s[j])) j++;
    *at = i;
    *len = j - i;
}

typedef struct {
    bool ok;
    char *name;
    yc_symbol_kind kind;
    int col, level;
    char *container;
} rec;

static rec found(const caps *c, yc_symbol_kind kind, int level) {
    rec r = { 0 };
    size_t at, len;
    if (!group(c, "name", &at, &len)) return r;
    r.ok = true;
    r.name = malloc(len + 1);
    memcpy(r.name, c->s + at, len);
    r.name[len] = 0;
    r.kind = kind;
    r.col = (int)at;
    r.level = level;
    return r;
}

static bool is_c_family(const yc_language *l) {
    return !strcmp(l->id, "c") || !strcmp(l->id, "cpp") || !strcmp(l->id, "objective-c") || !strcmp(l->id, "objective-cpp");
}

/* ---- skipping comments and long strings ---- */

typedef struct {
    const char *block_comment;   /* inside a block comment: what ends it */
    char long_bracket[40];       /* inside a long bracket: what ends it ("" none) */
    bool docstring, fence;
} skip_state;

/* a long bracket ([, some =, [) opened and left open on the line: what closes it into out; quotes aside,
 * after the line comment only a bracket right after it opens one, the rest is the comment */
static bool long_bracket_left_open(const char *s, size_t n, const char *comment, char *out, size_t cap) {
    size_t cl = strlen(comment);
    for (size_t at = 0; at < n;) {
        if (s[at] == '"' || s[at] == '\'') {
            char q = s[at++];
            while (at < n && s[at] != q) at += 1 + (s[at] == '\\');
            at++;
            continue;
        }
        bool commented = n - at >= cl && !memcmp(s + at, comment, cl);
        size_t open = at + (commented ? cl : 0);
        if (open < n && s[open] == '[') {
            size_t lv = 0;
            while (open + 1 + lv < n && s[open + 1 + lv] == '=') lv++;
            if (open + 1 + lv < n && s[open + 1 + lv] == '[') {
                char close[40];
                if (lv > 36) lv = 36;
                close[0] = ']';
                memset(close + 1, '=', lv);
                close[lv + 1] = ']';
                close[lv + 2] = 0;
                size_t body = open + lv + 2;
                if (contains(s + body, n - body, close)) {
                    size_t k = strlen(close), e = body;
                    while (e + k <= n && memcmp(s + e, close, k)) e++;
                    at = e + k;
                    continue;
                }
                yc_snprintf(out, cap, "%s", close);
                return true;
            }
        }
        if (commented) return false;
        at++;
    }
    return false;
}

static bool skip_line(skip_state *st, const char *s, size_t n, const yc_language *l) {
    size_t lead = 0;
    while (lead < n && is_space(s[lead])) lead++;
    const char *t = s + lead;
    size_t tn = n - lead;
    if (!strcmp(l->id, "markdown")) {
        if (starts(t, tn, "```") || starts(t, tn, "~~~")) { st->fence = !st->fence; return true; }
        return st->fence;
    }
    if (st->block_comment) {
        if (contains(s, n, st->block_comment)) st->block_comment = NULL;
        return true;
    }
    for (const yc_comment_pair *b = l->block_comments; b && b->open; b++)
        if (starts(t, tn, b->open)) {
            size_t k = strlen(b->open);
            st->block_comment = contains(t + k, tn - k, b->close) ? NULL : b->close;
            return true;
        }
    if (l->long_brackets) {
        if (st->long_bracket[0]) {
            if (contains(s, n, st->long_bracket)) st->long_bracket[0] = 0;
            return true;
        }
        if (!long_bracket_left_open(s, n, l->long_brackets, st->long_bracket, sizeof st->long_bracket)) st->long_bracket[0] = 0;
    }
    if (l->triple_quotes) {
        int quotes = 0;
        for (size_t i = 0; i + 3 <= n;) {
            if (!memcmp(s + i, "\"\"\"", 3) || !memcmp(s + i, "'''", 3)) { quotes++; i += 3; } else i++;
        }
        bool inside = st->docstring;
        if (quotes % 2 == 1) st->docstring = !st->docstring;
        if (inside || (quotes > 0 && tn && (t[0] == '"' || t[0] == '\''))) return true;
    }
    for (const char *const *c = l->line_comments; c && *c; c++)
        if (starts(t, tn, *c) && !starts(t, tn, "#define")) return true;
    return false;
}

/* ---- C ---- */

typedef struct {
    char *previous;      /* the last line of code */
    bool typedef_block;  /* inside a block a line starting typedef began and no line starting } ended */
} c_context;

static void c_advance(c_context *c, const char *s, size_t n) {
    bool blank = true;
    for (size_t i = 0; i < n && blank; i++) blank = is_space(s[i]);
    if (blank) return;
    if (starts(s, n, "typedef") && !memchr(s, ';', n)) c->typedef_block = true;
    else if (n && s[0] == '}') c->typedef_block = false;
    free(c->previous);
    c->previous = malloc(n + 1);
    memcpy(c->previous, s, n);
    c->previous[n] = 0;
}

/* symbols at a C line's start: typedefs, } name_t;, globals, functions with their type on the line
 * before or an __attribute__ */
static rec recognize_c(const char *s, size_t n, const c_context *c) {
    rec none = { 0 };
    if (!n || is_space(s[0])) return none;
    caps k;
    if (cap(P_C_TYPEDEF_POINTER, s, n, &k) || cap(P_C_TYPEDEF, s, n, &k)) return found(&k, YC_SYM_TYPE, 0);
    if (cap(P_C_CLOSE, s, n, &k)) return found(&k, c->typedef_block ? YC_SYM_TYPE : YC_SYM_VARIABLE, 0);
    size_t fw = first_word(s, n);
    if (in_list(s, fw, C_STATEMENTS)) return none;
    /* attributes as blanks of their length: columns stay */
    char *plain = malloc(n + 1);
    memcpy(plain, s, n);
    plain[n] = 0;
    bool changed = false;
    yc_rx_match m;
    for (size_t from = 0; RX[P_C_ATTRIBUTE] && from <= n && yc_rx_find(RX[P_C_ATTRIBUTE], plain, n, from, &m);) {
        memset(plain + m.start[0], ' ', (size_t)(m.end[0] - m.start[0]));
        changed = changed || m.end[0] > m.start[0];
        from = m.end[0] > m.start[0] ? (size_t)m.end[0] : (size_t)m.end[0] + 1;
    }
    if (changed) {
        size_t skipped = 0;
        while (skipped < n && is_space(plain[skipped])) skipped++;
        caps f;
        size_t at, len;
        if (cap(P_C_FUNCTION, plain + skipped, n - skipped, &f) && group(&f, "name", &at, &len) && !in_list(plain + skipped + at, len, NOT_NAMES)) {
            rec r = found(&f, YC_SYM_FUNCTION, 0);
            r.col += (int)skipped;
            free(plain);
            return r;
        }
    }
    free(plain);
    size_t at, len;
    if (cap(P_C_BARE_FUNCTION, s, n, &k) && group(&k, "name", &at, &len) && !in_list(s + at, len, NOT_NAMES) && c->previous) {
        size_t pn = strlen(c->previous), ta, tl;
        caps tline;
        first_token(c->previous, pn, &ta, &tl);
        if (cap(P_C_TYPE_LINE, c->previous, pn, &tline) && !is_space(c->previous[0]) && !in_list(c->previous + ta, tl, C_STATEMENTS))
            return found(&k, YC_SYM_FUNCTION, 0);
    }
    if (cap(P_C_GLOBAL, s, n, &k) && group(&k, "head", &at, &len)) {
        const char *head = s + at;
        size_t hl = len;
        while (hl && (is_space(head[hl - 1]) || head[hl - 1] == '*')) hl--;
        bool one_word = true;
        for (size_t i = 0; i < hl; i++) if (is_space(head[i])) one_word = false;
        bool multiply = one_word && len >= 3 && !memcmp(s + at + len - 3, " * ", 3);   /* a * b: a product */
        bool forward = (hl == 6 && !memcmp(head, "struct", 6)) || (hl == 4 && !memcmp(head, "enum", 4)) || (hl == 5 && !memcmp(head, "union", 5)) ||
                       (hl == 5 && !memcmp(head, "class", 5));
        if (!multiply && !forward) return found(&k, YC_SYM_VARIABLE, 0);
    }
    return none;
}

/* after a C++ function's (, line by line: the body's { or an initializer list's : gives 1, what
 * ends a declaration or cannot be in a signature gives 0, nothing yet -1 */
typedef struct { int depth; bool comment; } c_signature;

static int signature_scan(c_signature *g, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char next = i + 1 < n ? s[i + 1] : 0;
        if (g->comment) {
            if (s[i] == '*' && next == '/') { g->comment = false; i++; }
            continue;
        }
        switch (s[i]) {
        case '/':
            if (next == '/') return -1;
            if (next == '*') { g->comment = true; i++; continue; }
            if (g->depth == 0) return 0;
            break;
        case '"': case '\'': {
            char q = s[i++];
            while (i < n && s[i] != q) i += s[i] == '\\' ? 2 : 1;
            break;
        }
        case '(': g->depth++; break;
        case ')': if (g->depth == 0) return 0; g->depth--; break;
        default:
            if (g->depth > 0) break;
            if (s[i] == '{') return 1;
            if (s[i] == ':') { if (next == ':') { i++; break; } return 1; }
            if (s[i] == '-' && next == '>') { i++; break; }
            if (strchr(";=},?.+-|^!%", s[i])) return 0;
        }
    }
    return -1;
}

#define C_SIGNATURE_LINES 16
#define C_SIGNATURE_BYTES 4096

typedef struct { const char *text; size_t n; } doc;

/* the line after `line` from `at` on: its bounds */
static bool next_line(const doc *d, size_t *at, const char **s, size_t *n) {
    if (*at >= d->n) return false;
    const char *p = d->text + *at, *nl = memchr(p, '\n', d->n - *at);
    *s = p;
    *n = nl ? (size_t)(nl - p) : d->n - *at;
    *at += *n + (nl ? 1 : 0);
    return true;
}

/* an indented C++ function in a type or namespace: the signature may span lines; a declaration
 * without a body is not one. owner: the type's name; without a return type only its constructor
 * and destructor */
static rec recognize_c_member(const doc *d, size_t after, const char *s, size_t n, int indent, const char *owner) {
    rec none = { 0 };
    caps k;
    if (!cap(P_C_MEMBER_START, s, n, &k)) return none;
    size_t at, len, ta, tl, ha, hl;
    if (!group(&k, "name", &at, &len)) return none;
    first_token(s, n, &ta, &tl);
    if (in_list(s + at, len, NOT_NAMES) || in_list(s + ta, tl, NOT_NAMES) || in_list(s + ta, tl, C_STATEMENTS)) return none;
    if (!group(&k, "head", &ha, &hl)) {
        const char *nm = s + at;
        size_t nl = len;
        if (nl && nm[0] == '~') { nm++; nl--; }
        if (!owner || strlen(owner) != nl || memcmp(owner, nm, nl)) return none;
    }
    c_signature g = { 1, false };
    size_t bytes = n, end0 = (size_t)k.m.end[0];
    int body = signature_scan(&g, s + end0, n - end0);
    size_t pos = after;
    const char *ls;
    size_t ln;
    for (int i = 0; i < C_SIGNATURE_LINES && next_line(d, &pos, &ls, &ln); i++) {
        bytes += ln + 1;
        if (body >= 0 || bytes > C_SIGNATURE_BYTES) break;
        body = signature_scan(&g, ls, ln);
    }
    if (body != 1) return none;
    rec r = found(&k, YC_SYM_FUNCTION, indent);
    return r;
}

/* struct, enum or union followed by a name that is a use of the type, not its definition */
static bool c_type_use(const caps *k, const char *s, size_t n, const yc_language *l) {
    if (!is_c_family(l) || !(group_is(k, "kw", "struct") || group_is(k, "kw", "enum") || group_is(k, "kw", "union"))) return false;
    size_t at, len;
    if (!group(k, "name", &at, &len)) return false;
    size_t i = at + len;
    while (i < n && is_space(s[i])) i++;
    return !(i >= n || s[i] == '{' || s[i] == ':' || starts(s + i, n - i, "//"));
}

/* ---- one line ---- */

static rec recognize(const char *s, size_t n, const yc_language *l) {
    rec none = { 0 };
    int indent = indent_width(s, n);
    caps k;
    const char *id = l->id;
    if (!strcmp(id, "markdown")) {
        if (!cap(P_HEADING, s, n, &k)) return none;
        size_t at, len;
        group(&k, "hashes", &at, &len);
        rec r = found(&k, YC_SYM_HEADING, (int)len);
        if (r.ok && !r.name[0]) { free(r.name); return none; }
        return r;
    }
    if (!strcmp(id, "toml") || !strcmp(id, "ini") || !strcmp(id, "properties")) return cap(P_SECTION, s, n, &k) ? found(&k, YC_SYM_SECTION, indent) : none;
    if (!strcmp(id, "yaml")) return cap(P_YAML_KEY, s, n, &k) ? found(&k, YC_SYM_SECTION, indent) : none;
    if (!strcmp(id, "sql")) {
        if (!cap(P_SQL_CREATE, s, n, &k)) return none;
        size_t at, len;
        group(&k, "kw", &at, &len);
        char kw[16] = "";
        for (size_t i = 0; i < len && i < 15; i++) kw[i] = (char)(s[at + i] | 0x20);
        bool fn = !strcmp(kw, "function") || !strcmp(kw, "procedure") || !strcmp(kw, "trigger");
        return found(&k, fn ? YC_SYM_FUNCTION : YC_SYM_TYPE, indent);
    }
    if (!strcmp(id, "makefile")) {
        size_t at, len;
        if (cap(P_MAKE_TARGET, s, n, &k) && group(&k, "name", &at, &len) && s[at] != '.') return found(&k, YC_SYM_FUNCTION, indent);
        return none;
    }
    if (!strcmp(id, "shell") || !strcmp(id, "fish")) {
        if (!cap(P_SHELL_FUNCTION, s, n, &k)) return none;
        size_t at, len;
        if (!group(&k, "name", &at, &len) && !group(&k, "bare", &at, &len)) return none;
        rec r = { true, malloc(len + 1), YC_SYM_FUNCTION, (int)at, indent, NULL };
        memcpy(r.name, s + at, len);
        r.name[len] = 0;
        return r;
    }
    static const char *const NONE[] = { "text", "json", "html", "xml", "svg", "css", "scss", "sass", "less", "wxss", "dockerfile", "dotenv", "ignore", NULL };
    if (in_list(id, strlen(id), NONE)) return none;
    if (!strcmp(id, "go") && cap(P_GO_METHOD, s, n, &k)) {
        rec r = found(&k, YC_SYM_METHOD, indent);
        size_t at, len;
        if (r.ok && group(&k, "recv", &at, &len)) {
            r.container = malloc(len + 1);
            memcpy(r.container, s + at, len);
            r.container[len] = 0;
        }
        return r;
    }
    if (!strcmp(id, "rust") && cap(P_RUST_IMPL, s, n, &k)) {
        rec r = found(&k, YC_SYM_MODULE, indent);
        if (r.ok) { size_t e = strlen(r.name); while (e && is_space(r.name[e - 1])) r.name[--e] = 0; }
        return r;
    }
    if (cap(P_DECLARATION, s, n, &k) && !c_type_use(&k, s, n, l)) {
        yc_symbol_kind kind = YC_SYM_FUNCTION;
        static const char *const MODULES[] = { "mod", "module", "namespace", "extension", NULL };
        static const char *const TYPES[] = { "class", "struct", "enum", "trait", "interface", "type", "union", "protocol", "object", "record", NULL };
        size_t at, len;
        group(&k, "kw", &at, &len);
        if (in_list(s + at, len, MODULES)) kind = YC_SYM_MODULE;
        else if (in_list(s + at, len, TYPES)) kind = YC_SYM_TYPE;
        return found(&k, kind, indent);
    }
    if (cap(P_ARROW, s, n, &k)) return found(&k, YC_SYM_FUNCTION, indent);
    bool c_family = is_c_family(l);
    static const char *const BRACES[] = { "javascript", "typescript", "arkts", "vue", "wxml", "wxs", "java", "groovy", "scala", "kotlin", NULL };
    bool braces = c_family || in_list(id, strlen(id), BRACES);
    size_t at, len;
    if (braces && cap(P_METHOD, s, n, &k) && group(&k, "name", &at, &len) && !in_list(s + at, len, NOT_NAMES)) return found(&k, YC_SYM_FUNCTION, indent);
    if (c_family) {
        if (cap(P_C_FUNCTION, s, n, &k)) {
            size_t ha, hl, ta, tl;
            group(&k, "head", &ha, &hl);
            first_token(s + ha, hl, &ta, &tl);
            static const char *const STATEMENT[] = { "return", "else", "if", "while", "for", "switch", "case", "typedef", "goto", NULL };
            if (!in_list(s + ha + ta, tl, STATEMENT) && group(&k, "name", &at, &len) && !in_list(s + at, len, NOT_NAMES)) return found(&k, YC_SYM_FUNCTION, indent);
        }
        if (cap(P_C_DEFINE, s, n, &k)) return found(&k, YC_SYM_VARIABLE, indent);
        return none;   /* static int x: recognize_c's, not a variable named int */
    }
    if (cap(P_TOP_VARIABLE, s, n, &k)) return found(&k, YC_SYM_VARIABLE, indent);
    if (!strcmp(id, "python") && cap(P_PY_ASSIGN, s, n, &k)) return found(&k, YC_SYM_VARIABLE, indent);
    return none;
}

/* ---- the file ---- */

typedef struct { int level; char *name; yc_symbol_kind kind; } parent;

static bool contains_kind(yc_symbol_kind k) { return k == YC_SYM_FUNCTION || k == YC_SYM_METHOD || k == YC_SYM_TYPE || k == YC_SYM_MODULE || k == YC_SYM_HEADING; }

int yc_symbols(const char *text, size_t n, const yc_language *lang, yc_symbol **out) {
    compile_once();
    *out = NULL;
    if (!lang) return 0;
    int count = 0, cap_out = 0, np = 0, cap_p = 0;
    yc_symbol *found_syms = NULL;
    parent *parents = NULL;
    skip_state st;
    memset(&st, 0, sizeof st);
    c_context c = { NULL, false };
    bool c_family = is_c_family(lang);
    doc d = { text, n };
    size_t pos = 0;
    const char *s;
    size_t len;
    for (int line = 0; next_line(&d, &pos, &s, &len); line++) {
        while (len && s[len - 1] == '\r') len--;
        if (skip_line(&st, s, len, lang)) continue;
        rec r;
        if (c_family) {
            r = recognize_c(s, len, &c);
            c_advance(&c, s, len);
            if (!r.ok) r = recognize(s, len, lang);
            if (!r.ok) {
                int indent = indent_width(s, len);
                const parent *p = NULL;
                for (int i = np - 1; i >= 0; i--) if (parents[i].level < indent) { p = &parents[i]; break; }
                if (p && (p->kind == YC_SYM_TYPE || p->kind == YC_SYM_MODULE))
                    r = recognize_c_member(&d, pos, s, len, indent, p->kind == YC_SYM_TYPE ? p->name : NULL);
            }
        } else r = recognize(s, len, lang);
        if (!r.ok) continue;
        while (np && parents[np - 1].level >= r.level) free(parents[--np].name);
        const parent *p = np ? &parents[np - 1] : NULL;
        /* ArkTS: in a function, a call ending with { is a component with a closure, not a declaration */
        if (!strcmp(lang->id, "arkts") && r.kind == YC_SYM_FUNCTION && p && (p->kind == YC_SYM_FUNCTION || p->kind == YC_SYM_METHOD)) {
            caps k;
            if (!cap(P_DECLARATION, s, len, &k) && !cap(P_ARROW, s, len, &k)) { free(r.name); free(r.container); continue; }
        }
        if (r.kind == YC_SYM_FUNCTION && p && (p->kind == YC_SYM_TYPE || p->kind == YC_SYM_MODULE)) r.kind = YC_SYM_METHOD;
        if (!r.container && p) r.container = sym_dup(p->name);
        int depth = np;
        if (contains_kind(r.kind)) {
            if (np == cap_p) { cap_p = cap_p ? cap_p * 2 : 16; parents = realloc(parents, sizeof *parents * (size_t)cap_p); }
            parents[np++] = (parent){ r.level, sym_dup(r.name), r.kind };
        }
        if (count == cap_out) { cap_out = cap_out ? cap_out * 2 : 64; found_syms = realloc(found_syms, sizeof *found_syms * (size_t)cap_out); }
        found_syms[count++] = (yc_symbol){ r.name, r.kind, line, r.col, r.container, depth, r.kind == YC_SYM_HEADING ? r.level : 0 };
    }
    for (int i = 0; i < np; i++) free(parents[i].name);
    free(parents);
    free(c.previous);
    *out = found_syms;
    return count;
}

void yc_symbols_free(yc_symbol *s, int n) {
    for (int i = 0; i < n; i++) { free(s[i].name); free(s[i].container); }
    free(s);
}

const char *yc_symbol_kind_name(yc_symbol_kind k) {
    static const char *const names[] = { "Function", "Method", "Type", "Module", "Variable", "Heading", "Section" };
    return (unsigned)k < 7 ? names[k] : "";
}
