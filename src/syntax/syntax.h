/* Syntax colors without a parser: each language is a table of rules, a line
 * is cut into tokens by them, and what crosses a line break (block comments,
 * multi-line strings, here documents, embedded code) is carried in a four
 * byte state at the start of the next line. A highlighter keeps those states
 * per line, drops them from an edited line on, and works out only as far as
 * the lines in view, a bounded number of lines per frame.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-syntax,
 * Apache-2.0. Modified: C; lines are handed in as code points (yb_syn_decode)
 * and tokens come back in code point offsets, as in Winc; yc_syn_spans turns
 * them into byte ranges. No CUI and no core here. */
#ifndef YB_SYNTAX_H
#define YB_SYNTAX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Lines longer than this many characters are cut for drawing and coloring. */
#define YB_SYN_MAX_LINE_CHARS 10000

typedef enum {
    YB_TOK_TEXT, YB_TOK_KEYWORD, YB_TOK_BUILTIN, YB_TOK_TYPE, YB_TOK_STRING, YB_TOK_ESCAPE, YB_TOK_NUMBER,
    YB_TOK_COMMENT, YB_TOK_FUNCTION, YB_TOK_DECORATOR, YB_TOK_PROPERTY, YB_TOK_VARIABLE, YB_TOK_TAG,
    YB_TOK_ATTRIBUTE, YB_TOK_HEADING, YB_TOK_EMPHASIS, YB_TOK_STRONG, YB_TOK_LINK, YB_TOK_INSERTED,
    YB_TOK_DELETED, YB_TOK_WARNING, YB_TOK_COUNT
} yb_tok_kind;

typedef struct { uint32_t start, end; uint8_t kind; } yb_token;   /* code point offsets in the line, end exclusive */

/* What is open at the start of a line. */
typedef enum {
    YB_LS_NORMAL = 0, YB_LS_BLOCK_COMMENT, YB_LS_TRIPLE_DOUBLE, YB_LS_TRIPLE_SINGLE, YB_LS_BACKTICK, YB_LS_DOUBLE_QUOTE,
    YB_LS_SINGLE_QUOTE, YB_LS_RAW0, YB_LS_RAW1, YB_LS_RAW2, YB_LS_FENCE, YB_LS_CPP_RAW, YB_LS_HEREDOC, YB_LS_LONG_STRING,
    YB_LS_LONG_COMMENT, YB_LS_BLOCK_STRING, YB_LS_PERCENT, YB_LS_TAG, YB_LS_EMBEDDED, YB_LS_STYLE_VALUE, YB_LS_BLOCK_SCALAR
} yb_ls_tag;

/* tag and its data: BLOCK_COMMENT a = index, b = depth; FENCE a = tilde, b = language << 8 | inner;
 * CPP_RAW, HEREDOC b; LONG_*, BLOCK_STRING, TAG, BLOCK_SCALAR a; PERCENT a = open, b = depth;
 * EMBEDDED a = script, b = inner */
typedef struct { uint8_t tag, a; uint16_t b; } yb_line_state;

typedef enum { YB_RAW_NONE, YB_RAW_RUST, YB_RAW_CPP, YB_RAW_SWIFT } yb_raw_strings;
typedef enum { YB_HEREDOC_NONE, YB_HEREDOC_SHELL, YB_HEREDOC_COMPACT, YB_HEREDOC_PHP } yb_heredocs;
typedef enum { YB_MARKUP_NONE, YB_MARKUP_XML, YB_MARKUP_HTML } yb_markup;
typedef enum { YB_VARS_NONE, YB_VARS_SHELL, YB_VARS_MAKE, YB_VARS_DOLLAR, YB_VARS_IN_STRINGS, YB_VARS_RUBY, YB_VARS_BATCH } yb_variables;

typedef struct { const char *open; uint32_t close; const char *const *prefixes; bool single_quotes; } yb_interpolation;
typedef struct { const char *open, *close; bool interpolate; } yb_block_string;
typedef struct { const char *open, *close; } yb_comment_pair;

/* A language's rules. Lists end with NULL (strings) or 0 (characters, comment pairs with open NULL). */
typedef struct yb_language {
    const char *id, *name;
    const char *const *extensions, *const *file_names, *const *name_prefixes, *const *interpreters;
    const char *const *keywords, *const *builtins;
    bool ignore_case;
    const char *const *line_comments;
    bool comment_needs_space;
    const yb_comment_pair *block_comments;
    bool nested_comments, line_start_comments, double_quote_string, triple_quotes, multiline_strings;
    bool single_quote_string, single_quote_escapes;
    uint32_t escape_char;
    bool doubled_quotes, apostrophes, backtick_string, backtick_escapes, template_interpolation;
    const yb_interpolation *interpolation;
    const char *const *raw_prefixes;
    const yb_block_string *block_strings;
    const char *long_brackets, *line_string;
    bool regex_literals, markdown, code_tokens;
    const uint32_t *surround;
    yb_raw_strings raw_strings;
    bool code_escapes;
    yb_variables variables;
    yb_heredocs heredocs;
    bool decorators, hash_attributes, hash_lines, diff_lines, log_lines;
    const uint32_t *key_separators;
    bool section_headers, quoted_keys, quoted_identifiers;
    yb_markup markup;
    const char *const *script_tags;
    bool stylesheet, colon_symbols, block_scalars, prose_quotes;
    const uint32_t *name_chars, *name_sigils, *name_suffixes;
    bool percent_literals, backslash_commands, capitalized_types, macros;
    const uint32_t *indent_after;
    bool tag_indent;
    const char *indent_unit;
    const struct yb_syn_set *set;   /* Y3: the set it belongs to, where its fences and embedded code find their languages; NULL: the built-in one */
} yb_language;

/* ---- languages (lang.c) ---- */

int yb_syn_language_count(void);
const yb_language *yb_syn_language_at(int i);
const yb_language *yb_syn_find(const char *key);                 /* by id or name, any case; NULL when unknown */
const yb_language *yb_syn_detect(const char *file_name);          /* by file name; plain text when unknown */
const yb_language *yb_syn_detect_first_line(const char *file_name, const char *first_line);   /* also #! */
const yb_language *yb_syn_plain(void);
int yb_syn_fence_language(const uint32_t *info, size_t n);       /* a Markdown fence's info string; -1 none */
const yb_language *yb_syn_embedded(bool script);                  /* HTML: <script> as TypeScript, <style> as SCSS */

/* names (lang.c): languages that share names (C and C++, JS and HTML...); a name's bytes;
 * the name at or just before byte at of s, sigils and suffixes included */
bool yb_syn_is_related(const yb_language *a, const yb_language *b);
bool yb_syn_is_name_char(const yb_language *l, unsigned char c);
bool yb_syn_is_name(const yb_language *l, const char *w, size_t n);
bool yb_syn_name_range(const yb_language *l, const char *s, size_t n, size_t at, size_t *start, size_t *end);

/* ---- language sets (langset.c, langfile.c): the built-in languages and the person's own (Y3,
 * docs/design/editor/custom-syntax.md) ----
 *
 * A set is read only once built. NULL stands for the built-in set everywhere. The person's
 * languages (new ones, and built-in ones a file changed) are looked at first when a file name,
 * a #! line or a fence names a language; the built-in ones after, in their own order. A
 * language of a set carries it (yb_language.set): its fences and embedded code look there. */

#define YB_SYN_LANG_MAX 255      /* languages in a set: a fence keeps one's index in a byte, 0xFF for none */
#define YB_SYN_USER_MAX 64       /* new languages of the person's files (changing a built-in one takes none); past it: an error */
#define YB_SYN_FILES 64          /* language files read; past it: not read, counted ("more") */
#define YB_SYN_FILE_BYTES (64u << 10)   /* a larger file: not read (an error) */
#define YB_SYN_LIST_MAX 512      /* entries of a list (keywords...): past it, an error */
#define YB_SYN_STR_MAX 64        /* bytes of a string (a keyword at most 24 characters, the lexer's words) */

typedef struct yb_syn_set yb_syn_set;

const yb_syn_set *yb_syn_builtin(void);
int yb_syn_set_count(const yb_syn_set *s);
const yb_language *yb_syn_set_at(const yb_syn_set *s, int i);
const yb_language *yb_syn_set_find(const yb_syn_set *s, const char *key);
/* by file name, then (first_line may be NULL) by a #! line; plain text when unknown */
const yb_language *yb_syn_set_detect(const yb_syn_set *s, const char *file_name, const char *first_line);
int yb_syn_set_fence_language(const yb_syn_set *s, const uint32_t *info, size_t n);   /* an index, -1 none */
const yb_language *yb_syn_set_embedded(const yb_syn_set *s, bool script);
bool yb_syn_set_is_user(const yb_syn_set *s, const yb_language *l);   /* new or changed by the person's file */
uint64_t yb_syn_set_version(const yb_syn_set *s);                    /* what yb_syn_set_build was given; 0 built-in */
bool yb_syn_is_plain(const yb_language *l);                           /* plain text (in any set), or NULL */

/* What became of each language file. Codes, not words: the UI says them in the person's language. */
typedef enum {
    YB_SYNF_OK, YB_SYNF_TOO_LARGE, YB_SYNF_JSON, YB_SYNF_ID, YB_SYNF_UNKNOWN_KEY, YB_SYNF_TYPE, YB_SYNF_LOCKED,
    YB_SYNF_TOO_MANY, YB_SYNF_TOO_LONG, YB_SYNF_EMPTY, YB_SYNF_WORD, YB_SYNF_BASE, YB_SYNF_CLASH, YB_SYNF_MERGE,
    YB_SYNF_DUP, YB_SYNF_FULL, YB_SYNF_VALUE, YB_SYNF_COUNT
} yb_synf_code;
typedef struct yb_syn_file_result {
    char file[96];          /* its name (cut) */
    char id[40];            /* the language's id when it had one */
    uint8_t code;           /* yb_synf_code */
    bool changed_builtin;   /* loaded, and it changes a built-in language */
    char field[40];         /* the field at fault; "" none */
    char value[48];         /* the value at fault, cut; "" none */
    int line;               /* a JSON error's line (1 based); 0 none */
} yb_syn_file_result;
typedef struct { yb_syn_file_result files[YB_SYN_FILES]; int n; } yb_syn_report;

/* A set of the built-in languages and n files (names and bytes; a NULL text: too large).
 * Pure: the same files give the same set, on any thread. report may be NULL. Never NULL. */
yb_syn_set *yb_syn_set_build(const char *const *names, const char *const *texts, const size_t *lens, int n, uint64_t version,
                             yb_syn_report *report);
void yb_syn_set_free(yb_syn_set *s);   /* NULL and the built-in one: nothing */

/* ---- lexing (lexer.c) ---- */

/* Tokens of one line of n code points that starts in state; returns the
 * state the next line starts in. tokens gets at most cap, sorted. */
yb_line_state yb_syn_line(const yb_language *l, const uint32_t *chars, size_t n, yb_line_state state,
                          yb_token *tokens, size_t cap, size_t *count);
/* Only the next line's state: no tokens, no keyword lookups. */
yb_line_state yb_syn_scan(const yb_language *l, const uint32_t *chars, size_t n, yb_line_state state);
bool yb_syn_state_eq(yb_line_state a, yb_line_state b);
const yb_language *yb_syn_state_language(yb_line_state s);       /* the embedded language a line starts in, or NULL */

/* UTF-8 to code points (invalid bytes become U+FFFD, one each); returns how
 * many were written. offsets (may be NULL) gets each code point's byte offset
 * and one more for the end. */
size_t yb_syn_decode(const char *s, size_t len, uint32_t *out, uint32_t *offsets, size_t cap);

/* ---- per document (highlighter.c) ---- */

typedef struct yb_highlighter yb_highlighter;
/* Reads line i (0 based) of the document: its bytes, without the line break; false past the end. */
typedef bool (*yb_syn_line_fn)(void *user, size_t i, const char **bytes, size_t *len);

yb_highlighter *yb_highlighter_new(const yb_language *l);
void yb_highlighter_free(yb_highlighter *h);
const yb_language *yb_highlighter_language(const yb_highlighter *h);
void yb_highlighter_invalidate_from(yb_highlighter *h, size_t line);   /* after an edit on that line */
/* The state at the start of line `line`, working on from the last known line
 * at most `budget` lines; false when it did not get there (draw that line
 * from NORMAL and ask again next frame). */
bool yb_highlighter_state_at(yb_highlighter *h, yb_syn_line_fn read, void *user, size_t nlines, size_t line, size_t budget,
                             yb_line_state *out);
/* For huge files: the state worked out from `lookback` lines before `line`
 * as if NORMAL there; wrong only for comments or strings longer than that. */
yb_line_state yb_highlighter_state_near(yb_highlighter *h, yb_syn_line_fn read, void *user, size_t line, size_t lookback);

#endif
