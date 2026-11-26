/* The indent a text uses, from its first lines: tabs, or a number of spaces.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc),
 * crates/winc-core/src/text/indent.rs (detect), Apache-2.0. Modified: C over
 * the piece table. */
#include "text/text.h"
#include <stdbool.h>

#define SCAN_LINES 2000     /* the indent shows in a file's start; big files need no more */
#define PREFIX_BYTES 128    /* the indent is at a line's start; deeper than common files */

int yc_indent_detect(const yc_text *t) {
    size_t tab_lines = 0, space_lines = 0, deltas[9] = { 0 }, smallest = (size_t)-1;
    long previous = -1;   /* the width of the last non-blank line indented by spaces, or not indented */
    size_t lines = yc_text_lines(t);
    for (size_t line = 0; line < lines && line < SCAN_LINES; line++) {
        size_t a = yc_text_line_start(t, line), b = yc_text_line_end(t, line), end = b - a > PREFIX_BYTES ? a + PREFIX_BYTES : b;
        size_t k = a;
        bool tab_first = false, mixed = false;
        while (k < end) {
            int c = yc_text_byte(t, k);
            if (c != ' ' && c != '\t') break;
            if (c == '\t') { if (k == a) tab_first = true; else mixed = true; }
            k++;
        }
        /* a blank line: not counted, and the lines around it are still compared */
        bool blank = true;
        for (size_t q = k; q < b && blank; q++) { int c = yc_text_byte(t, q); blank = c == ' ' || c == '\t' || c == '\r'; }
        if (blank) continue;
        if (tab_first) { tab_lines++; previous = -1; continue; }
        if (mixed) { previous = -1; continue; }   /* spaces and tabs mixed: no telling; nor from the next line */
        size_t width = k - a;
        if (yc_text_byte(t, k) == '*' && width % 2 == 1) continue;   /* the odd space before a block comment's " * " */
        if (width > 0) { space_lines++; if (width < smallest) smallest = width; }
        if (previous >= 0) {
            size_t delta = width > (size_t)previous ? width - (size_t)previous : (size_t)previous - width;
            if (delta >= 2 && delta <= 8) deltas[delta]++;
        }
        previous = (long)width;
    }
    if (!tab_lines && !space_lines) return 0;
    if (tab_lines > space_lines) return -1;
    /* the commonest difference; on a tie the smaller, since going back two levels of n is 2n */
    int best = 2;
    for (int d = 3; d <= 8; d++) if (deltas[d] > deltas[best]) best = d;
    if (deltas[best]) return best;
    return smallest >= 2 && smallest <= 8 ? (int)smallest : 0;   /* no differences: the smallest indent */
}
