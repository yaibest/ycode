/* Putting a downloaded update in place, Windows (selfupdate.h): the installer, silent, does it all. */
#ifdef _WIN32
#include "os/selfupdate.h"
#include "base/app.h"
#include "os/daemon.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/win32.h"
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

char *yb_selfupdate_unpack(const char *zip, const char *dir, char **why) {
    (void)zip; (void)dir;
    *why = yb_strdup("not on this system");
    return NULL;
}

bool yb_selfupdate_launch(const char *data_dir, const char *package, bool relaunch, char **why) {
    /* /S: silent. It finds ycode running (this core's last moments, the windows going) and closes it, runs the old
     * uninstaller, puts the new files in, and starts YCode again when YCODE_UPDATE_RELAUNCH=1 (packaging/windows/ycode.nsi) */
    char rk[80];
    yb_snprintf(rk, sizeof rk, "%sUPDATE_RELAUNCH", YB_APP.env);
    wchar_t *wrk = yb_wide(rk);
    SetEnvironmentVariableW(wrk, relaunch ? L"1" : NULL);
    free(wrk);
    char *log = yb_printf("%s/update/apply.log", data_dir);
    bool ok = yb_spawn_detached(package, "/S", data_dir, log, why);
    free(log);
    return ok;
}

int yb_selfupdate_apply(void) { return 1; }   /* (the installer does it) */

void yb_selfupdate_rmtree(const char *path) {   /* (SHFileOperation took no "/" path, as ycode's all are) */
    yb_fs_rmtree(path, 64, NULL);
}
#endif
