/* Cutting one line into tokens by a language's rules. See syntax.h.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-syntax/src/lexer.rs
 * and lexer/{strings,shell,markup,style,markdown,data,log}.rs, Apache-2.0.
 * Modified: C; the line is a code point array; a step that ends the line
 * returns `res` with done set and the next line's state (Rust's
 * Err(LineState)); "no match" is NONE (Rust's None). Unicode classes
 * (alphabetic, upper and lower case, white space) are exact for ASCII and
 * Latin, Greek and Cyrillic, and approximate elsewhere (CJK counts as
 * letters without case, punctuation and symbol blocks do not). */
#include "syntax/syntax.h"
#include <stdlib.h>
#include <string.h>

#define NONE ((size_t)-1)
#define MAX_TEMPLATE_DEPTH 8
#define MAX_UNCLOSED 16
#define HEREDOC_DASH 0x8000u
#define HEREDOC_QUOTED 0x4000u
#define HEREDOC_HASH 0x3FFFu

/* ---- Unicode classes ---- */

static bool u_space(uint32_t c) {
    return c == ' ' || (c >= 0x09 && c <= 0x0D) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

static bool u_alpha(uint32_t c) {
    if (c < 0x80) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    if (u_space(c)) return false;
    if (c < 0xC0) return c == 0xAA || c == 0xB5 || c == 0xBA;
    if (c == 0xD7 || c == 0xF7) return false;
    if (c >= 0x2000 && c <= 0x2BFF) return c == 0x2071 || c == 0x207F || (c >= 0x2090 && c <= 0x209C);
    if (c >= 0x3000 && c <= 0x303F) return c >= 0x3005 && c <= 0x3007;
    if ((c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF20) || (c >= 0xFF3B && c <= 0xFF40) || (c >= 0xFF5B && c <= 0xFF65)) return false;
    if ((c >= 0xE000 && c <= 0xF8FF) || (c >= 0x1F000 && c <= 0x1FFFF) || (c >= 0xFFF0 && c <= 0xFFFF)) return false;
    if (c >= 0x0300 && c <= 0x036F) return false;   /* combining marks */
    return true;
}

static bool u_digit(uint32_t c) { return c >= '0' && c <= '9'; }
static bool u_alnum(uint32_t c) { return u_alpha(c) || u_digit(c) || (c >= 0xFF10 && c <= 0xFF19) || (c >= 0x0660 && c <= 0x0669); }

static bool u_upper(uint32_t c) {
    if (c < 0x80) return c >= 'A' && c <= 'Z';
    if (c >= 0xC0 && c <= 0xDE) return c != 0xD7;
    if (c >= 0x100 && c <= 0x17F) return (c & 1) == 0;
    if (c >= 0x391 && c <= 0x3A9) return true;
    if (c >= 0x400 && c <= 0x42F) return true;
    return false;
}

static bool u_lower(uint32_t c) {
    if (c < 0x80) return c >= 'a' && c <= 'z';
    if (c >= 0xDF && c <= 0xFF) return c != 0xF7;
    if (c >= 0x100 && c <= 0x17F) return (c & 1) == 1;
    if (c >= 0x3B1 && c <= 0x3C9) return true;
    if (c >= 0x430 && c <= 0x45F) return true;
    return false;
}

static bool a_hex(uint32_t c) { return u_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static bool a_alpha(uint32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool a_alnum(uint32_t c) { return a_alpha(c) || u_digit(c); }
static bool a_punct(uint32_t c) { return (c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126); }
static uint32_t a_lower(uint32_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static bool is_name(uint32_t c) { return u_alnum(c) || c == '_'; }
static bool is_ident_start(uint32_t c) { return u_alpha(c) || c == '_' || c == '$'; }
static bool is_ident(uint32_t c) { return u_alnum(c) || c == '_' || c == '$'; }

static bool in_chars(const uint32_t *set, uint32_t c) {
    for (; set && *set; set++) if (*set == c) return true;
    return false;
}

static bool in_str(const char *set, uint32_t c) { return c < 0x80 && c && strchr(set, (int)c); }

/* ---- UTF-8 ---- */

static uint32_t utf8_next(const unsigned char **p, const unsigned char *end) {
    const unsigned char *s = *p;
    uint32_t c = *s++;
    int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
    if (extra < 0) { *p = s; return 0xFFFD; }
    if (extra) c &= 0x3Fu >> extra;
    for (int k = 0; k < extra; k++) {
        if (s >= end || (*s & 0xC0) != 0x80) { *p = s; return 0xFFFD; }
        c = c << 6 | (*s++ & 0x3F);
    }
    *p = s;
    return c;
}

size_t yc_syn_decode(const char *str, size_t len, uint32_t *out, uint32_t *offsets, size_t cap) {
    const unsigned char *s = (const unsigned char *)str, *end = s + len, *start = s;
    size_t n = 0;
    while (s < end && n < cap) {
        if (offsets) offsets[n] = (uint32_t)(s - start);
        out[n++] = utf8_next(&s, end);
    }
    if (offsets) offsets[n] = (uint32_t)(s - start);
    return n;
}

/* ---- the lexer ---- */

typedef struct { yc_token *buf; size_t cap, count; } tokbuf;

typedef struct {
    const yc_language *L;
    const uint32_t *c;
    size_t n;
    tokbuf *tok;           /* NULL: only the line's end state is wanted */
    size_t base;           /* chars[0]'s offset in the whole line (embedded code) */
    uint8_t depth, unclosed;
    bool closes_known;
    bool has_heredoc;
    yc_line_state heredoc;
    bool selector, expect_property, in_value, table_row;
} lexer;

typedef struct { bool done; size_t at; yc_line_state st; } res;
static res go(size_t at) { res r = { false, at, { 0, 0, 0 } }; return r; }
static res stop(yc_line_state st) { res r = { true, 0, st }; return r; }

static yc_line_state ls(uint8_t tag, uint8_t a, uint16_t b) { yc_line_state s = { tag, a, b }; return s; }
static const yc_line_state NORMAL = { YC_LS_NORMAL, 0, 0 };
bool yc_syn_state_eq(yc_line_state a, yc_line_state b) { return a.tag == b.tag && a.a == b.a && a.b == b.b; }
static bool is_normal(yc_line_state s) { return s.tag == YC_LS_NORMAL; }

static void lexer_init(lexer *x, const yc_language *L, const uint32_t *c, size_t n, tokbuf *tok, size_t base) {
    memset(x, 0, sizeof *x);
    x->L = L; x->c = c; x->n = n; x->tok = tok; x->base = base;
}

static void push(lexer *x, size_t start, size_t end, int kind) {
    if (end <= start || !x->tok) return;
    tokbuf *t = x->tok;
    /* tokens come in order; a full buffer keeps the first ones */
    if (t->count < t->cap) t->buf[t->count] = (yc_token){ (uint32_t)(x->base + start), (uint32_t)(x->base + end), (uint8_t)kind };
    t->count++;
}

static size_t token_count(const lexer *x) { return x->tok ? x->tok->count : 0; }

static void retag(lexer *x, size_t from, int kind) {
    if (!x->tok) return;
    for (size_t k = from; k < x->tok->count && k < x->tok->cap; k++) x->tok->buf[k].kind = (uint8_t)kind;
}

static uint32_t at(const lexer *x, size_t i) { return i < x->n ? x->c[i] : 0; }   /* 0: past the end */
static bool has(const lexer *x, size_t i) { return i < x->n; }

/* chars[i..] starts with the UTF-8 pattern */
static bool starts_with(const uint32_t *c, size_t n, size_t i, const char *pattern) {
    const unsigned char *p = (const unsigned char *)pattern, *end = p + strlen(pattern);
    while (p < end) {
        uint32_t want = utf8_next(&p, end);
        if (i >= n || c[i] != want) return false;
        i++;
    }
    return true;
}

static bool starts_with_nocase(const uint32_t *c, size_t n, size_t i, const char *pattern) {
    for (const char *p = pattern; *p; p++, i++)
        if (i >= n || a_lower(c[i]) != a_lower((uint32_t)(unsigned char)*p)) return false;
    return true;
}

static size_t utf8_count(const char *s) {
    size_t k = 0;
    for (; *s; s++) k += ((unsigned char)*s & 0xC0) != 0x80;
    return k;
}

typedef bool (*accept_fn)(uint32_t c);
static size_t scan(const uint32_t *c, size_t n, size_t from, accept_fn ok) {
    size_t j = from;
    while (j < n && ok(c[j])) j++;
    return j < from ? from : j;
}

/* small predicates for scan */
static bool p_space(uint32_t c) { return u_space(c); }
static bool p_name(uint32_t c) { return is_name(c); }
static bool p_ident(uint32_t c) { return is_ident(c); }
static bool p_digit(uint32_t c) { return u_digit(c); }
static bool p_hex(uint32_t c) { return a_hex(c); }
static bool p_alpha(uint32_t c) { return u_alpha(c); }
static bool p_aalpha(uint32_t c) { return a_alpha(c); }
static bool p_alnum(uint32_t c) { return u_alnum(c); }
static bool p_hash(uint32_t c) { return c == '#'; }
static bool p_eq(uint32_t c) { return c == '='; }
static bool p_tab(uint32_t c) { return c == '\t'; }
static bool p_blank(uint32_t c) { return c == ' ' || c == '\t'; }
static bool p_spacechar(uint32_t c) { return c == ' '; }
static bool p_octal(uint32_t c) { return c >= '0' && c <= '7'; }
static bool p_digits_alnum_us(uint32_t c) { return a_alnum(c) || c == '_'; }
static bool p_attr_path(uint32_t c) { return is_name(c) || c == ':' || c == '\\'; }
static bool p_decorator(uint32_t c) { return is_ident(c) || c == '.'; }
static bool p_symbol_name(uint32_t c) { return is_name(c) || c == '-'; }
static bool p_symbol_op(uint32_t c) { return in_str("+-*/%<>=!~`[]^&|", c); }
static bool p_css(uint32_t c) { return is_name(c) || c == '-'; }
static bool p_tag_name(uint32_t c) { return is_name(c) || c == '-' || c == ':' || c == '.'; }

/* An ASCII word of at most 24 characters, lowercased when asked; false otherwise. */
static bool ascii_word(const uint32_t *c, size_t len, char *buf, bool lowercase) {
    if (len > 24) return false;
    for (size_t k = 0; k < len; k++) {
        if (c[k] >= 0x80) return false;
        buf[k] = (char)(lowercase ? a_lower(c[k]) : c[k]);
    }
    buf[len] = 0;
    return true;
}

static bool in_list(const char *const *list, const char *w) {
    for (; list && *list; list++) if (!strcmp(*list, w)) return true;
    return false;
}

static uint16_t delimiter_hash(const uint32_t *w, size_t len) {
    uint32_t h = 0x811c9dc5u;
    for (size_t k = 0; k < len; k++) { h ^= w[k]; h *= 0x01000193u; }
    return (uint16_t)(h ^ (h >> 16));
}

static size_t escape_len(const uint32_t *c, size_t n, size_t j) {
#define HEX(from, max) ((scan(c, n, (from), p_hex) < (from) + (max) ? scan(c, n, (from), p_hex) : (from) + (max)) - j)
    if (j + 1 >= n) return 1;
    uint32_t d = c[j + 1];
    if (d == 'x') return HEX(j + 2, 2);
    if (d == 'u' && j + 2 < n && c[j + 2] == '{') {
        for (size_t k = j + 2; k < n; k++) if (c[k] == '}') return k - (j + 2) + 3;
        return 2;
    }
    if (d == 'u') return HEX(j + 2, 4);
    if (d == 'U') return HEX(j + 2, 8);
    if (p_octal(d)) { size_t e = scan(c, n, j + 1, p_octal); return (e < j + 4 ? e : j + 4) - j; }
    return 2;
#undef HEX
}

/* ---- states of embedded code in one byte ---- */

static uint8_t compact(yc_line_state s) {
    switch (s.tag) {
    case YC_LS_BACKTICK: return 1;
    case YC_LS_STYLE_VALUE: return 2;
    case YC_LS_TRIPLE_DOUBLE: return 3;
    case YC_LS_TRIPLE_SINGLE: return 4;
    case YC_LS_DOUBLE_QUOTE: return 5;
    case YC_LS_SINGLE_QUOTE: return 6;
    case YC_LS_RAW0: return 7;
    case YC_LS_RAW1: return 8;
    case YC_LS_RAW2: return 9;
    case YC_LS_BLOCK_STRING: return s.a < 0x10 ? (uint8_t)(0x10 | s.a) : 0;
    case YC_LS_TAG: return s.a < 0x10 ? (uint8_t)(0x20 | s.a) : 0;
    case YC_LS_BLOCK_COMMENT: return s.a < 8 && s.b < 8 ? (uint8_t)(0x40 | s.a << 3 | s.b) : 0;
    case YC_LS_LONG_STRING: return s.a < 0x40 ? (uint8_t)(0x80 | s.a) : 0;
    case YC_LS_LONG_COMMENT: return s.a < 0x40 ? (uint8_t)(0xC0 | s.a) : 0;
    default: return 0;
    }
}

static yc_line_state expand(uint8_t v) {
    switch (v) {
    case 1: return ls(YC_LS_BACKTICK, 0, 0);
    case 2: return ls(YC_LS_STYLE_VALUE, 0, 0);
    case 3: return ls(YC_LS_TRIPLE_DOUBLE, 0, 0);
    case 4: return ls(YC_LS_TRIPLE_SINGLE, 0, 0);
    case 5: return ls(YC_LS_DOUBLE_QUOTE, 0, 0);
    case 6: return ls(YC_LS_SINGLE_QUOTE, 0, 0);
    case 7: return ls(YC_LS_RAW0, 0, 0);
    case 8: return ls(YC_LS_RAW1, 0, 0);
    case 9: return ls(YC_LS_RAW2, 0, 0);
    default: break;
    }
    if (v >= 0x10 && v <= 0x1F) return ls(YC_LS_BLOCK_STRING, v & 0x0F, 0);
    if (v >= 0x20 && v <= 0x2F) return ls(YC_LS_TAG, v & 0x0F, 0);
    if (v >= 0x40 && v <= 0x7F) { uint16_t d = v & 7; return ls(YC_LS_BLOCK_COMMENT, (v >> 3) & 7, d ? d : 1); }
    if (v >= 0x80 && v <= 0xBF) return ls(YC_LS_LONG_STRING, v & 0x3F, 0);
    if (v >= 0xC0) return ls(YC_LS_LONG_COMMENT, v & 0x3F, 0);
    return NORMAL;
}

const yc_language *yc_syn_state_language(yc_line_state s) {
    if (s.tag == YC_LS_EMBEDDED) return s.a ? yc_syn_embedded(true) : yc_syn_find("css");
    if (s.tag == YC_LS_FENCE) return yc_syn_language_at(s.b >> 8);
    return NULL;
}

/* ---- spans: how a string ends ---- */

typedef struct {
    const char *close;
    bool escapes, escape_tokens, doubled;
    int kind;
    yc_line_state carry;
    const char *interp_open;   /* NULL: no interpolation */
    uint32_t interp_close;
    bool variables;
} span;

typedef struct { bool raw, interpolated; } prefix;

static prefix plain_prefix(const yc_language *L) {
    prefix p = { false, L->interpolation && (!L->interpolation->prefixes || !L->interpolation->prefixes[0]) };
    return p;
}

static span quoted_span(const yc_language *L, const char *close, bool single, prefix pre, yc_line_state carry) {
    span s;
    memset(&s, 0, sizeof s);
    s.escapes = !single || L->single_quote_escapes;
    const yc_interpolation *it = L->interpolation && pre.interpolated && (!single || L->interpolation->single_quotes) ? L->interpolation : NULL;
    bool vars;
    switch (L->variables) {
    case YC_VARS_NONE: case YC_VARS_RUBY: vars = false; break;
    case YC_VARS_IN_STRINGS: vars = it != NULL; break;
    default: vars = !single && !pre.raw; break;
    }
    s.close = close;
    s.escape_tokens = s.escapes && !pre.raw;
    s.doubled = L->doubled_quotes;
    s.kind = YC_TOK_STRING;
    s.carry = carry;
    if (it) { s.interp_open = it->open; s.interp_close = it->close; }
    s.variables = vars;
    return s;
}

static span literal_span(const char *close, int kind, yc_line_state carry) {
    span s;
    memset(&s, 0, sizeof s);
    s.close = close;
    s.kind = kind;
    s.carry = carry;
    return s;
}

static span backtick_span(const yc_language *L) {
    if (L->quoted_identifiers) return literal_span("`", YC_TOK_PROPERTY, NORMAL);
    span s;
    memset(&s, 0, sizeof s);
    s.close = "`";
    s.escapes = s.escape_tokens = L->backtick_escapes;
    s.kind = YC_TOK_STRING;
    s.carry = ls(YC_LS_BACKTICK, 0, 0);
    if (L->template_interpolation) { s.interp_open = "${"; s.interp_close = '}'; }
    s.variables = !(L->variables == YC_VARS_NONE || L->variables == YC_VARS_IN_STRINGS || L->variables == YC_VARS_RUBY);
    return s;
}

static size_t block_count(const yc_language *L) {
    size_t k = 0;
    while (L->block_strings && L->block_strings[k].open) k++;
    return k;
}

static bool block_string_span(const yc_language *L, uint8_t index, span *out) {
    if (index >= block_count(L)) return false;
    const yc_block_string *b = &L->block_strings[index];
    span s;
    memset(&s, 0, sizeof s);
    s.close = b->close;
    s.doubled = L->doubled_quotes;
    s.kind = YC_TOK_STRING;
    s.carry = ls(YC_LS_BLOCK_STRING, index, 0);
    if (L->interpolation && b->interpolate) { s.interp_open = L->interpolation->open; s.interp_close = L->interpolation->close; }
    s.variables = b->interpolate && L->variables != YC_VARS_NONE;
    *out = s;
    return true;
}

static const char *const RAW_CLOSE[3] = { "\"", "\"#", "\"##" };

static bool state_span(yc_line_state st, const yc_language *L, span *out) {
    prefix plain = plain_prefix(L);
    switch (st.tag) {
    case YC_LS_TRIPLE_DOUBLE: *out = quoted_span(L, "\"\"\"", false, plain, st); return true;
    case YC_LS_TRIPLE_SINGLE: *out = quoted_span(L, "'''", true, plain, st); return true;
    case YC_LS_DOUBLE_QUOTE: *out = quoted_span(L, "\"", false, plain, st); return true;
    case YC_LS_SINGLE_QUOTE: *out = quoted_span(L, "'", true, plain, st); return true;
    case YC_LS_BACKTICK: *out = backtick_span(L); return true;
    case YC_LS_RAW0: case YC_LS_RAW1: case YC_LS_RAW2: *out = literal_span(RAW_CLOSE[st.tag - YC_LS_RAW0], YC_TOK_STRING, st); return true;
    case YC_LS_BLOCK_STRING: return block_string_span(L, st.a, out);
    default: return false;
    }
}

/* ---- forward declarations ---- */

static yc_line_state run(lexer *x, yc_line_state state);
static size_t token(lexer *x, size_t i);
static size_t close_span(lexer *x, size_t start, size_t from, const span *s);
static bool opening(lexer *x, size_t i, size_t *len, span *out);
static yc_line_state markup_line(lexer *x, yc_line_state state);
static bool fence(lexer *x, yc_line_state state, yc_line_state *next);
static res markdown_block(lexer *x);
static size_t markdown_inline(lexer *x, size_t i);
static size_t section_header(lexer *x);
static void style_line_start(lexer *x, yc_line_state state);
static size_t style_token(lexer *x, size_t i);
static size_t key(lexer *x);
static bool block_scalar_start(const lexer *x, uint8_t *key_col);
static res block_scalar_line(lexer *x, uint8_t key_col);
static yc_line_state heredoc_line(lexer *x, uint16_t tag);
static bool heredoc_opening(const lexer *x, size_t i, size_t *end, uint16_t *tag);
static bool variable(const lexer *x, size_t i, bool in_string, size_t *end, int *kind);
static yc_line_state log_line(lexer *x);
static int classify(const lexer *x, size_t start, size_t end);

/* ---- the line ---- */

static yc_line_state line_end(lexer *x, yc_line_state carry) {
    if (is_normal(carry)) {
        if (x->has_heredoc) return x->heredoc;
        if (x->in_value) return ls(YC_LS_STYLE_VALUE, 0, 0);
        if (x->L->block_scalars) {
            uint8_t k;
            return block_scalar_start(x, &k) ? ls(YC_LS_BLOCK_SCALAR, k, 0) : NORMAL;
        }
    }
    return carry;
}

static const char *const CODE_DIRECTIVES[] = { "define", "undef", "if", "ifdef", "ifndef", "elif", "elifdef", "elifndef", "elseif",
                                               "else", "endif", "include", "include_next", "import", NULL };

static size_t blank_from(const lexer *x, size_t from) { return scan(x->c, x->n, from, p_space); }
static bool p_word_dir(uint32_t c) { return u_alnum(c) || c == '_'; }

static size_t directive(lexer *x, size_t first) {
    size_t start = blank_from(x, first + 1), end = scan(x->c, x->n, start, p_word_dir);
    char name[32];
    if (!ascii_word(x->c + start, end - start, name, false) || !in_list(CODE_DIRECTIVES, name)) return NONE;
    push(x, first, end, YC_TOK_DECORATOR);
    size_t next = blank_from(x, end);
    if (!strcmp(name, "define") || !strcmp(name, "undef")) {
        size_t name_end = scan(x->c, x->n, next, p_word_dir);
        push(x, next, name_end, YC_TOK_FUNCTION);
        return name_end;
    }
    if ((!strcmp(name, "include") || !strcmp(name, "include_next") || !strcmp(name, "import")) && at(x, next) == '<') {
        for (size_t k = next; k < x->n; k++)
            if (x->c[k] == '>') { push(x, next, k + 1, YC_TOK_STRING); return k + 1; }
        return NONE;
    }
    return end;
}

static yc_line_state diff_line(lexer *x) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    int kind = -1;
    if (starts_with(c, n, 0, "+++ ") || starts_with(c, n, 0, "--- ")) kind = YC_TOK_KEYWORD;
    else if (starts_with(c, n, 0, "@@")) kind = YC_TOK_FUNCTION;
    else if (n && c[0] == '+') kind = YC_TOK_INSERTED;
    else if (n && c[0] == '-') kind = YC_TOK_DELETED;
    else if (n && c[0] == '\\') kind = YC_TOK_COMMENT;
    if (kind >= 0) push(x, 0, n, kind);
    return NORMAL;
}

static bool followed_by_colon(const lexer *x, size_t end) {
    for (size_t k = end; k < x->n; k++) if (!u_space(x->c[k])) return x->c[k] == ':';
    return false;
}

static size_t comment_pairs(const yc_language *L) {
    size_t k = 0;
    while (L->block_comments && L->block_comments[k].open) k++;
    return k;
}

static bool comment_opening(const lexer *x, size_t i, uint8_t *index, size_t *len) {
    const yc_language *L = x->L;
    if (L->line_start_comments && i != 0) return false;
    size_t np = comment_pairs(L);
    for (size_t k = 0; k < np && k < 256; k++)
        if (starts_with(x->c, x->n, i, L->block_comments[k].open)) {
            *index = (uint8_t)k;
            *len = utf8_count(L->block_comments[k].open);
            return true;
        }
    return false;
}

static res comment_close(lexer *x, size_t start, size_t from, uint8_t index, uint16_t depth) {
    const yc_language *L = x->L;
    size_t n = x->n;
    if (index >= comment_pairs(L)) return go(from);
    const char *open = L->block_comments[index].open, *close = L->block_comments[index].close;
    if (L->line_start_comments) {
        push(x, start, n, YC_TOK_COMMENT);
        if (from == 0 && starts_with(x->c, n, 0, close)) return go(n);
        return stop(ls(YC_LS_BLOCK_COMMENT, index, depth));
    }
    size_t j = from, ol = utf8_count(open), cl = utf8_count(close);
    while (j < n) {
        if (L->nested_comments && starts_with(x->c, n, j, open)) {
            if (depth < 255) depth++;
            j += ol;
        } else if (starts_with(x->c, n, j, close)) {
            j += cl;
            depth--;
            if (depth == 0) { push(x, start, j, YC_TOK_COMMENT); return go(j); }
        } else j++;
    }
    push(x, start, n, YC_TOK_COMMENT);
    return stop(ls(YC_LS_BLOCK_COMMENT, index, depth));
}

static bool at_line_comment(const lexer *x, size_t i) {
    bool any = false;
    for (const char *const *p = x->L->line_comments; p && *p && !any; p++) any = starts_with(x->c, x->n, i, *p);
    return any && (!x->L->comment_needs_space || i == 0 || u_space(x->c[i - 1]));
}

static size_t hash_attribute(lexer *x, size_t i) {
    if (x->c[i] != '#') return NONE;
    size_t open;
    if (at(x, i + 1) == '[') open = i + 2;
    else if (starts_with(x->c, x->n, i + 1, "![")) open = i + 3;
    else return NONE;
    size_t end = scan(x->c, x->n, open, p_attr_path);
    push(x, i, end, YC_TOK_DECORATOR);
    return end;
}

static prefix prefix_at(const lexer *x, size_t i) {
    const yc_language *L = x->L;
    size_t start = 0;
    for (size_t k = i; k > 0; k--)
        if (!(is_ident(x->c[k - 1]) || x->c[k - 1] == '@')) { start = k; break; }
    if (start == i) return plain_prefix(L);
    char word[32];
    if (!ascii_word(x->c + start, i - start, word, false)) word[0] = 0;
    prefix p;
    p.raw = in_list(L->raw_prefixes, word);
    p.interpolated = false;
    if (L->interpolation) {
        if (!L->interpolation->prefixes || !L->interpolation->prefixes[0]) p.interpolated = !p.raw;
        else p.interpolated = in_list(L->interpolation->prefixes, word);
    }
    return p;
}

static const char *const STRING_AFTER_KEYWORDS[] = { "return", "from", "import", "export", "module", "default", "as", "assert", "with",
                                                     "case", "throw", "yield", "await", "typeof", "void", "delete", "in", "of",
                                                     "instanceof", "new", "else", "do", NULL };
static const char *const REGEX_AFTER_KEYWORDS[] = { "return", "typeof", "instanceof", "in", "of", "new", "delete", "void", "throw",
                                                    "case", "do", "else", "yield", "await", "if", "unless", "while", "until",
                                                    "when", "and", "or", "not", "split", "grep", NULL };

/* the last non-space before i, or NONE */
static size_t last_nonspace(const lexer *x, size_t before) {
    for (size_t k = before; k > 0; k--) if (!u_space(x->c[k - 1])) return k - 1;
    return NONE;
}

static size_t ident_start_before(const lexer *x, size_t end_incl) {   /* start of the identifier ending at end_incl */
    for (size_t k = end_incl; k > 0; k--) if (!is_ident(x->c[k - 1])) return k;
    return 0;
}

static bool after_word(const lexer *x, size_t i) {
    size_t end = last_nonspace(x, i);
    if (end == NONE || !is_ident(x->c[end])) return false;
    size_t start = ident_start_before(x, end);
    char w[32];
    return !(ascii_word(x->c + start, end + 1 - start, w, false) && in_list(STRING_AFTER_KEYWORDS, w));
}

static bool apostrophe(const lexer *x, size_t i) {
    return x->L->apostrophes && i > 0 && (u_alnum(x->c[i - 1]) || x->c[i - 1] == '_');
}

static bool raw_opening(const lexer *x, size_t i, size_t *len, yc_line_state *state) {
    const uint32_t *c = x->c;
    if (i > 0 && is_ident(c[i - 1])) return false;
    bool rust = x->L->raw_strings == YC_RAW_RUST;
    size_t j = i;
    if (rust) {
        if (at(x, j) == 'b') j++;
        if (at(x, j) != 'r') return false;
        j++;
    }
    size_t hashes = scan(c, x->n, j, p_hash) - j;
    if (!rust && hashes == 0) return false;
    if (hashes > 2) return false;
    if (at(x, j + hashes) != '"') return false;
    *len = j + hashes + 1 - i;
    *state = ls((uint8_t)(YC_LS_RAW0 + hashes), 0, 0);
    return true;
}

static bool opening(lexer *x, size_t i, size_t *len, span *out) {
    const yc_language *L = x->L;
    uint32_t c = x->c[i];
    size_t nb = block_count(L);
    for (size_t k = 0; k < nb && k < 256; k++)
        if (starts_with(x->c, x->n, i, L->block_strings[k].open)) {
            *len = utf8_count(L->block_strings[k].open);
            return block_string_span(L, (uint8_t)k, out);
        }
    if (L->triple_quotes) {
        if (starts_with(x->c, x->n, i, "\"\"\"")) { *out = quoted_span(L, "\"\"\"", false, prefix_at(x, i), ls(YC_LS_TRIPLE_DOUBLE, 0, 0)); *len = 3; return true; }
        if (starts_with(x->c, x->n, i, "'''")) { *out = quoted_span(L, "'''", true, prefix_at(x, i), ls(YC_LS_TRIPLE_SINGLE, 0, 0)); *len = 3; return true; }
    }
    if (L->raw_strings == YC_RAW_RUST || L->raw_strings == YC_RAW_SWIFT) {
        yc_line_state st;
        if (raw_opening(x, i, len, &st)) return state_span(st, L, out);
    }
    if (c == '"' && L->quoted_identifiers) {
        *out = literal_span("\"", YC_TOK_PROPERTY, NORMAL);
        out->doubled = true;
        *len = 1;
        return true;
    }
    if (c == '"' && !L->double_quote_string) return false;
    if ((c == '"' || c == '\'') && L->prose_quotes && after_word(x, i)) return false;
    if (c == '"') {
        *out = quoted_span(L, "\"", false, prefix_at(x, i), L->multiline_strings ? ls(YC_LS_DOUBLE_QUOTE, 0, 0) : NORMAL);
        *len = 1;
        return true;
    }
    if (c == '\'' && L->single_quote_string && !apostrophe(x, i)) {
        *out = quoted_span(L, "'", true, prefix_at(x, i), L->multiline_strings ? ls(YC_LS_SINGLE_QUOTE, 0, 0) : NORMAL);
        *len = 1;
        return true;
    }
    if (c == '`' && L->backtick_string) { *out = backtick_span(L); *len = 1; return true; }
    return false;
}

/* ---- strings: interpolation, regex literals, raw and long strings ---- */

static size_t interpolation_body(lexer *x, size_t from, uint32_t closer) {
    uint32_t opener = closer == ')' ? '(' : '{';
    x->depth++;
    size_t nested = 0, k = from, end = NONE;
    for (;;) {
        if (k >= x->n) break;
        uint32_t c = x->c[k];
        if (c == closer && nested == 0) { end = k + 1; break; }
        if (c == opener) { nested++; k++; continue; }
        if (c == closer) { nested--; k++; continue; }
        size_t len;
        span s;
        if (opening(x, k, &len, &s)) {
            size_t e = close_span(x, k, k + len, &s);
            if (e == NONE) break;
            k = e;
        } else k = token(x, k);
    }
    x->depth--;
    return end;
}

static size_t interpolation(lexer *x, size_t start, size_t from, uint32_t closer);

static size_t interpolation_to_close(lexer *x, size_t start, size_t from, uint32_t closer) {
    if (x->tok && !x->closes_known) {
        /* a dry run first: tokens only when the interpolation closes on this line */
        tokbuf *keep = x->tok;
        x->tok = NULL;
        size_t end = interpolation(x, start, from, closer);
        x->tok = keep;
        if (end == NONE) return NONE;
        x->closes_known = true;
        push(x, start, from, YC_TOK_STRING);
        end = interpolation_body(x, from, closer);
        x->closes_known = false;
        return end;
    }
    push(x, start, from, YC_TOK_STRING);
    return interpolation_body(x, from, closer);
}

static size_t interpolation(lexer *x, size_t start, size_t from, uint32_t closer) {
    if (x->depth >= MAX_TEMPLATE_DEPTH || x->unclosed >= MAX_UNCLOSED) return NONE;
    size_t end = interpolation_to_close(x, start, from, closer);
    if (end == NONE) x->unclosed++;
    return end;
}

static bool after_condition(const lexer *x, size_t close) {
    size_t depth = 0, open = NONE;
    for (size_t k = close + 1; k > 0; k--) {
        uint32_t c = x->c[k - 1];
        if (c == ')') depth++;
        else if (c == '(') depth--;
        if (depth == 0) { open = k - 1; break; }
    }
    if (open == NONE) return false;
    size_t e = last_nonspace(x, open);
    size_t end = e == NONE ? 0 : e + 1;
    size_t start = 0;
    for (size_t k = end; k > 0; k--) if (!is_ident(x->c[k - 1])) { start = k; break; }
    char w[32];
    return ascii_word(x->c + start, end - start, w, false) && (!strcmp(w, "if") || !strcmp(w, "while") || !strcmp(w, "for") || !strcmp(w, "with"));
}

static size_t regex_end(const lexer *x, size_t i) {
    const uint32_t *c = x->c;
    if (at(x, i + 1) == '/' || at(x, i + 1) == '*') return NONE;
    size_t p = last_nonspace(x, i);
    if (p != NONE) {
        uint32_t prev = c[p];
        if (is_ident(prev)) {
            size_t start = ident_start_before(x, p);
            char w[32];
            if (!(ascii_word(c + start, p + 1 - start, w, false) && in_list(REGEX_AFTER_KEYWORDS, w))) return NONE;
        } else if (prev == ')' && after_condition(x, p)) {
        } else if (in_str(")]}\"'`<", prev)) return NONE;
    }
    bool in_class = false;
    for (size_t j = i + 1; j < x->n; j++) {
        switch (c[j]) {
        case '\\': j++; break;
        case '[': in_class = true; break;
        case ']': in_class = false; break;
        case '/': if (!in_class) return scan(c, x->n, j + 1, p_aalpha); break;
        default: break;
        }
    }
    return NONE;
}

static bool cpp_raw_opening(const lexer *x, size_t i, size_t *open_end, uint16_t *hash) {
    const uint32_t *c = x->c;
    if (i > 0 && is_ident(c[i - 1])) return false;
    static const char *const prefixes[] = { "R", "LR", "uR", "UR", "u8R" };
    const char *pre = NULL;
    for (int k = 0; k < 5 && !pre; k++) if (starts_with(c, x->n, i, prefixes[k])) pre = prefixes[k];
    if (!pre) return false;
    size_t quote = i + strlen(pre);
    if (at(x, quote) != '"') return false;
    size_t delim = quote + 1, paren = NONE;
    for (size_t k = delim; k < x->n && k < delim + 17; k++) if (c[k] == '(') { paren = k; break; }
    if (paren == NONE) return false;
    for (size_t k = delim; k < paren; k++)
        if (u_space(c[k]) || c[k] == ')' || c[k] == '\\' || c[k] == '"') return false;
    *open_end = paren + 1;
    *hash = delimiter_hash(c + delim, paren - delim);
    return true;
}

static size_t cpp_raw_close(lexer *x, size_t start, size_t from, uint16_t hash) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    for (size_t paren = from; paren < n; paren++) {
        if (c[paren] != ')') continue;
        for (size_t q = paren + 1; q < n && q < paren + 18; q++)
            if (c[q] == '"') {
                if (delimiter_hash(c + paren + 1, q - paren - 1) == hash) { push(x, start, q + 1, YC_TOK_STRING); return q + 1; }
                break;
            }
    }
    push(x, start, n, YC_TOK_STRING);
    return NONE;
}

static bool percent_opening(const lexer *x, size_t i, size_t *end, uint8_t *open) {
    const uint32_t *c = x->c;
    if (c[i] != '%') return false;
    bool typed = has(x, i + 1) && in_str("qQwWiIrsx", c[i + 1]);
    size_t pos = i + 1 + (typed ? 1 : 0);
    if (!has(x, pos)) return false;
    uint32_t o = c[pos];
    if (typed) {
        if (!a_punct(o) || o == '=') return false;
    } else {
        size_t p = last_nonspace(x, i);
        bool bad_prev = p != NONE && (is_ident(c[p]) || c[p] == ')' || c[p] == ']' || c[p] == '}');
        if (!(o == '(' || o == '[' || o == '{' || o == '<') || bad_prev) return false;
    }
    if (o > 255) return false;
    *end = pos + 1;
    *open = (uint8_t)o;
    return true;
}

static res percent_close(lexer *x, size_t start, size_t from, uint8_t open, uint16_t depth) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    uint32_t oc = open, cc = oc == '(' ? ')' : oc == '[' ? ']' : oc == '{' ? '}' : oc == '<' ? '>' : oc;
    size_t j = from;
    while (j < n) {
        uint32_t ch = c[j];
        if (ch == '\\') { j += 2; continue; }
        if (ch == cc) {
            depth--;
            if (depth == 0) { push(x, start, j + 1, YC_TOK_STRING); return go(j + 1); }
        } else if (ch == oc) {
            if (depth < 0xFFFF) depth++;
        }
        j++;
    }
    push(x, start, n, YC_TOK_STRING);
    return stop(ls(YC_LS_PERCENT, open, depth));
}

static bool long_opening(const lexer *x, size_t i, const char *comment, size_t *end, uint8_t *level, bool *is_comment) {
    const uint32_t *c = x->c;
    size_t marker = utf8_count(comment), bracket;
    if (starts_with(c, x->n, i, comment) && at(x, i + marker) == '[') { bracket = i + marker; *is_comment = true; }
    else if (c[i] == '[') { bracket = i; *is_comment = false; }
    else return false;
    size_t eq = scan(c, x->n, bracket + 1, p_eq);
    if (at(x, eq) != '[') return false;
    if (eq - bracket - 1 > 255) return false;
    *level = (uint8_t)(eq - bracket - 1);
    *end = eq + 1;
    return true;
}

static res long_close(lexer *x, size_t start, size_t from, uint8_t level, bool comment) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    int kind = comment ? YC_TOK_COMMENT : YC_TOK_STRING;
    for (size_t b = from; b < n; b++) {
        if (c[b] != ']') continue;
        size_t eq = scan(c, n, b + 1, p_eq);
        if (eq - b - 1 == level && at(x, eq) == ']') { push(x, start, eq + 1, kind); return go(eq + 1); }
    }
    push(x, start, n, kind);
    return stop(ls(comment ? YC_LS_LONG_COMMENT : YC_LS_LONG_STRING, level, 0));
}

/* ---- closing a string ---- */

static size_t close_span(lexer *x, size_t start, size_t from, const span *s) {
    size_t n = x->n, cl = utf8_count(s->close), j = from;
    uint32_t esc = x->L->escape_char;
    while (j < n) {
        uint32_t c = x->c[j];
        if (s->interp_open && starts_with(x->c, n, j, s->interp_open)) {
            /* {{ is a literal brace (C#, Python's f-strings) */
            if (!strcmp(s->interp_open, "{") && at(x, j + 1) == '{') { j += 2; continue; }
            size_t end = interpolation(x, start, j + utf8_count(s->interp_open), s->interp_close);
            if (end != NONE) {
                start = end - 1;   /* the closing brace goes with the string after it */
                j = end;
                continue;
            }
        }
        size_t vend;
        int vkind;
        if (s->escapes && c == esc) {
            size_t len = escape_len(x->c, n, j);
            if (s->escape_tokens) {
                push(x, start, j, s->kind);
                push(x, j, j + len < n ? j + len : n, YC_TOK_ESCAPE);
                start = j + len < n ? j + len : n;
            }
            j += len > 2 ? len : 2;
        } else if (s->variables && (c == '$' || c == '%' || c == '!') && variable(x, j, true, &vend, &vkind)) {
            push(x, start, j, s->kind);
            push(x, j, vend, vkind);
            start = vend;
            j = vend;
        } else if (starts_with(x->c, n, j, s->close)) {
            if (s->doubled && starts_with(x->c, n, j + cl, s->close)) { j += 2 * cl; continue; }
            size_t end = j + cl;
            push(x, start, end, s->kind);
            return end;
        } else j++;
    }
    push(x, start, n > start ? n : start, s->kind);
    return NONE;
}

/* ---- the line, from the state it starts in ---- */

static res resume(lexer *x, yc_line_state st) {
    switch (st.tag) {
    case YC_LS_NORMAL: return go(0);
    case YC_LS_HEREDOC: return stop(heredoc_line(x, st.b));
    case YC_LS_CPP_RAW: { size_t e = cpp_raw_close(x, 0, 0, st.b); return e == NONE ? stop(st) : go(e); }
    case YC_LS_BLOCK_COMMENT: return comment_close(x, 0, 0, st.a, st.b);
    case YC_LS_LONG_STRING: return long_close(x, 0, 0, st.a, false);
    case YC_LS_LONG_COMMENT: return long_close(x, 0, 0, st.a, true);
    case YC_LS_PERCENT: return percent_close(x, 0, 0, st.a, st.b);
    case YC_LS_BLOCK_SCALAR: return block_scalar_line(x, st.a);
    default: {
        span s;
        if (!state_span(st, x->L, &s)) return go(0);
        size_t e = close_span(x, 0, 0, &s);
        return e == NONE ? stop(s.carry) : go(e);
    }
    }
}

static res step(lexer *x, size_t i) {
    const yc_language *L = x->L;
    size_t n = x->n, end;
    if (L->hash_attributes && (end = hash_attribute(x, i)) != NONE) return go(end);
    if (L->long_brackets) {
        uint8_t level;
        bool comment;
        if (long_opening(x, i, L->long_brackets, &end, &level, &comment)) return long_close(x, i, end, level, comment);
    }
    uint8_t index;
    size_t len;
    if (comment_opening(x, i, &index, &len)) return comment_close(x, i, i + len, index, 1);
    if (L->percent_literals) {
        uint8_t open;
        if (percent_opening(x, i, &end, &open)) return percent_close(x, i, end, open, 1);
    }
    if (at_line_comment(x, i)) { push(x, i, n, YC_TOK_COMMENT); return stop(line_end(x, NORMAL)); }
    if (L->line_string && starts_with(x->c, n, i, L->line_string)) { push(x, i, n, YC_TOK_STRING); return stop(line_end(x, NORMAL)); }
    if (L->raw_strings == YC_RAW_CPP) {
        uint16_t hash;
        if (cpp_raw_opening(x, i, &end, &hash)) {
            size_t e = cpp_raw_close(x, i, end, hash);
            return e == NONE ? stop(ls(YC_LS_CPP_RAW, 0, hash)) : go(e);
        }
    }
    span s;
    if (opening(x, i, &len, &s)) {
        size_t before = token_count(x);
        size_t e = close_span(x, i, i + len, &s);
        if (e == NONE) return stop(line_end(x, s.carry));
        if (L->quoted_keys && x->c[i] == '"' && followed_by_colon(x, e)) retag(x, before, YC_TOK_PROPERTY);
        return go(e);
    }
    return go(token(x, i));
}

static yc_line_state run(lexer *x, yc_line_state state) {
    const yc_language *L = x->L;
    if (L->markup != YC_MARKUP_NONE) return markup_line(x, state);
    size_t n = x->n;
    yc_line_state next;
    if (L->markdown && fence(x, state, &next)) return next;
    res r = resume(x, state);
    if (r.done) return r.st;
    size_t i = r.at;
    if (i == 0) {
        if (L->diff_lines) return diff_line(x);
        if (L->log_lines) return log_line(x);
        if (L->hash_lines) {
            size_t first = NONE;
            for (size_t k = 0; k < n; k++) if (!u_space(x->c[k])) { first = k; break; }
            if (first != NONE && x->c[first] == '#' && !(at(x, first + 1) == '"' || at(x, first + 1) == '#' || at(x, first + 1) == '[')) {
                size_t end = directive(x, first);
                if (end == NONE) { push(x, first, n, YC_TOK_DECORATOR); return NORMAL; }
                i = end;
            }
        }
        if (L->markdown) {
            res m = markdown_block(x);
            if (m.done) return m.st;
            i = m.at;
        }
        if (L->section_headers) {
            size_t end = section_header(x);
            if (end != NONE) i = end;
        }
        if (L->stylesheet) style_line_start(x, state);
        /* a continued declaration value does not start with a property name */
        if (i == 0 && state.tag != YC_LS_STYLE_VALUE && L->key_separators && L->key_separators[0]) {
            size_t end = key(x);
            if (end != NONE) { i = end; x->selector = false; x->in_value = L->stylesheet; }
        }
    }
    while (i < n) {
        res s = step(x, i);
        if (s.done) return s.st;
        i = s.at;
    }
    return line_end(x, NORMAL);
}

/* ---- tokens outside strings and comments ---- */

static size_t number(lexer *x, size_t i) {
    const uint32_t *c = x->c;
    size_t n = x->n;
#define DIGITS(from) scan(c, n, (from), p_digits_alnum_us)
#define DOT_DIGIT(p) (at(x, (p)) == '.' && u_digit(at(x, (p) + 1)))
    size_t end = DIGITS(i + 1);
    if (DOT_DIGIT(end)) end = DIGITS(end + 1);
    /* more "dot digit" makes a version or an address (1.4.1, 127.0.0.1); after @ a package version */
    bool version = i > 0 && c[i - 1] == '@';
    while (DOT_DIGIT(end)) { version = true; end = DIGITS(end + 1); }
    if (!version) push(x, i, end, YC_TOK_NUMBER);
    return end;
#undef DIGITS
#undef DOT_DIGIT
}

static int classify(const lexer *x, size_t start, size_t end) {
    const yc_language *L = x->L;
    char w[32];
    if (ascii_word(x->c + start, end - start, w, L->ignore_case)) {
        if (in_list(L->keywords, w)) return YC_TOK_KEYWORD;
        if (in_list(L->builtins, w)) return YC_TOK_BUILTIN;
    }
    if (L->capitalized_types && u_upper(x->c[start])) {
        for (size_t k = start; k < end; k++) if (u_lower(x->c[k])) return YC_TOK_TYPE;
    }
    if (!L->code_tokens || (end - start == 1 && x->c[start] == '$')) return -1;   /* $ of $(...) is no function */
    if (L->macros && at(x, end) == '!' && (at(x, end + 1) == '(' || at(x, end + 1) == '[' || at(x, end + 1) == '{')) return YC_TOK_FUNCTION;
    for (size_t k = end; k < x->n; k++) {
        if (x->c[k] == ' ' || x->c[k] == '\t') continue;
        return x->c[k] == '(' ? YC_TOK_FUNCTION : -1;
    }
    return -1;
}

static size_t symbol(const lexer *x, size_t i) {
    const uint32_t *c = x->c;
    if (i > 0 && (is_ident(c[i - 1]) || c[i - 1] == ':')) return NONE;
    size_t op = scan(c, x->n, i + 1, p_symbol_op);
    if (op > i + 1 && !(at(x, i + 1) == '=' || at(x, i + 1) == '>' || at(x, i + 1) == '[')) return op;
    if (!(has(x, i + 1) && (u_alpha(c[i + 1]) || c[i + 1] == '_'))) return NONE;
    size_t end = scan(c, x->n, i + 1, p_symbol_name);
    return end + ((at(x, end) == '?' || at(x, end) == '!') ? 1 : 0);
}

static size_t token(lexer *x, size_t i) {
    const yc_language *L = x->L;
    const uint32_t *c = x->c;
    size_t n = x->n, end;
    uint32_t ch = c[i];
    if (L->markdown && (end = markdown_inline(x, i)) != NONE) return end;
    if (L->stylesheet && (end = style_token(x, i)) != NONE) return end;
    if (ch == '\\' && L->backslash_commands) {
        end = scan(c, n, i + 1, p_alpha);
        if (end > i + 1) { push(x, i, end, YC_TOK_KEYWORD); return end; }
        return i + 2;
    }
    if (ch == L->escape_char && L->code_escapes) return i + 2;
    int kind;
    if ((ch == '$' || ch == '@' || ch == '%' || ch == '!') && variable(x, i, false, &end, &kind)) { push(x, i, end, kind); return end; }
    if (ch == '<' && L->heredocs != YC_HEREDOC_NONE) {
        uint16_t tag;
        if (heredoc_opening(x, i, &end, &tag)) {
            push(x, i, end, YC_TOK_KEYWORD);
            if (!x->has_heredoc) { x->has_heredoc = true; x->heredoc = ls(YC_LS_HEREDOC, 0, tag); }
            return end;
        }
    }
    if (ch == '/' && L->regex_literals && (end = regex_end(x, i)) != NONE) { push(x, i, end, YC_TOK_STRING); return end; }
    if (ch == ':' && L->colon_symbols && (end = symbol(x, i)) != NONE) { push(x, i, end, YC_TOK_VARIABLE); return end; }
    /* where single quotes are no strings, 'a' and '\n' are character literals; the rest
     * (Rust's lifetimes) is plain text */
    if (ch == '\'' && !L->single_quote_string && L->code_tokens) {
        end = NONE;
        if (at(x, i + 1) == '\\') {
            for (size_t j = i + 3; j < n && j < i + 12; j++) if (c[j] == '\'') { end = j + 1; break; }
        } else if (at(x, i + 2) == '\'') end = i + 3;
        if (end != NONE) { push(x, i, end, YC_TOK_STRING); return end; }
        return i + 1;
    }
    /* a decorator's @ has a name right after it; with spaces around it is an operator (a @ b) */
    if (ch == '@' && L->decorators && has(x, i + 1) && is_ident_start(c[i + 1])) {
        end = scan(c, n, i + 1, p_decorator);
        push(x, i, end, YC_TOK_DECORATOR);
        return end;
    }
    if (u_digit(ch) && L->code_tokens && (i == 0 || !is_ident(c[i - 1]))) return number(x, i);
    if (is_ident_start(ch)) {
        end = scan(c, n, i + 1, p_ident);
        if (x->tok) {
            int k = classify(x, i, end);
            if (k >= 0) push(x, i, end, k);
        }
        return end;
    }
    return i + 1;
}

/* ---- variables, here documents ---- */

static bool name_start(uint32_t c) { return u_alpha(c) || c == '_'; }

static size_t braced(const lexer *x, size_t from, uint32_t close) {
    for (size_t k = from; k < x->n; k++) if (x->c[k] == close) return k + 1;
    return NONE;
}

static size_t shell_braced(const lexer *x, size_t from) {
    const uint32_t *c = x->c;
    size_t nested = 0, j = from;
    while (j < x->n) {
        uint32_t ch = c[j];
        if (ch == '\\') j++;
        else if (ch == '\'' || ch == '"') {
            size_t k = j + 1;
            while (k < x->n && c[k] != ch) k += (ch == '"' && c[k] == '\\') ? 2 : 1;
            j = k;
        } else if (ch == '{') nested++;
        else if (ch == '}' && nested == 0) return j + 1;
        else if (ch == '}') nested--;
        j++;
    }
    return NONE;
}

static bool p_make_name(uint32_t c) { return !u_space(c) && !in_str("(){}$:,", c); }

static bool variable(const lexer *x, size_t i, bool in_string, size_t *end, int *kind) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    uint32_t sigil = c[i];
    if (!has(x, i + 1)) return false;
    uint32_t next = c[i + 1];
    *kind = YC_TOK_VARIABLE;
    size_t e;
    switch (x->L->variables) {
    case YC_VARS_NONE: return false;
    case YC_VARS_SHELL:
        if (sigil != '$') return false;
        if (next == '{') { if ((e = shell_braced(x, i + 2)) == NONE) return false; *end = e; return true; }
        if (name_start(next)) { *end = scan(c, n, i + 2, p_name); return true; }
        if (u_digit(next) || in_str("@*#?$!-", next)) { *end = i + 2; return true; }
        return false;
    case YC_VARS_MAKE:
        if (sigil != '$') return false;
        if (next == '(' || next == '{') {
            uint32_t cl = next == '(' ? ')' : '}';
            size_t name_end = scan(c, n, i + 2, p_make_name);
            if (name_end == i + 2 || !has(x, name_end)) return false;
            uint32_t d = c[name_end];
            if (d == cl) { *end = name_end + 1; return true; }
            if (d == ':') { if ((e = braced(x, name_end, cl)) == NONE) return false; *end = e; return true; }
            if (u_space(d)) { *end = name_end; *kind = YC_TOK_FUNCTION; return true; }
            return false;
        }
        if (next == '$') {
            if (!has(x, i + 2)) return false;
            uint32_t d = c[i + 2];
            if (d == '{') { if ((e = braced(x, i + 3, '}')) == NONE) return false; *end = e; return true; }
            if (name_start(d)) { *end = scan(c, n, i + 3, p_name); return true; }
            return false;
        }
        if (u_alnum(next) || in_str("@<^*?+|%", next)) { *end = i + 2; return true; }
        return false;
    case YC_VARS_DOLLAR:
        if (sigil != '$') return false;
        if (next == '{') { if ((e = braced(x, i + 2, '}')) == NONE) return false; *end = e; return true; }
        if (name_start(next)) {
            e = scan(c, n, i + 2, p_name);
            if (at(x, e) == ':' && has(x, e + 1) && name_start(c[e + 1])) e = scan(c, n, e + 1, p_name);
            if (at(x, e) == '{') { if ((e = braced(x, e + 1, '}')) == NONE) return false; }
            *end = e;
            return true;
        }
        return false;
    case YC_VARS_IN_STRINGS:
        if (sigil != '$' || !in_string || !name_start(next)) return false;
        *end = scan(c, n, i + 2, p_name);
        return true;
    case YC_VARS_RUBY:
        if (sigil == '@' && next == '@' && has(x, i + 2) && name_start(c[i + 2])) { *end = scan(c, n, i + 2, p_name); return true; }
        if ((sigil == '@' || sigil == '$') && name_start(next)) { *end = scan(c, n, i + 1, p_name); return true; }
        if (sigil == '$' && (u_digit(next) || in_str("!@~&`'+/\\;,.<>_*$?:\"", next))) { *end = i + 2; return true; }
        return false;
    case YC_VARS_BATCH:
        if (sigil == '%' && next == '%' && has(x, i + 2) && u_alpha(c[i + 2])) { *end = i + 3; return true; }
        if (sigil == '%' && (u_digit(next) || next == '*')) { *end = i + 2; return true; }
        if (sigil == '%' && next == '~') { *end = scan(c, n, i + 2, p_alnum); return true; }
        if ((sigil == '%' || sigil == '!') && !u_space(next) && next != sigil) {
            for (size_t k = i + 1; k < n; k++)
                if (c[k] == sigil || u_space(c[k])) {
                    if (c[k] != sigil) return false;
                    *end = k + 1;
                    return true;
                }
            return false;
        }
        return false;
    }
    return false;
}

static bool p_heredoc_word(uint32_t c) { return !u_space(c) && !in_str(";|&<>()'\"", c); }

static bool heredoc_opening(const lexer *x, size_t i, size_t *end, uint16_t *tag) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    yc_heredocs style = x->L->heredocs;
    const char *arrows = style == YC_HEREDOC_PHP ? "<<<" : "<<";
    size_t al = strlen(arrows);
    if (!starts_with(c, n, i, arrows) || at(x, i + al) == '<') return false;
    if (i > 0 && c[i - 1] == '<') return false;
    if (style == YC_HEREDOC_SHELL) {   /* inside (( )) it is a shift */
        size_t open = 0, close = 0;
        for (size_t k = 0; k + 1 < i; k++) {
            if (c[k] == '(' && c[k + 1] == '(') open++;
            if (c[k] == ')' && c[k + 1] == ')') close++;
        }
        if (open > close) return false;
    }
    size_t j = i + al;
    bool dash = style == YC_HEREDOC_PHP;
    uint32_t d = at(x, j);
    if ((style == YC_HEREDOC_SHELL && d == '-') || (style == YC_HEREDOC_COMPACT && (d == '-' || d == '~'))) { dash = true; j++; }
    if (style != YC_HEREDOC_COMPACT) j = scan(c, n, j, p_blank);
    if (!has(x, j)) return false;
    size_t ws, we, e;
    bool quoted;
    uint32_t q = c[j];
    if (q == '\'' || q == '"') {
        size_t close = NONE;
        for (size_t k = j + 1; k < n; k++) if (c[k] == q) { close = k; break; }
        if (close == NONE) return false;
        ws = j + 1; we = close; e = close + 1;
        quoted = !(style == YC_HEREDOC_PHP && q == '"');
    } else if (q == '\\' && style == YC_HEREDOC_SHELL) {
        we = scan(c, n, j + 1, p_heredoc_word);
        ws = j + 1; e = we; quoted = true;
    } else if (u_alpha(q) || q == '_') {
        we = style == YC_HEREDOC_SHELL ? scan(c, n, j, p_heredoc_word) : scan(c, n, j, p_name);
        ws = j; e = we; quoted = false;
    } else return false;
    if (we == ws) return false;
    uint16_t t = delimiter_hash(c + ws, we - ws) & HEREDOC_HASH;
    if (dash) t |= HEREDOC_DASH;
    if (quoted) t |= HEREDOC_QUOTED;
    *end = e;
    *tag = t;
    return true;
}

static yc_line_state heredoc_line(lexer *x, uint16_t tag) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    yc_heredocs style = x->L->heredocs;
    size_t from = 0;
    if (tag & HEREDOC_DASH) from = style == YC_HEREDOC_SHELL ? scan(c, n, 0, p_tab) : scan(c, n, 0, p_space);
    size_t to = n;
    if (style == YC_HEREDOC_PHP) to = scan(c, n, from, p_name);
    else if (style == YC_HEREDOC_COMPACT) { while (to > 0 && u_space(c[to - 1])) to--; }
    if (to > from && (delimiter_hash(c + from, to - from) & HEREDOC_HASH) == (tag & HEREDOC_HASH)) {
        push(x, from, to, YC_TOK_KEYWORD);
        return NORMAL;
    }
    if ((tag & HEREDOC_QUOTED) || x->L->variables == YC_VARS_NONE) {
        push(x, 0, n, YC_TOK_STRING);
        return ls(YC_LS_HEREDOC, 0, tag);
    }
    size_t start = 0, j = 0, end;
    int kind;
    while (j < n) {
        if (c[j] == x->L->escape_char) j += 2;
        else if ((c[j] == '$' || c[j] == '%' || c[j] == '!') && variable(x, j, true, &end, &kind)) {
            push(x, start, j, YC_TOK_STRING);
            push(x, j, end, kind);
            start = end;
            j = end;
        } else j++;
    }
    push(x, start, n, YC_TOK_STRING);
    return ls(YC_LS_HEREDOC, 0, tag);
}

/* ---- markup: tags, attributes, entities, embedded script and style ---- */

enum { CONTENT = 0, SCRIPT = 1, STYLE = 2 };

static bool cdata(const lexer *x, size_t i, size_t *len, span *out) {
    size_t nb = block_count(x->L);
    for (size_t k = 0; k < nb && k < 256; k++)
        if (starts_with(x->c, x->n, i, x->L->block_strings[k].open)) {
            *out = literal_span(x->L->block_strings[k].close, YC_TOK_STRING, ls(YC_LS_BLOCK_STRING, (uint8_t)k, 0));
            *len = utf8_count(x->L->block_strings[k].open);
            return true;
        }
    return false;
}

static bool tag_open(lexer *x, size_t i, size_t *end_out, uint8_t *content) {
    const uint32_t *c = x->c;
    if (!has(x, i + 1)) return false;
    size_t name;
    int kind;
    uint32_t d = c[i + 1];
    if (d == '/') { name = i + 2; kind = YC_TOK_TAG; }
    else if (d == '!' || d == '?') { name = i + 2; kind = YC_TOK_DECORATOR; }
    else { name = i + 1; kind = YC_TOK_TAG; }
    if (!has(x, name) || !u_alpha(c[name])) return false;
    size_t end = scan(c, x->n, name, p_tag_name);
    push(x, kind == YC_TOK_DECORATOR ? i + 1 : name, end, kind);
    uint8_t ct = CONTENT;
    if (name == i + 1 && x->L->markup == YC_MARKUP_HTML) {
        for (const char *const *t = x->L->script_tags; t && *t; t++)
            if (end - name == strlen(*t) && starts_with_nocase(c, x->n, name, *t)) ct = SCRIPT;
        if (ct == CONTENT && end - name == 5 && starts_with_nocase(c, x->n, name, "style")) ct = STYLE;
    }
    *end_out = end;
    *content = ct;
    return true;
}

static bool p_attr_value(uint32_t c) { return !u_space(c) && c != '>'; }
static bool p_attr_name(uint32_t c) { return !u_space(c) && !in_str("=>/\"'", c); }

static size_t attribute_value(lexer *x, size_t i) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    if (!has(x, i)) return n;
    uint32_t q = c[i];
    if (q == '"' || q == '\'') {
        size_t end = n;
        for (size_t k = i + 1; k < n; k++) if (c[k] == q) { end = k + 1; break; }
        push(x, i, end, YC_TOK_STRING);
        return end;
    }
    if (q == '{') {
        size_t depth = 0;
        for (size_t k = i; k < n; k++) {
            if (c[k] == '{') depth++;
            else if (c[k] == '}') depth--;
            if (depth == 0) return k + 1;
        }
        return n;
    }
    size_t end = scan(c, n, i, p_attr_value);
    push(x, i, end, YC_TOK_STRING);
    return end > i + 1 ? end : i + 1;
}

/* inside a tag: go on at the returned position (true) or the tag ended there (false) */
static bool inside_tag(lexer *x, size_t i, size_t *pos) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    uint32_t ch = c[i];
    if (ch == '>') { *pos = i + 1; return false; }
    if ((ch == '/' || ch == '?') && at(x, i + 1) == '>') { *pos = i + 2; return false; }
    if (ch == '=') { *pos = attribute_value(x, scan(c, n, i + 1, p_space)); return true; }
    if (u_space(ch) || ch == '/' || ch == '?') { *pos = i + 1; return true; }
    if (ch == '"' || ch == '\'' || ch == '{') { *pos = attribute_value(x, i); return true; }
    size_t end = scan(c, n, i, p_attr_name);
    push(x, i, end, YC_TOK_ATTRIBUTE);
    size_t p = end > i + 1 ? end : i + 1;
    *pos = p < n ? p : n;
    return true;
}

static size_t entity(lexer *x, size_t i) {
    size_t name = i + 1 + (at(x, i + 1) == '#' ? 1 : 0);
    size_t end = scan(x->c, x->n, name, p_alnum);
    if (end == name || at(x, end) != ';') return NONE;
    push(x, i, end + 1, YC_TOK_ESCAPE);
    return end + 1;
}

static res embedded(lexer *x, size_t from, bool script, uint8_t inner) {
    const uint32_t *c = x->c;
    size_t n = x->n, end = NONE;
    static const char *const style_tags[] = { "style", NULL };
    const char *const *tags = script ? x->L->script_tags : style_tags;
    for (size_t k = from; k < n && end == NONE; k++) {
        if (!starts_with_nocase(c, n, k, "</")) continue;
        for (const char *const *t = tags; t && *t; t++) if (starts_with_nocase(c, n, k + 2, *t)) { end = k; break; }
    }
    size_t stop_at = end == NONE ? n : end;
    lexer sub;
    lexer_init(&sub, yc_syn_set_embedded(x->L->set, script), c + from, stop_at - from, x->tok, x->base + from);
    yc_line_state next = run(&sub, expand(inner));
    if (end == NONE) return stop(ls(YC_LS_EMBEDDED, script, compact(next)));
    return go(end);
}

static yc_line_state markup_line(lexer *x, yc_line_state state) {
    size_t n = x->n, i;
    bool in_tag = false;
    uint8_t tag_kind = 0;
    if (state.tag == YC_LS_TAG) { in_tag = true; tag_kind = state.a; i = 0; }
    else if (state.tag == YC_LS_EMBEDDED) {
        res r = embedded(x, 0, state.a, (uint8_t)state.b);
        if (r.done) return r.st;
        i = r.at;
    } else {
        res r = resume(x, state);
        if (r.done) return r.st;
        i = r.at;
    }
    while (i < n) {
        if (in_tag) {
            size_t pos;
            if (inside_tag(x, i, &pos)) i = pos;
            else {
                in_tag = false;
                i = pos;
                if (tag_kind != CONTENT) {
                    res r = embedded(x, i, tag_kind == SCRIPT, 0);
                    if (r.done) return r.st;
                    i = r.at;
                }
            }
            continue;
        }
        uint8_t index;
        size_t len;
        if (comment_opening(x, i, &index, &len)) {
            res r = comment_close(x, i, i + len, index, 1);
            if (r.done) return r.st;
            i = r.at;
            continue;
        }
        span s;
        if (cdata(x, i, &len, &s)) {
            size_t e = close_span(x, i, i + len, &s);
            if (e == NONE) return s.carry;
            i = e;
            continue;
        }
        if (x->c[i] == '<') {
            size_t end;
            uint8_t ct;
            if (tag_open(x, i, &end, &ct)) { in_tag = true; tag_kind = ct; i = end; }
            else i++;
        } else if (x->c[i] == '&') {
            size_t e = entity(x, i);
            i = e == NONE ? i + 1 : e;
        } else i++;
    }
    return in_tag ? ls(YC_LS_TAG, tag_kind, 0) : NORMAL;
}

/* ---- style sheets ---- */

static void style_line_start(lexer *x, yc_line_state state) {
    if (state.tag == YC_LS_STYLE_VALUE) { x->selector = false; x->expect_property = false; x->in_value = true; return; }
    size_t first = NONE, last = NONE;
    for (size_t k = 0; k < x->n; k++) if (!u_space(x->c[k])) { if (first == NONE) first = k; last = k; }
    if (first == NONE) return;
    if (x->c[first] == '@' || x->c[first] == '}') { x->selector = false; x->expect_property = false; return; }
    bool brace = false;
    for (size_t k = 0; k < x->n; k++) brace |= x->c[k] == '{';
    x->selector = brace || x->c[last] == ',';
    x->expect_property = !x->selector;
}

static size_t selector_token(lexer *x, size_t i) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    uint32_t ch = c[i];
    if ((ch == '.' || ch == '#') && has(x, i + 1) && (u_alpha(c[i + 1]) || c[i + 1] == '_' || c[i + 1] == '-')) {
        size_t end = scan(c, n, i + 1, p_css);
        push(x, i, end, YC_TOK_ATTRIBUTE);
        return end;
    }
    if (ch == ':') {
        size_t name = i;
        while (name < n && c[name] == ':') name++;
        size_t end = scan(c, n, name, p_css);
        push(x, i, end, YC_TOK_BUILTIN);
        return end > i + 1 ? end : i + 1;
    }
    if (ch == '&') { push(x, i, i + 1, YC_TOK_KEYWORD); return i + 1; }
    if (ch == '[') {
        for (size_t k = i; k < n; k++) if (c[k] == ']') return k + 1;
        return i + 1;
    }
    if (u_alpha(ch)) {
        size_t end = scan(c, n, i, p_css);
        push(x, i, end, classify(x, i, end) == YC_TOK_KEYWORD ? YC_TOK_KEYWORD : YC_TOK_TAG);
        return end;
    }
    return NONE;
}

static size_t style_token(lexer *x, size_t i) {
    const uint32_t *c = x->c;
    size_t n = x->n;
    uint32_t ch = c[i];
    if (ch == '{') { x->selector = false; x->expect_property = true; x->in_value = false; return i + 1; }
    if (ch == '}') {
        bool more = false;
        for (size_t k = i + 1; k < n; k++) more |= c[k] == '{';
        x->selector = more;
        x->expect_property = false;
        x->in_value = false;
        return i + 1;
    }
    if (ch == ';') { x->expect_property = !x->selector; x->in_value = false; return i + 1; }
    if (x->selector) return selector_token(x, i);
    if (ch == '#') {
        size_t end = scan(c, n, i + 1, p_hex), len = end - i - 1;
        if ((len == 3 || len == 4 || len == 6 || len == 8) && !(has(x, end) && p_css(c[end]))) { push(x, i, end, YC_TOK_NUMBER); return end; }
        return NONE;
    }
    bool starts_name = u_alpha(ch) || (ch == '-' && has(x, i + 1) && (u_alpha(c[i + 1]) || c[i + 1] == '-'));
    if (x->expect_property && starts_name) {
        size_t end = scan(c, n, i, p_css);
        x->expect_property = false;
        size_t colon = scan(c, n, end, p_space);
        if (at(x, colon) == ':') { push(x, i, end, YC_TOK_PROPERTY); x->in_value = true; return end; }
        return NONE;
    }
    if (!u_space(ch)) x->expect_property = false;
    return NONE;
}

/* ---- Markdown ---- */

static bool fence(lexer *x, yc_line_state state, yc_line_state *next) {
    const uint32_t *c = x->c;
    size_t n = x->n, indent = scan(c, n, 0, p_space);
    uint32_t marker = has(x, indent) && (c[indent] == '`' || c[indent] == '~') ? c[indent] : 0;
    size_t run_end = indent;
    if (marker) while (run_end < n && c[run_end] == marker) run_end++;
    bool is_fence = run_end - indent >= 3;
    if (state.tag == YC_LS_FENCE) {
        uint32_t close = state.a ? '~' : '`';
        bool rest_blank = true;
        for (size_t k = run_end; k < n; k++) rest_blank &= u_space(c[k]);
        if (is_fence && marker == close && rest_blank) { push(x, indent, n, YC_TOK_STRING); *next = NORMAL; return true; }
        uint8_t lang = (uint8_t)(state.b >> 8), inner = (uint8_t)(state.b & 0xFF);
        const yc_language *code = yc_syn_set_at(x->L->set, lang);   /* (Y3: in the Markdown language's own set) */
        if (!code) { push(x, 0, n, YC_TOK_STRING); *next = state; return true; }
        lexer sub;
        lexer_init(&sub, code, c, n, x->tok, x->base);
        yc_line_state nx = run(&sub, expand(inner));
        *next = ls(YC_LS_FENCE, state.a, (uint16_t)(lang << 8 | compact(nx)));
        return true;
    }
    if (!is_fence || !is_normal(state)) return false;
    if (marker == '`') for (size_t k = run_end; k < n; k++) if (c[k] == '`') return false;
    push(x, indent, n, YC_TOK_STRING);
    int lang = yc_syn_set_fence_language(x->L->set, c + run_end, n - run_end);
    *next = ls(YC_LS_FENCE, marker == '~', (uint16_t)((lang < 0 ? 0xFF : lang) << 8));
    return true;
}

static res markdown_block(lexer *x) {
    const uint32_t *c = x->c;
    size_t n = x->n, i = scan(c, n, 0, p_space);
    while (at(x, i) == '>') { push(x, i, i + 1, YC_TOK_KEYWORD); i = scan(c, n, i + 1, p_space); }
    size_t hashes = scan(c, n, i, p_hash) - i;
    if (hashes >= 1 && hashes <= 6 && (!has(x, i + hashes) || u_space(c[i + hashes]))) { push(x, i, n, YC_TOK_HEADING); return stop(NORMAL); }
    if (at(x, i) == '=') {
        size_t last = NONE;
        for (size_t k = n; k > i; k--) if (c[k - 1] != ' ' && c[k - 1] != '\t') { last = k - 1; break; }
        bool all = last != NONE;
        for (size_t k = i; all && k <= last; k++) all = c[k] == '=';
        if (all) { push(x, i, n, YC_TOK_HEADING); return stop(NORMAL); }
    }
    bool bar = false, dash = false, table_rule = true;
    for (size_t k = i; k < n; k++) {
        bar |= c[k] == '|';
        dash |= c[k] == '-';
        table_rule &= in_str("|-: \t", c[k]);
    }
    if (bar && dash && table_rule) { push(x, i, n, YC_TOK_KEYWORD); return stop(NORMAL); }
    x->table_row = at(x, i) == '|';
    uint32_t mark = at(x, i);
    if (mark == '-' || mark == '*' || mark == '_') {
        bool only = true;
        size_t count = 0;
        for (size_t k = i; k < n; k++) { only &= c[k] == mark || c[k] == ' ' || c[k] == '\t'; count += c[k] == mark; }
        if (only && count >= 3) { push(x, i, n, YC_TOK_KEYWORD); return stop(NORMAL); }
    }
    if (at(x, i) == '[') {
        size_t close = NONE;
        for (size_t k = i; k < n; k++) if (c[k] == ']') { close = k; break; }
        if (close != NONE && at(x, close + 1) == ':') {
            size_t label_end = close + 1;
            push(x, i, label_end, YC_TOK_LINK);
            size_t url = scan(c, n, label_end + 1, p_space), url_end = url;
            while (url_end < n && !u_space(c[url_end])) url_end++;
            push(x, url, url_end, YC_TOK_STRING);
            return go(url_end);
        }
    }
    size_t marker_end = NONE;
    uint32_t m0 = at(x, i);
    if (m0 == '-' || m0 == '*' || m0 == '+') marker_end = i + 1;
    else if (u_digit(m0)) {
        size_t digits = scan(c, n, i, p_digit);
        if (digits - i <= 9 && (at(x, digits) == '.' || at(x, digits) == ')')) marker_end = digits + 1;
    }
    if (marker_end != NONE && (!has(x, marker_end) || u_space(c[marker_end]))) {
        push(x, i, marker_end, YC_TOK_KEYWORD);
        i = scan(c, n, marker_end, p_space);
        if (at(x, i) == '[' && (at(x, i + 1) == ' ' || at(x, i + 1) == 'x' || at(x, i + 1) == 'X') && at(x, i + 2) == ']') {
            push(x, i, i + 3, YC_TOK_KEYWORD);
            i += 3;
        }
    }
    return go(i);
}

static size_t run_of(const lexer *x, size_t from, uint32_t ch) {
    size_t k = from;
    while (k < x->n && x->c[k] == ch) k++;
    return k - from;
}

static size_t code_span(lexer *x, size_t i) {
    size_t open = i + run_of(x, i, '`'), len = open - i, j = open;
    while (j < x->n) {
        if (x->c[j] != '`') { j++; continue; }
        size_t r = run_of(x, j, '`');
        if (r == len) { push(x, i, j + r, YC_TOK_STRING); return j + r; }
        j += r;
    }
    return open;
}

static size_t emphasis(lexer *x, size_t i) {
    const uint32_t *c = x->c;
    uint32_t mark = c[i];
    size_t open = i + run_of(x, i, mark), len = open - i;
#define WORD(k) (has(x, (k)) && u_alnum(c[(k)]))
    if (!has(x, open) || u_space(c[open]) || (mark == '_' && i > 0 && WORD(i - 1))) return open;
    size_t j = open;
    while (j < x->n) {
        if (c[j] != mark) { j++; continue; }
        size_t r = run_of(x, j, mark), run_end = j + r;
        if (r == len && !u_space(c[j - 1]) && !(mark == '_' && WORD(run_end))) {
            push(x, i, run_end, (mark == '~' || len == 1) ? YC_TOK_EMPHASIS : YC_TOK_STRONG);
            return run_end;
        }
        j = run_end;
    }
    return open;
#undef WORD
}

static size_t highlight(lexer *x, size_t i) {
    const uint32_t *c = x->c;
    size_t marks = run_of(x, i, '=');
    if (marks != 2) return i + marks;
    size_t j = i + 2, n = x->n;
    while (j < n) {
        uint32_t ch = c[j];
        if (ch == '\\' && has(x, j + 1) && a_punct(c[j + 1])) j += 2;
        else if (ch == '`') {
            size_t ticks = run_of(x, j, '`'), k = j + ticks;
            while (k < n && (c[k] != '`' || run_of(x, k, '`') != ticks)) k += c[k] == '`' ? run_of(x, k, '`') : 1;
            j = k < n ? k + ticks : j + ticks;
        } else if (ch == '=' && run_of(x, j, '=') == 2) {
            bool blank_first = j == i + 2 || u_space(c[i + 2]);
            bool blank_last = j == i + 2 || u_space(c[j - 1]);
            if (blank_first || blank_last) break;
            push(x, i, j + 2, YC_TOK_EMPHASIS);
            return j + 2;
        } else if (ch == '=') j += run_of(x, j, '=');
        else j++;
    }
    return i + 2;
}

static size_t link(lexer *x, size_t start, size_t bracket) {
    const uint32_t *c = x->c;
    size_t n = x->n, depth = 0, close = NONE;
    for (size_t k = bracket; k < n; k++) {
        if (c[k] == '[') depth++;
        else if (c[k] == ']') depth--;
        if (depth == 0) { close = k; break; }
    }
    if (close == NONE) return NONE;
    uint32_t open, closer;
    if (at(x, close + 1) == '(') { open = '('; closer = ')'; }
    else if (at(x, close + 1) == '[') { open = '['; closer = ']'; }
    else return NONE;
    size_t end = NONE;
    depth = 0;
    for (size_t k = close + 1; k < n; k++) {
        if (c[k] == open) depth++;
        else if (c[k] == closer) depth--;
        if (depth == 0) { end = k; break; }
    }
    if (end == NONE) return NONE;
    push(x, start, close + 1, YC_TOK_LINK);
    push(x, close + 1, end + 1, YC_TOK_STRING);
    return end + 1;
}

static size_t angle(lexer *x, size_t i) {
    const uint32_t *c = x->c;
    size_t close = NONE;
    for (size_t k = i; k < x->n; k++) if (c[k] == '>') { close = k; break; }
    if (close == NONE || close == i + 1) return NONE;
    uint32_t first = c[i + 1];
    if (!(a_alpha(first) || first == '/' || first == '!')) return NONE;
    bool space = false, mark = false;
    for (size_t k = i + 1; k < close; k++) { space |= u_space(c[k]); mark |= c[k] == ':' || c[k] == '@'; }
    push(x, i, close + 1, !space && mark ? YC_TOK_LINK : YC_TOK_TAG);
    return close + 1;
}

static bool p_url_char(uint32_t c) { return !u_space(c) && c != '<'; }

static size_t bare_url(lexer *x, size_t i) {
    const uint32_t *c = x->c;
    if (i > 0 && u_alnum(c[i - 1])) return NONE;
    if (!starts_with(c, x->n, i, "https://") && !starts_with(c, x->n, i, "http://") && !starts_with(c, x->n, i, "www.")) return NONE;
    size_t end = scan(c, x->n, i, p_url_char);
    while (end > i && in_str(".,:;!?)*_", c[end - 1])) end--;
    push(x, i, end, YC_TOK_LINK);
    return end;
}

static size_t markdown_inline(lexer *x, size_t i) {
    uint32_t ch = x->c[i];
    switch (ch) {
    case '`': return code_span(x, i);
    case '\\': return has(x, i + 1) && a_punct(x->c[i + 1]) ? i + 2 : NONE;
    case '*': case '_': case '~': return emphasis(x, i);
    case '=': return highlight(x, i);
    case '[': return link(x, i, i);
    case '!': return at(x, i + 1) == '[' ? link(x, i, i + 1) : NONE;
    case '<': return angle(x, i);
    case 'h': case 'w': return bare_url(x, i);
    case '|':
        if (!x->table_row) return NONE;
        push(x, i, i + 1, YC_TOK_KEYWORD);
        return i + 1;
    default: return NONE;
    }
}

/* ---- data: YAML block scalars, section headers, keys ---- */

static bool p_blockscalar_ind(uint32_t c) { return c == '-' || c == '+' || u_digit(c); }

static bool block_scalar_start(const lexer *x, uint8_t *key_col) {
    const uint32_t *c = x->c;
    size_t n = x->n, end = n;
    for (size_t k = 1; k < n; k++) if (c[k] == '#' && u_space(c[k - 1])) { end = k; break; }
    size_t e = NONE;
    for (size_t k = end; k > 0; k--) if (!u_space(c[k - 1])) { e = k; break; }
    if (e == NONE) return false;
    size_t ind = NONE;
    for (size_t k = e; k > 0; k--) if (!p_blockscalar_ind(c[k - 1])) { ind = k - 1; break; }
    if (ind == NONE || !(c[ind] == '|' || c[ind] == '>')) return false;
    size_t before = NONE;
    for (size_t k = ind; k > 0; k--) if (!u_space(c[k - 1])) { before = k - 1; break; }
    size_t column = scan(c, n, 0, p_spacechar), dash = NONE;
    while (at(x, column) == '-' && has(x, column + 1) && u_space(c[column + 1])) { dash = column; column = scan(c, n, column + 1, p_spacechar); }
    size_t k;
    if (before == NONE) k = 0;
    else if (c[before] == ':' && before >= column) k = column;
    else if (c[before] == '-') { if (dash == NONE) return false; k = dash; }
    else return false;
    if (k > 255) return false;
    *key_col = (uint8_t)k;
    return true;
}

static res block_scalar_line(lexer *x, uint8_t key_col) {
    size_t first = NONE;
    for (size_t k = 0; k < x->n; k++) if (!u_space(x->c[k])) { first = k; break; }
    if (first == NONE) return stop(ls(YC_LS_BLOCK_SCALAR, key_col, 0));
    if (first > key_col) { push(x, first, x->n, YC_TOK_STRING); return stop(ls(YC_LS_BLOCK_SCALAR, key_col, 0)); }
    return go(0);
}

static size_t section_header(lexer *x) {
    const uint32_t *c = x->c;
    size_t n = x->n, start = scan(c, n, 0, p_space);
    if (at(x, start) != '[') return NONE;
    size_t close = NONE;
    for (size_t k = start; k < n; k++) if (c[k] == ']') { close = k; break; }
    if (close == NONE) return NONE;
    size_t end = close;
    while (end < n && c[end] == ']') end++;
    for (size_t k = start; k < end; k++)
        if (!(is_name(c[k]) || in_str("[].-\"' /:", c[k]))) return NONE;
    size_t rest = scan(c, n, end, p_space);
    if (rest < n && !at_line_comment(x, rest)) return NONE;
    push(x, start, end, YC_TOK_HEADING);
    return end;
}

static size_t key(lexer *x) {
    const uint32_t *c = x->c;
    size_t n = x->n, i = scan(c, n, 0, p_space);
    while (at(x, i) == '-' && has(x, i + 1) && u_space(c[i + 1])) i = scan(c, n, i + 1, p_space);
    size_t start = i, end;
    if (!has(x, start)) return NONE;
    uint32_t q = c[start];
    if (q == '"' || q == '\'') {
        size_t j = start + 1;
        while (j < n && c[j] != q) j += (q == '"' && c[j] == '\\') ? 2 : 1;
        if (j >= n) return NONE;
        end = j + 1;
    } else if (is_ident(q) || in_str(".-@/%", q)) {
        end = start;
        while (end < n && !u_space(c[end]) && !in_chars(x->L->key_separators, c[end]) && !in_str("\"'()[]{},;#", c[end])) end++;
    } else return NONE;
    size_t sep = scan(c, n, end, p_blank);
    if (!has(x, sep)) return NONE;
    uint32_t s = c[sep];
    if (!in_chars(x->L->key_separators, s)) return NONE;
    bool quoted = q == '"' || q == '\'';
    if (s == ':' && !quoted && has(x, sep + 1) && !u_space(c[sep + 1])) return NONE;
    push(x, start, end, YC_TOK_PROPERTY);
    return end;
}

/* ---- logs ---- */

static const struct { const char *name; int kind; } LEVELS[] = {
    { "TRACE", YC_TOK_COMMENT }, { "VERBOSE", YC_TOK_COMMENT }, { "DEBUG", YC_TOK_BUILTIN }, { "INFO", YC_TOK_INSERTED },
    { "NOTICE", YC_TOK_INSERTED }, { "WARN", YC_TOK_WARNING }, { "WARNING", YC_TOK_WARNING }, { "ERROR", YC_TOK_DELETED },
    { "ERR", YC_TOK_DELETED }, { "FATAL", YC_TOK_DELETED }, { "CRITICAL", YC_TOK_DELETED }, { "CRIT", YC_TOK_DELETED },
    { "SEVERE", YC_TOK_DELETED }, { "PANIC", YC_TOK_DELETED }, { "ALERT", YC_TOK_DELETED }, { "EMERG", YC_TOK_DELETED },
};
static const char *const LEVEL_KEYS[] = { "level", "lvl", "severity", "loglevel", "log_level", NULL };
static const char *const MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec", NULL };
static const char *const UNITS[] = { "ns", "us", "\xc2\xb5s", "ms", "s", "m", "h", "d", "b", "kb", "mb", "gb", "tb", "kib", "mib", "gib",
                                     "tib", "hz", "khz", "mhz", "%", NULL };

typedef struct { const uint32_t *c; size_t n; } line_ref;

static bool is_word(uint32_t c) { return u_alnum(c) || c == '_'; }
static uint32_t lat(line_ref l, size_t k) { return k < l.n ? l.c[k] : 0; }
static bool lhas(line_ref l, size_t k) { return k < l.n; }
static size_t word_end(line_ref l, size_t i) { while (i < l.n && is_word(l.c[i])) i++; return i; }
static size_t digits_end(line_ref l, size_t i) { while (i < l.n && u_digit(l.c[i])) i++; return i; }
static bool ends(line_ref l, size_t i) { return !lhas(l, i) || !is_word(l.c[i]); }
static size_t fixed_digits(line_ref l, size_t i, size_t count) { return digits_end(l, i) == i + count ? i + count : NONE; }
static bool month_at(line_ref l, size_t i) {
    for (const char *const *m = MONTHS; *m; m++) if (starts_with(l.c, l.n, i, *m)) return true;
    return false;
}

static size_t string_end(line_ref l, size_t i, uint32_t quote) {
    bool apos = quote == '\'';
    if (apos && i > 0 && is_word(l.c[i - 1])) return NONE;
    for (size_t j = i + 1; j < l.n; j++) {
        uint32_t ch = l.c[j];
        if (ch == '\\') { j++; continue; }
        if (ch == quote && !(apos && !ends(l, j + 1))) return j > i + 1 ? j + 1 : NONE;
    }
    return NONE;
}

static size_t zone_end(line_ref l, size_t i) {
    if (!lhas(l, i)) return NONE;
    uint32_t ch = l.c[i];
    if (ch == 'Z') return i + 1;
    if (ch == '+' || ch == '-') {
        size_t hours = fixed_digits(l, i + 1, 2);
        if (hours == NONE) hours = fixed_digits(l, i + 1, 4);
        if (hours == NONE) return NONE;
        if (lat(l, hours) == ':') { size_t m = fixed_digits(l, hours + 1, 2); return m == NONE ? hours : m; }
        return hours;
    }
    return NONE;
}

static size_t time_end(line_ref l, size_t i) {
    size_t end = fixed_digits(l, i, 2);
    if (end == NONE) return NONE;
    for (int k = 0; k < 2; k++) {
        if (lat(l, end) != ':') return NONE;
        end = fixed_digits(l, end + 1, 2);
        if (end == NONE) return NONE;
    }
    if ((lat(l, end) == '.' || lat(l, end) == ',') && u_digit(lat(l, end + 1))) end = digits_end(l, end + 1);
    size_t z = zone_end(l, end);
    return z == NONE ? end : z;
}

static size_t timestamp_end(line_ref l, size_t i) {
    size_t end = NONE, year = fixed_digits(l, i, 4);
    uint32_t sep = year != NONE ? lat(l, year) : 0;
    size_t month = (sep == '-' || sep == '/') ? fixed_digits(l, year + 1, 2) : NONE;
    size_t day = month != NONE && lat(l, month) == sep ? fixed_digits(l, month + 1, 2) : NONE;
    if (day != NONE) {
        uint32_t d = lat(l, day);
        if (d == 'T' || d == ' ' || d == '_') { size_t t = time_end(l, day + 1); end = t == NONE ? day : t; }
        else end = day;
    } else {
        size_t dd = fixed_digits(l, i, 2), yy, t;
        if (dd != NONE && lat(l, dd) == '/' && month_at(l, dd + 1) && lat(l, dd + 4) == '/' && (yy = fixed_digits(l, dd + 5, 4)) != NONE &&
            lat(l, yy) == ':' && (t = time_end(l, yy + 1)) != NONE) {
            if (lat(l, t) == ' ') { size_t z = zone_end(l, t + 1); end = z == NONE ? t : z; }
            else end = t;
        } else {
            end = time_end(l, i);
            if (end == NONE) return NONE;
        }
    }
    return ends(l, end) ? end : NONE;
}

static size_t ip_end(line_ref l, size_t i) {
    size_t end = i;
    for (int g = 0; g < 4; g++) {
        if (g > 0) { if (lat(l, end) != '.') return NONE; end++; }
        size_t s = digits_end(l, end);
        if (s - end < 1 || s - end > 3) return NONE;
        unsigned v = 0;
        for (size_t k = end; k < s; k++) v = v * 10 + (l.c[k] - '0');
        if (v > 255) return NONE;
        end = s;
    }
    bool longer = lat(l, end) == '.' && !ends(l, end + 1);
    if (longer || !ends(l, end)) return NONE;
    if (lat(l, end) == ':' || lat(l, end) == '/') {
        size_t suffix = digits_end(l, end + 1);
        if (suffix > end + 1 && ends(l, suffix)) end = suffix;
    }
    return end;
}

static size_t uuid_end(line_ref l, size_t i) {
    static const size_t lens[5] = { 8, 4, 4, 4, 12 };
    size_t end = i;
    for (int g = 0; g < 5; g++) {
        if (g > 0) { if (lat(l, end) != '-') return NONE; end++; }
        if (end + lens[g] > l.n) return NONE;
        for (size_t k = end; k < end + lens[g]; k++) if (!a_hex(l.c[k])) return NONE;
        end += lens[g];
    }
    return ends(l, end) ? end : NONE;
}

static size_t number_end(line_ref l, size_t i) {
    if (i > 0 && l.c[i - 1] == '.') return NONE;
    if (l.c[i] == '0' && (lat(l, i + 1) == 'x' || lat(l, i + 1) == 'X')) {
        size_t end = i + 2;
        while (end < l.n && a_hex(l.c[end])) end++;
        return end > i + 2 && ends(l, end) ? end : NONE;
    }
    size_t end = digits_end(l, i);
    while (lat(l, end) == '.' && u_digit(lat(l, end + 1))) end = digits_end(l, end + 1);
    if (lat(l, end) == '%') return end + 1;
    size_t unit = end;
    while (unit < l.n && u_alpha(l.c[unit])) unit++;
    if (unit > end && ends(l, unit)) {
        char text[16];
        size_t tn = 0;
        for (size_t k = end; k < unit && tn + 4 < sizeof text; k++) {
            uint32_t ch = l.c[k];
            if (ch < 0x80) text[tn++] = (char)a_lower(ch);
            else if (ch == 0xB5) { text[tn++] = (char)0xC2; text[tn++] = (char)0xB5; }
            else { tn = sizeof text; break; }
        }
        if (tn >= sizeof text) return NONE;
        text[tn] = 0;
        return in_list(UNITS, text) ? unit : NONE;
    }
    return ends(l, end) ? end : NONE;
}

static bool numeric(line_ref l, size_t i, size_t *end, int *kind) {
    size_t e = timestamp_end(l, i);
    if (e != NONE) { *end = e; *kind = YC_TOK_COMMENT; return true; }
    if ((e = uuid_end(l, i)) == NONE && (e = ip_end(l, i)) == NONE && (e = number_end(l, i)) == NONE) return false;
    *end = e;
    *kind = YC_TOK_NUMBER;
    return true;
}

static bool is_path(uint32_t c) { return u_alnum(c) || in_str("_-./\\~+@%", c); }

static size_t path_tail(line_ref l, size_t i) {
    size_t end = i;
    while (end < l.n && is_path(l.c[end])) end++;
    while (end > i && l.c[end - 1] == '.') end--;
    for (int k = 0; k < 2; k++) {
        size_t num = digits_end(l, end + 1);
        if (lat(l, end) != ':' || num == end + 1 || !ends(l, num)) break;
        end = num;
    }
    return end;
}

static size_t path_end(line_ref l, size_t i) {
    size_t root;
    if (l.c[i] == '/') root = i;
    else if (l.c[i] == '~') root = i + 1;
    else { size_t dots = 0; while (i + dots < l.n && l.c[i + dots] == '.') dots++; root = i + (dots < 2 ? dots : 2); }
    if (!lhas(l, root + 1)) return NONE;
    uint32_t first = l.c[root + 1];
    bool bad_before = i > 0 && (is_word(l.c[i - 1]) || in_str("/<.~", l.c[i - 1]));
    if (lat(l, root) != '/' || bad_before || !(u_alnum(first) || first == '_' || first == '.' || first == '~')) return NONE;
    return path_tail(l, root + 1);
}

static size_t url_end(line_ref l, size_t i) {
    size_t scheme = i;
    while (scheme < l.n && (a_alnum(l.c[scheme]) || in_str("+.-", l.c[scheme]))) scheme++;
    if (!starts_with(l.c, l.n, scheme, "://")) return NONE;
    size_t end = scheme + 3;
    while (end < l.n && !(u_space(l.c[end]) || in_str("\"'<>`", l.c[end]))) end++;
    while (end > scheme + 3 && in_str(".,;:!?)]}", l.c[end - 1])) end--;
    return end > scheme + 3 ? end : NONE;
}

static bool after_level_key(line_ref l, size_t i) {
    size_t k = i;
    while (k > 0 && (l.c[k - 1] == ' ' || l.c[k - 1] == '"')) k--;
    if (k == 0 || !(l.c[k - 1] == '=' || l.c[k - 1] == ':')) return false;
    k--;
    while (k > 0 && (l.c[k - 1] == ' ' || l.c[k - 1] == '"')) k--;
    size_t e = k;
    while (k > 0 && is_word(l.c[k - 1])) k--;
    char w[32];
    return ascii_word(l.c + k, e - k, w, true) && in_list(LEVEL_KEYS, w);
}

static int level(line_ref l, size_t i, size_t end) {
    char text[16], upper[16];
    if (end - i >= sizeof text) return -1;
    for (size_t k = i; k < end; k++) {
        if (l.c[k] >= 0x80) return -1;
        text[k - i] = (char)l.c[k];
        upper[k - i] = (char)(l.c[k] >= 'a' && l.c[k] <= 'z' ? l.c[k] - 32 : l.c[k]);
    }
    text[end - i] = upper[end - i] = 0;
    int kind = -1;
    for (size_t k = 0; k < sizeof LEVELS / sizeof LEVELS[0]; k++) if (!strcmp(LEVELS[k].name, upper)) kind = LEVELS[k].kind;
    if (kind < 0) return -1;
    bool bracketed = i > 0 && l.c[i - 1] == '[' && lat(l, end) == ']';
    bool labelled = lat(l, end) == ':' && lat(l, end + 1) != ':';
    return (!strcmp(text, upper) || bracketed || labelled || after_level_key(l, i)) ? kind : -1;
}

static bool ends_with_str(const uint32_t *c, size_t len, const char *s) {
    size_t sl = strlen(s);
    if (len < sl) return false;
    for (size_t k = 0; k < sl; k++) if (c[len - sl + k] != (unsigned char)s[k]) return false;
    return true;
}

static bool eq_str(const uint32_t *c, size_t len, const char *s) { return strlen(s) == len && ends_with_str(c, len, s); }

static bool log_word(line_ref l, size_t i, bool frame, size_t *out, int *kind) {
    size_t end = word_end(l, i);
    if (end == i + 3 && month_at(l, i)) {
        size_t day = i + 3;
        while (day < l.n && l.c[day] == ' ') day++;
        size_t time = digits_end(l, day), t;
        if (day - i - 3 >= 1 && day - i - 3 <= 2 && time - day >= 1 && time - day <= 2 && lat(l, time) == ' ' &&
            (t = time_end(l, time + 1)) != NONE && ends(l, t)) { *out = t; *kind = YC_TOK_COMMENT; return true; }
    }
    size_t e;
    if ((e = url_end(l, i)) != NONE) { *out = e; *kind = YC_TOK_LINK; return true; }
    if (end == i + 1 && a_alpha(l.c[i]) && lat(l, end) == ':' && (lat(l, end + 1) == '\\' || lat(l, end + 1) == '/') &&
        lhas(l, end + 2) && (u_alnum(l.c[end + 2]) || l.c[end + 2] == '_')) { *out = path_tail(l, end + 2); *kind = YC_TOK_LINK; return true; }
    if ((e = uuid_end(l, i)) != NONE) { *out = e; *kind = YC_TOK_NUMBER; return true; }
    int lv = level(l, i, end);
    if (lv >= 0) { *out = end; *kind = lv; return true; }
    const uint32_t *w = l.c + i;
    size_t wl = end - i, marker = NONE;
    if (eq_str(w, wl, "Caused") && starts_with(l.c, l.n, end, " by:")) marker = end + 3;
    else if (eq_str(w, wl, "Traceback") && starts_with(l.c, l.n, end, " (most recent call last)")) marker = end;
    else if (eq_str(w, wl, "panic") && lat(l, end) == ':') marker = end;
    else if (eq_str(w, wl, "panicked") && starts_with(l.c, l.n, end, " at ")) marker = end;
    if (marker != NONE) { *out = marker; *kind = YC_TOK_KEYWORD; return true; }
    size_t dotted = end, last = i;
    while ((lat(l, dotted) == '.' || lat(l, dotted) == '$') && lhas(l, dotted + 1) && is_word(l.c[dotted + 1])) {
        last = dotted + 1;
        dotted = word_end(l, last);
    }
    if (frame && lat(l, dotted) == '(') { *out = dotted; *kind = YC_TOK_FUNCTION; return true; }
    const uint32_t *nm = l.c + last;
    size_t nl = dotted - last;
    bool exception = ends_with_str(nm, nl, "Exception") || (ends_with_str(nm, nl, "Error") && !eq_str(nm, nl, "Error"));
    if (exception && nl && u_upper(nm[0])) { *out = dotted; *kind = YC_TOK_TYPE; return true; }
    size_t k = end;
    while ((lat(l, k) == '.' || lat(l, k) == '-') && lhas(l, k + 1) && is_word(l.c[k + 1])) k = word_end(l, k + 1);
    bool starts = i == 0 || u_space(l.c[i - 1]) || in_str("([{,;|", l.c[i - 1]);
    bool value = lhas(l, k + 1) && !u_space(l.c[k + 1]) && l.c[k + 1] != '=';
    if (starts && lat(l, k) == '=' && value) { *out = k; *kind = YC_TOK_PROPERTY; return true; }
    return false;
}

static yc_line_state log_line(lexer *x) {
    if (!x->tok) return NORMAL;
    line_ref l = { x->c, x->n };
    size_t n = x->n, i = 0;
    while (i < n && u_space(x->c[i])) i++;
    bool frame = i > 0 && starts_with(x->c, n, i, "at ");
    if (frame) { push(x, i, i + 2, YC_TOK_KEYWORD); i += 2; }
    bool quotes = true;
    while (i < n) {
        uint32_t ch = x->c[i];
        size_t end = NONE;
        int kind = -1;
        if (ch == '"') { end = string_end(l, i, '"'); kind = YC_TOK_STRING; }
        else if (ch == '\'' && quotes) {
            end = string_end(l, i, '\'');
            quotes = end != NONE || (i > 0 && is_word(x->c[i - 1]));
            kind = YC_TOK_STRING;
        } else if (ch == '/' || ch == '.' || ch == '~') { end = path_end(l, i); kind = YC_TOK_LINK; }
        else if (u_digit(ch)) { if (!numeric(l, i, &end, &kind)) end = NONE; }
        else if (is_word(ch)) { if (!log_word(l, i, frame, &end, &kind)) end = NONE; }
        if (end != NONE) { push(x, i, end, kind); i = end; }
        else if (is_word(ch)) i = word_end(l, i);
        else i++;
    }
    return NORMAL;
}

/* ---- entry points ---- */

yc_line_state yc_syn_line(const yc_language *l, const uint32_t *chars, size_t n, yc_line_state state, yc_token *tokens, size_t cap,
                          size_t *count) {
    tokbuf t = { tokens, cap, 0 };
    lexer x;
    lexer_init(&x, l, chars, n, &t, 0);
    yc_line_state next = run(&x, state);
    if (count) *count = t.count < cap ? t.count : cap;
    return next;
}

yc_line_state yc_syn_scan(const yc_language *l, const uint32_t *chars, size_t n, yc_line_state state) {
    lexer x;
    lexer_init(&x, l, chars, n, NULL, 0);
    return run(&x, state);
}
