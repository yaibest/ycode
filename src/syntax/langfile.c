/* The person's language files (Y2, Y3: docs/design/editor/custom-syntax.md): a JSON object per
 * file, its keys yc_language's fields, turned into a language set with the built-in languages.
 *
 *   { "id": "mydsl", "name": "My DSL", "base": "lua", "extensions": ["mdsl"],
 *     "keywords": ["rule", "when"], "line_comments": ["--"] }
 *   { "id": "python", "merge": true, "keywords": ["+", "struct"] }        (changes the built-in Python)
 *   { "id": "html", "merge": true, "extensions": ["+", "tpl"] }           (only a file name)
 *
 * id: [a-z0-9_-], at most 32 bytes; a built-in one only with "merge": true. base: the built-in
 * language a new one starts from (else from plain text). A list replaces the one it inherits; one
 * whose first entry is "+" adds to it, "-" takes its entries out of it. The fields that tie
 * embedded languages in (markdown, markup, script_tags, stylesheet, block_scalars,
 * percent_literals) come only from the base. An unknown key is an error, so a misspelt one is
 * seen. Comments and trailing commas are allowed.
 *
 * Pure: bytes in, a set out (no files, no threads); the same files give the same set. Everything
 * a set holds is in its chunks, freed at once. Combinations the lexer was never made for (empty
 * delimiters, a letter as the escape) are refused here, not left to the lexer (fuzz_synlang). */
#include "syntax/langset.h"
#include "base/util.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

extern const yc_language *const YC_SYN_LANGUAGES[];
extern const int YC_SYN_LANGUAGE_COUNT;
extern const yc_language *const YC_SYN_PLAIN_LANGUAGE;

#define DELIM_MAX 16          /* bytes of a delimiter (a comment's or a string's ends, a prefix) */
#define CHARS_MAX 32          /* characters of a character set */
#define PAIRS_MAX 8           /* block comments: the state keeps the index in 3 bits when embedded */
#define BLOCKS_MAX 15         /* block strings: in 4 bits */
#define PREFIXES_MAX 32       /* an interpolation's prefixes */

/* ---- the set's memory: chunks, freed at once ---- */

struct yc_syn_chunk { struct yc_syn_chunk *next; size_t used, cap; double data[]; };

static void *mem(yc_syn_set *s, size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (!s->mem || s->mem->cap - s->mem->used < n) {
        size_t cap = n > 16384 ? n : 16384;
        struct yc_syn_chunk *c = malloc(sizeof *c + cap);
        if (!c) abort();   /* small: fatal when it fails */
        c->next = s->mem;
        c->used = 0;
        c->cap = cap;
        s->mem = c;
    }
    void *p = (char *)s->mem->data + s->mem->used;
    s->mem->used += n;
    memset(p, 0, n);
    return p;
}

static char *mem_str(yc_syn_set *s, const char *str, size_t n) {
    char *p = mem(s, n + 1);
    memcpy(p, str, n);
    p[n] = 0;
    return p;
}

void yc_syn_set_free(yc_syn_set *s) {
    if (!s || s == yc_syn_builtin()) return;
    struct yc_syn_chunk *c = s->mem;
    while (c) { struct yc_syn_chunk *next = c->next; free(c); c = next; }   /* (the set itself is in them) */
}

/* ---- errors ---- */

typedef struct {
    yc_syn_set *set;
    yc_syn_file_result *res;   /* this file's */
    bool failed;
} ctx;

static void fail(ctx *c, yc_synf_code code, const char *field, const char *value, size_t vlen) {
    if (c->failed) return;
    c->failed = true;
    c->res->code = (uint8_t)code;
    yc_snprintf(c->res->field, sizeof c->res->field, "%s", field ? field : "");
    if (value) {
        if (vlen >= sizeof c->res->value) vlen = yc_utf8_cut(value, vlen, sizeof c->res->value - 1);
        memcpy(c->res->value, value, vlen);
        c->res->value[vlen] = 0;
        for (char *p = c->res->value; *p; p++) if ((unsigned char)*p < 0x20) *p = ' ';   /* shown on one line */
    }
}

/* ---- values ---- */

static bool has_nul(yyjson_val *v) { return strlen(yyjson_get_str(v)) != yyjson_get_len(v); }

/* a delimiter or prefix: not empty, at most max bytes, no white space, no NUL */
static const char *delim(ctx *c, const char *field, yyjson_val *v, size_t max) {
    if (!yyjson_is_str(v)) { fail(c, YC_SYNF_TYPE, field, NULL, 0); return NULL; }
    size_t n = yyjson_get_len(v);
    const char *s = yyjson_get_str(v);
    if (!n || has_nul(v)) { fail(c, YC_SYNF_EMPTY, field, NULL, 0); return NULL; }
    if (n > max) { fail(c, YC_SYNF_TOO_LONG, field, s, n); return NULL; }
    for (size_t i = 0; i < n; i++)
        if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') { fail(c, YC_SYNF_VALUE, field, s, n); return NULL; }
    return mem_str(c->set, s, n);
}

/* one character (a code point) */
static bool one_char(const char *s, size_t n, uint32_t *out) {
    const unsigned char *p = (const unsigned char *)s;
    if (!n) return false;
    uint32_t cp;
    size_t k;
    if (p[0] < 0x80) { cp = p[0]; k = 1; }
    else if ((p[0] & 0xE0) == 0xC0) { cp = p[0] & 0x1F; k = 2; }
    else if ((p[0] & 0xF0) == 0xE0) { cp = p[0] & 0x0F; k = 3; }
    else if ((p[0] & 0xF8) == 0xF0) { cp = p[0] & 0x07; k = 4; }
    else return false;
    if (k > n) return false;
    for (size_t i = 1; i < k; i++) cp = cp << 6 | (p[i] & 0x3F);
    *out = cp;
    return k == n && cp != 0;
}

static bool is_ascii_punct(uint32_t c) { return (c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126); }

/* a string of characters, 0 terminated */
static const uint32_t *char_set(ctx *c, const char *field, yyjson_val *v) {
    if (!yyjson_is_str(v)) { fail(c, YC_SYNF_TYPE, field, NULL, 0); return NULL; }
    const char *s = yyjson_get_str(v);
    size_t n = yyjson_get_len(v);
    if (has_nul(v)) { fail(c, YC_SYNF_VALUE, field, NULL, 0); return NULL; }
    uint32_t tmp[CHARS_MAX];
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        size_t w = ((unsigned char)s[i] < 0x80) ? 1 : ((unsigned char)s[i] & 0xE0) == 0xC0 ? 2 : ((unsigned char)s[i] & 0xF0) == 0xE0 ? 3 : 4;
        if (i + w > n || !one_char(s + i, w, &tmp[k < CHARS_MAX ? k : 0])) { fail(c, YC_SYNF_VALUE, field, s, n); return NULL; }
        if (++k > CHARS_MAX) { fail(c, YC_SYNF_TOO_LONG, field, s, n); return NULL; }
        i += w;
    }
    uint32_t *out = mem(c->set, sizeof *out * (k + 1));
    memcpy(out, tmp, sizeof *out * k);
    return out;
}

/* ---- lists of strings: replaced, or "+" added to, or "-" taken from the inherited one ---- */

typedef enum { W_ANY, W_DELIM, W_WORD, W_EXT } word_kind;

static bool word_ok(word_kind k, const char *s, size_t n) {
    if (!n) return false;
    if (k == W_WORD) {   /* the lexer's words: ASCII, at most 24 characters, no space */
        if (n > 24) return false;
        for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] <= 0x20 || (unsigned char)s[i] >= 0x7F) return false;
        return true;
    }
    if (k == W_DELIM || k == W_EXT)
        for (size_t i = 0; i < n; i++) if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r' || (k == W_EXT && s[i] == '/')) return false;
    return true;
}

static const char *const *str_list(ctx *c, const char *field, yyjson_val *v, const char *const *inherited, word_kind kind, bool lower) {
    if (!yyjson_is_arr(v)) { fail(c, YC_SYNF_TYPE, field, NULL, 0); return NULL; }
    size_t total = yyjson_arr_size(v);
    int mode = 0;   /* 0 replace, 1 add, 2 take out */
    size_t from = 0;
    yyjson_val *first = yyjson_arr_get_first(v);
    if (first && yyjson_is_str(first) && yyjson_get_len(first) == 1 && (yyjson_get_str(first)[0] == '+' || yyjson_get_str(first)[0] == '-')) {
        mode = yyjson_get_str(first)[0] == '+' ? 1 : 2;
        from = 1;
    }
    if (total - from > YC_SYN_LIST_MAX) { fail(c, YC_SYNF_TOO_MANY, field, NULL, 0); return NULL; }
    size_t have = 0;
    for (const char *const *p = inherited; mode && p && *p; p++) have++;
    const char **out = mem(c->set, sizeof *out * (have + total + 1));
    size_t n = 0;
    if (mode == 1) for (size_t i = 0; i < have; i++) out[n++] = inherited[i];
    const char **taken = mode == 2 ? mem(c->set, sizeof *taken * (total + 1)) : NULL;
    size_t ntaken = 0;
    for (size_t i = from; i < total; i++) {
        yyjson_val *e = yyjson_arr_get(v, i);
        if (!yyjson_is_str(e)) { fail(c, YC_SYNF_TYPE, field, NULL, 0); return NULL; }
        const char *s = yyjson_get_str(e);
        size_t len = yyjson_get_len(e);
        if (kind == W_EXT) while (len && *s == '.') { s++; len--; }   /* ".foo" as "foo" */
        if (!len || has_nul(e)) { fail(c, YC_SYNF_EMPTY, field, NULL, 0); return NULL; }
        if (len > YC_SYN_STR_MAX) { fail(c, YC_SYNF_TOO_LONG, field, s, len); return NULL; }
        if (!word_ok(kind, s, len)) { fail(c, kind == W_WORD ? YC_SYNF_WORD : YC_SYNF_VALUE, field, s, len); return NULL; }
        char *copy = mem_str(c->set, s, len);
        if (lower) for (char *q = copy; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = (char)(*q + 32);
        if (taken) taken[ntaken++] = copy;
        else out[n++] = copy;
    }
    if (mode == 2) {
        for (size_t i = 0; i < have; i++) {
            bool gone = false;
            for (size_t k = 0; k < ntaken && !gone; k++) gone = !strcmp(inherited[i], taken[k]);
            if (!gone) out[n++] = inherited[i];
        }
    }
    if (n > YC_SYN_LIST_MAX) { fail(c, YC_SYNF_TOO_MANY, field, NULL, 0); return NULL; }
    out[n] = NULL;
    return out;
}

/* ---- the fields ---- */

typedef enum { F_BOOL, F_STRS, F_WORDS, F_EXTS, F_DELIMS, F_STR, F_CHAR, F_CHARS, F_PAIRS, F_RAW, F_HEREDOC, F_VARS, F_INTERP, F_BLOCKS, F_LOCKED } ftype;
typedef struct { const char *key; ftype t; size_t off; } field;

#define FB(k) { #k, F_BOOL, offsetof(yc_language, k) }
#define FL(k) { #k, F_LOCKED, 0 }
static const field FIELDS[] = {
    { "extensions", F_EXTS, offsetof(yc_language, extensions) },
    { "file_names", F_STRS, offsetof(yc_language, file_names) },
    { "name_prefixes", F_STRS, offsetof(yc_language, name_prefixes) },
    { "interpreters", F_DELIMS, offsetof(yc_language, interpreters) },
    { "keywords", F_WORDS, offsetof(yc_language, keywords) },
    { "builtins", F_WORDS, offsetof(yc_language, builtins) },
    FB(ignore_case),
    { "line_comments", F_DELIMS, offsetof(yc_language, line_comments) },
    FB(comment_needs_space),
    { "block_comments", F_PAIRS, offsetof(yc_language, block_comments) },
    FB(nested_comments), FB(line_start_comments), FB(double_quote_string), FB(triple_quotes), FB(multiline_strings),
    FB(single_quote_string), FB(single_quote_escapes),
    { "escape_char", F_CHAR, offsetof(yc_language, escape_char) },
    FB(doubled_quotes), FB(apostrophes), FB(backtick_string), FB(backtick_escapes), FB(template_interpolation),
    { "interpolation", F_INTERP, offsetof(yc_language, interpolation) },
    { "raw_prefixes", F_DELIMS, offsetof(yc_language, raw_prefixes) },
    { "block_strings", F_BLOCKS, offsetof(yc_language, block_strings) },
    { "long_brackets", F_STR, offsetof(yc_language, long_brackets) },
    { "line_string", F_STR, offsetof(yc_language, line_string) },
    FB(regex_literals), FL(markdown), FB(code_tokens),
    { "surround", F_CHARS, offsetof(yc_language, surround) },
    { "raw_strings", F_RAW, offsetof(yc_language, raw_strings) },
    FB(code_escapes),
    { "variables", F_VARS, offsetof(yc_language, variables) },
    { "heredocs", F_HEREDOC, offsetof(yc_language, heredocs) },
    FB(decorators), FB(hash_attributes), FB(hash_lines), FB(diff_lines), FB(log_lines),
    { "key_separators", F_CHARS, offsetof(yc_language, key_separators) },
    FB(section_headers), FB(quoted_keys), FB(quoted_identifiers),
    FL(markup), FL(script_tags), FL(stylesheet), FB(colon_symbols), FL(block_scalars), FB(prose_quotes),
    { "name_chars", F_CHARS, offsetof(yc_language, name_chars) },
    { "name_sigils", F_CHARS, offsetof(yc_language, name_sigils) },
    { "name_suffixes", F_CHARS, offsetof(yc_language, name_suffixes) },
    FL(percent_literals), FB(backslash_commands), FB(capitalized_types), FB(macros),
    { "indent_after", F_CHARS, offsetof(yc_language, indent_after) },
    FB(tag_indent),
    { "indent_unit", F_STR, offsetof(yc_language, indent_unit) },
};
#undef FB
#undef FL

static int enum_of(const char *s, const char *const *names) {
    for (int i = 0; names[i]; i++) if (!strcmp(s, names[i])) return i;
    return -1;
}

static void set_field(ctx *c, yc_language *L, const field *f, yyjson_val *v) {
    char *at = (char *)L + f->off;
    switch (f->t) {
    case F_LOCKED: fail(c, YC_SYNF_LOCKED, f->key, NULL, 0); return;
    case F_BOOL:
        if (!yyjson_is_bool(v)) { fail(c, YC_SYNF_TYPE, f->key, NULL, 0); return; }
        *(bool *)at = yyjson_get_bool(v);
        return;
    case F_STRS: case F_WORDS: case F_EXTS: case F_DELIMS: {
        word_kind k = f->t == F_WORDS ? W_WORD : f->t == F_EXTS ? W_EXT : f->t == F_DELIMS ? W_DELIM : W_ANY;
        const char *const *l = str_list(c, f->key, v, *(const char *const **)at, k, f->t == F_EXTS);
        if (l) *(const char *const **)at = l;
        return;
    }
    case F_STR: {
        if (yyjson_is_null(v)) { *(const char **)at = !strcmp(f->key, "indent_unit") ? "    " : NULL; return; }
        if (!strcmp(f->key, "indent_unit")) {   /* white space only: not a delimiter */
            if (!yyjson_is_str(v)) { fail(c, YC_SYNF_TYPE, f->key, NULL, 0); return; }
            const char *u = yyjson_get_str(v);
            size_t n = yyjson_get_len(v);
            if (!n || n > DELIM_MAX) { fail(c, n ? YC_SYNF_TOO_LONG : YC_SYNF_EMPTY, f->key, NULL, 0); return; }
            for (size_t i = 0; i < n; i++) if (u[i] != ' ' && u[i] != '\t') { fail(c, YC_SYNF_VALUE, f->key, u, n); return; }
            *(const char **)at = mem_str(c->set, u, n);
            return;
        }
        const char *s = delim(c, f->key, v, DELIM_MAX);
        if (s) *(const char **)at = s;
        return;
    }
    case F_CHAR: {
        if (yyjson_is_null(v)) { *(uint32_t *)at = 0; return; }
        uint32_t ch;
        if (!yyjson_is_str(v)) { fail(c, YC_SYNF_TYPE, f->key, NULL, 0); return; }
        if (!one_char(yyjson_get_str(v), yyjson_get_len(v), &ch) || !is_ascii_punct(ch)) {
            fail(c, YC_SYNF_VALUE, f->key, yyjson_get_str(v), yyjson_get_len(v));
            return;
        }
        *(uint32_t *)at = ch;
        return;
    }
    case F_CHARS: {
        const uint32_t *set = char_set(c, f->key, v);
        if (set) *(const uint32_t **)at = set;
        return;
    }
    case F_PAIRS: {
        if (!yyjson_is_arr(v)) { fail(c, YC_SYNF_TYPE, f->key, NULL, 0); return; }
        size_t n = yyjson_arr_size(v);
        if (n > PAIRS_MAX) { fail(c, YC_SYNF_TOO_MANY, f->key, NULL, 0); return; }
        yc_comment_pair *out = mem(c->set, sizeof *out * (n + 1));
        for (size_t i = 0; i < n; i++) {
            yyjson_val *p = yyjson_arr_get(v, i);
            if (!yyjson_is_arr(p) || yyjson_arr_size(p) != 2) { fail(c, YC_SYNF_TYPE, f->key, NULL, 0); return; }
            out[i].open = delim(c, f->key, yyjson_arr_get(p, 0), DELIM_MAX);
            out[i].close = delim(c, f->key, yyjson_arr_get(p, 1), DELIM_MAX);
            if (c->failed) return;
        }
        *(const yc_comment_pair **)at = out;
        return;
    }
    case F_RAW: case F_HEREDOC: case F_VARS: {
        static const char *const raw[] = { "none", "rust", "cpp", "swift", NULL };
        static const char *const here[] = { "none", "shell", "compact", "php", NULL };
        static const char *const vars[] = { "none", "shell", "make", "dollar", "in_strings", "ruby", "batch", NULL };
        const char *const *names = f->t == F_RAW ? raw : f->t == F_HEREDOC ? here : vars;
        int k = yyjson_is_str(v) ? enum_of(yyjson_get_str(v), names) : -1;
        if (!yyjson_is_str(v)) { fail(c, YC_SYNF_TYPE, f->key, NULL, 0); return; }
        if (k < 0) { fail(c, YC_SYNF_VALUE, f->key, yyjson_get_str(v), yyjson_get_len(v)); return; }
        if (f->t == F_RAW) L->raw_strings = (yc_raw_strings)k;
        else if (f->t == F_HEREDOC) L->heredocs = (yc_heredocs)k;
        else L->variables = (yc_variables)k;
        return;
    }
    case F_INTERP: {
        if (yyjson_is_null(v)) { L->interpolation = NULL; return; }
        if (!yyjson_is_obj(v)) { fail(c, YC_SYNF_TYPE, f->key, NULL, 0); return; }
        yc_interpolation *in = mem(c->set, sizeof *in);
        static const char *const no_prefixes[] = { NULL };
        in->prefixes = no_prefixes;
        yyjson_obj_iter it = yyjson_obj_iter_with(v);
        bool open = false, close = false;
        for (yyjson_val *k; (k = yyjson_obj_iter_next(&it)) && !c->failed;) {
            const char *key = yyjson_get_str(k);
            yyjson_val *x = yyjson_obj_iter_get_val(k);
            if (!strcmp(key, "open")) { in->open = delim(c, "interpolation.open", x, 8); open = true; }
            else if (!strcmp(key, "close")) {
                uint32_t ch;
                if (!yyjson_is_str(x) || !one_char(yyjson_get_str(x), yyjson_get_len(x), &ch) || !is_ascii_punct(ch)) {
                    fail(c, YC_SYNF_VALUE, "interpolation.close", yyjson_is_str(x) ? yyjson_get_str(x) : NULL, yyjson_get_len(x));
                    return;
                }
                in->close = ch;
                close = true;
            } else if (!strcmp(key, "prefixes")) {
                if (yyjson_is_arr(x) && yyjson_arr_size(x) > PREFIXES_MAX) { fail(c, YC_SYNF_TOO_MANY, "interpolation.prefixes", NULL, 0); return; }
                const char *const *l = str_list(c, "interpolation.prefixes", x, NULL, W_DELIM, false);
                if (l) in->prefixes = l;
            } else if (!strcmp(key, "single_quotes")) {
                if (!yyjson_is_bool(x)) { fail(c, YC_SYNF_TYPE, "interpolation.single_quotes", NULL, 0); return; }
                in->single_quotes = yyjson_get_bool(x);
            } else fail(c, YC_SYNF_UNKNOWN_KEY, "interpolation", key, yyjson_get_len(k));
        }
        if (!c->failed && (!open || !close)) fail(c, YC_SYNF_EMPTY, !open ? "interpolation.open" : "interpolation.close", NULL, 0);
        if (!c->failed) L->interpolation = in;
        return;
    }
    case F_BLOCKS: {
        if (!yyjson_is_arr(v)) { fail(c, YC_SYNF_TYPE, f->key, NULL, 0); return; }
        size_t n = yyjson_arr_size(v);
        if (n > BLOCKS_MAX) { fail(c, YC_SYNF_TOO_MANY, f->key, NULL, 0); return; }
        yc_block_string *out = mem(c->set, sizeof *out * (n + 1));
        for (size_t i = 0; i < n && !c->failed; i++) {
            yyjson_val *b = yyjson_arr_get(v, i);
            if (!yyjson_is_obj(b)) { fail(c, YC_SYNF_TYPE, f->key, NULL, 0); return; }
            yyjson_obj_iter it = yyjson_obj_iter_with(b);
            for (yyjson_val *k; (k = yyjson_obj_iter_next(&it)) && !c->failed;) {
                const char *key = yyjson_get_str(k);
                yyjson_val *x = yyjson_obj_iter_get_val(k);
                if (!strcmp(key, "open")) out[i].open = delim(c, "block_strings.open", x, DELIM_MAX);
                else if (!strcmp(key, "close")) out[i].close = delim(c, "block_strings.close", x, DELIM_MAX);
                else if (!strcmp(key, "interpolate")) {
                    if (!yyjson_is_bool(x)) { fail(c, YC_SYNF_TYPE, "block_strings.interpolate", NULL, 0); return; }
                    out[i].interpolate = yyjson_get_bool(x);
                } else fail(c, YC_SYNF_UNKNOWN_KEY, "block_strings", key, yyjson_get_len(k));
            }
            if (!c->failed && (!out[i].open || !out[i].close)) fail(c, YC_SYNF_EMPTY, !out[i].open ? "block_strings.open" : "block_strings.close", NULL, 0);
        }
        if (!c->failed) L->block_strings = out;
        return;
    }
    }
}

/* ---- one file ---- */

static const yc_language *builtin_by_id(const char *id) {
    for (int i = 0; i < YC_SYN_LANGUAGE_COUNT; i++) if (!strcmp(YC_SYN_LANGUAGES[i]->id, id)) return YC_SYN_LANGUAGES[i];
    return NULL;
}

static bool id_ok(const char *s, size_t n) {
    if (!n || n > 32) return false;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_' || s[i] == '-')) return false;
    return true;
}

static int line_of(const char *text, size_t pos) {
    int line = 1;
    for (size_t i = 0; i < pos && text[i]; i++) if (text[i] == '\n') line++;
    return line;
}

/* the language of one file, in the set's memory; NULL with res filled when it is not taken.
 * *builtin: the built-in language it changes ("merge"), else NULL */
static yc_language *parse_file(yc_syn_set *set, const char *text, size_t len, yc_syn_file_result *res, const yc_language **builtin) {
    ctx c = { set, res, false };
    *builtin = NULL;
    yyjson_read_err err;
    yyjson_doc *doc = yyjson_read_opts((char *)text, len, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS, NULL, &err);
    yyjson_val *root = doc ? yyjson_doc_get_root(doc) : NULL;
    if (!doc) { fail(&c, YC_SYNF_JSON, NULL, err.msg, strlen(err.msg)); res->line = line_of(text, err.pos < len ? err.pos : len); return NULL; }
    if (!yyjson_is_obj(root)) { fail(&c, YC_SYNF_JSON, NULL, NULL, 0); yyjson_doc_free(doc); return NULL; }

    yyjson_val *id = yyjson_obj_get(root, "id"), *base = yyjson_obj_get(root, "base"), *merge = yyjson_obj_get(root, "merge");
    if (!yyjson_is_str(id) || !id_ok(yyjson_get_str(id), yyjson_get_len(id)) || has_nul(id)) {
        fail(&c, YC_SYNF_ID, "id", yyjson_is_str(id) ? yyjson_get_str(id) : NULL, yyjson_get_len(id));
        yyjson_doc_free(doc);
        return NULL;
    }
    yc_snprintf(res->id, sizeof res->id, "%s", yyjson_get_str(id));
    if (merge && !yyjson_is_bool(merge)) fail(&c, YC_SYNF_TYPE, "merge", NULL, 0);
    bool merging = merge && yyjson_get_bool(merge);
    const yc_language *same = builtin_by_id(res->id), *from = YC_SYN_PLAIN_LANGUAGE;
    if (merging) {
        if (!same) fail(&c, YC_SYNF_MERGE, "id", res->id, strlen(res->id));
        else if (base) fail(&c, YC_SYNF_VALUE, "base", NULL, 0);   /* a change of a built-in language starts from it */
        from = same;
    } else if (same) fail(&c, YC_SYNF_CLASH, "id", res->id, strlen(res->id));
    if (!merging && base) {
        const yc_language *b = yyjson_is_str(base) ? builtin_by_id(yyjson_get_str(base)) : NULL;
        if (!b) fail(&c, YC_SYNF_BASE, "base", yyjson_is_str(base) ? yyjson_get_str(base) : NULL, yyjson_get_len(base));
        else from = b;
    }
    if (c.failed) { yyjson_doc_free(doc); return NULL; }

    yc_language *L = mem(set, sizeof *L);
    *L = *from;
    L->set = set;
    if (!merging) {
        L->id = mem_str(set, res->id, strlen(res->id));
        L->name = L->id;
        /* a new language is not named by its base's file names: those stay the base's */
        static const char *const none[] = { NULL };
        L->extensions = L->file_names = L->name_prefixes = L->interpreters = none;
    }
    bool ignore_case_set = false;
    yyjson_obj_iter it = yyjson_obj_iter_with(root);
    for (yyjson_val *k; (k = yyjson_obj_iter_next(&it)) && !c.failed;) {
        const char *key = yyjson_get_str(k);
        yyjson_val *v = yyjson_obj_iter_get_val(k);
        if (!strcmp(key, "id") || !strcmp(key, "base") || !strcmp(key, "merge")) continue;
        if (!strcmp(key, "name")) {
            if (!yyjson_is_str(v) || !yyjson_get_len(v) || has_nul(v)) { fail(&c, YC_SYNF_TYPE, "name", NULL, 0); break; }
            size_t n = yyjson_get_len(v);
            if (n > YC_SYN_STR_MAX) { fail(&c, YC_SYNF_TOO_LONG, "name", yyjson_get_str(v), n); break; }
            L->name = mem_str(set, yyjson_get_str(v), n);
            continue;
        }
        const field *f = NULL;
        for (size_t i = 0; i < sizeof FIELDS / sizeof FIELDS[0] && !f; i++) if (!strcmp(FIELDS[i].key, key)) f = &FIELDS[i];
        if (!f) { fail(&c, YC_SYNF_UNKNOWN_KEY, NULL, key, yyjson_get_len(k)); break; }
        set_field(&c, L, f, v);
        if (!strcmp(key, "ignore_case")) ignore_case_set = true;
    }
    yyjson_doc_free(doc);
    if (c.failed) return NULL;
    /* the lexer looks words up lowercased when the case is ignored */
    if (L->ignore_case && (ignore_case_set || L->keywords != from->keywords || L->builtins != from->builtins)) {
        const char *const **lists[2] = { &L->keywords, &L->builtins };
        for (int k = 0; k < 2; k++) {
            size_t n = 0;
            for (const char *const *p = *lists[k]; p && *p; p++) n++;
            const char **out = mem(set, sizeof *out * (n + 1));
            for (size_t i = 0; i < n; i++) {
                char *w = mem_str(set, (*lists[k])[i], strlen((*lists[k])[i]));
                for (char *q = w; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = (char)(*q + 32);
                out[i] = w;
            }
            *lists[k] = out;
        }
    }
    *builtin = merging ? same : NULL;
    return L;
}

/* ---- the set ---- */

yc_syn_set *yc_syn_set_build(const char *const *names, const char *const *texts, const size_t *lens, int n, uint64_t version,
                             yc_syn_report *report) {
    yc_syn_set tmp = { 0 };
    yc_syn_set *set = mem(&tmp, sizeof *set);   /* the set lives in its own chunks */
    set->mem = tmp.mem;
    set->version = version;
    if (n > YC_SYN_FILES) n = YC_SYN_FILES;
    if (n < 0) n = 0;
    yc_syn_report scratch;
    yc_syn_report *rep = report ? report : &scratch;
    memset(rep, 0, sizeof *rep);
    rep->n = n;

    int count = YC_SYN_LANGUAGE_COUNT;
    const yc_language **langs = mem(set, sizeof *langs * YC_SYN_LANG_MAX);
    short *order = mem(set, sizeof *order * YC_SYN_LANG_MAX);
    bool *changed = mem(set, sizeof *changed * YC_SYN_LANG_MAX);
    for (int i = 0; i < count; i++) {   /* the built-in ones, each a copy of its own that knows this set */
        yc_language *L = mem(set, sizeof *L);
        *L = *YC_SYN_LANGUAGES[i];
        L->set = set;
        langs[i] = L;
    }
    int nuser = 0, nnew = 0;
    for (int f = 0; f < n; f++) {
        yc_syn_file_result *res = &rep->files[f];
        yc_snprintf(res->file, sizeof res->file, "%s", names && names[f] ? names[f] : "");
        if (!texts || !texts[f]) { res->code = YC_SYNF_TOO_LARGE; continue; }
        size_t len = lens ? lens[f] : strlen(texts[f]);
        if (len > YC_SYN_FILE_BYTES) { res->code = YC_SYNF_TOO_LARGE; continue; }
        const yc_language *builtin;
        yc_language *L = parse_file(set, texts[f], len, res, &builtin);
        if (!L) continue;
        int at = -1;
        for (int i = 0; i < count && at < 0; i++) if (!strcmp(langs[i]->id, L->id)) at = i;
        if (builtin) {   /* replaces the built-in one, at its index; one file each */
            if (at < 0 || changed[at]) { res->code = YC_SYNF_DUP; continue; }
            langs[at] = L;
            changed[at] = true;
            order[nuser++] = (short)at;
            res->changed_builtin = true;
        } else {
            if (at >= 0) { res->code = YC_SYNF_DUP; continue; }
            if (nnew >= YC_SYN_USER_MAX || count >= YC_SYN_LANG_MAX) { res->code = YC_SYNF_FULL; continue; }
            langs[count] = L;
            changed[count] = true;
            order[nuser++] = (short)count;
            count++;
            nnew++;
        }
        res->code = YC_SYNF_OK;
    }
    /* the person's in file order (names sorted by the caller), then the built-in ones in theirs */
    int k = nuser;
    for (int i = 0; i < count; i++) if (!changed[i]) order[k++] = (short)i;
    set->count = count;
    set->langs = langs;
    set->order = order;
    set->nuser = nuser;
    return set;
}
