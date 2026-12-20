/* Which program this is (base/app.h): ycode's names, as they were before ybase took them as YB_APP's. */
#include "unit.h"
#include "base/app.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

void test_app(void) {
    CHECK(!strcmp(YB_APP.id, "ycode") && !strcmp(YB_APP.env, "YCODE_") && !strcmp(YB_APP.home, ".ycode"));
    const char *was = getenv("YCODE_DATA_DIR");
    char *keep = was ? yb_strdup(was) : NULL;
    uv_os_setenv("YCODE_DATA_DIR", "/tmp/ycode-app-test");
    CHECK(yb_app_env("DATA_DIR") && !strcmp(yb_app_env("DATA_DIR"), "/tmp/ycode-app-test"));
    char *dd = yb_data_dir();
    CHECK(dd && !strcmp(dd, "/tmp/ycode-app-test"));   /* the variable wins */
    free(dd);
    /* (not yb_data_dir without the variable: that asks yb_home_dir, which keeps the first home it sees, and a later
     * test that points HOME at a temporary folder (test_autostart) would then write into the real one) */
    if (keep) { uv_os_setenv("YCODE_DATA_DIR", keep); free(keep); } else uv_os_unsetenv("YCODE_DATA_DIR");
    CHECK(!yb_app_env("NO_SUCH_VARIABLE_HERE"));
}
