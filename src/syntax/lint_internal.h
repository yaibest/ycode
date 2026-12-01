/* What lint.c, lint_config.c and lint_code.c share: where problems go, and the per-byte class of a text (code,
 * string, comment) the lexer gives. Not for other layers. */
#ifndef YC_LINT_INTERNAL_H
#define YC_LINT_INTERNAL_H

#include "syntax/lint.h"
#include <stddef.h>

typedef struct {
    yc_problem *out;
    int cap, n;
} yc_lint_sink;

void yc_lint_add(yc_lint_sink *s, uint32_t line, uint32_t col, uint32_t len, int level, int rule, const char *arg, size_t alen);

enum { YC_LC_CODE = 0, YC_LC_STRING, YC_LC_COMMENT };
/* each byte's class (YC_LC_*), n bytes (malloc'd); a line longer than the lexer reads is all COMMENT (not judged) */
unsigned char *yc_lint_classes(const char *text, size_t n, const yc_language *lang);

void yc_lint_config_rules(const char *text, size_t n, const yc_language *lang, yc_lint_sink *s);   /* lint_config.c (step 4) */
void yc_lint_md_anchors(const char *text, size_t n, const yc_language *lang, yc_lint_sink *s);   /* lint_refs.c (step 5) */
void yc_lint_code_rules(const char *text, size_t n, const yc_language *lang, unsigned flags, yc_lint_sink *s);   /* lint_code.c */

#endif
