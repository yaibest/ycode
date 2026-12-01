/* CSV (text/csv.c): any bytes; the rows' starts in order inside the text, every cell read within its buffer. */
#include "text/csv.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    const char *t = (const char *)data;
    uint32_t rows[64];
    bool more;
    char sep = size && data[0] == 't' ? '\t' : ',';
    int k = yc_csv_rows(t, size, sep, rows, 64, &more);
    for (int i = 0; i < k; i++) {
        if (rows[i] >= size || (i && rows[i] <= rows[i - 1])) abort();
        size_t end = i + 1 < k ? rows[i + 1] : size;
        char cell[16];
        int nc = yc_csv_cell(t, rows[i], end, sep, -1, NULL, 0);
        if (nc < 0 || nc > YC_CSV_COLS) abort();
        for (int c = 0; c < nc && c < 8; c++) { yc_csv_cell(t, rows[i], end, sep, c, cell, sizeof cell); if (strlen(cell) >= sizeof cell) abort(); }
    }
    return 0;
}
