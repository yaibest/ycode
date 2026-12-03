/* The editor's typing helpers, their pure part (editing.c): what a typed bracket or quote does (auto-closing pairs),
 * what Return puts on the next line (the indent one more, a pair split, a comment or a Markdown list continued). Each
 * reads the caret's line alone; any thread. The editor (ui/editor/editor.c) does the edits. */
#ifndef YC_EDITING_H
#define YC_EDITING_H

#include "syntax/syntax.h"
#include <stdbool.h>
#include <stddef.h>

/* a typed character: put in as it is, opened as a pair (its closer after the caret), or typed over the closer there */
enum { YC_PAIR_PLAIN = 0, YC_PAIR_OPEN, YC_PAIR_OVER };
/* line: the caret's line (n bytes, without its line break), col: the caret's byte. *close: the closer for OPEN */
int yc_pair_typed(char c, const char *line, size_t n, size_t col, const yc_language *lang, char *close);
/* the closer that wraps a selection when c is typed over it, 0 none (a bracket; a quote the language has) */
char yc_pair_closer(char c, const yc_language *lang);
/* the caret between a pair with nothing in it, "(|)": Backspace takes both */
bool yc_pair_empty(const char *line, size_t n, size_t col, const yc_language *lang);

/* Return at col: after the line break and the line's own indent, */
#define YC_ENTER_PREFIX 40
typedef struct {
    bool indent;                    /* one indent unit more (after { [ ( or Python's :) */
    bool split;                     /* "{|}": the closer to a line of its own at the line's indent, the caret between */
    char prefix[YC_ENTER_PREFIX];   /* a comment or a list continued: "// ", "* ", "- ", "3. ", "> ", "- [ ] " */
    char close[8];                  /* a doc comment just opened (slash star star): a line after the caret's closing it */
    bool end;                       /* an empty comment line or list item: its marker taken out, no new line */
    size_t end_from, end_len;       /* (end) the marker's bytes in the line */
} yc_enter;
/* comments: continue line comments (// #) as well as block ones (/ * and * lines); false only the block ones */
void yc_enter_plan(const char *line, size_t n, size_t col, const yc_language *lang, bool comments, yc_enter *out);

#endif
