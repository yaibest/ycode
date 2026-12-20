/* Checks within one file, in place of a language server (docs/design/editor/lint.md, step 1): only what is surely
 * wrong. Brackets that do not pair (code only: strings and comments left out, by the lexer), a string or block comment
 * still open at the end, merge conflict markers, JSON that does not parse; and TODO / FIXME in comments (information,
 * for the list). The bracket and open-at-the-end rules run only for the languages whose lexer is good enough for them
 * (yb_lint_reliable): no error on known good code (tests/unit/test_lint.c). Step 4 (lint_config.c, lint_code.c):
 * duplicate keys in JSON, TOML and YAML, a TOML table twice, tabs in YAML's indentation, a name defined twice in one
 * scope; and, asked for, two hints: code after return and a local never used. Step 5 (lint_refs.c): a Markdown link
 * to "#anchor" with no such heading; the references the core checks on disk. Pure: no threads, no files. */
#ifndef YB_LINT_H
#define YB_LINT_H

#include "syntax/syntax.h"
#include <stdint.h>

enum { YB_PROB_ERROR = 0, YB_PROB_WARNING, YB_PROB_HINT, YB_PROB_INFO };
enum { YB_RULE_BRACKET = 1, YB_RULE_UNCLOSED, YB_RULE_CONFLICT, YB_RULE_JSON, YB_RULE_TODO, YB_RULE_TOOL,   /* TOOL: a checker's, its words in arg */
       YB_RULE_DUP_KEY, YB_RULE_DUP_TABLE, YB_RULE_YAML_TAB, YB_RULE_DUP_DEF,   /* step 4: arg the key, table, name */
       YB_RULE_UNREACHABLE, YB_RULE_UNUSED,                                     /* hints (YB_LINT_HINTS): arg the keyword, the name */
       YB_RULE_MISSING_FILE, YB_RULE_MISSING_ANCHOR };                          /* step 5: arg the path, the #anchor */

#define YB_LINT_HINTS 1u   /* yb_lint_ex: the hint level rules too (the setting editor.problemHints, off by default) */

#define YB_LINT_MAX_BYTES (2u << 20)   /* larger texts: not checked (0 problems) */

/* a problem: 0-based line, byte column and length in that line; arg: the rule's detail (the bracket, a TODO's text,
 * the parser's message), NUL ended */
typedef struct { uint32_t line, col, len; uint8_t level, rule; char arg[160]; char source[16]; } yb_problem;   /* source: a tool's name, "" ycode */

/* the problems of text (n bytes) in lang (NULL: only the rules for any text), name its file's name (JSON with
 * comments: tsconfig.json, *.jsonc, run.json), at most cap into out; returns how many */
int yb_lint(const char *text, size_t n, const yb_language *lang, const char *name, yb_problem *out, int cap);
int yb_lint_ex(const char *text, size_t n, const yb_language *lang, const char *name, yb_problem *out, int cap, unsigned flags);
bool yb_lint_reliable(const yb_language *lang);   /* the bracket and open-at-the-end rules run for it */

/* step 5 (lint_refs.c): what the text points at by a relative path, for the core to look for (it may stat). kind:
 * FILE an #include "./x" (a path), MODULE an import './x' (extensions and index files tried), PYMOD a Python
 * ".pkg.mod" (dots up), LINK a Markdown link "path#anchor" ("#anchor" alone: judged in yb_lint already) */
enum { YB_REF_FILE = 1, YB_REF_MODULE, YB_REF_PYMOD, YB_REF_LINK };
typedef struct { uint32_t line, col, len; uint8_t kind; char target[512]; } yb_lint_ref;
int yb_lint_refs(const char *text, size_t n, const yb_language *lang, yb_lint_ref *out, int cap);
bool yb_md_has_anchor(const char *text, size_t n, const char *anchor);   /* a heading or id= there (compared loosely) */
int yb_md_anchor_line(const char *text, size_t n, const char *anchor);   /* its line (from 0, "x-1" the second x), -1 none */

#endif
