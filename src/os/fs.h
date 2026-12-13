/* The file system's writing side, one way on every platform (docs/design/os/fs.md). What differs per platform is here
 * and nowhere else: Windows' "C:" a mkdir neither makes nor calls existing, a directory junction removed as a link
 * (never what it points at), a read-only file removed all the same, rename over an existing file, a file another
 * program holds open (renamed or removed again for a moment: F8). Reading stays libuv's (uv_fs_stat, uv_fs_scandir):
 * it differs nowhere.
 *
 * Synchronous: a pool's work function calls these (the core's loop and the UI thread do no disk I/O). Any thread.
 * Each returns true when done; `err`, when not NULL, gets libuv's negative error (0 when done), which
 * yc_fs_err_text turns into the reason a person reads. Tests: tests/unit/test_fs.c, run on macOS and 102windev. */
#ifndef YC_FS_H
#define YC_FS_H

#include <stdbool.h>
#include <stddef.h>

#define YC_FS_PRIVATE 0700        /* a folder of ycode's own (the data folder, an account's): only its owner */
#define YC_FS_SHARED 0755         /* a folder in the person's project or elsewhere theirs */
#define YC_FS_FILE_PRIVATE 0600   /* a file with a key or a token in it, or only ycode's */
#define YC_FS_FILE_SHARED 0644

typedef enum { YC_FS_NONE, YC_FS_FILE, YC_FS_DIR, YC_FS_LINK, YC_FS_OTHER } yc_fs_kind;

/* what is at path; follow false: a link (a symbolic link, Windows' junction) is YC_FS_LINK, not what it points at */
yc_fs_kind yc_fs_kind_of(const char *path, bool follow);
bool yc_fs_exists(const char *path);   /* anything there, a link followed */

/* the whole file, NUL after it (not counted in len); NULL when it cannot be read or is larger than max (UV_EFBIG) */
char *yc_fs_read(const char *path, size_t max, size_t *len);
char *yc_fs_read_err(const char *path, size_t max, size_t *len, int *err);

/* the folder and the ones above it. Only the folder's own result counts (one above it may not be made and still be
 * there: Windows' "C:", a share's "\\server", a parent one may go through but not write); one there already must be
 * a folder (else UV_ENOTDIR). mode: YC_FS_PRIVATE or YC_FS_SHARED, for the folders made (ones there keep theirs) */
bool yc_fs_mkdirs(const char *path, int mode, int *err);

/* one folder, never over what is there (UV_EEXIST): a new folder the person asked for */
bool yc_fs_mkdir(const char *path, int mode, int *err);

/* written whole or not at all (A6): a temporary file beside it with a random name, made with its mode from the
 * start (an existing file's mode, else new_mode: never readable by others while a key is being written; a private
 * new_mode, 0600, takes the group's and others' bits from an existing one too), synced,
 * renamed over. A link is followed: the file it names changes, the link stays. The temporary file goes on failure */
bool yc_fs_write_atomic(const char *path, const void *data, size_t n, int new_mode, int *err);
typedef struct { const void *p; size_t n; } yc_fs_part;
bool yc_fs_write_atomic_parts(const char *path, const yc_fs_part *parts, int nparts, int new_mode, int *err);   /* one after another */

/* a scratch file written straight (truncated, not synced, not renamed): an input handed to a program and removed after
 * (a formatter's, git's stdin). Nobody reads it while it is written; anything kept goes through yc_fs_write_atomic */
bool yc_fs_write_file(const char *path, const void *data, size_t n, int mode, int *err);

/* from to to, replacing a file there (the C library's on Windows does not). Not across disks (UV_EXDEV) */
bool yc_fs_rename(const char *from, const char *to, int *err);

/* a file, a link (never what it points at) or an empty folder; a read-only file too. Nothing there: true */
bool yc_fs_remove(const char *path, int *err);

/* a folder and all in it; links inside removed as links. Deeper than max_depth: stopped, false (UV_ELOOP), what was
 * removed stays removed. Nothing there: true */
bool yc_fs_rmtree(const char *path, int max_depth, int *err);

/* a link at `at` to the folder `target` (absolute): a symbolic link, Windows' directory junction (no rights needed;
 * the target must be on a local disk) */
bool yc_fs_link_dir(const char *target, const char *at, int *err);

/* the temporary files yc_fs_write_atomic leaves when the process dies between writing and renaming, in one folder
 * (not below it): removed when older than a minute. The data folder's at start (CLAUDE.md: 启动时收拾). Returns how
 * many */
int yc_fs_sweep_temps(const char *dir);

/* err as the reason a person reads: "\x0e" + a core-fs-err-* id the UI translates (yc_tr_core), or libuv's own
 * words for one not listed. A static string */
const char *yc_fs_err_text(int err);

#endif
