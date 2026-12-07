/* yc_os_language on Linux and the other Unix systems: the locale variables that say which
 * language messages are in, in the order setlocale reads them. */
#include "os/locale.h"
#include "base/util.h"   /* yc_snprintf */
#include <stdio.h>
#include <stdlib.h>

void yc_os_language(char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    static const char *const vars[] = { "LC_ALL", "LC_MESSAGES", "LANG" };
    for (int i = 0; i < 3; i++) {
        const char *v = getenv(vars[i]);
        if (v && *v && v[0] != 'C' && v[0] != 'P') { yc_snprintf(out, cap, "%s", v); return; }   /* not "C" or "POSIX" */
    }
}
