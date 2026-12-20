/* yb_app_env (app.h). */
#include "base/app.h"
#include "base/util.h"
#include <stdlib.h>

const char *yb_app_env(const char *name) {
    char key[96];
    yb_snprintf(key, sizeof key, "%s%.64s", YB_APP.env, name);
    return getenv(key);
}
