/* The trash elsewhere: the freedesktop.org Trash specification. The item goes
 * to $XDG_DATA_HOME/Trash/files (~/.local/share/Trash) under a name not taken
 * yet, with an info file saying where it came from and when, written first
 * and exclusively; a file on another disk is refused rather than copied. The
 * file manager shows the folder that holds it (xdg-open). */
#include "os/trash.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/proc.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void mkdirs(const char *path) { yb_fs_mkdirs(path, YB_FS_PRIVATE, NULL); }

int yb_trash(const char *path, char *err, size_t cap) {
    int tr;
    if (yb_trash_test(path, err, cap, &tr)) return tr;   /* tests: their folder, never the user's trash */
    const char *data = getenv("XDG_DATA_HOME"), *home = yb_home_dir();
    char trash[4096];
    if (data && *data) yb_snprintf(trash, sizeof trash, "%s/Trash", data);
    else if (home) yb_snprintf(trash, sizeof trash, "%s/.local/share/Trash", home);
    else { if (err) yb_snprintf(err, cap, "\x01" "core-trash-no-home"); return -1; }
    char files[4200], info[4200];
    yb_snprintf(files, sizeof files, "%s/files", trash);
    yb_snprintf(info, sizeof info, "%s/info", trash);
    mkdirs(files);
    mkdirs(info);
    const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path;
    char base[512], info_path[4800], dest[4800];
    int fd = -1;
    for (int k = 0; k < 1000 && fd < 0; k++) {
        if (k) yb_snprintf(base, sizeof base, "%s.%d", name, k);
        else yb_snprintf(base, sizeof base, "%s", name);
        yb_snprintf(info_path, sizeof info_path, "%s/%s.trashinfo", info, base);
        fd = open(info_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0 && errno != EEXIST) break;
    }
    if (fd < 0) { if (err) yb_snprintf(err, cap, "\x01" "core-trash-unwritable"); return -1; }
    char when[32];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", &tm);
    /* the path, percent-encoded but for unreserved characters and / */
    FILE *f = fdopen(fd, "w");
    fprintf(f, "[Trash Info]\nPath=");
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/-._~", *p)) fputc(*p, f);
        else fprintf(f, "%%%02X", *p);
    }
    fprintf(f, "\nDeletionDate=%s\n", when);
    fclose(f);
    yb_snprintf(dest, sizeof dest, "%s/%s", files, base);
    if (rename(path, dest) == 0) return 0;
    int e = errno;
    unlink(info_path);
    if (err) yb_snprintf(err, cap, e == EXDEV ? "\x01" "core-trash-other-disk" : "\x01" "core-trash-failed" "\x1f" "%s", strerror(e));
    return -1;
}

void yb_reveal(const char *path) {
    char dir[4096];
    yb_snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) *slash = 0;
    char *argv[] = { "xdg-open", dir, NULL };
    char *out = NULL;
    yb_run(NULL, argv, NULL, &out, 4096);
    free(out);
}
