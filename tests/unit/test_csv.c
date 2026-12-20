/* CSV and TSV (text/csv.c): rows over quoted newlines, cells unquoted, doubled quotes, empty cells, CRLF, no final
 * newline, a cut at the row cap. */
#include "unit.h"
#include "text/csv.h"
#include <string.h>

void test_csv(void) {
    const char *t = "name,note,n\r\n\"Ann\",\"said \"\"hi\"\"\nthen left\",3\nBob,,\n,x,\"a,b\"";
    size_t n = strlen(t);
    uint32_t rows[8];
    bool more;
    int k = yb_csv_rows(t, n, ',', rows, 8, &more);
    CHECK(k == 4 && !more);
    char c[64];
    CHECK(yb_csv_cell(t, rows[0], rows[1], ',', 1, c, sizeof c) == 3 && !strcmp(c, "note"));
    CHECK(yb_csv_cell(t, rows[1], rows[2], ',', 1, c, sizeof c) == 3 && !strcmp(c, "said \"hi\" then left"));
    CHECK(yb_csv_cell(t, rows[1], rows[2], ',', 0, c, sizeof c) == 3 && !strcmp(c, "Ann"));
    CHECK(yb_csv_cell(t, rows[2], rows[3], ',', 1, c, sizeof c) == 3 && !strcmp(c, ""));
    CHECK(yb_csv_cell(t, rows[3], n, ',', 2, c, sizeof c) == 3 && !strcmp(c, "a,b"));
    CHECK(yb_csv_cell(t, rows[2], rows[3], ',', 5, c, sizeof c) == 3 && !strcmp(c, ""));   /* past its cells: empty */
    char tiny[4];
    CHECK(yb_csv_cell(t, rows[0], rows[1], ',', 0, tiny, sizeof tiny) == 3 && strlen(tiny) == 3);
    CHECK(yb_csv_rows(t, n, ',', rows, 2, &more) == 2 && more);
    const char *tsv = "a\tb\n1\t2\n";
    CHECK(yb_csv_sep("x.tsv") == '\t' && yb_csv_sep("x.csv") == ',' && yb_csv_sep(NULL) == ',');
    k = yb_csv_rows(tsv, strlen(tsv), '\t', rows, 8, &more);
    CHECK(k == 2 && yb_csv_cell(tsv, rows[1], strlen(tsv), '\t', 1, c, sizeof c) == 2 && !strcmp(c, "2"));
    CHECK(yb_csv_rows("", 0, ',', rows, 8, &more) == 0);
}
