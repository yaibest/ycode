/* os/fs.h (docs/design/os/fs.md): the same checks on macOS, Linux and Windows (102windev), the Windows cases among
 * them: "C:" and "\" in a path, a junction removed as a link, a read-only file, a file another program holds open */
#include "unit.h"
#include "os/fs.h"
#include "base/util.h"
#include <string.h>
#include <sys/stat.h>
#include <uv.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>   /* getuid, symlink */
#endif

static char *at(const char *dir, const char *rel) { return yc_printf("%s/%s", dir, rel); }

static bool put(const char *path, const char *text) {
    return yc_fs_write_file(path, text, strlen(text), YC_FS_FILE_SHARED, NULL);
}

static int count_temps(const char *dir) {   /* yc_fs_write_atomic's ".ycode-xxxxxxxx" left in dir */
    uv_fs_t req;
    int n = 0;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
        uv_dirent_t d;
        while (uv_fs_scandir_next(&req, &d) != UV_EOF) if (strstr(d.name, ".ycode-")) n++;
    }
    uv_fs_req_cleanup(&req);
    return n;
}

#ifndef _WIN32
static int mode_of(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? (int)(st.st_mode & 0777) : -1;
}
#endif

static void t_mkdirs(const char *root) {
    char *deep = at(root, "a/b/c"), *slash = at(root, "s/t/"), *file = at(root, "f.txt"), *under = at(root, "f.txt/x");
    int e = 1;
    CHECK(yc_fs_mkdirs(deep, YC_FS_SHARED, &e) && e == 0 && yc_fs_kind_of(deep, true) == YC_FS_DIR);
    CHECK(yc_fs_mkdirs(deep, YC_FS_SHARED, &e) && e == 0);   /* there already */
    CHECK(yc_fs_mkdirs(slash, YC_FS_PRIVATE, NULL));        /* a separator ending it */
    CHECK(put(file, "x"));
    CHECK(!yc_fs_mkdirs(file, YC_FS_SHARED, &e) && e == UV_ENOTDIR);   /* a file there: not a folder */
    CHECK(!yc_fs_mkdirs(under, YC_FS_SHARED, &e) && e != 0);
    CHECK(!yc_fs_mkdirs("", YC_FS_SHARED, &e) && e == UV_EINVAL);
    char *bs = yc_strdup(deep);   /* the same with Windows' separators (on POSIX "\" is a name's: another folder, still made) */
    for (char *p = bs + strlen(root); *p; p++) if (*p == '/') *p = '\\';
#ifdef _WIN32
    CHECK(yc_fs_mkdirs(bs, YC_FS_SHARED, &e) && e == 0);   /* "C:\...": the drive is not made and does not count */
    char *bs2 = yc_strdup(root);   /* all of it with "\", from the drive on: the 12-12 account folder's case */
    for (char *p = bs2; *p; p++) if (*p == '/') *p = '\\';
    char *nw = yc_printf("%s\\.codex-915", bs2);
    CHECK(yc_fs_mkdirs(nw, YC_FS_PRIVATE, &e) && e == 0 && yc_fs_kind_of(nw, true) == YC_FS_DIR);
    free(nw); free(bs2);
#else
    char *ro = at(root, "ro"), *in = at(root, "ro/x");
    CHECK(yc_fs_mkdirs(ro, YC_FS_SHARED, NULL));
    chmod(ro, 0500);
    if (getuid() != 0) CHECK(!yc_fs_mkdirs(in, YC_FS_SHARED, &e) && (e == UV_EACCES || e == UV_EPERM));   /* (root may) */
    chmod(ro, 0700);
    free(ro); free(in);
#endif
    free(bs); free(deep); free(slash); free(file); free(under);
}

static void t_write(const char *root) {
    char *p = at(root, "w.txt"), *nested = at(root, "nope/w.txt");
    int e = 1;
    CHECK(yc_fs_write_atomic(p, "one", 3, YC_FS_FILE_PRIVATE, &e) && e == 0);
    size_t n = 0;
    char *got = yc_fs_read(p, 100, &n);
    CHECK(got && n == 3 && !strcmp(got, "one"));
    free(got);
#ifndef _WIN32
    CHECK(mode_of(p) == 0600);   /* made with its mode, never readable by others between */
    chmod(p, 0640);
    CHECK(yc_fs_write_atomic(p, "two", 3, YC_FS_FILE_SHARED, NULL) && mode_of(p) == 0640);   /* an existing file's kept */
    CHECK(yc_fs_write_atomic(p, "two", 3, YC_FS_FILE_PRIVATE, NULL) && mode_of(p) == 0600);  /* a private one made private */
    char *q = at(root, "shared.txt");
    CHECK(yc_fs_write_atomic(q, "s", 1, YC_FS_FILE_SHARED, NULL) && (mode_of(q) & 0600) == 0600);
    free(q);
    char *target = at(root, "target.txt"), *link = at(root, "link.txt");   /* a link followed: the file changes, the link stays */
    CHECK(put(target, "old") && symlink(target, link) == 0);
    CHECK(yc_fs_write_atomic(link, "new", 3, YC_FS_FILE_SHARED, NULL) && yc_fs_kind_of(link, false) == YC_FS_LINK);
    got = yc_fs_read(target, 100, NULL);
    CHECK(got && !strcmp(got, "new"));
    free(got); free(target); free(link);
#endif
    yc_fs_part parts[3] = { { "ab", 2 }, { "", 0 }, { "cd", 2 } };
    CHECK(yc_fs_write_atomic_parts(p, parts, 3, YC_FS_FILE_SHARED, NULL));
    got = yc_fs_read(p, 100, &n);
    CHECK(got && n == 4 && !strcmp(got, "abcd"));
    free(got);
    CHECK(!yc_fs_write_atomic(nested, "x", 1, YC_FS_FILE_SHARED, &e) && e == UV_ENOENT);   /* its folder not there */
    CHECK(count_temps(root) == 0);   /* none left, done or failed */
    CHECK(!yc_fs_read(p, 3, NULL));   /* larger than max */
    yc_fs_read_err(p, 3, NULL, &e);
    CHECK(e == UV_EFBIG);
    CHECK(!yc_fs_read(root, 100, NULL));   /* a folder is no file */
    yc_fs_read_err(nested, 100, NULL, &e);
    CHECK(e == UV_ENOENT);
    char *empty = at(root, "empty.txt");
    CHECK(yc_fs_write_atomic(empty, "", 0, YC_FS_FILE_SHARED, NULL));
    got = yc_fs_read(empty, 10, &n);
    CHECK(got && n == 0 && got[0] == 0);
    free(got); free(empty); free(p); free(nested);
}

static void t_rename_remove(const char *root) {
    char *a = at(root, "ra.txt"), *b = at(root, "rb.txt"), *ro = at(root, "ro.txt"), *d = at(root, "rd"), *gone = at(root, "gone");
    int e = 1;
    CHECK(put(a, "a") && put(b, "b"));
    CHECK(yc_fs_rename(a, b, &e) && e == 0 && !yc_fs_exists(a));   /* over an existing one (Windows' rename() refuses) */
    char *got = yc_fs_read(b, 10, NULL);
    CHECK(got && !strcmp(got, "a"));
    free(got);
    CHECK(put(ro, "r"));
    uv_fs_t req;
    uv_fs_chmod(NULL, &req, ro, 0444, NULL);   /* (Windows: the read-only attribute) */
    uv_fs_req_cleanup(&req);
    CHECK(yc_fs_remove(ro, &e) && e == 0 && !yc_fs_exists(ro));
    CHECK(yc_fs_mkdirs(d, YC_FS_SHARED, NULL) && yc_fs_remove(d, NULL) && !yc_fs_exists(d));   /* an empty folder */
    CHECK(yc_fs_remove(gone, &e) && e == 0);   /* nothing there: done */
    CHECK(yc_fs_mkdirs(d, YC_FS_SHARED, NULL) && put(a, "x"));
    char *inside = at(root, "rd/k.txt");
    CHECK(put(inside, "k") && !yc_fs_remove(d, &e) && e != 0 && yc_fs_exists(inside));   /* a folder with something in it stays */
    free(inside); free(a); free(b); free(ro); free(d); free(gone);
}

/* a link to a folder outside: removed as a link, what it points at untouched (Windows: a junction) */
static void t_links(const char *root) {
    char *outside = at(root, "outside"), *keep = at(root, "outside/keep.txt"), *tree = at(root, "tree"), *deep = at(root, "tree/x/y");
    char *ln = at(root, "tree/x/ln"), *ln2 = at(root, "ln2"), *rof = at(root, "tree/x/ro.txt");
    int e = 1;
    CHECK(yc_fs_mkdirs(outside, YC_FS_SHARED, NULL) && put(keep, "keep"));
    CHECK(yc_fs_mkdirs(deep, YC_FS_SHARED, NULL));
    CHECK(yc_fs_link_dir(outside, ln, &e) && e == 0);
    CHECK(yc_fs_kind_of(ln, false) == YC_FS_LINK && yc_fs_kind_of(ln, true) == YC_FS_DIR);
    uv_fs_t req;
    int lr = uv_fs_lstat(NULL, &req, ln, NULL);
    unsigned long lm = lr == 0 ? (unsigned long)(req.statbuf.st_mode & 0170000) : 0;
    uv_fs_req_cleanup(&req);
    printf("  (fs: a %s link's lstat mode is 0%lo)\n",
#ifdef _WIN32
           "junction",
#else
           "symbolic",
#endif
           lm);   /* design F step 0: what libuv says, kept in the log */
    CHECK(put(rof, "r"));
    uv_fs_chmod(NULL, &req, rof, 0444, NULL);
    uv_fs_req_cleanup(&req);
    CHECK(yc_fs_rmtree(tree, 1, &e) == false && e == UV_ELOOP);   /* tree/x/y: deeper than 1, stopped */
    CHECK(yc_fs_exists(keep));
    CHECK(yc_fs_rmtree(tree, 20, &e) && e == 0 && !yc_fs_exists(tree));
    CHECK(yc_fs_exists(keep));   /* through the link: never */
    CHECK(yc_fs_link_dir(outside, ln2, NULL) && yc_fs_remove(ln2, &e) && e == 0 && !yc_fs_exists(ln2) && yc_fs_exists(keep));
    CHECK(yc_fs_rmtree(ln2, 5, NULL));   /* nothing there */
    free(outside); free(keep); free(tree); free(deep); free(ln); free(ln2); free(rof);
}

static void t_sweep(const char *root) {
    char *dir = at(root, "sw"), *old = at(root, "sw/a.json.ycode-0123abcd"), *fresh = at(root, "sw/b.json.ycode-89abcdef");
    char *other = at(root, "sw/c.ycode-zz"), *plain = at(root, "sw/a.json");
    CHECK(yc_fs_mkdirs(dir, YC_FS_SHARED, NULL) && put(old, "o") && put(fresh, "f") && put(other, "c") && put(plain, "p"));
    uv_fs_t req;
    double t = (double)time(NULL) - 3600;
    uv_fs_utime(NULL, &req, old, t, t, NULL);
    uv_fs_req_cleanup(&req);
    CHECK(yc_fs_sweep_temps(dir) == 1);
    CHECK(!yc_fs_exists(old) && yc_fs_exists(fresh) && yc_fs_exists(other) && yc_fs_exists(plain));
    free(dir); free(old); free(fresh); free(other); free(plain);
}

#ifdef _WIN32
/* F8: a file another program holds open without FILE_SHARE_DELETE (an agent, the scanner): renamed once it lets go */
typedef struct { const char *path; int ms; } hold_arg;
static void hold(void *u) {
    hold_arg *h = u;
    wchar_t w[1024];
    MultiByteToWideChar(CP_UTF8, 0, h->path, -1, w, 1024);
    HANDLE f = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    Sleep((DWORD)h->ms);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}

static void t_held(const char *root) {
    char *a = at(root, "held.txt"), *b = at(root, "held2.txt");
    CHECK(put(a, "h"));
    hold_arg h = { a, 80 };
    uv_thread_t th;
    uv_thread_create(&th, hold, &h);
    Sleep(20);
    int e = 1;
    CHECK(yc_fs_rename(a, b, &e) && e == 0);   /* held for 80 ms: done within the retries */
    uv_thread_join(&th);
    hold_arg h2 = { b, 1500 };
    uv_thread_create(&th, hold, &h2);
    Sleep(20);
    uint64_t t0 = uv_hrtime();
    bool ok = yc_fs_remove(b, &e);
    double ms = (double)(uv_hrtime() - t0) / 1e6;
    printf("  (fs: a held file's remove: %s, %s, %.0f ms)\n", ok ? "done" : "refused", ok ? "" : uv_err_name(e), ms);
    CHECK(!ok && (e == UV_EBUSY || e == UV_EPERM || e == UV_EACCES) && ms < 1000);   /* gives up after about 300 ms */
    uv_thread_join(&th);
    free(a); free(b);
}

static void t_long(const char *root) {   /* design F9: over MAX_PATH (260): made where long paths are on, else too long */
    yc_buf b = { 0 };
    yc_buf_puts(&b, root);
    while (b.len < 300) yc_buf_puts(&b, "/abcdefghijklmnopqrstuvwxyz0123456789");
    int e = 0;
    bool ok = yc_fs_mkdirs(b.p, YC_FS_SHARED, &e);
    char *f = yc_printf("%s/f.txt", b.p);
    int we = 0;
    bool wrote = ok && yc_fs_write_atomic(f, "x", 1, YC_FS_FILE_SHARED, &we);
    printf("  (fs: a %zu-byte path: mkdirs %s %s, write %s %s)\n", b.len, ok ? "done" : "refused", ok ? "" : uv_err_name(e),
           wrote ? "done" : "refused", wrote || !ok ? "" : uv_err_name(we));
    CHECK(ok || e == UV_ENAMETOOLONG);   /* long paths on: made; off: said as too long, not "not there" */
    free(f);
    yc_buf_free(&b);
}
#endif

void test_fs(void) {
    char tmp[512];
    if (!unit_tmpdir(tmp, sizeof tmp, "ycode-fs")) { CHECK(!"a temporary folder"); return; }
    t_mkdirs(tmp);
    t_write(tmp);
    t_rename_remove(tmp);
    t_links(tmp);
    t_sweep(tmp);
#ifdef _WIN32
    t_held(tmp);
    t_long(tmp);
#endif
    CHECK(yc_fs_rmtree(tmp, 64, NULL) && !yc_fs_exists(tmp));

    CHECK(!strcmp(yc_fs_err_text(UV_EACCES), YC_T_REF "core-fs-err-access") && !strcmp(yc_fs_err_text(UV_ENOTDIR), YC_T_REF "core-fs-err-notdir"));
    CHECK(!strcmp(yc_fs_err_text(0), "") && yc_fs_err_text(UV_ECONNRESET)[0] != YC_T_REF[0]);   /* not listed: libuv's words */
}

/* base/util.c: a path a person gave; a name good on every system */
void test_path_user(void) {
    const char *h = yc_home_dir();
    int why = -1;
    char *a = yc_path_from_user("  \"~/.codex-2\"  ", &why), *want = h ? yc_printf("%s/.codex-2", h) : NULL;
    if (h) CHECK(a && !strcmp(a, want) && why == YC_PATH_OK);
    free(a); free(want);
    CHECK(!yc_path_from_user("codex-2", &why) && why == YC_PATH_RELATIVE);
    CHECK(!yc_path_from_user("~bob/x", &why) && why == YC_PATH_RELATIVE);
    CHECK(!yc_path_from_user("  ", &why) && why == YC_PATH_EMPTY && !yc_path_from_user(NULL, &why) && why == YC_PATH_EMPTY);
    a = yc_path_from_user("C:\\Users\\tyc15\\.codex-915", &why);
#ifdef _WIN32
    CHECK(a && !strcmp(a, "C:/Users/tyc15/.codex-915"));   /* ycode's form, "/" */
#else
    CHECK(a && yc_path_absolute(a));   /* ("\\" is a name's character here: left as it is) */
#endif
    free(a);
    a = yc_path_from_user("'/opt/x y/'", NULL);
    CHECK(a && !strcmp(a, "/opt/x y/"));
    free(a);
#define OK(s) yc_path_name_ok(s, strlen(s))
    CHECK(OK("a.c") && OK("README") && OK(".gitignore") && OK("a b") && OK("con.d") == false && OK("consul") && OK("COM10") && OK("lpt") && OK("中文.md"));
    CHECK(!OK("") && !OK(".") && !OK("..") && !OK("a:b") && !OK("a*") && !OK("a?") && !OK("a|b") && !OK("a<") && !OK("a\"b") && !OK("a\\b") && !OK("a/b"));
    CHECK(!OK("a.") && !OK("a ") && !OK("CON") && !OK("con") && !OK("Nul.txt") && !OK("aux.tar.gz") && !OK("COM1") && !OK("lpt9.log") && !OK("CON .txt"));
    CHECK(!OK("a\tb") && !yc_path_name_ok("ab", 0) && !yc_path_name_ok(NULL, 1));
    char longname[300];
    memset(longname, 'x', sizeof longname);
    CHECK(yc_path_name_ok(longname, 255) && !yc_path_name_ok(longname, 256));
#undef OK
}
