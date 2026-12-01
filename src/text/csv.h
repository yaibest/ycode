/* A CSV or TSV text as a table (F14): its rows' starts (a quoted field may hold the separator, quotes doubled and
 * newlines), and one cell of a row unquoted. Pure (test_csv, fuzz_csv). */
#ifndef YC_CSV_H
#define YC_CSV_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_CSV_ROWS 200000      /* rows indexed: past it the table says it shows the first ones */
#define YC_CSV_COLS 256         /* a row's cells read past it: not shown */

char yc_csv_sep(const char *path);   /* '\t' for .tsv, ',' else */
/* each row's start offset into rows (at most cap); returns how many; *more when rows were left */
int yc_csv_rows(const char *text, size_t n, char sep, uint32_t *rows, int cap, bool *more);
/* the row [start, end)'s cells: their count (at most YC_CSV_COLS); with col >= 0, that cell unquoted into out (cut to cap) */
int yc_csv_cell(const char *text, size_t start, size_t end, char sep, int col, char *out, size_t cap);

#endif
