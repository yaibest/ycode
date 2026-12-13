/* This machine's id (daemon.h yc_machine_id). */
#include "os/daemon.h"
#include "base/util.h"
#include "os/fs.h"
#include <uv.h>
#include <stdlib.h>
#include <string.h>

static bool hex32(const char *s, size_t n) {
    if (n < 32) return false;
    for (int i = 0; i < 32; i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}

const char *yc_machine_id(void) {
    static char id[40];
    if (id[0]) return id;
    char *dir = yc_data_dir(), *path = yc_printf("%s/machine.id", dir);
    size_t n = 0;
    char *text = yc_fs_read(path, 64, &n);
    if (text && hex32(text, n)) { memcpy(id, text, 32); id[32] = 0; }
    free(text);
    if (!id[0]) {
        unsigned char r[16];
        if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) memset(r, 0, sizeof r);
        for (int i = 0; i < 16; i++) yc_snprintf(id + i * 2, 3, "%02x", r[i]);
        yc_fs_mkdirs(dir, YC_FS_SHARED, NULL);
        yc_fs_write_atomic(path, id, 32, YC_FS_FILE_PRIVATE, NULL);
    }
    free(path); free(dir);
    return id;
}
