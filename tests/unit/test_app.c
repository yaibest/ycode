/* Which program this is (base/app.h): ycode's names, as they were before ybase took them as YB_APP's. */
#include "unit.h"
#include "base/app.h"
#include "base/util.h"
#include "proto/envname.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

static bool secret(const char *n) { return yc_env_name_secret(n, strlen(n)); }

void test_app(void) {
    CHECK(secret("OPENAI_API_KEY") && secret("x-api-key") && secret("Authorization") && secret("GH_TOKEN") && secret("Db_Password") && secret("KEY"));
    CHECK(!secret("PATH") && !secret("KE") && !secret("") && !secret("OPENAI_BASE_URL") && !yc_env_name_secret("KEY", 2));
    CHECK(yc_env_name_ok("PATH") && yc_env_name_ok("X-One") && !yc_env_name_ok("") && !yc_env_name_ok("A B") && !yc_env_name_ok("A=") && !yc_env_name_ok("A:") && !yc_env_name_ok("A\n") && !yc_env_name_ok(NULL));
    char longest[129]; memset(longest, 'a', 128); longest[128] = 0;
    CHECK(!yc_env_name_ok(longest)); longest[127] = 0; CHECK(yc_env_name_ok(longest));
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
