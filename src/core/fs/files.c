/* Reading the thread's folder for the files panel and @ mentions, on the
 * thread pool. Paths from the UI are relative to the thread's folder and may
 * not leave it. Text files over FILE_PREVIEW_MAX come back as FILE_LARGE with
 * no content: the editor reads them itself, on a thread of its own. */
#include "base/util.h"
#include "core/core_internal.h"
#include "os/net.h"
#include "media/image.h"
#include "core/fs/watch.h"
#include "core/res.h"
#include "text/linediff.h"
#include "text/gitpath.h"
#include "core/lanes.h"
#include "os/proc.h"
#include "os/trash.h"
#include "os/copy.h"
#include "os/fs.h"
#include "core/git/gitops.h"
#include "os/env.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <uv.h>

#define FILE_PREVIEW_MAX (1u << 20)        /* larger text files: FILE_LARGE, read by the editor */
#define INDEX_MAX (16u << 20)

typedef struct {
    int kind;
    int64_t thread;
    char *root, *rel;
    yc_msg *reply;          /* sent from done() */
    char *data;             /* CMD_SAVE_FILE: the text */
    size_t ndata;
    int req;                /* CMD_FILE_OP: the operation; CMD_PICTURE: its seq */
} file_job;

/* rejects absolute paths and any ".." component */
bool yc_safe_rel(const char *rel) {
    if (!rel) return false;
    if (rel[0] == '/' || rel[0] == '\\') return false;
    for (const char *p = rel; *p;) {
        size_t n = strcspn(p, "/\\");
        if (n == 2 && p[0] == '.' && p[1] == '.') return false;
        p += n;
        if (*p) p++;
    }
    return true;
}

/* a symbolic link (a junction on Windows) as what it points at: UV_DIRENT_DIR or UV_DIRENT_FILE, its link mark
 * in *link (1 a link, 2 one whose target is not there; 0 none). One stat for a link (or a type readdir does
 * not know), none for the rest */
#define LINK_NONE 0
#define LINK_OK 1
#define LINK_BROKEN 2
static uv_dirent_type_t entry_type(const char *dir, const uv_dirent_t *e, int *link) {
    *link = LINK_NONE;
    if (e->type != UV_DIRENT_LINK && e->type != UV_DIRENT_UNKNOWN) return e->type;
    char *p = yb_printf("%s/%s", dir, e->name);
    uv_fs_t req;
    bool was_link = e->type == UV_DIRENT_LINK;
    if (!was_link) {   /* readdir did not say (some file systems): lstat does */
        was_link = uv_fs_lstat(NULL, &req, p, NULL) == 0 && (req.statbuf.st_mode & S_IFMT) == S_IFLNK;
        uv_fs_req_cleanup(&req);
    }
    int rc = uv_fs_stat(NULL, &req, p, NULL);
    uv_dirent_type_t t = rc == 0 && (req.statbuf.st_mode & S_IFMT) == S_IFDIR ? UV_DIRENT_DIR : UV_DIRENT_FILE;
    uv_fs_req_cleanup(&req);
    free(p);
    if (was_link) *link = rc == 0 ? LINK_OK : LINK_BROKEN;
    return t;
}

static int cmp_entries(const void *a, const void *b) {
    const uv_dirent_t *x = a, *y = b;
    bool dx = x->type == UV_DIRENT_DIR, dy = y->type == UV_DIRENT_DIR;
    if (dx != dy) return dx ? -1 : 1;
    /* case does not matter, then bytes (Winc's tree order: a.txt before AGENTS.md) */
    for (const unsigned char *p = (const unsigned char *)x->name, *q = (const unsigned char *)y->name;; p++, q++) {
        int a = *p >= 'A' && *p <= 'Z' ? *p + 32 : *p, c = *q >= 'A' && *q <= 'Z' ? *q + 32 : *q;
        if (a != c) return a - c;
        if (!*p) break;
    }
    return strcmp(x->name, y->name);
}

typedef struct { uv_dirent_t e; unsigned char link; } dir_ent;   /* RK_DIR's entry and its link mark, sorted together */
static int cmp_dir_ents(const void *a, const void *b) { return cmp_entries(&((const dir_ent *)a)->e, &((const dir_ent *)b)->e); }


static bool ends_with_ci(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    if (m > n) return false;
    for (size_t i = 0; i < m; i++) {
        char a = s[n - m + i], b = suffix[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (a != b) return false;
    }
    return true;
}

static bool is_image(const char *path) {
    const char *exts[] = { ".png", ".jpg", ".jpeg", ".gif", ".bmp", NULL };
    for (int i = 0; exts[i]; i++) if (ends_with_ci(path, exts[i])) return true;
    return false;
}

#define INDEX_DIRS 65536   /* folders added to the index at most (their table is twice that); past it the rest are left out */

static uint64_t dir_hash(const char *s, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
    return h;
}

/* the folders of the paths in out[0..len) (each line's every "a/", "a/b/"), once each, appended as lines ending in
 * "/" after the files: an @ mention names a folder too */
static char *with_folders(char *out, size_t *len) {
    enum { SLOTS = INDEX_DIRS * 2 };
    struct slot { uint32_t at, n; } *set = calloc(SLOTS, sizeof *set);   /* at + 1 (0 empty), into out */
    if (!set) return out;
    yb_buf b = { 0 };
    yb_buf_append(&b, out, *len);
    int dirs = 0;
    for (size_t i = 0; i < *len && dirs < INDEX_DIRS;) {
        size_t e = i;
        while (e < *len && out[e] != '\n') e++;
        for (size_t k = i; k < e && dirs < INDEX_DIRS; k++) {
            if (out[k] != '/') continue;
            size_t n = k - i;   /* "a/b" of "a/b/c" */
            uint64_t h = dir_hash(out + i, n);
            size_t s = (size_t)(h % SLOTS);
            bool seen = false;
            while (set[s].at) {
                if (set[s].n == n && !memcmp(out + set[s].at - 1, out + i, n)) { seen = true; break; }
                s = (s + 1) % SLOTS;
            }
            if (seen) continue;
            set[s].at = (uint32_t)i + 1;
            set[s].n = (uint32_t)n;
            yb_buf_append(&b, out + i, n);
            yb_buf_puts(&b, "/\n");
            dirs++;
        }
        i = e + 1;
    }
    free(set);
    free(out);
    *len = b.len;
    return yb_buf_take(&b);
}

/* RK_FILEINDEX: git's list of the folder's files, a path a line (cut at INDEX_MAX, at a line's end), then their
 * folders, each once with a "/" at its end; empty when it is not a repository */
char *yc_res_fileindex(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)key; (void)extra;
    char *out = NULL;
    size_t len = 0;
    char *ls[] = { "git", "ls-files", "--cached", "--others", "--exclude-standard", NULL };
    bool cut = false;
    int rc = yb_run_bytes_head(root, ls, &out, &len, INDEX_MAX, &cut);
    if (rc != 0 || !out) {   /* A4: a failure is an error (the list held stays); not a repository: none */
        free(out);
        if (rc != 0 && (*err = yc_git_failure(root, rc))) return NULL;
        out = NULL;
        len = 0;
    }
    while (len && out[len - 1] != '\n') len--;   /* cut at INDEX_MAX: the path cut there goes, the rest is the list */
    if (!out) out = yb_strdup("");
    else { out[len] = 0; out = with_folders(out, &len); }
    *n = len;
    return out;
}

/* the whole text to a temporary file beside the file, then renamed over it,
 * so the file is never half written; its permissions are kept */
static void save_file(file_job *j) {
    char *path = yb_printf("%s/%s", j->root, j->rel);
    yc_msg *m = yc_msg_new(EV_FILE_SAVED);
    m->thread = j->thread;
    m->s1 = yb_strdup(j->rel);
    bool ok = yb_fs_write_atomic(path, j->data, j->ndata, YB_FS_FILE_SHARED, NULL);   /* A6: a link stays a link, synced, its permissions kept */
    if (!ok) m->s2 = yc_t("core-save-failed", j->rel, NULL);
    m->i1 = ok;
    j->reply = m;
    free(path);
}

/* the folders above a new entry's path, made as needed ("a/b/c.txt": a, then a/b): the tree's
 * name field takes a path, as Winc's does */
static void make_parents(const char *root, const char *rel) {
    const char *slash = strrchr(rel, '/');
    if (!slash) return;
    char *dir = yb_printf("%s/%.*s", root, (int)(slash - rel), rel);
    yb_fs_mkdirs(dir, YB_FS_SHARED, NULL);   /* there already: fine */
    free(dir);
}

/* each part of a new name good on every system (docs/design/os/fs.md F10: the repository goes to Windows too) */
static bool names_ok(const char *rel) {
    if (!rel || !*rel) return false;
    for (const char *a = rel; ; ) {
        const char *e = strchr(a, '/');
        size_t n = e ? (size_t)(e - a) : strlen(a);
        if (!yb_path_name_ok(a, n)) return false;
        if (!e) return true;
        a = e + 1;
    }
}

/* ---- moving and copying (the tree's drag and drop) ---- */

#define COPY_FILES_MAX 100000             /* a copy of more: stopped, what was copied removed, said */
#define COPY_BYTES_MAX (16ull << 30)
#define COPY_DEPTH_MAX 64
#define COPY_SECONDS 600.0                /* its deadline (the task's, yb_task_opts.seconds); past it: as the limits */
#define COPY_NAME_TRIES 1000              /* "name 2.ext" .. "name 1000.ext"; all there: refused */

typedef struct { int files; uint64_t bytes; uint64_t start; double seconds; yb_cancel *cancel; bool over; } copy_budget;

static bool copy_stopped(copy_budget *b) {
    if (b->over) return true;
    if (b->files > COPY_FILES_MAX || b->bytes > COPY_BYTES_MAX || yb_cancel_is_set(b->cancel) ||
        (double)(uv_hrtime() - b->start) / 1e9 > b->seconds)
        b->over = true;
    return b->over;
}

/* from (a file, a link or a folder) to to, which is not there; its folder is. A folder's links are copied as links. */
static int copy_any(const char *from, const char *to, copy_budget *b, int depth) {
    if (depth > COPY_DEPTH_MAX) return UV_ELOOP;
    if (copy_stopped(b)) return UV_ECANCELED;
    uv_fs_t st;
    int r = uv_fs_lstat(NULL, &st, from, NULL);
    uint64_t mode = st.statbuf.st_mode, size = st.statbuf.st_size;
    uv_fs_req_cleanup(&st);
    if (r < 0) return r;
    if ((mode & S_IFMT) != S_IFDIR) {
        b->files++;
        b->bytes += size;
        if (copy_stopped(b)) return UV_ECANCELED;
        bool cloned = false;
        return yb_copy_file(from, to, &cloned) == 0 ? 0 : UV_EIO;
    }
    if (!yb_fs_mkdir(to, YB_FS_SHARED, &r)) return r;
    uv_fs_t req;
    r = uv_fs_scandir(NULL, &req, from, 0, NULL);
    if (r < 0) { uv_fs_req_cleanup(&req); return r; }
    r = 0;
    uv_dirent_t e;
    while (!r && uv_fs_scandir_next(&req, &e) != UV_EOF) {
        char *a = yb_printf("%s/%s", from, e.name), *c = yb_printf("%s/%s", to, e.name);
        r = copy_any(a, c, b, depth + 1);
        free(a);
        free(c);
    }
    uv_fs_req_cleanup(&req);
    return r;
}

/* a name for name in the folder dir (rel, "" the root) that is not taken: name, else "name 2.ext", "name 3.ext"..
 * (a folder's, or one with no extension: "name 2"); NULL when all are */
static char *free_name(const char *root, const char *dir, const char *name, bool is_dir) {
    const char *dot = is_dir ? NULL : strrchr(name, '.');
    if (dot == name) dot = NULL;   /* ".env": all of it the name */
    size_t stem = dot ? (size_t)(dot - name) : strlen(name);
    for (int k = 1; k <= COPY_NAME_TRIES; k++) {
        char *rel = k == 1 ? (*dir ? yb_printf("%s/%s", dir, name) : yb_strdup(name))
                           : (*dir ? yb_printf("%s/%.*s %d%s", dir, (int)stem, name, k, dot ? dot : "") : yb_printf("%.*s %d%s", (int)stem, name, k, dot ? dot : ""));
        char *full = yb_printf("%s/%s", root, rel);
        bool taken = yb_fs_kind_of(full, false) != YB_FS_NONE;
        free(full);
        if (!taken) return rel;
        free(rel);
    }
    return NULL;
}

static char *real_path(const char *p) {
    uv_fs_t req;
    char *out = uv_fs_realpath(NULL, &req, p, NULL) == 0 && req.ptr ? yb_strdup(req.ptr) : NULL;
    uv_fs_req_cleanup(&req);
    return out;
}

/* is in under (the same path, or inside it)? */
static bool path_within(const char *in, const char *under) {
    size_t n = strlen(under);
    while (n > 1 && (under[n - 1] == '/' || under[n - 1] == '\\')) n--;
    return !strncmp(in, under, n) && (in[n] == 0 || in[n] == '/' || in[n] == '\\');
}

/* FILE_OP_COPY (from: rel, inside the folder) and FILE_OP_IMPORT (from: an absolute path, dropped from outside): into
 * the folder dir (rel), under a name not taken; *out the new path. A copy cut short (a limit, the deadline, a failure)
 * is removed, not left half there */
static int copy_into(const char *root, const char *from, const char *dir, char **out) {
    *out = NULL;
    yb_fs_kind k = yb_fs_kind_of(from, false);
    if (k == YB_FS_NONE) return UV_ENOENT;
    char *dest_dir = *dir ? yb_printf("%s/%s", root, dir) : yb_strdup(root);
    if (yb_fs_kind_of(dest_dir, true) != YB_FS_DIR) { free(dest_dir); return UV_ENOTDIR; }
    char *real_from = real_path(from), *real_dest = real_path(dest_dir);
    bool inside = k == YB_FS_DIR && real_from && real_dest && path_within(real_dest, real_from);   /* a folder into itself */
    free(real_from);
    free(real_dest);
    free(dest_dir);
    if (inside) return UV_EINVAL;
    char *rel = free_name(root, dir, yb_basename(from), k == YB_FS_DIR);
    if (!rel) return UV_EEXIST;
    char *to = yb_printf("%s/%s", root, rel);
    yb_run_limits lim = yb_run_limits_now();
    copy_budget b = { 0, 0, uv_hrtime(), COPY_SECONDS, lim.cancel, false };
    int r = copy_any(from, to, &b, 0);
    if (r < 0 && b.over) r = UV_E2BIG;   /* past a limit: said as such (the error at the end) */
    if (r < 0) {
        if (k == YB_FS_DIR) yb_fs_rmtree(to, COPY_DEPTH_MAX + 2, NULL);
        else yb_fs_remove(to, NULL);
        free(rel);
    } else *out = rel;
    free(to);
    return r;
}

/* FILE_OP_MOVE: rel to the path to (rel), never over one that is there, nor a folder into itself */
static int move_to(const char *root, const char *rel, const char *to) {
    if (path_within(to, rel)) return UV_EINVAL;
    char *a = yb_printf("%s/%s", root, rel), *b = yb_printf("%s/%s", root, to);
    int r = yb_fs_kind_of(b, false) != YB_FS_NONE ? UV_EEXIST : 0;
    if (!r) yb_fs_rename(a, b, &r);
    free(a);
    free(b);
    return r;
}

/* a new empty file or folder, never over one that is there; or a rename, never over one either */
static void file_op(file_job *j) {
    char *path = yb_printf("%s/%s", j->root, j->rel);
    yc_msg *m = yc_msg_new(EV_FILE_OP);
    m->thread = j->thread;
    m->i1 = j->req;
    uv_fs_t req;
    int r = 0;
    bool naming = j->req == FILE_OP_NEW_FILE || j->req == FILE_OP_NEW_DIR || j->req == FILE_OP_RENAME;
    /* (a rename: its new last name; the folders it is in are there already, whatever their names) */
    if (naming && !(j->req == FILE_OP_RENAME ? j->data && *j->data && names_ok(yb_basename(j->data)) : names_ok(j->rel))) {
        m->s1 = yb_strdup(j->req == FILE_OP_RENAME ? j->data : j->rel);
        m->i2 = 0;
        m->s2 = yc_t("core-op-failed", YB_T_REF "core-fs-err-name", NULL);
        j->reply = m;
        free(path);
        return;
    }
    if (j->req == FILE_OP_NEW_FILE || j->req == FILE_OP_NEW_DIR) make_parents(j->root, j->rel);
    if (j->req == FILE_OP_NEW_FILE) {
        r = uv_fs_open(NULL, &req, path, UV_FS_O_CREAT | UV_FS_O_EXCL | UV_FS_O_WRONLY, 0644, NULL);
        uv_fs_req_cleanup(&req);
        if (r >= 0) { uv_fs_close(NULL, &req, r, NULL); uv_fs_req_cleanup(&req); }
        m->s1 = yb_strdup(j->rel);
    } else if (j->req == FILE_OP_NEW_DIR) {
        yb_fs_mkdir(path, YB_FS_SHARED, &r);
        m->s1 = yb_strdup(j->rel);
    } else if (j->req == FILE_OP_TRASH) {
        char why[512] = "";
        const char *test_trash = getenv("YCODE_TRASH_DIR");   /* tests: never the user's own trash */
        if (test_trash && *test_trash) {
            const char *slash = strrchr(path, '/');
            char *to = yb_printf("%s/%s", test_trash, slash ? slash + 1 : path);
            yb_fs_rename(path, to, &r);
            if (r < 0) yb_snprintf(why, sizeof why, YC_T("core-op-failed") "\x1f%s", yb_fs_err_text(r));
            free(to);
        } else r = yb_trash(path, why, sizeof why);
        m->s1 = yb_strdup(j->rel);
        if (r < 0) { m->s2 = yb_strdup(why); m->i2 = 0; j->reply = m; free(path); return; }
    } else if (j->req == FILE_OP_MOVE) {
        if (!names_ok(yb_basename(j->data))) r = UV_EINVAL;
        else r = move_to(j->root, j->rel, j->data);
        m->s1 = yb_strdup(j->data);
        m->s3 = yb_strdup(j->rel);   /* where it was: the tabs follow, the folder it left is listed again */
    } else if (j->req == FILE_OP_COPY || j->req == FILE_OP_IMPORT) {
        char *from = j->req == FILE_OP_COPY ? yb_printf("%s/%s", j->root, j->rel) : yb_strdup(j->rel), *made = NULL;
        r = copy_into(j->root, from, j->data ? j->data : "", &made);
        m->s1 = made ? made : yb_strdup(yb_basename(j->rel));
        free(from);
    } else if (j->req == FILE_OP_REVEAL) {
        yb_reveal(path);
        free(path);
        yc_msg_free(m);
        return;
    } else {
        char *to = yb_printf("%s/%s", j->root, j->data);
        r = uv_fs_stat(NULL, &req, to, NULL) == 0 ? UV_EEXIST : 0;
        uv_fs_req_cleanup(&req);
        if (!r) yb_fs_rename(path, to, &r);
        free(to);
        m->s1 = yb_strdup(j->data);
    }
    m->i2 = r >= 0;
    if (r < 0)
        m->s2 = r == UV_EEXIST ? yc_t("core-already-there", m->s1, NULL)
              : r == UV_E2BIG && (j->req == FILE_OP_COPY || j->req == FILE_OP_IMPORT) ? yc_t("core-copy-too-big", m->s1, NULL)
              : r == UV_EINVAL && (j->req == FILE_OP_MOVE || j->req == FILE_OP_COPY || j->req == FILE_OP_IMPORT) ? yc_t("core-into-itself", m->s1, NULL)
              : yc_t("core-op-failed", yb_fs_err_text(r), NULL);
    j->reply = m;
    free(path);
}

/* ---- a picture pasted into a Markdown file (docs/design/editor/markdown-insert.md MI4) ---- */

#define PICTURE_NAMES 10000   /* "<file>-1.png" .. ; all there: refused */

/* data as <dir>/<the Markdown file's name>-<k>.png, dir "assets" or "images" beside the file when there is one, else its own
 * folder; never over a file that is there. *made its path (rel) */
int yc_picture_put(const char *root, const char *md, const char *data, size_t n, char **made) {
    *made = NULL;
    const char *base = yb_basename(md), *dot = strrchr(base, '.');
    int stem = (int)(dot && dot != base ? (size_t)(dot - base) : strlen(base)), up = (int)(base - md);   /* up: the folder with its "/" */
    static const char *const DIRS[] = { "assets/", "images/", "" };
    const char *sub = "";
    for (int i = 0; i < 2 && !*sub; i++) {
        char *d = yb_printf("%s/%.*s%s", root, up, md, DIRS[i]);
        d[strlen(d) - 1] = 0;
        if (yb_fs_kind_of(d, true) == YB_FS_DIR) sub = DIRS[i];
        free(d);
    }
    for (int k = 1; k <= PICTURE_NAMES; k++) {
        char *rel = yb_printf("%.*s%s%.*s-%d.png", up, md, sub, stem, base, k), *path = yb_printf("%s/%s", root, rel);
        uv_fs_t req;
        int r = uv_fs_open(NULL, &req, path, UV_FS_O_CREAT | UV_FS_O_EXCL | UV_FS_O_WRONLY, 0644, NULL);   /* the name taken first */
        uv_fs_req_cleanup(&req);
        if (r >= 0) {
            uv_fs_close(NULL, &req, r, NULL);
            uv_fs_req_cleanup(&req);
            int err = 0;
            r = yb_fs_write_atomic(path, data, n, YB_FS_FILE_SHARED, &err) ? 0 : err ? err : UV_EIO;
            if (r < 0) yb_fs_remove(path, NULL);
        }
        free(path);
        if (r >= 0) { *made = rel; return 0; }
        free(rel);
        if (r != UV_EEXIST) return r;
    }
    return UV_EEXIST;
}

static void picture_op(file_job *j) {
    yc_msg *m = yc_msg_new(EV_FILE_OP);
    m->thread = j->thread;
    m->i1 = FILE_OP_PICTURE;
    m->seq = j->req;
    m->s3 = yb_strdup(j->rel);
    char *made = NULL;
    int r = j->ndata > 8 && j->ndata <= YC_ATTACH_MAX && !memcmp(j->data, "\x89PNG\r\n\x1a\n", 8) ? yc_picture_put(j->root, j->rel, j->data, j->ndata, &made) : UV_EINVAL;
    m->i2 = r >= 0;
    m->s1 = made;
    if (r < 0) m->s2 = yc_t("core-op-failed", yb_fs_err_text(r), NULL);
    j->reply = m;
}

/* git status for the file tree: a letter per changed path */
typedef struct { const char *path, *oid; } tree_entry;

static int cmp_entry(const void *a, const void *b) { return strcmp(((const tree_entry *)a)->path, ((const tree_entry *)b)->path); }

static const tree_entry *find_entry(const tree_entry *t, size_t n, const char *path) {
    tree_entry key = { path, NULL };
    return bsearch(&key, t, n, sizeof *t, cmp_entry);
}

static void add_path(yb_buf *b, const char *path, size_t n) {
    yb_buf_append(b, path, n);
    yb_buf_append(b, "\n", 1);
}

#define HASH_BATCH 256   /* untracked files compared with the snapshot per git hash-object */

/* The paths the agent changed since checkpoint ref, one per line into b. Tracked
 * files: git diff against the snapshot (it reports the snapshot's untracked files
 * as deleted, since the index does not know them, so those are left to the next
 * step). Untracked files: new if the snapshot (which holds untracked files too)
 * lacks them, changed if their content's hash differs from its blob. */
static void agent_changes(const char *root, const char *ref, const yc_git_entry *st, int nst, yb_buf *b) {
    char *tree = NULL, *out = NULL;
    size_t nt = 0, n = 0;
    char *ls[] = { "git", "ls-tree", "-r", "-z", "--full-tree", (char *)ref, NULL };
    if (yb_run_bytes(root, ls, &tree, &nt, INDEX_MAX) != 0 || !tree) { free(tree); return; }   /* no snapshot: say nothing */
    /* <mode> SP <type> SP <oid> TAB <path> NUL */
    size_t count = 0;
    for (size_t i = 0; i < nt; i++) count += tree[i] == 0;
    tree_entry *te = malloc(sizeof *te * (count + 1));
    size_t k = 0;
    for (size_t at = 0; at < nt;) {
        size_t len = strnlen(tree + at, nt - at);
        if (at + len >= nt) break;
        char *rec = tree + at, *tab = memchr(rec, '\t', len), *sp = memchr(rec, ' ', len);
        sp = sp ? memchr(sp + 1, ' ', (size_t)(tab ? tab - sp - 1 : 0)) : NULL;
        if (tab && sp) { *tab = 0; te[k++] = (tree_entry){ tab + 1, sp + 1 }; }
        at += len + 1;
    }
    yb_qsort(te, k, sizeof *te, cmp_entry);
    /* tracked: the diff, but for paths that are untracked now */
    char *diff[] = { "git", "diff", "--name-only", "-z", (char *)ref, "--", NULL };
    if (yb_run_bytes(root, diff, &out, &n, INDEX_MAX) == 0 && out)
        for (size_t at = 0; at < n;) {
            size_t len = strnlen(out + at, n - at);
            if (at + len >= n) break;
            bool untracked = false;
            for (int i = 0; i < nst && !untracked; i++) untracked = st[i].change == 'U' && !strcmp(st[i].path, out + at);
            if (len && !untracked) add_path(b, out + at, len);
            at += len + 1;
        }
    free(out);
    /* untracked: new, or a content the snapshot did not have */
    const char *check[HASH_BATCH];
    const char *oids[HASH_BATCH];
    int nc = 0;
    for (int i = 0; i <= nst; i++) {
        if (i < nst && st[i].change == 'U') {
            const tree_entry *e = find_entry(te, k, st[i].path);
            if (!e) { add_path(b, st[i].path, strlen(st[i].path)); continue; }
            check[nc] = st[i].path;
            oids[nc++] = e->oid;
        }
        if (nc && (nc == HASH_BATCH || i == nst)) {
            char *argv[HASH_BATCH + 4];
            int a = 0;
            argv[a++] = "git";
            argv[a++] = "hash-object";
            argv[a++] = "--";
            for (int c = 0; c < nc; c++) argv[a++] = (char *)check[c];
            argv[a] = NULL;
            char *hashes = NULL;
            if (yb_run(root, argv, NULL, &hashes, (size_t)nc * 80 + 64) == 0 && hashes) {
                const char *h = hashes;
                for (int c = 0; c < nc && *h; c++) {
                    size_t hl = strcspn(h, "\n");
                    if (strncmp(h, oids[c], hl) || oids[c][hl] != 0) add_path(b, check[c], strlen(check[c]));
                    h += hl;
                    if (*h) h++;
                }
            }
            free(hashes);
            nc = 0;
        }
    }
    free(te);
    free(tree);
}

/* git status as entries (yc_git_parse_status), *k of them; NULL when there are none to have: not a repository
 * (*err NULL), or git failed (*err why, A4) */
#define STATUS_MAX 20000
static yc_git_entry *status_entries(const char *root, char **out, int *k, char **err) {
    size_t n = 0;
    *out = NULL;
    *k = 0;
    *err = NULL;
    char *argv[] = { "git", "status", "--porcelain=v1", "-z", "--untracked-files=all", NULL };
    int rc = yb_run_bytes(root, argv, out, &n, INDEX_MAX);
    if (rc != 0 || !*out) {
        free(*out);
        *out = NULL;
        *err = rc ? yc_git_failure(root, rc) : yb_strdup(YC_T("core-git-too-much"));
        return NULL;
    }
    yc_git_entry *e = malloc(sizeof *e * STATUS_MAX);
    if (!e) abort();
    *k = yc_git_parse_status(*out, n, e, STATUS_MAX);
    return e;
}

/* RK_GITSTATUS: letter \t path, a line each (D U A R M !: gitops.h); empty when nothing changed or no repository */
char *yc_res_gitstatus(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)key; (void)extra;
    char *out;
    int k;
    yc_git_entry *e = status_entries(root, &out, &k, err);
    if (*err) return NULL;
    yb_buf b = { 0 };
    for (int i = 0; i < k; i++) {
        char head[3] = { e[i].change, '\t', 0 };
        yb_buf_puts(&b, head);
        yb_buf_puts(&b, e[i].path);
        yb_buf_append(&b, "\n", 1);
    }
    free(e);
    free(out);
    *n = b.len;
    return b.len ? yb_buf_take(&b) : yb_strdup("");
}

/* RK_AGENTCHG: the paths the agent changed this turn, a line each (extra: the turn's first checkpoint, NULL
 * while no turn runs: nothing) */
char *yc_res_agentchg(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)key;
    yb_buf b = { 0 };
    if (extra) {
        char *out;
        int k;
        yc_git_entry *e = status_entries(root, &out, &k, err);
        if (*err) return NULL;
        if (e) agent_changes(root, extra, e, k, &b);
        free(e);
        free(out);
    }
    *n = b.len;
    return b.len ? yb_buf_take(&b) : yb_strdup("");
}

static void work(void *u) {
    file_job *j = u;
    if (j->kind == CMD_FILE_OP) file_op(j);
    else if (j->kind == CMD_SAVE_FILE) save_file(j);
    else if (j->kind == CMD_PICTURE) picture_op(j);

}

/* ran false: a newer request for the same thing replaced it before it started (that one answers) */
static void done(void *u, bool ran) {
    file_job *j = u;
    if (!ran) { free(j->root); free(j->rel); free(j->data); free(j); return; }
    if (j->reply) yc_emit(j->reply);
    free(j->root);
    free(j->rel);
    free(j->data);
    free(j);
}

/* Its lane and place (core/sched.h): reads have a key, so a newer read of the same thing replaces
 * one still waiting (git status asked every 3 s cannot pile up); a save and a file operation are
 * kept, and run in order with the others on that file or in that folder. */
static void queue(file_job *j) {
    yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE };
    char *name = NULL;
    switch (j->kind) {
    case CMD_SAVE_FILE: name = yb_printf("%s/%s", j->root, j->rel); o.serial = name; o.flags = YB_TASK_KEEP; break;
    default: name = yb_printf("fs:%s", j->root); o.serial = name; o.flags = YB_TASK_KEEP; break;   /* CMD_FILE_OP, CMD_PICTURE */
    }
    if (j->kind == CMD_FILE_OP && (j->req == FILE_OP_COPY || j->req == FILE_OP_IMPORT)) o.seconds = COPY_SECONDS;
    yb_sched(&o, work, done, j);
    free(name);
}


void yc_files_picture(int64_t root, int seq, const char *md, char *png, size_t n) {
    const char *folder = yc_root_path(root);
    if (!folder || !png || !md || !*md || !yc_safe_rel(md)) { free(png); return; }
    file_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->kind = CMD_PICTURE;
    j->req = seq;
    j->thread = root;
    j->root = yb_strdup(folder);
    j->rel = yb_strdup(md);
    j->data = png;
    j->ndata = n;
    queue(j);
}

/* quitting: the folders' watches (watch.c) close */
void yc_files_shutdown(void) { yc_watch_shutdown(); }

void yc_files_save(int64_t root, const char *rel, const char *data, size_t n) {
    const char *folder = yc_root_path(root);
    if (!folder || !yc_safe_rel(rel ? rel : "") || !rel || !*rel) return;
    file_job *j = calloc(1, sizeof *j);
    j->kind = CMD_SAVE_FILE;
    j->thread = root;   /* EV_FILE_SAVED goes back to the root */
    j->root = yb_strdup(folder);
    j->rel = yb_strdup(rel);
    j->data = malloc(n ? n : 1);
    if (n) memcpy(j->data, data, n);
    j->ndata = n;
    queue(j);
}

void yc_files_op(int64_t root, int op, const char *rel, const char *to) {
    const char *folder = yc_root_path(root);
    /* FILE_OP_IMPORT: rel an absolute path outside (what was dropped on the tree); to the folder it goes in ("" the root),
     * as for FILE_OP_COPY. A rename's and a move's to: the new path */
    bool abs_from = op == FILE_OP_IMPORT;
    if (!folder || !rel || !*rel || (abs_from ? !yb_path_absolute(rel) : !yc_safe_rel(rel))) return;
    if ((op == FILE_OP_RENAME || op == FILE_OP_MOVE) && (!to || !*to || !yc_safe_rel(to))) return;
    if ((op == FILE_OP_COPY || op == FILE_OP_IMPORT) && to && !yc_safe_rel(to)) return;
    file_job *j = calloc(1, sizeof *j);
    j->kind = CMD_FILE_OP;
    j->req = op;
    j->thread = root;   /* EV_FILE_OP goes back to the root */
    j->root = yb_strdup(folder);
    j->rel = yb_strdup(rel);
    if (to) { j->data = yb_strdup(to); j->ndata = strlen(to); }
    queue(j);
}


/* ---- resources (core/res.h): a folder's entries, a file's state on disk, its changed lines ---- */

/* Which of a folder's entries git ignores (the tree greys them): `git check-ignore` on them, in batches of at most
 * IGNORE_BATCH paths and IGNORE_BATCH_BYTES of arguments. The folder itself goes first: ignored, all it holds is, and no
 * more is asked. Not a repository, or git failing or past its deadline: none marked (the tree as it was). Tracked
 * files are not ignored (check-ignore looks at the index). */
#define IGNORE_BATCH 256
#define IGNORE_BATCH_BYTES (64u << 10)
#define IGNORE_OUT_MAX (1u << 20)   /* an answer longer than this: that batch unmarked */
/* V5: one `git ls-files --others --ignored --directory` for the folder (49 ms on 50,000 files) instead of check-ignore's
 * batches (155 ms for the 504 entries of its root): true when it answered (even "none"); false: git failed in a way
 * check-ignore may not (its answer past IGNORE_OUT_MAX), so that is asked */
static bool mark_ignored_listed(const char *root, const char *rel, const uv_dirent_t *ents, int k, bool *ign) {
    char *argv[] = { "git", "--literal-pathspecs", "ls-files", "-z", "--others", "--ignored", "--exclude-standard", "--directory", "--", (char *)rel, NULL };
    if (!*rel) argv[8] = NULL;   /* the root: all of it */
    char *out = NULL;
    size_t n = 0;
    int rc = yb_run_bytes(root, argv, &out, &n, IGNORE_OUT_MAX);
    if (rc != 0) { free(out); return true; }   /* not a repository, stopped: none marked (as check-ignore's 128) */
    if (!out) return false;   /* too long an answer */
    const char **names = malloc(sizeof *names * (size_t)(k + 1));
    if (!names) abort();
    for (int i = 0; i < k; i++) names[i] = ents[i].name;
    bool whole = false;
    yb_git_ignored_list(out, n, rel, names, k, ign, &whole);
    if (whole) for (int i = 0; i < k; i++) ign[i] = true;
    free(names);
    free(out);
    return true;
}

static void mark_ignored(const char *root, const char *rel, const uv_dirent_t *ents, int k, bool *ign) {
    if (mark_ignored_listed(root, rel, ents, k, ign)) return;
    char **paths = malloc(sizeof *paths * (size_t)(k + 1));
    if (!paths) abort();
    int np = 0;
    /* "./" before each: a name starting with ':' is not taken as pathspec magic (check-ignore has no
     * --literal-pathspecs); git prints them back as given */
    if (*rel) paths[np++] = yb_printf("./%s", rel);
    for (int i = 0; i < k; i++) paths[np++] = *rel ? yb_printf("./%s/%s", rel, ents[i].name) : yb_printf("./%s", ents[i].name);
    bool *hit = calloc((size_t)np + 1, sizeof *hit);
    char **argv = malloc(sizeof *argv * (IGNORE_BATCH + 8));   /* git -c core.quotePath=false check-ignore -- ... NULL */
    if (!hit || !argv) abort();
    for (int at = 0; at < np;) {
        int a = 0;
        argv[a++] = "git"; argv[a++] = "-c"; argv[a++] = "core.quotePath=false";
        argv[a++] = "check-ignore"; argv[a++] = "--";
        int first = at;
        size_t bytes = 0;
        while (at < np && at - first < IGNORE_BATCH && (at == first || bytes + strlen(paths[at]) + 1 <= IGNORE_BATCH_BYTES)) {
            bytes += strlen(paths[at]) + 1;
            argv[a++] = paths[at++];
        }
        argv[a] = NULL;
        char *out = NULL;
        size_t n = 0;
        int rc = yb_run_bytes(root, argv, &out, &n, IGNORE_OUT_MAX);
        if (rc == 0 && out) yb_git_ignored_parse(out, n, (const char *const *)paths + first, at - first, hit + first);
        free(out);
        if (rc != 0 && rc != 1) break;   /* 1: none of them; 128: not a repository; < 0: stopped */
        if (*rel && hit[0]) {   /* the folder is: everything in it */
            for (int i = 0; i < k; i++) ign[i] = true;
            break;
        }
    }
    if (!(*rel && hit[0])) for (int i = 0; i < k; i++) ign[i] = hit[i + (*rel ? 1 : 0)];
    for (int i = 0; i < np; i++) free(paths[i]);
    free(paths);
    free(hit);
    free(argv);
}

/* RK_DIR: folders first, then files, as the tree shows them (cmp_entries); at most 4096, then "m \t N": N more not listed.
 * A symbolic link is listed as what it points at: "l" a link to a folder, "k" a link to a file, "b" a link whose
 * target is not there (shown as a file). An entry git ignores has its letter in capitals ("D", "F", "L", "K", "B") */
char *yc_res_dir(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    const char *rel = key.path ? key.path : "";
    if (*rel && !yc_safe_rel(rel)) { *err = yb_strdup(YC_T("core-outside")); return NULL; }
    char *dir = *rel ? yb_printf("%s/%s", root, rel) : yb_strdup(root);
    uv_fs_t req;
    yb_buf b = { 0 };
    int rc = uv_fs_scandir(NULL, &req, dir, 0, NULL);
    if (rc >= 0) {
        uv_dirent_t *ents = malloc(sizeof *ents * 4096), e;
        unsigned char *links = malloc(4096);   /* each entry's link mark (entry_type), sorted with it */
        if (!ents || !links) abort();
        int k = 0, more = 0;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
            if (!strcmp(e.name, ".git")) continue;
            if (k == 4096) { more++; continue; }   /* B6: past the limit only counted, said in the last line */
            int link;
            ents[k] = e;
            ents[k].type = entry_type(dir, &e, &link);
            ents[k].name = yb_strdup(e.name);
            links[k] = (unsigned char)link;
            k++;
        }
        dir_ent *sorted = malloc(sizeof *sorted * (size_t)(k + 1));
        if (!sorted) abort();
        for (int i = 0; i < k; i++) sorted[i] = (dir_ent){ ents[i], links[i] };
        yb_qsort(sorted, (size_t)k, sizeof sorted[0], cmp_dir_ents);
        for (int i = 0; i < k; i++) { ents[i] = sorted[i].e; links[i] = sorted[i].link; }
        free(sorted);
        bool *ign = calloc((size_t)k + 1, sizeof *ign);
        if (!ign) abort();
        if (k) mark_ignored(root, rel, ents, k, ign);
        for (int i = 0; i < k; i++) {
            bool d = ents[i].type == UV_DIRENT_DIR;
            char letter = links[i] == LINK_BROKEN ? 'b' : links[i] == LINK_OK ? (d ? 'l' : 'k') : (d ? 'd' : 'f');
            char head[2] = { ign[i] ? (char)(letter - 32) : letter, '\t' };
            yb_buf_append(&b, head, 2);
            yb_buf_puts(&b, ents[i].name);
            yb_buf_append(&b, "\n", 1);
            free((char *)ents[i].name);
        }
        free(ign);
        free(links);
        if (more) { char line[32]; yb_snprintf(line, sizeof line, "m\t%d\n", more); yb_buf_puts(&b, line); }
        free(ents);
    }
    uv_fs_req_cleanup(&req);
    free(dir);
    if (rc < 0) { yb_buf_free(&b); *err = yc_t("core-list-failed", uv_strerror(rc), NULL);
 return NULL; }
    *n = b.len;
    return b.len ? yb_buf_take(&b) : yb_strdup("");
}

/* RK_IMAGE: a picture (a Markdown file's), decoded here, on the pool, so the UI only makes a texture of
 * it: "w \t h \t width \t height" and a newline, then RGBA8. Bounded: a file of YC_IMAGE_FILE_MAX at most,
 * decoded within media/image.c's limits, sent with its longer side at most key.n (64..4096) */
static uint8_t *px_alloc(void *u, size_t n) { (void)u; return malloc(n); }
static void px_release(void *u, uint8_t *p, size_t n) { (void)u; (void)n; free(p); }

char *yc_res_image(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    const char *rel = key.path ? key.path : "";
    if (!*rel || !yc_safe_rel(rel)) { *err = yb_strdup(YC_T("core-outside")); return NULL; }
    char *path = yb_printf("%s/%s", root, rel);
    FILE *f = fopen(path, "rb");
    free(path);
    if (!f) { *err = yb_strdup(YC_T("core-unreadable")); return NULL; }
    uint8_t *bytes = malloc(YC_IMAGE_FILE_MAX + 1);
    if (!bytes) { fclose(f); *err = yb_strdup(YC_T("core-image-too-large")); return NULL; }
    size_t got = fread(bytes, 1, YC_IMAGE_FILE_MAX + 1, f);
    fclose(f);
    if (got > YC_IMAGE_FILE_MAX) { free(bytes); *err = yb_strdup(YC_T("core-image-too-large")); return NULL; }
    return yc_image_blob(bytes, got, key.n, n, err);
}

/* RK_FILEBODY (batch 9): a large file's bytes, whole, for an editor on another machine (at most YC_FETCH_MAX) */
char *yc_res_filebody(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    const char *rel = key.path ? key.path : "";
    if (!*rel || !yc_safe_rel(rel)) { *err = yb_strdup(YC_T("core-outside")); return NULL; }
    char *path = yb_printf("%s/%s", root, rel);
    int e = 0;
    char *body = yb_fs_read_err(path, YC_FETCH_MAX, n, &e);
    free(path);
    if (!body) *err = yb_strdup(e == UV_EFBIG ? YC_T("core-fetch-too-large") : YC_T("core-unreadable"));
    return body;
}

/* a file's first bytes, `want` at most, malloc'd after `room` bytes left for the caller (one more after them, for a NUL);
 * *size the whole file's. NULL: why in *err */
static char *file_start(const char *root, const char *rel, size_t want, size_t room, size_t *got, long long *size, char **err) {
    if (!rel || !*rel || !yc_safe_rel(rel)) { *err = yb_strdup(YC_T("core-outside")); return NULL; }
    char *path = yb_printf("%s/%s", root, rel);
    FILE *f = fopen(path, "rb");
    free(path);
    char *b = f ? malloc(room + want + 1) : NULL;
    if (!b) { if (f) fclose(f); *err = yb_strdup(YC_T("core-unreadable")); return NULL; }
    *got = fread(b + room, 1, want, f);
    *size = !fseek(f, 0, SEEK_END) ? (long long)ftell(f) : 0;
    fclose(f);
    if (*size < (long long)*got) *size = (long long)*got;
    return b;
}

/* RK_FILEHEAD (plan 17 D5): a large text file's start, n bytes at most (YC_FILEHEAD_MAX), ended at its last whole line */
char *yc_res_filehead(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    size_t want = key.n > 0 && (size_t)key.n < YC_FILEHEAD_MAX ? (size_t)key.n : YC_FILEHEAD_MAX, got = 0;
    char head[64];
    long long size = 0;
    char *b = file_start(root, key.path, want, sizeof head, &got, &size, err);
    if (!b) return NULL;
    bool cut = (long long)got < size;
    size_t keep = got;
    if (cut) {   /* (ended at a line's end, and never inside a character) */
        while (keep > 0 && b[sizeof head + keep - 1] != '\n') keep--;
        if (!keep) keep = yb_utf8_cut(b + sizeof head, got, got);
    }
    int hn = yb_snprintf(head, sizeof head, "%lld\t%d\n", size, cut ? 1 : 0);
    memmove(b + hn, b + sizeof head, keep);
    memcpy(b, head, (size_t)hn);
    *n = (size_t)hn + keep;
    b[*n] = 0;
    return b;
}

/* RK_FILEBYTES (plan 32 C3): the start of a file that is not text, as it is */
char *yc_res_filebytes(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    size_t got = 0;
    char head[64];
    long long size = 0;
    char *b = file_start(root, key.path, YC_FILEBYTES_MAX, sizeof head, &got, &size, err);
    if (!b) return NULL;
    int hn = yb_snprintf(head, sizeof head, "%lld\n", size);
    memmove(b + hn, b + sizeof head, got);
    memcpy(b, head, (size_t)hn);
    *n = (size_t)hn + got;
    b[*n] = 0;
    return b;
}

/* RK_PROJECT_ICON (batch 14 D6): a project's picture for its Dock tile. extra "folder \t choice": choice "-" none (its
 * initials), a whole path the person picked, or empty: .ycode/icon.png in its folder, else the first of PROJECT_ICONS there
 * that is a picture (only these: no walk of the folder). A file of PROJECT_ICON_MAX at most; past it, the next one */
#define PROJECT_ICON_MAX (2u << 20)
static const char *const PROJECT_ICONS[] = {
    ".ycode/icon.png", "icon.png", "logo.png", "assets/icon.png", "assets/logo.png", "public/favicon.png", "public/logo.png",
    "static/favicon.png", "docs/logo.png", ".github/logo.png", "packaging/icons/icon.png", "resources/icon.png",
};

static uint8_t *icon_bytes(const char *path, size_t *got) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *b = malloc(PROJECT_ICON_MAX + 1);
    if (!b) { fclose(f); return NULL; }
    *got = fread(b, 1, PROJECT_ICON_MAX + 1, f);
    fclose(f);
    if (*got > PROJECT_ICON_MAX || !yb_image_known(b, *got)) { free(b); return NULL; }
    return b;
}

char *yc_res_project_icon(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root;
    const char *tab = extra ? strchr(extra, '\t') : NULL;
    if (!tab) { *err = yb_strdup(YC_T("core-unreadable")); return NULL; }
    char *folder = yb_strndup(extra, (size_t)(tab - extra));
    const char *choice = tab + 1;
    uint8_t *b = NULL;
    size_t got = 0;
    if (!strcmp(choice, "-") || *choice == '=') {}   /* its initials, or its name (12-10) */
    else if (*choice) { if (yb_path_absolute(choice) && strlen(choice) < 4096) b = icon_bytes(choice, &got); }
    else
        for (size_t i = 0; i < sizeof PROJECT_ICONS / sizeof PROJECT_ICONS[0] && !b; i++) {
            char *p = yb_printf("%s/%s", folder, PROJECT_ICONS[i]);
            b = icon_bytes(p, &got);
            free(p);
        }
    free(folder);
    if (!b) { *err = yb_strdup(YC_T("core-unreadable")); return NULL; }   /* (none: the tile shows its initials) */
    return yc_image_blob(b, got, key.n, n, err);
}

/* RK_ATTACHIMAGE: a picture attached to a message, by its absolute path (the composer's chips: pasted ones in the data folder,
 * chosen ones anywhere the person picked), read and decoded as RK_IMAGE's */
char *yc_res_attachimage(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    const char *path = key.path ? key.path : "";
    if (!yb_path_absolute(path) || strlen(path) > 4096) { *err = yb_strdup(YC_T("core-outside")); return NULL; }
    FILE *f = fopen(path, "rb");
    if (!f) { *err = yb_strdup(YC_T("core-unreadable")); return NULL; }
    uint8_t *bytes = malloc(YC_IMAGE_FILE_MAX + 1);
    if (!bytes) { fclose(f); *err = yb_strdup(YC_T("core-image-too-large")); return NULL; }
    size_t got = fread(bytes, 1, YC_IMAGE_FILE_MAX + 1, f);
    fclose(f);
    if (got > YC_IMAGE_FILE_MAX) { free(bytes); *err = yb_strdup(YC_T("core-image-too-large")); return NULL; }
    return yc_image_blob(bytes, got, key.n, n, err);
}

/* a picture's bytes (taken) decoded and shrunk to the side wanted: RK_IMAGE's and RK_NETIMAGE's blob */
char *yc_image_blob(uint8_t *bytes, size_t got, int want, size_t *n, char **err) {
    if (!yb_image_known(bytes, got)) { free(bytes); *err = yb_strdup(YC_T("core-image-unsupported")); return NULL; }
    yb_png_alloc a = { px_alloc, px_release, NULL };
    uint32_t w = 0, h = 0;
    uint8_t *px = NULL;
    size_t len = 0;
    bool ok = yb_decode_image(bytes, got, &a, &w, &h, &px, &len);
    free(bytes);
    if (!ok) { *err = yb_strdup(YC_T("core-image-broken")); return NULL; }   /* (or past the decoder's limits) */
    uint32_t side = want < 64 ? 64 : want > 2048 ? 2048 : (uint32_t)want, sw = w, sh = h;   /* B8: at most 16.7 MB of pixels */
    uint8_t *shrunk = yb_image_shrink(px, w, h, side, &sw, &sh);
    if (shrunk) { free(px); px = shrunk; } else { sw = w; sh = h; }
    char head[96];
    int hn = yb_snprintf(head, sizeof head, "%u\t%u\t%u\t%u\n", sw, sh, w, h);
    size_t pn = (size_t)sw * sh * 4;
    char *out = malloc((size_t)hn + pn + 1);
    if (!out) abort();
    memcpy(out, head, (size_t)hn);
    memcpy(out + hn, px, pn);
    out[hn + pn] = 0;
    free(px);
    *n = (size_t)hn + pn;
    return out;
}

/* RK_FILE: the file on disk, "kind \t size \t mtime (ns) \t inode" and a newline, then for FILE_TEXT its
 * text (up to FILE_PREVIEW_MAX), for FILE_IMAGE its whole path (the UI decodes it: R1's exception), for
 * FILE_BINARY (a NUL in its first 8000 bytes) and FILE_LARGE nothing. The state is in it, so a new
 * version is a change on disk (a rename over it changes the inode) */
char *yc_res_file(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    const char *rel = key.path ? key.path : "";
    if (!*rel || !yc_safe_rel(rel)) { *err = yb_strdup(YC_T("core-outside")); return NULL; }
    char *path = yb_printf("%s/%s", root, rel);
    uv_fs_t req;
    if (uv_fs_stat(NULL, &req, path, NULL) != 0 || (req.statbuf.st_mode & S_IFMT) != S_IFREG) {
        uv_fs_req_cleanup(&req);
        /* a symbolic link whose target is not there: said so, not "could not be read" */
        bool broken = uv_fs_lstat(NULL, &req, path, NULL) == 0 && (req.statbuf.st_mode & S_IFMT) == S_IFLNK;
        uv_fs_req_cleanup(&req);
        if (broken) { uv_fs_t lr; broken = uv_fs_stat(NULL, &lr, path, NULL) != 0; uv_fs_req_cleanup(&lr); }
        free(path);
        *err = yb_strdup(broken ? YC_T("core-link-broken") : YC_T("core-unreadable"));
        return NULL;
    }
    uv_stat_t st = req.statbuf;
    uv_fs_req_cleanup(&req);
    int kind = FILE_TEXT;
    char *body = NULL;
    size_t bn = 0;
    if (is_image(rel)) { kind = FILE_IMAGE; body = yb_strdup(path); bn = strlen(body); }
    else {
        FILE *f = fopen(path, "rb");
        if (!f) { free(path); *err = yb_strdup(YC_T("core-unreadable")); return NULL; }
        bool large = st.st_size > FILE_PREVIEW_MAX;
        size_t cap = large ? 8000 : (size_t)st.st_size;
        body = malloc(cap + 1);
        if (!body) abort();
        bn = fread(body, 1, cap, f);
        fclose(f);
        body[bn] = 0;
        if (memchr(body, 0, bn < 8000 ? bn : 8000)) kind = FILE_BINARY;
        else if (large) kind = FILE_LARGE;   /* the editor reads it on a thread of its own */
        if (kind != FILE_TEXT) { free(body); body = NULL; bn = 0; }
    }
    free(path);
    char head[128];
    int hn = yb_snprintf(head, sizeof head, "%d\t%llu\t%lld%09ld\t%llu\n", kind, (unsigned long long)st.st_size, (long long)st.st_mtim.tv_sec,
                      (long)st.st_mtim.tv_nsec, (unsigned long long)st.st_ino);
    char *out = malloc((size_t)hn + bn + 1);
    if (!out) abort();
    memcpy(out, head, (size_t)hn);
    if (bn) memcpy(out + hn, body, bn);
    out[hn + bn] = 0;
    free(body);
    *n = (size_t)hn + bn;
    return out;
}

/* RK_BACKUP: the unsaved edits backed up for the folder's file (backup.c), "" none, else a first line
 * (yc_backup_read's mark: the hash of the disk text they were made over, or "!" / "-") and the text;
 * extra: the folder's threads, whose backups before 2026-11-26 were theirs */
char *yc_res_backup(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)err;
    const char *slow = getenv("YCODE_TEST_BACKUP_SLOW_MS");   /* tests: the answer comes after the document was put away */
    if (slow) uv_sleep((unsigned)atoi(slow));
    char mark[9];
    char *text = key.path && yc_safe_rel(key.path) ? yc_backup_read(root, key.path, extra, FILE_PREVIEW_MAX * 4, mark) : NULL;
    char *out = text ? yb_printf("%s\n%s", mark, text) : yb_strdup("");
    free(text);
    *n = strlen(out);
    return out;
}

#define MARKS_MAX 512   /* changed blocks marked; a file changed in more places shows the first ones */

/* RK_MARKS: the file against HEAD's version (git show), changed blocks as ranges of new lines */
char *yc_res_marks(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    const char *rel = key.path ? key.path : "";
    if (!*rel || !yc_safe_rel(rel)) { *err = yb_strdup(YC_T("core-outside")); return NULL; }
    char *path = yb_printf("%s/%s", root, rel);
    size_t cur_len = 0;
    char *cur = yb_fs_read(path, FILE_PREVIEW_MAX, &cur_len);
    free(path);
    char *head = NULL;
    size_t head_len = 0;
    if (cur && !memchr(cur, 0, cur_len < 8000 ? cur_len : 8000)) {
        char *spec = yb_printf("HEAD:%s", rel);
        char *show[] = { "git", "show", spec, NULL };
        if (yb_run_bytes(root, show, &head, &head_len, FILE_PREVIEW_MAX) != 0) { free(head); head = NULL; }
        free(spec);
    }
    yb_buf b = { 0 };
    if (cur && head) {
        yb_hunk *h = malloc(sizeof *h * MARKS_MAX);
        if (!h) abort();
        int k = yb_line_diff(head, head_len, cur, cur_len, true, h, MARKS_MAX);
        if (k > MARKS_MAX) k = MARKS_MAX;
        for (int i = 0; i < k; i++) {
            if (!h[i].new_count) continue;   /* a deletion has no new lines to mark */
            char line[64];
            yb_snprintf(line, sizeof line, "%d\t%d\t%d\n", h[i].new_start, h[i].new_start + h[i].new_count - 1, h[i].old_count ? 0 : 3);
            yb_buf_puts(&b, line);
        }
        free(h);
    }
    free(cur);
    free(head);
    *n = b.len;
    return b.len ? yb_buf_take(&b) : yb_strdup("");
}

/* F10: RK_NETIMAGE, path an https URL: fetched through core/net on the NET lane (https only, redirects too but never to
 * http; 10 MB, 30 s), then as RK_IMAGE. The UI asks only when the setting allows pictures from the network (off by
 * default: a document opened sends no request by itself). The tests point the URL at tests/mock_net.py
 * (YCODE_NET_TEST_MAP, core/net) */
#define NETIMAGE_MAX (10u << 20)
char *yc_res_netimage(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    const char *url = key.path ? key.path : "";
    if (strncmp(url, "https://", 8) || strlen(url) > 2048 || strpbrk(url, " \n\r\t\"")) { *err = yb_strdup(YC_T("core-image-unsupported")); return NULL; }
    yb_net_reply r;
    yb_net_fetch(&(yb_net_req){ .url = url, .total_ms = 30000, .idle_ms = 30000, .max_body = NETIMAGE_MAX }, &r);
    if (r.err != YB_NET_OK || r.status < 200 || r.status >= 300 || !r.nbody) { yb_net_reply_free(&r); *err = yb_strdup(YC_T("core-image-fetch-failed")); return NULL; }
    char *out = r.body;
    size_t len = r.nbody;
    r.body = NULL;
    yb_net_reply_free(&r);
    return yc_image_blob((uint8_t *)out, len, key.n, n, err);
}

/* ---- CMD_FETCH_FILE (batch 9, remote.md "用系统应用打开"): a file's bytes for a remote window, read on the IO lane ---- */
typedef struct { char *path, *name, *data; size_t n; int seq, err; } fetch_job;

static void fetch_work(void *u) {
    fetch_job *j = u;
    j->data = yb_fs_read_err(j->path, YC_FETCH_MAX, &j->n, &j->err);
}

static void fetch_done(void *u, bool ran) {
    fetch_job *j = u;
    yc_msg *m = yc_msg_new(EV_FETCHED);
    m->seq = j->seq;
    m->s1 = yb_strdup(j->name);
    if (ran && j->data) { m->blob = j->data; m->nblob = j->n; j->data = NULL; }   /* handed over */
    else m->s2 = yb_strdup(j->err == UV_EFBIG ? YC_T("core-fetch-too-large") : YC_T("core-fetch-failed"));
    yc_emit(m);
    free(j->data); free(j->path); free(j->name);
    free(j);
}

void yc_files_fetch(int64_t root, int seq, const char *rel) {
    const char *folder = yc_root_path(root);
    fetch_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->seq = seq;
    const char *base = rel ? rel + strlen(rel) : "";
    while (rel && base > rel && base[-1] != '/' && base[-1] != '\\') base--;
    j->name = yb_strdup(*base ? base : "file");
    if (!folder || !rel || !*rel || !yc_safe_rel(rel)) { j->err = UV_EINVAL; fetch_done(j, false); return; }
    j->path = yb_printf("%s/%s", folder, rel);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = 0 }, fetch_work, fetch_done, j);
}

/* ---- a folder of ycode's own to the trash (a bot's, a project group's), on the pool ---- */
static void trash_work(void *u) {
    char err[256] = "";
    if (yb_fs_exists(u) && yb_trash(u, err, sizeof err) != 0) fprintf(stderr, "ycode: a folder not trashed: %s\n", err);
}
static void trash_after(void *u, bool ran) { (void)ran; free(u); }

void yc_folder_to_trash(char *path, const char *serial) {
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP, .serial = serial }, trash_work, trash_after, path);
}
