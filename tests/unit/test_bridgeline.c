/* proto/bridgeline.c's need line (the host's script asking for this build, docs/remote.md "主机的构建"): the machine
 * normalized, the host's xz version (none, "-", 5.2.5, 5.4.6), cut and malformed lines. */
#include "unit.h"
#include "proto/bridgeline.h"
#include <string.h>

static int need(const char *line, char *os, char *arch, int *xz) {
    size_t at = 0, used = 0;
    return yc_bridge_find_need(line, strlen(line + 1) + 1, os, 32, arch, 32, xz, &at, &used);   /* (line starts with its NUL) */
}

void test_bridgeline(void) {
    char os[32], arch[32];
    int xz = -1;
    CHECK(need("\0ycode-need Linux x86_64\n", os, arch, &xz) == 1 && !strcmp(os, "linux") && !strcmp(arch, "x64") && xz == 0);
    CHECK(need("\0ycode-need Linux aarch64 xz=5.4.6\n", os, arch, &xz) == 1 && !strcmp(arch, "arm64") && xz == 504);
    CHECK(need("\0ycode-need Linux x86_64 xz=5.2.5\n", os, arch, &xz) == 1 && xz == 502);
    CHECK(need("\0ycode-need Darwin arm64 xz=-\n", os, arch, &xz) == 1 && !strcmp(os, "macos") && xz == 0);
    CHECK(need("\0ycode-need Linux x86_64 xz=5.4.6", os, arch, &xz) == 0);   /* (no newline yet) */
    CHECK(need("\0ycode-need Linux x86_64 xz=5 extra\n", os, arch, &xz) == -1);
    CHECK(need("\0ycode-need Linux\n", os, arch, &xz) == -1);
}
