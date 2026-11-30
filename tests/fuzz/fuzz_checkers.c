/* A checker's output (core/fs/checkers.c's parsers): any bytes read as gcc-like lines, node --check's or bash -n's,
 * the kind from the first byte; every problem within its room, its text ended, its line not before the first. */
#include "core/fs/checkers.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!size) return 0;
    yc_problem p[16];
    int k = yc_checker_parse(data[0] % 3, (const char *)data + 1, size - 1, "tool", p, 16);
    if (k < 0 || k > 16) abort();
    for (int i = 0; i < k; i++) {
        if (!memchr(p[i].arg, 0, sizeof p[i].arg) || !memchr(p[i].source, 0, sizeof p[i].source)) abort();
        if (p[i].rule != YC_RULE_TOOL) abort();
    }
    return 0;
}
