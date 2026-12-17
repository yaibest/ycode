/* The SSH bridge's line in what ssh's standard output brings (proto/bridgeline.h): any bytes. A line found is within
 * the input, its fields ended and printable, the protocol range ordered; and the same input in two pieces finds the same
 * (or needs more for the first piece). */
#include "proto/bridgeline.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void printable(const char *s) {
    size_t n = strlen(s);
    if (!n || n >= YC_BRIDGE_FIELD) abort();
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x21 || (unsigned char)s[i] > 0x7e) abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    yc_bridge_hello h;
    size_t junk = 0, used = 0;
    int r = yc_bridge_find((const char *)d, n, &h, &junk, &used);
    if (r == 1) {
        if (used > n || junk >= used || junk > YC_BRIDGE_JUNK_MAX || d[junk] != 0 || d[used - 1] != '\n') abort();
        printable(h.build); printable(h.machine); printable(h.token);
        if (h.proto_min > h.proto_max) abort();
        /* the first part of it: needs more, or is the same line when it is whole already */
        yc_bridge_hello h2;
        size_t j2 = 0, u2 = 0;
        int r2 = yc_bridge_find((const char *)d, used - 1, &h2, &j2, &u2);
        if (r2 == 1 && u2 > used - 1) abort();
        /* written again from its fields: found again, the same */
        size_t ln = 0;
        char *line = yc_bridge_line(h.build, h.machine, h.token, &ln);
        yc_bridge_hello h3;
        size_t j3 = 0, u3 = 0;
        if (yc_bridge_find(line, ln, &h3, &j3, &u3) != 1 || j3 != 0 || u3 != ln || strcmp(h3.token, h.token)) abort();
        free(line);
    } else if (r != 0 && r != -1) abort();
    char os[YC_BRIDGE_FIELD], arch[YC_BRIDGE_FIELD];
    size_t at = 0, end = 0;
    int xz = -1;
    int k = yc_bridge_find_need((const char *)d, n, os, sizeof os, arch, sizeof arch, &xz, &at, &end);
    if (k == 1 && (end > n || at >= end || d[at] != 0 || d[end - 1] != '\n' || !os[0] || !arch[0])) abort();
    if (xz < 0 || xz > 1000 * 100) abort();
    return 0;
}
