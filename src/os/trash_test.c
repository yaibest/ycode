/* The trash in tests (trash.h): YCODE_TRASH_DIR's folder instead of the user's own. Every platform's yb_trash asks it first. */
#include "os/trash.h"
#include "base/app.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* (12-05: only the file tree's delete looked at the variable; a bot's folder, a worktree's, a skill's went to the user's trash
 * from the self tests.) */
int yb_trash_test(const char *path, char *err, size_t cap, int *r) {
    const char *dir = yb_app_env("TRASH_DIR");
    char fallback[4096];
    if ((!dir || !*dir) && yb_app_env("SELFTEST") && yb_app_env("DATA_DIR")) {   /* a self test that did not say: its data folder's, */
        yb_snprintf(fallback, sizeof fallback, "%s/test-trash", yb_app_env("DATA_DIR"));   /* never the user's own */
        yb_fs_mkdirs(fallback, YB_FS_SHARED, NULL);
        dir = fallback;
    }
    if (!dir || !*dir) return 0;
    const char *base = strrchr(path, '/');
#ifdef _WIN32
    const char *bs = strrchr(path, '\\');
    if (!base || (bs && bs > base)) base = bs;
#endif
    base = base ? base + 1 : path;
    char to[4096];
    *r = -1;
    for (int k = 0; k < 1000; k++) {
        if (k) yb_snprintf(to, sizeof to, "%s/%s %d", dir, base, k); else yb_snprintf(to, sizeof to, "%s/%s", dir, base);
        FILE *f = fopen(to, "rb");   /* (taken: a file, or a folder on POSIX; rename refuses a folder in the way anyway) */
        if (f) { fclose(f); continue; }
        if (yb_fs_rename(path, to, NULL)) { *r = 0; return 1; }
    }
    if (err && cap) yb_snprintf(err, cap, "could not move %s into %s", path, dir);
    return 1;
}