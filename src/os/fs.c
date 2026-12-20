/* os/fs.h on libuv, the same code on every platform; the few places Windows needs more are marked _WIN32
 * (docs/design/os/fs.md F1–F8; what was measured on 102windev is in docs/platform.md). */
#include "os/fs.h"
#include "base/app.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <uv.h>

#ifndef S_IFMT
#define S_IFMT 0170000
#endif
#define KIND_LNK 0120000
#define KIND_DIR 0040000
#define KIND_REG 0100000

/* yb_fs_write_atomic's temporary files: <name>.<app id>-<8 hex> (<name>.ycode-1a2b3c4d) */
#define TEMP_STALE_S 60              /* a temporary file older than this nobody is writing any more */
#define SWEEP_MAX 4096               /* entries looked at in one folder by yb_fs_sweep_temps: the rest next start */

static bool fail(int *err, int e) { if (err) *err = e; return e == 0; }

/* F9: Windows without long paths turned on says a path over MAX_PATH is not there (ENOENT): said as too long */
#ifdef _WIN32
#define WIN_MAX_PATH 260
static int sized(const char *path, int e) { return e == UV_ENOENT && path && strlen(path) >= WIN_MAX_PATH ? UV_ENAMETOOLONG : e; }
#else
static int sized(const char *path, int e) { (void)path; return e; }
#endif

/* F8: Windows refuses to rename or remove a file another program has open without FILE_SHARE_DELETE (an agent, the
 * virus scanner, an editor), mostly for a moment. 10, 20, 40, 80, 160 ms: about 300 ms in all, then the error */
#ifdef _WIN32
static bool held(int r) { return r == UV_EBUSY || r == UV_EPERM || r == UV_EACCES; }
#define RETRY(call) do { int r_ = (call); for (int ms_ = 10; held(r_) && ms_ <= 160; ms_ *= 2) { uv_sleep(ms_); r_ = (call); } rc = r_; } while (0)
#else
#define RETRY(call) do { rc = (call); } while (0)
#endif

static int do_rename(const char *from, const char *to) {
    uv_fs_t req;
    int r = uv_fs_rename(NULL, &req, from, to, NULL);
    uv_fs_req_cleanup(&req);
    return r;
}

static int do_unlink(const char *path) {   /* libuv's: on Windows it clears read-only and removes a directory link */
    uv_fs_t req;
    int r = uv_fs_unlink(NULL, &req, path, NULL);
    uv_fs_req_cleanup(&req);
    return r;
}

static int do_rmdir(const char *path) {
    uv_fs_t req;
    int r = uv_fs_rmdir(NULL, &req, path, NULL);
    uv_fs_req_cleanup(&req);
    return r;
}

yb_fs_kind yb_fs_kind_of(const char *path, bool follow) {
    if (!path || !*path) return YB_FS_NONE;
    uv_fs_t req;
    int r = follow ? uv_fs_stat(NULL, &req, path, NULL) : uv_fs_lstat(NULL, &req, path, NULL);
    unsigned long mode = r == 0 ? (unsigned long)(req.statbuf.st_mode & S_IFMT) : 0;
    uv_fs_req_cleanup(&req);
    if (r != 0) return YB_FS_NONE;
    if (mode == KIND_LNK) return YB_FS_LINK;
#ifdef _WIN32
    if (mode == KIND_DIR && !follow) {   /* a junction libuv calls a folder: one it can read as a link is a link */
        int l = uv_fs_readlink(NULL, &req, path, NULL);
        uv_fs_req_cleanup(&req);
        if (l == 0) return YB_FS_LINK;
    }
#endif
    return mode == KIND_DIR ? YB_FS_DIR : mode == KIND_REG ? YB_FS_FILE : YB_FS_OTHER;
}

bool yb_fs_exists(const char *path) { return yb_fs_kind_of(path, true) != YB_FS_NONE; }

char *yb_fs_read_err(const char *path, size_t max, size_t *len, int *err) {
    if (len) *len = 0;
    if (err) *err = 0;
    uv_fs_t req;
    int fd = uv_fs_open(NULL, &req, path, UV_FS_O_RDONLY, 0, NULL);
    uv_fs_req_cleanup(&req);
    if (fd < 0) { fail(err, sized(path, fd)); return NULL; }
    yb_buf b = { 0 };
    char chunk[16384];
    int e = 0;
    for (;;) {
        uv_buf_t ub = uv_buf_init(chunk, sizeof chunk);
        int n = uv_fs_read(NULL, &req, fd, &ub, 1, -1, NULL);
        uv_fs_req_cleanup(&req);
        if (n < 0) { e = n; break; }
        if (n == 0) break;
        if (b.len + (size_t)n > max) { e = UV_EFBIG; break; }
        yb_buf_append(&b, chunk, (size_t)n);
    }
    uv_fs_close(NULL, &req, fd, NULL);
    uv_fs_req_cleanup(&req);
    if (e) { yb_buf_free(&b); fail(err, e); return NULL; }
    if (len) *len = b.len;
    return yb_buf_take(&b);   /* (NUL after it) */
}

char *yb_fs_read(const char *path, size_t max, size_t *len) { return yb_fs_read_err(path, max, len, NULL); }

bool yb_fs_mkdir(const char *path, int mode, int *err) {
    uv_fs_t req;
    int r = uv_fs_mkdir(NULL, &req, path, mode, NULL);
    uv_fs_req_cleanup(&req);
    return fail(err, r);
}

bool yb_fs_mkdirs(const char *path, int mode, int *err) {
    if (!path || !*path) return fail(err, UV_EINVAL);
    char *p = yb_strdup(path);
    int e = 0;
    for (char *s = p + 1; ; s++) {
        if (*s == '/' || *s == '\\' || !*s) {
            char c = *s;
            *s = 0;
            uv_fs_t req;
            int r = uv_fs_mkdir(NULL, &req, p, mode, NULL);
            uv_fs_req_cleanup(&req);
            if (!c || !s[1]) e = r == UV_EEXIST ? 0 : r;   /* the folder itself (a separator may end the path) */
            *s = c;
            if (!c) break;
        }
    }
    free(p);
    if (!e) {
        yb_fs_kind k = yb_fs_kind_of(path, true);
        if (k == YB_FS_NONE) e = UV_ENOENT;
        else if (k != YB_FS_DIR) e = UV_ENOTDIR;
    }
    return fail(err, sized(path, e));
}

bool yb_fs_write_atomic(const char *path, const void *data, size_t n, int new_mode, int *err) {
    yb_fs_part one = { data, n };
    return yb_fs_write_atomic_parts(path, &one, 1, new_mode, err);
}

bool yb_fs_write_atomic_parts(const char *path, const yb_fs_part *parts, int nparts, int new_mode, int *err) {
    uv_fs_t req;
    char *real = NULL;
    if (uv_fs_realpath(NULL, &req, path, NULL) == 0 && req.ptr) real = yb_strdup(req.ptr);
    uv_fs_req_cleanup(&req);
    const char *target = real ? real : path;   /* not there yet: as named */
    int mode = new_mode;
    bool had = uv_fs_stat(NULL, &req, target, NULL) == 0;
    if (had) mode = (int)(req.statbuf.st_mode & 07777);
    if (had && !(new_mode & 077)) mode &= 0700;   /* a private one stays private even if it was not (a key in it) */
    uv_fs_req_cleanup(&req);
    unsigned char rnd[4] = { 0 };
    uv_random(NULL, NULL, rnd, sizeof rnd, 0, NULL);
    char *tmp = yb_printf("%s.%s-%02x%02x%02x%02x", target, YB_APP.id, rnd[0], rnd[1], rnd[2], rnd[3]);
    int e = 0;
    int fd = uv_fs_open(NULL, &req, tmp, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_EXCL, mode, NULL);   /* its mode from the start */
    uv_fs_req_cleanup(&req);
    if (fd < 0) e = fd;
    else {
        for (int k = 0; !e && k < nparts; k++) {
            const char *data = parts[k].p;
            size_t n = parts[k].n;
            for (size_t at = 0; !e && at < n;) {
                size_t chunk = n - at > (1u << 30) ? (1u << 30) : n - at;
                uv_buf_t b = uv_buf_init((char *)data + at, (unsigned)chunk);
                int w = uv_fs_write(NULL, &req, fd, &b, 1, -1, NULL);
                uv_fs_req_cleanup(&req);
                if (w < 0) e = w; else if (w == 0) e = UV_EIO; else at += (size_t)w;
            }
        }
        if (!e) { e = uv_fs_fsync(NULL, &req, fd, NULL); uv_fs_req_cleanup(&req); }
        int c = uv_fs_close(NULL, &req, fd, NULL);
        uv_fs_req_cleanup(&req);
        if (!e) e = c;
        if (!e && had) { uv_fs_chmod(NULL, &req, tmp, mode, NULL); uv_fs_req_cleanup(&req); }   /* (the umask took from it) */
        if (!e) { int rc; RETRY(do_rename(tmp, target)); e = rc; }
        if (e) do_unlink(tmp);
    }
    free(tmp);
    free(real);
    return fail(err, sized(path, e));
}

bool yb_fs_write_file(const char *path, const void *data, size_t n, int mode, int *err) {
    uv_fs_t req;
    int fd = uv_fs_open(NULL, &req, path, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_TRUNC, mode, NULL);
    uv_fs_req_cleanup(&req);
    if (fd < 0) return fail(err, sized(path, fd));
    int e = 0;
    for (size_t at = 0; !e && at < n;) {
        size_t chunk = n - at > (1u << 30) ? (1u << 30) : n - at;
        uv_buf_t b = uv_buf_init((char *)data + at, (unsigned)chunk);
        int w = uv_fs_write(NULL, &req, fd, &b, 1, -1, NULL);
        uv_fs_req_cleanup(&req);
        if (w < 0) e = w; else if (w == 0) e = UV_EIO; else at += (size_t)w;
    }
    int c = uv_fs_close(NULL, &req, fd, NULL);
    uv_fs_req_cleanup(&req);
    return fail(err, e ? e : c);
}

bool yb_fs_rename(const char *from, const char *to, int *err) {
    int rc;
    RETRY(do_rename(from, to));
    return fail(err, sized(strlen(from) > strlen(to) ? from : to, rc));
}

bool yb_fs_remove(const char *path, int *err) {
    int rc;
    yb_fs_kind k = yb_fs_kind_of(path, false);
    if (k == YB_FS_NONE) return fail(err, 0);
    if (k == YB_FS_DIR) RETRY(do_rmdir(path));
    else {
        RETRY(do_unlink(path));
        if (rc != 0 && k == YB_FS_LINK) rc = do_rmdir(path) == 0 ? 0 : rc;   /* a link to a folder some systems remove as a folder */
    }
    return fail(err, rc);
}

static int rmtree(const char *path, int depth, int max_depth) {
    if (depth > max_depth) return UV_ELOOP;
    uv_fs_t req;
    int e = 0;
    if (uv_fs_scandir(NULL, &req, path, 0, NULL) >= 0) {
        uv_dirent_t d;
        while (uv_fs_scandir_next(&req, &d) != UV_EOF) {
            char *p = yb_printf("%s/%s", path, d.name);
            int r = 0;
            if (yb_fs_kind_of(p, false) == YB_FS_DIR) r = rmtree(p, depth + 1, max_depth);   /* a link is not followed */
            else yb_fs_remove(p, &r);
            if (r && !e) e = r;
            free(p);
        }
    }
    uv_fs_req_cleanup(&req);
    if (e) return e;
    int r = 0;
    yb_fs_remove(path, &r);
    return r;
}

bool yb_fs_rmtree(const char *path, int max_depth, int *err) {
    yb_fs_kind k = yb_fs_kind_of(path, false);
    if (k == YB_FS_NONE) return fail(err, 0);
    if (k != YB_FS_DIR) return yb_fs_remove(path, err);
    return fail(err, rmtree(path, 0, max_depth));
}

bool yb_fs_link_dir(const char *target, const char *at, int *err) {
    uv_fs_t req;
    int r = uv_fs_symlink(NULL, &req, target, at, UV_FS_SYMLINK_DIR | UV_FS_SYMLINK_JUNCTION, NULL);
    uv_fs_req_cleanup(&req);
    return fail(err, r);
}

static bool temp_name(const char *name) {   /* <something>.ycode-<8 hex> */
    char mark[48];
    yb_snprintf(mark, sizeof mark, ".%s-", YB_APP.id);
    const char *m = strstr(name, mark);
    if (!m || m == name) return false;
    const char *h = m + strlen(mark);
    for (int i = 0; i < 8; i++) {
        char c = h[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return h[8] == 0;
}

int yb_fs_sweep_temps(const char *dir) {
    uv_fs_t req;
    int n = 0, seen = 0;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return 0; }
    uv_timeval64_t now;
    uv_gettimeofday(&now);
    uv_dirent_t d;
    while (uv_fs_scandir_next(&req, &d) != UV_EOF && seen++ < SWEEP_MAX) {
        if (d.type == UV_DIRENT_DIR || !temp_name(d.name)) continue;
        char *p = yb_printf("%s/%s", dir, d.name);
        uv_fs_t st;
        bool old = uv_fs_lstat(NULL, &st, p, NULL) == 0 && now.tv_sec - (int64_t)st.statbuf.st_mtim.tv_sec > TEMP_STALE_S;
        uv_fs_req_cleanup(&st);
        if (old && yb_fs_remove(p, NULL)) n++;
        free(p);
    }
    uv_fs_req_cleanup(&req);
    return n;
}

const char *yb_fs_err_text(int err) {
    switch (err) {
    case UV_EACCES: case UV_EPERM: return YB_T_REF "core-fs-err-access";
    case UV_ENOENT: return YB_T_REF "core-fs-err-missing";
    case UV_ENOTDIR: return YB_T_REF "core-fs-err-notdir";
    case UV_EISDIR: return YB_T_REF "core-fs-err-isdir";
    case UV_EEXIST: return YB_T_REF "core-fs-err-exists";
    case UV_ENAMETOOLONG: return YB_T_REF "core-fs-err-toolong";
    case UV_EBUSY: return YB_T_REF "core-fs-err-busy";
    case UV_ENOSPC: return YB_T_REF "core-fs-err-full";
    case UV_EROFS: return YB_T_REF "core-fs-err-readonly";
    case UV_EINVAL: return YB_T_REF "core-fs-err-name";
    case UV_EXDEV: return YB_T_REF "core-fs-err-otherdisk";
    case UV_ELOOP: return YB_T_REF "core-fs-err-deep";
    case UV_EFBIG: return YB_T_REF "core-fs-err-large";
    default: return err ? uv_strerror(err) : "";
    }
}
