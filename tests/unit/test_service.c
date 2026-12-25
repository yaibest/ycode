/* The core as a machine's service (core/remote/service.c): which of two builds is the later, the build a path is of, the unit
 * systemd reads (its quoting). What it does with a real systemd: tools/orb-bot.sh. */
#include "core/remote/service.h"
#include "unit.h"
#include <stdlib.h>
#include <string.h>

void test_service(void) {
    static const struct { const char *a, *b; int c; } V[] = {
        { "0.10.0+abc", "0.9.9+def", 1 }, { "0.10.0+abc", "0.10.0+def", 0 }, { "0.10.0", "0.10.1+x", -1 }, { "1.0.0+x", "0.99.99", 1 },
        { "", "0.1.0", -1 }, { "junk", "junk2", 0 }, { "0.10", "0.10.0+x", 0 }, { "99999999999999999999.0.0", "1.0.0", 1 },
    };
    for (size_t i = 0; i < sizeof V / sizeof V[0]; i++) {
        int c = yc_build_cmp(V[i].a, V[i].b), d = yc_build_cmp(V[i].b, V[i].a);
        CHECK((c > 0) - (c < 0) == V[i].c && (d > 0) - (d < 0) == -V[i].c);
    }
    char b[32];
    CHECK(yc_bin_build_of("/home/u/.ycode/bin/0.10.0+abc/ycoded", "/home/u", b, sizeof b) && !strcmp(b, "0.10.0+abc"));
    static const char *const NOT[] = { "/home/u/.ycode/bin/ycoded", "/home/u/.ycode/bin//ycoded", "/home/u/.ycode/bin/x/y/ycoded", "/home/u2/.ycode/bin/x/ycoded", "/usr/bin/ycoded",
                                       "/home/u/.ycode/bin/x/ycode", "/home/u/.ycode/bin/a-name-longer-than-there-is-place-for/ycoded", "" };
    for (size_t i = 0; i < sizeof NOT / sizeof NOT[0]; i++) CHECK(!yc_bin_build_of(NOT[i], "/home/u", b, sizeof b));
    CHECK(!yc_bin_build_of(NULL, "/home/u", b, sizeof b) && !yc_bin_build_of("/.ycode/bin/x/ycoded", "", b, sizeof b));
    char *u = yc_service_unit("/home/a b/$x/50%/\"q\"/ycoded", "/home/a b/50%/$d");
    CHECK(u && strstr(u, "\nExecStart=\"/home/a b/$$x/50%%/\\\"q\\\"/ycoded\" --core\n") && strstr(u, "\nEnvironment=\"YCODE_DATA_DIR=/home/a b/50%%/$d\"\n") && strstr(u, "\nRestart=always\n"));
    CHECK(u && yc_service_unit_is(u, "/home/a b/50%/$d") && !yc_service_unit_is(u, "/home/a b/50%") && !yc_service_unit_is(u, "/home/other"));
    free(u);
    CHECK(!yc_service_unit("/a\nExecStartPre=/bin/evil", "/d") && !yc_service_unit("/a", "/d\nX=1") && !yc_service_unit("ycoded", "/d") && !yc_service_unit(NULL, "/d"));
}
