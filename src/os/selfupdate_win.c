/* Putting a downloaded update in place, Windows (selfupdate.h): the installer, silent, does it all. */
#ifdef _WIN32
#include "os/selfupdate.h"
#include "os/daemon.h"
#include "base/util.h"
#include "os/win32.h"
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

char *yc_selfupdate_unpack(const char *zip, const char *dir, char **why) {
    (void)zip; (void)dir;
    *why = yc_strdup("not on this system");
    return NULL;
}

bool yc_selfupdate_launch(const char *data_dir, const char *package, bool relaunch, char **why) {
    /* /S: silent. It finds ycode running (this core's last moments, the windows going) and closes it, runs the old
     * uninstaller, puts the new files in, and starts YCode again when YCODE_UPDATE_RELAUNCH=1 (packaging/windows/ycode.nsi) */
    SetEnvironmentVariableW(L"YCODE_UPDATE_RELAUNCH", relaunch ? L"1" : NULL);
    char *log = yc_printf("%s/update/apply.log", data_dir);
    bool ok = yc_spawn_detached(package, "/S", data_dir, log, why);
    free(log);
    return ok;
}

int yc_selfupdate_apply(void) { return 1; }   /* (the installer does it) */

void yc_selfupdate_rmtree(const char *path) {
    wchar_t *w = yc_wide(path);
    if (!w) return;
    size_t n = wcslen(w);
    wchar_t *dbl = calloc(n + 2, sizeof(wchar_t));   /* SHFileOperation wants two NULs at the end */
    if (!dbl) abort();
    memcpy(dbl, w, n * sizeof(wchar_t));
    SHFILEOPSTRUCTW op = { 0 };
    op.wFunc = FO_DELETE;
    op.pFrom = dbl;
    op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
    free(dbl);
    free(w);
}
#endif
