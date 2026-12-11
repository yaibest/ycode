/* The system's permissions for what the core and the programs it starts touch (RK_PERMS, os/perms.h): on macOS its
 * agents, shells and git get what it gets, so it is the core that looks. Nothing here asks: a folder's the system
 * asks about itself the first time one is touched. RK_PERMS: the system, whose permissions they are, Full Disk
 * Access (one file opened), Screen Recording, Accessibility (the system's preflight calls). */
#include "core/core_internal.h"
#include "os/perms.h"
#include <stdio.h>
#include <string.h>

char *yc_res_perms(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)extra; (void)err;
    char owner[256] = "";
    yc_perm_owner(owner, sizeof owner);
#if defined(__APPLE__)
    const char *sys = "mac";
#elif defined(_WIN32)
    const char *sys = "windows";
#else
    const char *sys = "linux";
#endif
    char *out = yc_printf("system\t%s\nowner\t%s\nfull\t%d\nscreen\t%d\naccess\t%d\n", sys, owner, yc_perm_full_disk(),
                          yc_perm_screen(), yc_perm_accessibility());
    *n = strlen(out);
    return out;
}
