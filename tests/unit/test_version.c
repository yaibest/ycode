/* Version numbers (base/version.c): SemVer's parse and order, as the update check compares them. */
#include "unit.h"
#include "base/version.h"
#include <string.h>

static bool ok(const char *s) { yc_version v; return yc_version_parse(s, strlen(s), &v); }

void test_version(void) {
    yc_version v;
    CHECK(yc_version_parse("0.3.0", 5, &v) && v.major == 0 && v.minor == 3 && v.patch == 0 && !v.pre);
    CHECK(yc_version_parse("v1.2.3-beta.2+abc", 17, &v) && v.major == 1 && v.npre == 6 && !memcmp(v.pre, "beta.2", 6));
    CHECK(ok("10.20.30") && ok("1.0.0-alpha-a.b-c") && ok("1.0.0+build.1") && ok("0.0.0"));
    CHECK(!ok("") && !ok("1") && !ok("1.2") && !ok("1.2.3.4") && !ok("01.2.3") && !ok("1.2.3-") && !ok("1.2.3-a..b"));
    CHECK(!ok("1.2.3-01") && !ok("1.2.3+") && !ok("1.2.3 ") && !ok("-1.2.3") && !ok("1.2.3-a_b") && !ok("1234567890.0.0"));
    CHECK(!ok("1.2.3-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));   /* past YC_VERSION_MAX */
    /* SemVer 11's own order */
    const char *order[] = { "1.0.0-alpha", "1.0.0-alpha.1", "1.0.0-alpha.beta", "1.0.0-beta", "1.0.0-beta.2", "1.0.0-beta.11",
                            "1.0.0-rc.1", "1.0.0", "1.0.1", "1.1.0", "2.0.0", "10.0.0" };
    int n = (int)(sizeof order / sizeof order[0]);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            int c = yc_version_cmp_text(order[i], order[j]);
            CHECK(i < j ? c < 0 : i > j ? c > 0 : c == 0);
        }
    CHECK(yc_version_cmp_text("1.0.0+a", "1.0.0+b") == 0 && yc_version_cmp_text("v0.3.0", "0.3.0") == 0);
    CHECK(yc_version_cmp_text("junk", "0.0.1") < 0 && yc_version_cmp_text("0.0.1", NULL) > 0 && yc_version_cmp_text("x", "y") == 0);
}
