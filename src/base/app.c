/* yc_app_env (app.h). */
#include "base/app.h"
#include "base/util.h"
#include <stdlib.h>

const char *yc_app_env(const char *name) {
    char key[96];
    yc_snprintf(key, sizeof key, "%s%.64s", YC_APP.env, name);
    return getenv(key);
}
