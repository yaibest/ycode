/* What every Mermaid kind's parser needs: its lines with comments (%%, %%{init}%%) and a --- front matter
 * taken off, trimmed; words; and texts cleaned (quotes, `markdown`, <br>, #quot; and the like) into a
 * bounded pool of its own. Any bytes are taken (untrusted: a Markdown file, an agent's reply). */
#ifndef YC_DIAGRAM_DPARSE_H
#define YC_DIAGRAM_DPARSE_H
#include <stdbool.h>
#include <stddef.h>

typedef struct { const char *s, *e; int indent; } yc_dline;   /* trimmed; indent: its leading blanks (a tab four) */
typedef struct { const char *p, *end; bool front, first; } yc_dlines;

void yc_dl_init(yc_dlines *L, const char *code, size_t n);
bool yc_dl_next(yc_dlines *L, yc_dline *out);   /* the next line with text, false at the end */

const char *yc_dp_skip(const char *s, const char *e);       /* past blanks */
const char *yc_dp_rtrim(const char *s, const char *e);      /* before trailing blanks */
bool yc_dp_starts(const char *s, const char *e, const char *w);
bool yc_dp_word(const char *s, const char *e, const char *w);   /* w then a blank, ':', '{' or the end */
const char *yc_dp_find(const char *s, const char *e, const char *w);   /* the first w in [s, e), NULL none */
bool yc_dp_ident(char c);   /* a letter, digit, '_', '-', '.', or a byte of UTF-8 */

#define YC_DT_POOL (48u << 10)
typedef struct { char buf[YC_DT_POOL]; int used; bool cut; } yc_dtext;
/* [s, e) cleaned into the pool: its offset (*len its length); -1 when the pool is full or it is empty */
int yc_dt_add(yc_dtext *t, const char *s, const char *e, int *len);
int yc_dt_raw(yc_dtext *t, const char *s, int n);   /* as it is */

#endif
