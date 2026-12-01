/* A file's problems on disk (docs/design/editor/lint.md, step 2): ycode's own checks (syntax/lint.c) and the installed
 * tool for its language that only parses (never runs the project's code, needs none of its configuration): ruff or
 * python3's ast for Python, node --check, shellcheck or bash -n, gofmt -e. Found in the login shell's PATH; none: only
 * ycode's. RK_PROBLEMS's provider; the parsers are pure (fuzz_checkers). */
#ifndef YC_CHECKERS_H
#define YC_CHECKERS_H

#include "syntax/lint.h"
#include <stddef.h>

enum { YC_CHK_GCC = 0, YC_CHK_NODE, YC_CHK_BASHN };   /* how a checker's output reads */
#define YC_CHK_SECONDS 10.0                          /* a checker's deadline */
#define YC_CHK_OUT_MAX (256u << 10)                  /* its output read; past it, the rest left */

/* the problems a checker's output (n bytes) names, at most cap; source its name */
/* lint step 5: the relative references of a file (root/rel, its text) looked for on disk: missing files, missing
 * anchors in other Markdown files; at most cap into out; returns how many. Reads files: a worker's */
int yc_check_refs(const char *root, const char *rel, const char *text, size_t len, const yc_language *lang, yc_problem *out, int cap);
int yc_checker_parse(int kind, const char *out, size_t n, const char *source, yc_problem *p, int cap);

#endif
