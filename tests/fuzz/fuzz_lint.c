/* The file checks (syntax/lint.c, lint_config.c, lint_code.c): any bytes as a file of a language the first byte picks
 * (a trusted one for the bracket rule, JSON, TOML, YAML, the languages of the step 4 rules, plain), its high bit the
 * hints; the problems within the output's room, each on a line of the text. */
#include "syntax/lint.h"
#include "syntax/syntax.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!size) return 0;
    static const char *const names[] = { "a.c", "a.rs", "a.go", "a.json", "a.lua", "a.swift", "a.txt", "a.py",
                                         "a.toml", "a.yaml", "a.js", "a.ts", "a.md" };
    const char *name = names[(data[0] & 0x7f) % 13];
    unsigned flags = data[0] & 0x80 ? YC_LINT_HINTS : 0;
    const char *text = (const char *)data + 1;
    size_t n = size - 1;
    yc_problem p[32];
    int k = yc_lint_ex(text, n, yc_syn_detect(name), name, p, 32, flags);
    if (k < 0 || k > 32) abort();
    uint32_t lines = 0;
    for (size_t i = 0; i < n; i++) lines += text[i] == '\n';
    for (int i = 0; i < k; i++) {
        if (p[i].line > lines) abort();
        if (!memchr(p[i].arg, 0, sizeof p[i].arg)) abort();
    }
    yc_lint_ref r[16];   /* step 5: the references, each on a line, its target ended */
    int nr = yc_lint_refs(text, n, yc_syn_detect(name), r, 16);
    if (nr < 0 || nr > 16) abort();
    for (int i = 0; i < nr; i++) if (r[i].line > lines || !memchr(r[i].target, 0, sizeof r[i].target)) abort();
    char anchor[32];
    size_t an = n < sizeof anchor - 1 ? n : sizeof anchor - 1;
    memcpy(anchor, text, an);
    anchor[an] = 0;
    (void)yc_md_has_anchor(text, n, anchor);
    return 0;
}
