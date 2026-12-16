/* Start at login (os/autostart_posix.c) under a temporary HOME: set, read back with its program (a path with a space
 * and an "&" in it), followed to a moved program, turned off; nothing there reads as off. */
#include "unit.h"
#include "os/autostart.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void test_autostart(void) {
#ifndef _WIN32
    char home[256];
    snprintf(home, sizeof home, "/tmp/ycode-unit-home-%d", (int)((long long)(yc_now() * 1000) % 1000000));
    const char *was = getenv("HOME"), *xdg = getenv("XDG_CONFIG_HOME");
    char *keep = was ? yc_strdup(was) : NULL, *keep_xdg = xdg ? yc_strdup(xdg) : NULL;
    unit_setenv("HOME", home);
    {   /* Linux reads XDG_CONFIG_HOME each time, HOME only through yc_home_dir, cached at its first call (an earlier
         * test may have made it): point XDG at the temporary home so the file lands where it is read back below */
        char *cfg = yc_printf("%s/.config", home);
        unit_setenv("XDG_CONFIG_HOME", cfg);
        free(cfg);
    }
    char *exe = NULL;
    CHECK(!yc_autostart_get(&exe) && !exe);
    CHECK(yc_autostart_set(true, "/Apps/My Tools & Co/ycode"));
    CHECK(yc_autostart_get(&exe) && exe && !strcmp(exe, "/Apps/My Tools & Co/ycode"));
    free(exe);
    yc_autostart_follow("/Applications/ycode.app/Contents/MacOS/ycode");   /* moved: written for the new place */
    CHECK(yc_autostart_get(&exe) && exe && !strcmp(exe, "/Applications/ycode.app/Contents/MacOS/ycode"));
    free(exe);
    {   /* it starts the resident process: `ycode --core` */
        char *path = yc_printf("%s/%s", home,
#ifdef __APPLE__
                               "Library/LaunchAgents/dev.ycode.tray.plist");
#else
                               ".config/autostart/ycode-tray.desktop");
#endif
        size_t n = 0;
        char *all = yc_fs_read(path, 1 << 16, &n);
        CHECK(all && strstr(all, "--core"));
        free(all);
        free(path);
    }
    CHECK(yc_autostart_set(false, NULL) && !yc_autostart_get(NULL));
    CHECK(yc_autostart_set(false, NULL));   /* off again: still fine */
    yc_autostart_follow("/x/ycode");   /* off: following does not turn it on */
    CHECK(!yc_autostart_get(NULL));
    if (keep) unit_setenv("HOME", keep); else unit_unsetenv("HOME");
    if (keep_xdg) unit_setenv("XDG_CONFIG_HOME", keep_xdg); else unit_unsetenv("XDG_CONFIG_HOME");
    free(keep);
    free(keep_xdg);
    char *cmd = yc_printf("rm -rf '%s'", home);
    if (system(cmd) != 0) {}
    free(cmd);
#endif
}
