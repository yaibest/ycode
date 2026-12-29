/* platcfg.h */
#include "desk/platcfg.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/msg.h"
#include "proto/platform.h"
#include <stdlib.h>
#include <string.h>

static char *at(const char *dir, const char *name) { return yb_printf("%s/%s", dir, name); }

static bool same_as(const char *path, const char *text, size_t n) {
    size_t have = 0;
    char *t = yb_fs_read(path, YC_PLATFORM_MAX, &have);
    bool same = t && have == n && !memcmp(t, text, n);
    free(t);
    return same;
}

static bool usable(const char *text, size_t n) {
    yc_platform p;
    const char *why = NULL;
    if (!text || !n || !yc_platform_parse_desk(text, n, &p, &why)) return false;
    yc_platform_free(&p);
    return true;
}

int yc_desk_platform_take(const char *dir, const char *used, size_t nused, const char *text, size_t n) {
    if (!usable(text, n)) return YC_DESK_PF_REFUSED;
    if (used && nused == n && !memcmp(used, text, n)) return YC_DESK_PF_SAME;
    char *now = at(dir, "platform.json"), *prev = at(dir, "platform.prev"), *bad = at(dir, "platform.refused");
    int r = YC_DESK_PF_REFUSED;
    if (!same_as(bad, text, n)) {
        /* (what the service runs with, not the file: that may be another one on trial already) */
        r = yb_fs_write_atomic(prev, used ? used : "", used ? nused : 0, YB_FS_FILE_PRIVATE, NULL) &&
            yb_fs_write_atomic(now, text, n, YB_FS_FILE_PRIVATE, NULL) ? YC_DESK_PF_TAKEN : YC_DESK_PF_FAILED;
    }
    free(now); free(prev); free(bad);
    return r;
}

bool yc_desk_platform_install(const char *dir, const char *text, size_t n) {
    if (!usable(text, n)) return false;
    char *now = at(dir, "platform.json"), *prev = at(dir, "platform.prev"), *bad = at(dir, "platform.refused");
    bool ok = yb_fs_write_atomic(now, text, n, YB_FS_FILE_PRIVATE, NULL);
    yb_fs_remove(prev, NULL);
    yb_fs_remove(bad, NULL);
    free(now); free(prev); free(bad);
    return ok;
}

void yc_desk_platform_kept(const char *dir) {
    char *prev = at(dir, "platform.prev");
    yb_fs_remove(prev, NULL);
    free(prev);
}

bool yc_desk_platform_back(const char *dir) {
    char *now = at(dir, "platform.json"), *prev = at(dir, "platform.prev"), *bad = at(dir, "platform.refused");
    size_t n = 0;
    char *t = yb_fs_read(prev, YC_PLATFORM_MAX, &n);
    bool trial = t != NULL;
    if (trial) {
        yb_fs_rename(now, bad, NULL);
        trial = n ? yb_fs_rename(prev, now, NULL) : yb_fs_remove(prev, NULL);   /* (false: not tried for ever) */
    }
    free(t);
    free(now); free(prev); free(bad);
    return trial;
}
