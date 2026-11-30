/* yc_copy_file on macOS and Linux (copy.h) */
#include "os/copy.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/clonefile.h>
#endif
#ifdef __linux__
#include <sys/ioctl.h>
#include <linux/fs.h>   /* FICLONE */
#endif

#define COPY_CHUNK (256u << 10)

static int copy_link(const char *from, const char *to) {
    char target[4096];
    ssize_t n = readlink(from, target, sizeof target - 1);
    if (n < 0) return -1;
    target[n] = 0;
    return symlink(target, to) == 0 ? 0 : -1;
}

int yc_copy_file(const char *from, const char *to, bool *cloned) {
    if (cloned) *cloned = false;
    struct stat st;
    if (lstat(from, &st) != 0) return -1;
    if (S_ISLNK(st.st_mode)) return copy_link(from, to);
    if (!S_ISREG(st.st_mode)) return -1;
#ifdef __APPLE__
    if (clonefile(from, to, CLONE_NOFOLLOW) == 0) { if (cloned) *cloned = true; return 0; }
#endif
    int in = open(from, O_RDONLY | O_CLOEXEC);
    if (in < 0) return -1;
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, st.st_mode & 0777);
    if (out < 0) { close(in); return -1; }
#ifdef __linux__
    if (ioctl(out, FICLONE, in) == 0) { close(in); close(out); if (cloned) *cloned = true; return 0; }
#endif
    char *buf = malloc(COPY_CHUNK);
    int rc = buf ? 0 : -1;
    while (rc == 0) {
        ssize_t n = read(in, buf, COPY_CHUNK);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { if (n < 0) rc = -1; break; }
        for (ssize_t done = 0; done < n;) {
            ssize_t w = write(out, buf + done, (size_t)(n - done));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) { rc = -1; break; }
            done += w;
        }
    }
    free(buf);
    close(in);
    if (close(out) != 0) rc = -1;
    if (rc != 0) unlink(to);   /* not half a file */
    return rc;
}
