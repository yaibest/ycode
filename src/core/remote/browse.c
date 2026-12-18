/* RK_BROWSE (proto/msg.h; docs/design/remote/remote.md "远程时行为不同的": adding a project): a folder's folders on this
 * machine, for a window on another one, which cannot show this machine's folder picker. Absolute paths only (the home
 * when none); what it lists is only names (key.n 1: with their modified times, and for the home this machine's places),
 * never a file's content. On the IO lane. The lines: proto/browse.h. */
#include "core/core_internal.h"
#include "core/res.h"
#include "os/volumes.h"
#include "proto/browse.h"
#include <stdlib.h>
#include <string.h>

typedef struct { char *name; int64_t modified; } folder;
static int cmp_names(const void *a, const void *b) { return strcmp(((const folder *)a)->name, ((const folder *)b)->name); }

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* key.n 1 and the home asked for: this machine's places (proto/browse.h): the home, its Desktop, Documents and
 * Downloads where there are such, then the volumes */
static void put_places(yc_buf *b, const char *home) {
    static const struct { const char *sub; int kind; } in_home[] = {
        { "Desktop", YC_PLACE_DESKTOP }, { "Documents", YC_PLACE_DOCUMENTS }, { "Downloads", YC_PLACE_DOWNLOADS } };
    int n = 0;
    yc_browse_put_place(b, YC_PLACE_HOME, home, "");
    n++;
    for (size_t i = 0; i < sizeof in_home / sizeof in_home[0]; i++) {
        char *p = yc_printf("%s%s%s", home, SEP, in_home[i].sub);
        uv_fs_t st;
        if (uv_fs_stat(NULL, &st, p, NULL) == 0 && (st.statbuf.st_mode & S_IFMT) == S_IFDIR) { yc_browse_put_place(b, in_home[i].kind, p, ""); n++; }
        uv_fs_req_cleanup(&st);
        free(p);
    }
    yc_volume *v = malloc(sizeof *v * YC_BROWSE_PLACES);
    if (!v) abort();
    int nv = yc_volumes(v, YC_BROWSE_PLACES - n);
    static const int kinds[] = { [YC_VOL_ROOT] = YC_PLACE_ROOT, [YC_VOL_DISK] = YC_PLACE_VOLUME, [YC_VOL_NETWORK] = YC_PLACE_NETWORK,
                                 [YC_VOL_REMOVABLE] = YC_PLACE_REMOVABLE };
    for (int i = 0; i < nv; i++) yc_browse_put_place(b, v[i].kind >= 0 && v[i].kind <= YC_VOL_REMOVABLE ? kinds[v[i].kind] : YC_PLACE_VOLUME, v[i].path, v[i].name);
    free(v);
}

char *yc_res_browse(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    const char *want = key.path && *key.path ? key.path : yc_home_dir();
    char *dir = yc_path_expand(want);
    if (!dir) dir = yc_strdup(want);
#ifdef _WIN32
    bool absolute = dir[0] && dir[1] == ':';
#else
    bool absolute = dir[0] == '/';
#endif
    if (!absolute) { free(dir); *err = yc_strdup(YC_T("core-outside")); return NULL; }
    uv_fs_t rp;
    if (uv_fs_realpath(NULL, &rp, dir, NULL) == 0 && rp.ptr) { free(dir); dir = yc_strdup(rp.ptr); }
    uv_fs_req_cleanup(&rp);
    uv_fs_t req;
    int rc = uv_fs_scandir(NULL, &req, dir, 0, NULL);
    if (rc < 0) { uv_fs_req_cleanup(&req); *err = yc_strdup(uv_strerror(rc)); free(dir); return NULL; }
    bool detail = key.n == 1 || key.n == 2;   /* each one's modified time; asked for the home, the places too */
    bool files = key.n == 2;                  /* a file picker's: the files too, with their sizes */
    folder *names = malloc(sizeof *names * YC_BROWSE_MAX * (files ? 2 : 1));   /* folders, then (files) the files */
    if (!names) abort();
    folder *fnames = files ? names + YC_BROWSE_MAX : NULL;
    uint64_t *fbytes = files ? malloc(sizeof *fbytes * YC_BROWSE_MAX) : NULL;
    if (files && !fbytes) abort();
    int k = 0, nf = 0, more = 0;   /* (YC_BROWSE_MAX folders and as many files; past them counted) */
    uv_dirent_t e;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
        bool d = e.type == UV_DIRENT_DIR, f = e.type == UV_DIRENT_FILE;
        int64_t modified = 0;
        uint64_t bytes = 0;
        bool want_stat = e.type == UV_DIRENT_LINK || e.type == UV_DIRENT_UNKNOWN || (d && detail && k < YC_BROWSE_MAX) || (f && files && nf < YC_BROWSE_MAX);
        if (want_stat) {   /* a link to a folder is a folder here, to a file a file */
            char *full = yc_printf("%s/%s", dir, e.name);
            uv_fs_t st;
            int mode = uv_fs_stat(NULL, &st, full, NULL) == 0 ? (int)(st.statbuf.st_mode & S_IFMT) : -1;
            d = mode == S_IFDIR;
            f = mode == S_IFREG;
            if (d || f) { modified = (int64_t)st.statbuf.st_mtim.tv_sec; bytes = st.statbuf.st_size; }
            uv_fs_req_cleanup(&st);
            free(full);
        }
        if (strchr(e.name, '\n')) continue;   /* (a name with a new line cannot be a line) */
        if (d) {
            if (k == YC_BROWSE_MAX) { more++; continue; }
            names[k].name = yc_strdup(e.name);
            names[k++].modified = modified;
        } else if (f && files) {   /* (devices, pipes and sockets are not listed: reading one could block) */
            if (nf == YC_BROWSE_MAX) { more++; continue; }
            fnames[nf].name = yc_strdup(e.name);
            fnames[nf].modified = modified;
            fbytes[nf++] = bytes;
        }
    }
    uv_fs_req_cleanup(&req);
    yc_qsort(names, (size_t)k, sizeof *names, cmp_names);
    yc_buf b = { 0 };
    yc_buf_puts(&b, dir);
    yc_buf_append(&b, "\n", 1);
    for (int pass = 0; pass < 2; pass++) {   /* the visible ones, then (after a "." line) the hidden ones */
        if (pass) yc_buf_puts(&b, ".\n");
        for (int i = 0; i < k; i++)
            if ((names[i].name[0] == '.') == pass) yc_browse_put_folder(&b, names[i].name, names[i].modified, detail);
        for (int i = 0; i < nf; i++)   /* (the reader sorts them: a picker sorts by its column) */
            if ((fnames[i].name[0] == '.') == pass) yc_browse_put_file(&b, fnames[i].name, fnames[i].modified, fbytes[i]);
    }
    for (int i = 0; i < k; i++) free(names[i].name);
    for (int i = 0; i < nf; i++) free(fnames[i].name);
    free(names);
    free(fbytes);
    if (more) { char line[32]; yc_snprintf(line, sizeof line, "m\t%d\n", more); yc_buf_puts(&b, line); }
    if (detail && !(key.path && *key.path)) put_places(&b, dir);
    free(dir);
    *n = b.len;
    return b.p ? b.p : yc_strdup("");
}
