/* ycode as ybase names it (base/app.h): the names it always had. */
#include "base/app.h"

#ifndef YCODE_VERSION_TEXT   /* (the unit tests, the phone apps' library: no version given) */
#define YCODE_VERSION_TEXT "0.0.0-dev"
#endif

const yb_app_info YB_APP = { "ycode", "YCode", "YCODE_", ".ycode", "dev.ycode", YCODE_VERSION_TEXT };
