/* Syntax colors without a parser: each language is a table of rules, a line
 * is cut into tokens by them, and what crosses a line break (block comments,
 * multi-line strings, here documents, embedded code) is carried in a four
 * byte state at the start of the next line. A highlighter keeps those states
 * per line, drops them from an edited line on, and works out only as far as
 * the lines in view, a bounded number of lines per frame.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-syntax,
 * Apache-2.0. Modified: C; lines are handed in as code points (yc_syn_decode)
 * and tokens come back in code point offsets, as in Winc; yc_syn_spans turns
 * them into byte ranges. No CUI and no core here. */
#ifndef YC_SYNTAX_H
#define YC_SYNTAX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Lines longer than this many characters are cut for drawing and coloring. */
#define YC_SYN_MAX_LINE_CHARS 10000

typedef enum {
    YC_TOK_TEXT, YC_TOK_KEYWORD, YC_TOK_BUILTIN, YC_TOK_TYPE, YC_TOK_STRING, YC_TOK_ESCAPE, YC_TOK_NUMBER,
    YC_TOK_COMMENT, YC_TOK_FUNCTION, YC_TOK_DECORATOR, YC_TOK_PROPERTY, YC_TOK_VARIABLE, YC_TOK_TAG,
    YC_TOK_ATTRIBUTE, YC_TOK_HEADING, YC_TOK_EMPHASIS, YC_TOK_STRONG, YC_TOK_LINK, YC_TOK_INSERTED,
    YC_TOK_DELETED, YC_TOK_WARNING, YC_TOK_COUNT
} yc_tok_kind;

typedef struct { uint32_t start, end; uint8_t kind; } yc_token;   /* code point offsets in the line, end exclusive */

/* What is open at the start of a line. */
typedef enum {
    YC_LS_NORMAL = 0, YC_LS_BLOCK_COMMENT, YC_LS_TRIPLE_DOUBLE, YC_LS_TRIPLE_SINGLE, YC_LS_BACKTICK, YC_LS_DOUBLE_QUOTE,
    YC_LS_SINGLE_QUOTE, YC_LS_RAW0, YC_LS_RAW1, YC_LS_RAW2, YC_LS_FENCE, YC_LS_CPP_RAW, YC_LS_HEREDOC, YC_LS_LONG_STRING,
    YC_LS_LONG_COMMENT, YC_LS_BLOCK_STRING, YC_LS_PERCENT, YC_LS_TAG, YC_LS_EMBEDDED, YC_LS_STYLE_VALUE, YC_LS_BLOCK_SCALAR
} yc_ls_tag;

/* tag and its data: BLOCK_COMMENT a = index, b = depth; FENCE a = tilde, b = language << 8 | inner;
 * CPP_RAW, HEREDOC b; LONG_*, BLOCK_STRING, TAG, BLOCK_SCALAR a; PERCENT a = open, b = depth;
 * EMBEDDED a = script, b = inner */
typedef struct { uint8_t tag, a; uint16_t b; } yc_line_state;

typedef enum { YC_RAW_NONE, YC_RAW_RUST, YC_RAW_CPP, YC_RAW_SWIFT } yc_raw_strings;
typedef enum { YC_HEREDOC_NONE, YC_HEREDOC_SHELL, YC_HEREDOC_COMPACT, YC_HEREDOC_PHP } yc_heredocs;
typedef enum { YC_MARKUP_NONE, YC_MARKUP_XML, YC_MARKUP_HTML } yc_markup;
typedef enum { YC_VARS_NONE, YC_VARS_SHELL, YC_VARS_MAKE, YC_VARS_DOLLAR, YC_VARS_IN_STRINGS, YC_VARS_RUBY, YC_VARS_BATCH } yc_variables;

typedef struct { const char *open; uint32_t close; const char *const *prefixes; bool single_quotes; } yc_interpolation;
typedef struct { const char *open, *close; bool interpolate; } yc_block_string;
typedef struct { const char *open, *close; } yc_comment_pair;

/* A language's rules. Lists end with NULL (strings) or 0 (characters, comment pairs with open NULL). */
typedef struct yc_language {
    const char *id, *name;
    const char *const *extensions, *const *file_names, *const *name_prefixes, *const *interpreters;
    const char *const *keywords, *const *builtins;
    bool ignore_case;
    const char *const *line_comments;
    bool comment_needs_space;
    const yc_comment_pair *block_comments;
    bool nested_comments, line_start_comments, double_quote_string, triple_quotes, multiline_strings;
    bool single_quote_string, single_quote_escapes;
    uint32_t escape_char;
    bool doubled_quotes, apostrophes, backtick_string, backtick_escapes, template_interpolation;
    const yc_interpolation *interpolation;
    const char *const *raw_prefixes;
    const yc_block_string *block_strings;
    const char *long_brackets, *line_string;
    bool regex_literals, markdown, code_tokens;
    const uint32_t *surround;
    yc_raw_strings raw_strings;
    bool code_escapes;
    yc_variables variables;
    yc_heredocs heredocs;
    bool decorators, hash_attributes, hash_lines, diff_lines, log_lines;
    const uint32_t *key_separators;
    bool section_headers, quoted_keys, quoted_identifiers;
    yc_markup markup;
    const char *const *script_tags;
    bool stylesheet, colon_symbols, block_scalars, prose_quotes;
    const uint32_t *name_chars, *name_sigils, *name_suffixes;
    bool percent_literals, backslash_commands, capitalized_types, macros;
    const uint32_t *indent_after;
    bool tag_indent;
    const char *indent_unit;
    const struct yc_syn_set *set;   /* Y3: the set it belongs to, where its fences and embedded code find their languages; NULL: the built-in one */
} yc_language;

/* ---- languages (lang.c) ---- */

int yc_syn_language_count(void);
const yc_language *yc_syn_language_at(int i);
const yc_language *yc_syn_find(const char *key);                 /* by id or name, any case; NULL when unknown */
const yc_language *yc_syn_detect(const char *file_name);          /* by file name; plain text when unknown */
const yc_language *yc_syn_detect_first_line(const char *file_name, const char *first_line);   /* also #! */
const yc_language *yc_syn_plain(void);
int yc_syn_fence_language(const uint32_t *info, size_t n);       /* a Markdown fence's info string; -1 none */
const yc_language *yc_syn_embedded(bool script);                  /* HTML: <script> as TypeScript, <style> as SCSS */

/* names (lang.c): languages that share names (C and C++, JS and HTML...); a name's bytes;
 * the name at or just before byte at of s, sigils and suffixes included */
bool yc_syn_is_related(const yc_language *a, const yc_language *b);
bool yc_syn_is_name_char(const yc_language *l, unsigned char c);
bool yc_syn_is_name(const yc_language *l, const char *w, size_t n);
bool yc_syn_name_range(const yc_language *l, const char *s, size_t n, size_t at, size_t *start, size_t *end);

/* ---- language sets (langset.c, langfile.c): the built-in languages and the person's own (Y3,
 * docs/design/editor/custom-syntax.md) ----
 *
 * A set is read only once built. NULL stands for the built-in set everywhere. The person's
 * languages (new ones, and built-in ones a file changed) are looked at first when a file name,
 * a #! line or a fence names a language; the built-in ones after, in their own order. A
 * language of a set carries it (yc_language.set): its fences and embedded code look there. */

#define YC_SYN_LANG_MAX 255      /* languages in a set: a fence keeps one's index in a byte, 0xFF for none */
#define YC_SYN_USER_MAX 64       /* new languages of the person's files (changing a built-in one takes none); past it: an error */
#define YC_SYN_FILES 64          /* language files read; past it: not read, counted ("more") */
#define YC_SYN_FILE_BYTES (64u << 10)   /* a larger file: not read (an error) */
#define YC_SYN_LIST_MAX 512      /* entries of a list (keywords...): past it, an error */
#define YC_SYN_STR_MAX 64        /* bytes of a string (a keyword at most 24 characters, the lexer's words) */

typedef struct yc_syn_set yc_syn_set;

const yc_syn_set *yc_syn_builtin(void);
int yc_syn_set_count(const yc_syn_set *s);
const yc_language *yc_syn_set_at(const yc_syn_set *s, int i);
const yc_language *yc_syn_set_find(const yc_syn_set *s, const char *key);
/* by file name, then (first_line may be NULL) by a #! line; plain text when unknown */
const yc_language *yc_syn_set_detect(const yc_syn_set *s, const char *file_name, const char *first_line);
int yc_syn_set_fence_language(const yc_syn_set *s, const uint32_t *info, size_t n);   /* an index, -1 none */
const yc_language *yc_syn_set_embedded(const yc_syn_set *s, bool script);
bool yc_syn_set_is_user(const yc_syn_set *s, const yc_language *l);   /* new or changed by the person's file */
uint64_t yc_syn_set_version(const yc_syn_set *s);                    /* what yc_syn_set_build was given; 0 built-in */
bool yc_syn_is_plain(const yc_language *l);                           /* plain text (in any set), or NULL */

/* What became of each language file. Codes, not words: the UI says them in the person's language. */
typedef enum {
    YC_SYNF_OK, YC_SYNF_TOO_LARGE, YC_SYNF_JSON, YC_SYNF_ID, YC_SYNF_UNKNOWN_KEY, YC_SYNF_TYPE, YC_SYNF_LOCKED,
    YC_SYNF_TOO_MANY, YC_SYNF_TOO_LONG, YC_SYNF_EMPTY, YC_SYNF_WORD, YC_SYNF_BASE, YC_SYNF_CLASH, YC_SYNF_MERGE,
    YC_SYNF_DUP, YC_SYNF_FULL, YC_SYNF_VALUE, YC_SYNF_COUNT
} yc_synf_code;
typedef struct yc_syn_file_result {
    char file[96];          /* its name (cut) */
    char id[40];            /* the language's id when it had one */
    uint8_t code;           /* yc_synf_code */
    bool changed_builtin;   /* loaded, and it changes a built-in language */
    char field[40];         /* the field at fault; "" none */
    char value[48];         /* the value at fault, cut; "" none */
    int line;               /* a JSON error's line (1 based); 0 none */
} yc_syn_file_result;
typedef struct { yc_syn_file_result files[YC_SYN_FILES]; int n; } yc_syn_report;

/* A set of the built-in languages and n files (names and bytes; a NULL text: too large).
 * Pure: the same files give the same set, on any thread. report may be NULL. Never NULL. */
yc_syn_set *yc_syn_set_build(const char *const *names, const char *const *texts, const size_t *lens, int n, uint64_t version,
                             yc_syn_report *report);
void yc_syn_set_free(yc_syn_set *s);   /* NULL and the built-in one: nothing */

/* ---- lexing (lexer.c) ---- */

/* Tokens of one line of n code points that starts in state; returns the
 * state the next line starts in. tokens gets at most cap, sorted. */
yc_line_state yc_syn_line(const yc_language *l, const uint32_t *chars, size_t n, yc_line_state state,
                          yc_token *tokens, size_t cap, size_t *count);
/* Only the next line's state: no tokens, no keyword lookups. */
yc_line_state yc_syn_scan(const yc_language *l, const uint32_t *chars, size_t n, yc_line_state state);
bool yc_syn_state_eq(yc_line_state a, yc_line_state b);
const yc_language *yc_syn_state_language(yc_line_state s);       /* the embedded language a line starts in, or NULL */

/* UTF-8 to code points (invalid bytes become U+FFFD, one each); returns how
 * many were written. offsets (may be NULL) gets each code point's byte offset
 * and one more for the end. */
size_t yc_syn_decode(const char *s, size_t len, uint32_t *out, uint32_t *offsets, size_t cap);

/* ---- per document (highlighter.c) ---- */

typedef struct yc_highlighter yc_highlighter;
/* Reads line i (0 based) of the document: its bytes, without the line break; false past the end. */
typedef bool (*yc_syn_line_fn)(void *user, size_t i, const char **bytes, size_t *len);

yc_highlighter *yc_highlighter_new(const yc_language *l);
void yc_highlighter_free(yc_highlighter *h);
const yc_language *yc_highlighter_language(const yc_highlighter *h);
void yc_highlighter_invalidate_from(yc_highlighter *h, size_t line);   /* after an edit on that line */
/* The state at the start of line `line`, working on from the last known line
 * at most `budget` lines; false when it did not get there (draw that line
 * from NORMAL and ask again next frame). */
bool yc_highlighter_state_at(yc_highlighter *h, yc_syn_line_fn read, void *user, size_t nlines, size_t line, size_t budget,
                             yc_line_state *out);
/* For huge files: the state worked out from `lookback` lines before `line`
 * as if NORMAL there; wrong only for comments or strings longer than that. */
yc_line_state yc_highlighter_state_near(yc_highlighter *h, yc_syn_line_fn read, void *user, size_t line, size_t lookback);

#endif
