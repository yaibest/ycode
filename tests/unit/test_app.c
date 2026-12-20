/* Which program this is (base/app.h): ycode's names, as they were before ybase took them as YC_APP's. */
#include "unit.h"
#include "base/app.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

void test_app(void) {
    CHECK(!strcmp(YC_APP.id, "ycode") && !strcmp(YC_APP.env, "YCODE_") && !strcmp(YC_APP.home, ".ycode"));
    const char *was = getenv("YCODE_DATA_DIR");
    char *keep = was ? yc_strdup(was) : NULL;
    uv_os_setenv("YCODE_DATA_DIR", "/tmp/ycode-app-test");
    CHECK(yc_app_env("DATA_DIR") && !strcmp(yc_app_env("DATA_DIR"), "/tmp/ycode-app-test"));
    char *dd = yc_data_dir();
    CHECK(dd && !strcmp(dd, "/tmp/ycode-app-test"));   /* the variable wins */
    free(dd);
    /* (not yc_data_dir without the variable: that asks yc_home_dir, which keeps the first home it sees, and a later
     * test that points HOME at a temporary folder (test_autostart) would then write into the real one) */
    if (keep) { uv_os_setenv("YCODE_DATA_DIR", keep); free(keep); } else uv_os_unsetenv("YCODE_DATA_DIR");
    CHECK(!yc_app_env("NO_SUCH_VARIABLE_HERE"));
}
