/* The person's language files (syntax/langfile.c, docs/design/editor/custom-syntax.md Y6): any file is
 * read without harm, and a language it makes lexes any text the way fuzz_syntax asks of the built-in
 * ones (tokens inside their line, known kinds, the highlighter's states those of lexing in order).
 *
 * Byte 0 picks how the input is read:
 *   even: the bytes up to the first NUL are one language file, the rest the text;
 *   odd:  a language is put together from the next bytes (a base, each switch on or off, a pick of
 *         delimiters, enums and character sets), so the lexer meets combinations no built-in language
 *         has; the rest is the text. The file made that way still goes through the parser.
 * The text is also lexed as Markdown of the same set with a fence naming the language. */
#include "syntax/syntax.h"
#include "base/util.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *text; size_t len; size_t *starts; size_t nlines; } doc;

static bool read_line(void *user, size_t i, const char **bytes, size_t *len) {
    doc *d = user;
    if (i >= d->nlines) return false;
    size_t s = d->starts[i], e = i + 1 < d->nlines ? d->starts[i + 1] - 1 : d->len;
    *bytes = d->text + s;
    *len = e - s;
    return true;
}

static void lex_all(const yc_language *l, const char *text, size_t n) {
    static uint32_t chars[YC_SYN_MAX_LINE_CHARS + 2];
    static yc_token toks[1024];
    size_t *starts = malloc(sizeof *starts * (n + 2)), nlines = 0;
    yc_line_state *states = malloc(sizeof *states * (n + 2));
    if (!starts || !states) abort();
    yc_line_state st = { 0, 0, 0 };
    for (size_t at = 0;;) {
        starts[nlines] = at;
        states[nlines++] = st;
        const char *nl = memchr(text + at, '\n', n - at);
        size_t end = nl ? (size_t)(nl - text) : n;
        size_t nc = yc_syn_decode(text + at, end - at, chars, NULL, YC_SYN_MAX_LINE_CHARS + 1);
        if (nc <= YC_SYN_MAX_LINE_CHARS) {
            size_t count = 0;
            (void)yc_syn_line(l, chars, nc, st, toks, 1024, &count);
            for (size_t k = 0; k < count; k++)
                if (toks[k].start >= toks[k].end || toks[k].end > nc || toks[k].kind >= YC_TOK_COUNT) abort();
            st = yc_syn_scan(l, chars, nc, st);
        }
        if (!nl) break;
        at = end + 1;
    }
    doc d = { text, n, starts, nlines };
    yc_highlighter *h = yc_highlighter_new(l);
    for (size_t i = 0; i < nlines; i++) {
        yc_line_state got;
        if (yc_highlighter_state_at(h, read_line, &d, nlines, i, nlines + 1, &got) && !yc_syn_state_eq(got, states[i])) abort();
    }
    yc_highlighter_free(h);
    free(starts);
    free(states);
}

/* ---- a language put together from bytes ---- */

static const char *const SWITCHES[] = {
    "ignore_case", "comment_needs_space", "nested_comments", "line_start_comments", "double_quote_string", "triple_quotes",
    "multiline_strings", "single_quote_string", "single_quote_escapes", "doubled_quotes", "apostrophes", "backtick_string",
    "backtick_escapes", "template_interpolation", "regex_literals", "code_tokens", "code_escapes", "decorators",
    "hash_attributes", "hash_lines", "diff_lines", "log_lines", "section_headers", "quoted_keys", "quoted_identifiers",
    "colon_symbols", "prose_quotes", "backslash_commands", "capitalized_types", "macros", "tag_indent",
};
static const char *const BASES[] = { NULL, "c", "python", "lua", "shell", "ruby", "php", "rust", "sql", "yaml", "html", "markdown", "toml", "csharp", "powershell", "nix" };
static const char *const LINE_COMMENTS[] = { "[\"#\"]", "[\"//\"]", "[\"--\", \"//\"]", "[\";\"]", "[\"%\", \"#\"]", "[\"REM\"]", "[\"'\"]", "[]" };
static const char *const BLOCKS[] = { "[[\"/*\", \"*/\"]]", "[[\"(*\", \"*)\"], [\"{-\", \"-}\"]]", "[[\"<!--\", \"-->\"]]", "[[\"#|\", \"|#\"]]", "[[\"\\\"\\\"\\\"\", \"\\\"\\\"\\\"\"]]", "[]" };
static const char *const ESCAPES[] = { "\"\\\\\"", "\"^\"", "\"`\"", "null" };
static const char *const RAW[] = { "none", "rust", "cpp", "swift" };
static const char *const HERE[] = { "none", "shell", "compact", "php" };
static const char *const VARS[] = { "none", "shell", "make", "dollar", "in_strings", "ruby", "batch" };
static const char *const INTERP[] = {
    "null", "{\"open\": \"${\", \"close\": \"}\"}", "{\"open\": \"#{\", \"close\": \"}\", \"single_quotes\": true}",
    "{\"open\": \"\\\\(\", \"close\": \")\"}", "{\"open\": \"{\", \"close\": \"}\", \"prefixes\": [\"f\", \"$\"]}", "{\"open\": \"$(\", \"close\": \")\"}",
};
static const char *const BLOCK_STRINGS[] = {
    "[]", "[{\"open\": \"@\\\"\", \"close\": \"\\\"\", \"interpolate\": false}]", "[{\"open\": \"''\", \"close\": \"''\", \"interpolate\": true}]",
    "[{\"open\": \"<<<\", \"close\": \">>>\", \"interpolate\": true}, {\"open\": \"[=\", \"close\": \"=]\", \"interpolate\": false}]",
};
static const char *const STRS[] = { "null", "\"--\"", "\"#\"", "\"\\\\\\\\\"", "\"[\"" };
static const char *const CHARSETS[] = { "\"\"", "\"-\"", "\"$@\"", "\":=\"", "\"{[(\"", "\"?!\"", "\"<>\"", "\"*&%\"" };
static const char *const LISTS[] = { "[\"+\", \"zz\"]", "[\"-\", \"if\", \"def\"]", "[\"rule\", \"when\", \"end\"]", "[\"r\", \"b\", \"rb\"]" };

#define PICK(arr, b) (arr)[(b) % (sizeof (arr) / sizeof (arr)[0])]

/* the language file made of the bytes at p; how many bytes it used */
static size_t made_file(const uint8_t *p, size_t n, char *out, size_t cap) {
    uint8_t b[24] = { 0 };
    size_t used = n < sizeof b ? n : sizeof b;
    memcpy(b, p, used);
    const char *base = PICK(BASES, b[0]);
    size_t at = (size_t)yc_snprintf(out, cap, "{\"id\": \"made\"");
#define ADD(...) at += (size_t)yc_snprintf(out + at, cap - at, __VA_ARGS__)
    if (base) ADD(", \"base\": \"%s\"", base);
    ADD(", \"extensions\": [\"made\"]");
    uint32_t bits = (uint32_t)b[1] | (uint32_t)b[2] << 8 | (uint32_t)b[3] << 16 | (uint32_t)b[4] << 24;
    for (size_t i = 0; i < sizeof SWITCHES / sizeof SWITCHES[0]; i++)
        if (b[5] & 1u << (i % 8)) ADD(", \"%s\": %s", SWITCHES[i], bits >> i & 1 ? "true" : "false");
    if (b[6] & 1) ADD(", \"line_comments\": %s", PICK(LINE_COMMENTS, b[7]));
    if (b[6] & 2) ADD(", \"block_comments\": %s", PICK(BLOCKS, b[8]));
    if (b[6] & 4) ADD(", \"escape_char\": %s", PICK(ESCAPES, b[9]));
    if (b[6] & 8) ADD(", \"raw_strings\": \"%s\"", PICK(RAW, b[10]));
    if (b[6] & 16) ADD(", \"heredocs\": \"%s\"", PICK(HERE, b[10] >> 4));
    if (b[6] & 32) ADD(", \"variables\": \"%s\"", PICK(VARS, b[11]));
    if (b[6] & 64) ADD(", \"interpolation\": %s", PICK(INTERP, b[12]));
    if (b[6] & 128) ADD(", \"block_strings\": %s", PICK(BLOCK_STRINGS, b[13]));
    if (b[14] & 1) ADD(", \"long_brackets\": %s", PICK(STRS, b[15]));
    if (b[14] & 2) ADD(", \"line_string\": %s", PICK(STRS, b[15] >> 4));
    if (b[14] & 4) ADD(", \"surround\": %s", PICK(CHARSETS, b[16]));
    if (b[14] & 8) ADD(", \"key_separators\": %s", PICK(CHARSETS, b[17]));
    if (b[14] & 16) ADD(", \"name_chars\": %s", PICK(CHARSETS, b[18]));
    if (b[14] & 32) ADD(", \"name_sigils\": %s, \"name_suffixes\": %s", PICK(CHARSETS, b[19]), PICK(CHARSETS, b[19] >> 4));
    if (b[14] & 64) ADD(", \"keywords\": %s", PICK(LISTS, b[20]));
    if (b[14] & 128) ADD(", \"raw_prefixes\": %s, \"indent_after\": %s", PICK(LISTS, b[21]), PICK(CHARSETS, b[22]));
    ADD("}");
#undef ADD
    return used;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1) return 0;
    const char *file;
    size_t flen;
    const uint8_t *rest;
    static char made[4096];
    if (data[0] & 1) {
        size_t used = made_file(data + 1, size - 1, made, sizeof made);
        file = made;
        flen = strlen(made);
        rest = data + 1 + used;
    } else {
        const uint8_t *nul = memchr(data + 1, 0, size - 1);
        file = (const char *)data + 1;
        flen = nul ? (size_t)(nul - (data + 1)) : size - 1;
        rest = nul ? nul + 1 : data + size;
    }
    const char *text = (const char *)rest;
    size_t n = (size_t)(data + size - rest);

    /* the file twice (the same id twice is an error, not a crash), and a NULL one (too large) */
    const char *names[3] = { "a.json", "b.json", "c.json" };
    const char *texts[3] = { file, file, NULL };
    size_t lens[3] = { flen, flen, 0 };
    yc_syn_report rep;
    yc_syn_set *s = yc_syn_set_build(names, texts, lens, 3, 1, &rep);
    if (rep.n != 3 || rep.files[2].code != YC_SYNF_TOO_LARGE || rep.files[0].code >= YC_SYNF_COUNT) abort();
    if (rep.files[0].code == YC_SYNF_OK && rep.files[1].code != YC_SYNF_DUP) abort();
    const yc_language *l = rep.files[0].code == YC_SYNF_OK ? yc_syn_set_find(s, rep.files[0].id) : NULL;
    if (rep.files[0].code == YC_SYNF_OK && (!l || l->set != s)) abort();
    if (l) {
        lex_all(l, text, n);
        /* the same text in a fence of the set's Markdown */
        char *md = malloc(n + 64);
        if (!md) abort();
        int k = yc_snprintf(md, 64, "```%s\n", l->id);
        memcpy(md + k, text, n);
        lex_all(yc_syn_set_find(s, "markdown"), md, (size_t)k + n);
        free(md);
    }
    yc_syn_set_free(s);
    return 0;
}
