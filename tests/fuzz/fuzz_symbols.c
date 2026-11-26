/* syntax/symbols.c and scopes.c over any text in any language: byte 0 picks the language.
 * Every symbol has a name, a line inside the text and a column inside its line;
 * every block lies inside the text, ends after it starts, and the list is sorted. */
#include "syntax/symbols.h"
#include "syntax/scopes.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (n < 1) return 0;
    const yc_language *lang = yc_syn_language_at(d[0] % yc_syn_language_count());
    const char *text = (const char *)d + 1;
    size_t len = n - 1;
    int lines = 1;
    for (size_t i = 0; i < len; i++) lines += text[i] == '\n';
    yc_symbol *s;
    int k = yc_symbols(text, len, lang, &s);
    for (int i = 0; i < k; i++) {
        if (!s[i].name || s[i].line < 0 || s[i].line >= lines || s[i].col < 0 || s[i].depth < 0) abort();
        const char *p = text;   /* the line's length */
        for (int l = 0; l < s[i].line; l++) p = memchr(p, '\n', (size_t)(text + len - p)) + 1;
        const char *e = memchr(p, '\n', (size_t)(text + len - p));
        if ((size_t)s[i].col > (size_t)((e ? e : text + len) - p)) abort();
    }
    yc_symbols_free(s, k);
    yc_fold *f;
    int nf = yc_fold_ranges(text, len, lang, 1 + d[0] % 8, &f);
    for (int i = 0; i < nf; i++) {
        if (f[i].start < 0 || f[i].end <= f[i].start || f[i].end >= lines || f[i].level < 1) abort();
        if (i && f[i].start < f[i - 1].start) abort();
    }
    free(f);
    return 0;
}
