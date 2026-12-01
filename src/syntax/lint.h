/* Checks within one file, in place of a language server (docs/design/editor/lint.md, step 1): only what is surely
 * wrong. Brackets that do not pair (code only: strings and comments left out, by the lexer), a string or block comment
 * still open at the end, merge conflict markers, JSON that does not parse; and TODO / FIXME in comments (information,
 * for the list). The bracket and open-at-the-end rules run only for the languages whose lexer is good enough for them
 * (yc_lint_reliable): no error on known good code (tests/unit/test_lint.c). Step 4 (lint_config.c, lint_code.c):
 * duplicate keys in JSON, TOML and YAML, a TOML table twice, tabs in YAML's indentation, a name defined twice in one
 * scope; and, asked for, two hints: code after return and a local never used. Pure: no threads, no files. */
#ifndef YC_LINT_H
#define YC_LINT_H

#include "syntax/syntax.h"
#include <stdint.h>

enum { YC_PROB_ERROR = 0, YC_PROB_WARNING, YC_PROB_HINT, YC_PROB_INFO };
enum { YC_RULE_BRACKET = 1, YC_RULE_UNCLOSED, YC_RULE_CONFLICT, YC_RULE_JSON, YC_RULE_TODO, YC_RULE_TOOL,   /* TOOL: a checker's, its words in arg */
       YC_RULE_DUP_KEY, YC_RULE_DUP_TABLE, YC_RULE_YAML_TAB, YC_RULE_DUP_DEF,   /* step 4: arg the key, table, name */
       YC_RULE_UNREACHABLE, YC_RULE_UNUSED };                                   /* hints (YC_LINT_HINTS): arg the keyword, the name */

#define YC_LINT_HINTS 1u   /* yc_lint_ex: the hint level rules too (the setting editor.problemHints, off by default) */

#define YC_LINT_MAX_BYTES (2u << 20)   /* larger texts: not checked (0 problems) */

/* a problem: 0-based line, byte column and length in that line; arg: the rule's detail (the bracket, a TODO's text,
 * the parser's message), NUL ended */
typedef struct { uint32_t line, col, len; uint8_t level, rule; char arg[160]; char source[16]; } yc_problem;   /* source: a tool's name, "" ycode */

/* the problems of text (n bytes) in lang (NULL: only the rules for any text), name its file's name (JSON with
 * comments: tsconfig.json, *.jsonc, run.json), at most cap into out; returns how many */
int yc_lint(const char *text, size_t n, const yc_language *lang, const char *name, yc_problem *out, int cap);
int yc_lint_ex(const char *text, size_t n, const yc_language *lang, const char *name, yc_problem *out, int cap, unsigned flags);
bool yc_lint_reliable(const yc_language *lang);   /* the bracket and open-at-the-end rules run for it */

#endif
