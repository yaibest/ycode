/* syntax/definition.c over any name and text: byte 0 picks the language, then
 * the name up to a NUL, then the text. Definitions and usages lie inside the
 * text; the project query compiles whenever the finder does. */
#include "syntax/definition.h"
#include "text/rx.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (n < 2) return 0;
    const yc_language *lang = yc_syn_language_at(d[0] % yc_syn_language_count());
    const char *rest = (const char *)d + 1;
    size_t left = n - 1;
    const char *nul = memchr(rest, 0, left < 64 ? left : 64);
    if (!nul) return 0;
    char name[64];
    memcpy(name, rest, (size_t)(nul - rest));
    name[nul - rest] = 0;
    const char *text = nul + 1;
    size_t len = left - (size_t)(nul - rest) - 1;
    int lines = 1;
    for (size_t i = 0; i < len; i++) lines += text[i] == '\n';
    yc_def_finder *f = yc_def_finder_new(name, d[0] & 1, d[0] & 2);
    if (f) {
        yc_definition *defs;
        int k = yc_def_in_text(f, text, len, lang, &defs);
        for (int i = 0; i < k; i++) if (defs[i].line < 0 || defs[i].line >= lines || defs[i].col < 0 || (size_t)defs[i].col > len) abort();
        free(defs);
        char *q = yc_def_query(name, false);
        yc_rx *rx = yc_rx_new(q);
        yc_rx_free(rx);
        free(q);
        yc_def_finder_free(f);
    }
    yc_usage_filter *u = yc_usage_filter_new(name, lang);
    if (u) {
        int *ls, *cs;
        int k = yc_usage_occurrences(u, text, len, &ls, &cs);
        bool *ok = malloc(sizeof(bool) * (size_t)(k ? k : 1));
        yc_usages(u, lang, text, len, ls, cs, k, ok);
        for (int i = 0; i < k; i++) if (ls[i] < 0 || ls[i] >= lines) abort();
        free(ok); free(ls); free(cs);
        yc_usage_filter_free(u);
    }
    return 0;
}
