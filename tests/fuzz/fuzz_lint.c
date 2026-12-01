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
                                         "a.toml", "a.yaml", "a.js", "a.ts" };
    const char *name = names[(data[0] & 0x7f) % 12];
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
    return 0;
}
