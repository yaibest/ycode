/* What lint.c, lint_config.c and lint_code.c share: where problems go, and the per-byte class of a text (code,
 * string, comment) the lexer gives. Not for other layers. */
#ifndef YB_LINT_INTERNAL_H
#define YB_LINT_INTERNAL_H

#include "syntax/lint.h"
#include <stddef.h>

typedef struct {
    yb_problem *out;
    int cap, n;
} yb_lint_sink;

void yb_lint_add(yb_lint_sink *s, uint32_t line, uint32_t col, uint32_t len, int level, int rule, const char *arg, size_t alen);

enum { YB_LC_CODE = 0, YB_LC_STRING, YB_LC_COMMENT };
/* each byte's class (YC_LC_*), n bytes (malloc'd); a line longer than the lexer reads is all COMMENT (not judged) */
unsigned char *yb_lint_classes(const char *text, size_t n, const yb_language *lang);

void yb_lint_config_rules(const char *text, size_t n, const yb_language *lang, yb_lint_sink *s);   /* lint_config.c (step 4) */
void yb_lint_md_anchors(const char *text, size_t n, const yb_language *lang, yb_lint_sink *s);   /* lint_refs.c (step 5) */
void yb_lint_code_rules(const char *text, size_t n, const yb_language *lang, unsigned flags, yb_lint_sink *s);   /* lint_code.c */

#endif
