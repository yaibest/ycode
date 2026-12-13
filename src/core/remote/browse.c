/* RK_BROWSE (proto/msg.h; docs/design/remote/remote.md "远程时行为不同的": adding a project): a folder's folders on this
 * machine, for a window on another one, which cannot show this machine's folder picker. Absolute paths only (the home
 * when none); what it lists is only names, never a file's content. On the IO lane. */
#include "core/core_internal.h"
#include "core/res.h"
#include <stdlib.h>
#include <string.h>

static int cmp_names(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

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
    char **names = malloc(sizeof *names * YC_BROWSE_MAX);
    if (!names) abort();
    int k = 0, more = 0;
    uv_dirent_t e;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
        bool d = e.type == UV_DIRENT_DIR;
        if (e.type == UV_DIRENT_LINK || e.type == UV_DIRENT_UNKNOWN) {   /* a link to a folder is a folder here */
            char *full = yc_printf("%s/%s", dir, e.name);
            uv_fs_t st;
            d = uv_fs_stat(NULL, &st, full, NULL) == 0 && (st.statbuf.st_mode & S_IFMT) == S_IFDIR;
            uv_fs_req_cleanup(&st);
            free(full);
        }
        if (!d) continue;
        if (k == YC_BROWSE_MAX) { more++; continue; }
        names[k++] = yc_strdup(e.name);
    }
    uv_fs_req_cleanup(&req);
    yc_qsort(names, (size_t)k, sizeof *names, cmp_names);
    yc_buf b = { 0 };
    yc_buf_puts(&b, dir);
    yc_buf_append(&b, "\n", 1);
    for (int pass = 0; pass < 2; pass++) {   /* the visible ones, then (after a "." line) the hidden ones */
        if (pass) yc_buf_puts(&b, ".\n");
        for (int i = 0; i < k; i++) {
            if ((names[i][0] == '.') != pass) continue;
            yc_buf_puts(&b, names[i]);
            yc_buf_append(&b, "\n", 1);
        }
    }
    for (int i = 0; i < k; i++) free(names[i]);
    free(names);
    if (more) { char line[32]; yc_snprintf(line, sizeof line, "m\t%d\n", more); yc_buf_puts(&b, line); }
    free(dir);
    *n = b.len;
    return b.p ? b.p : yc_strdup("");
}
