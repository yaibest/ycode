#include "base/util.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <uv.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <unistd.h>   /* rmdir */
#endif

char *yc_strdup(const char *s) { return s ? yc_strndup(s, strlen(s)) : NULL; }

char *yc_strndup(const char *s, size_t n) {
    char *d = malloc(n + 1);
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}

char *yc_printf(const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *s = malloc((size_t)n + 1);
    vsnprintf(s, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return s;
}

size_t yc_utf8_cut(const char *s, size_t len, size_t max) {
    if (len <= max) return len;
    while (max && ((unsigned char)s[max] & 0xC0) == 0x80) max--;   /* s[max] starts the next character */
    return max;
}

size_t yc_clean_line(char *out, size_t cap, const char *in, size_t len, size_t max) {
    if (!cap) return 0;
    if (!in) len = 0;
    if (len > max) len = yc_utf8_cut(in, len, max);
    if (len >= cap) len = yc_utf8_cut(in, len, cap - 1);
    for (size_t i = 0; i < len; i++) { unsigned char c = (unsigned char)in[i]; out[i] = c < 0x20 || c == 0x7f ? ' ' : (char)c; }
    out[len] = 0;
    return len;
}

size_t yc_utf8_ceil(const char *s, size_t len, size_t at) {
    while (at < len && ((unsigned char)s[at] & 0xC0) == 0x80) at++;
    return at;
}

size_t yc_utf8_trim(const char *s, size_t len) {
    size_t i = len;
    int k = 0;
    while (i && k < 3 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) { i--; k++; }
    if (!i) return len;
    unsigned char lead = (unsigned char)s[i - 1];
    int need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    return lead >= 0xC0 && need > k + 1 ? i - 1 : len;   /* (other bad bytes are left as they are) */
}

int yc_snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    if (!cap || r < 0) return r;
    size_t len = (size_t)r < cap ? (size_t)r : cap - 1, t = yc_utf8_trim(buf, len);
    if (t == len) return r;
    buf[t] = 0;
    return (size_t)r < cap ? (int)t : r;
}

void yc_replace(char **dst, const char *src) {
    char *n = yc_strdup(src);
    free(*dst);
    *dst = n;
}

void yc_buf_append(yc_buf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 256;
        while (c < b->len + n + 1) c *= 2;
        b->p = realloc(b->p, c);
        b->cap = c;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

void yc_buf_puts(yc_buf *b, const char *s) { if (s) yc_buf_append(b, s, strlen(s)); }
void yc_buf_free(yc_buf *b) { free(b->p); b->p = NULL; b->len = b->cap = 0; }

char *yc_buf_take(yc_buf *b) {
    char *p = b->p ? b->p : yc_strdup("");
    b->p = NULL; b->len = b->cap = 0;
    return p;
}

const char *yc_basename(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++)
        if ((*p == '/' || *p == '\\') && p[1]) b = p + 1;
    return b;
}

bool yc_file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

char *yc_read_file(const char *path, size_t max, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    yc_buf b = {0};
    char chunk[16384];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) {
        yc_buf_append(&b, chunk, n);
        if (b.len > max) { fclose(f); yc_buf_free(&b); return NULL; }
    }
    fclose(f);
    if (len) *len = b.len;
    return yc_buf_take(&b);
}

bool yc_mkdirs(const char *path) {
    char tmp[4096];
    yc_snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char c = *p; *p = 0;
#ifdef _WIN32
            _mkdir(tmp);
#else
            mkdir(tmp, 0755);
#endif
            *p = c;
        }
    }
#ifdef _WIN32
    return _mkdir(tmp) == 0 || errno == EEXIST;
#else
    return mkdir(tmp, 0755) == 0 || errno == EEXIST;
#endif
}

/* A6: written whole or not at all. A link is followed (the file it names changes, the link stays); the temporary
 * file is beside the real one (a rename never crosses a disk), synced before it takes the file's place, with the
 * file's permission bits (0644 for a new one) */
bool yc_path_absolute(const char *p) {
    if (!p || !*p) return false;
    if (p[0] == '/' || p[0] == '\\') return true;
    return ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':' && (p[2] == '/' || p[2] == '\\');
}

void yc_path_fwd(char *p) {
#ifdef _WIN32
    for (; p && *p; p++) if (*p == '\\') *p = '/';
#else
    (void)p;
#endif
}

char *yc_path_fwd_dup(const char *p) {
    if (!p) return NULL;
    char *d = yc_strdup(p);
    yc_path_fwd(d);
    return d;
}

static bool path_sep(char c) {
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

static bool path_same_char(char a, char b) {
    if (path_sep(a) && path_sep(b)) return true;
#ifdef _WIN32
    if (a >= 'A' && a <= 'Z') a += 32;
    if (b >= 'A' && b <= 'Z') b += 32;
#endif
    return a == b;
}

const char *yc_path_under(const char *root, const char *path, char *buf, size_t cap) {
    if (!root || !path || !*root || !buf || !cap) return NULL;
    size_t n = strlen(root);
    while (n > 1 && path_sep(root[n - 1])) n--;   /* "/a/b/" as "/a/b" */
    for (size_t i = 0; i < n; i++) if (!path[i] || !path_same_char(root[i], path[i])) return NULL;
    const char *rest = path + n;
    if (!(n == 1 && path_sep(root[0]))) {   /* (root "/": what follows it) */
        if (!path_sep(*rest)) return NULL;
        rest++;
    }
    while (path_sep(*rest)) rest++;
    size_t len = strlen(rest);
    if (!len || len >= cap) return NULL;
    memcpy(buf, rest, len + 1);
    yc_path_fwd(buf);
    return buf;
}

bool yc_path_same(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t n = strlen(a), m = strlen(b);
    while (n > 1 && path_sep(a[n - 1])) n--;
    while (m > 1 && path_sep(b[m - 1])) m--;
    if (n != m) return false;
    for (size_t i = 0; i < n; i++) if (!path_same_char(a[i], b[i])) return false;
    return true;
}

char *yc_file_url(const char *path) {
    char *p = yc_path_fwd_dup(path ? path : "");
    char *u = yc_printf("file://%s%s", p[0] == '/' ? "" : "/", p);
    free(p);
    return u;
}

bool yc_rename(const char *from, const char *to) {   /* libuv's: MoveFileExW(MOVEFILE_REPLACE_EXISTING) on Windows */
    uv_fs_t req;
    bool ok = uv_fs_rename(NULL, &req, from, to, NULL) == 0;
    uv_fs_req_cleanup(&req);
    return ok;
}

bool yc_write_atomic(const char *path, const char *data, size_t n) {
    uv_fs_t req;
    char *real = NULL;
    if (uv_fs_realpath(NULL, &req, path, NULL) == 0 && req.ptr) real = yc_strdup(req.ptr);
    uv_fs_req_cleanup(&req);
    const char *target = real ? real : path;   /* not there yet: as named */
    int mode = 0644;
    if (uv_fs_stat(NULL, &req, target, NULL) == 0) mode = (int)(req.statbuf.st_mode & 07777);
    uv_fs_req_cleanup(&req);
    unsigned char r[4] = { 0 };
    uv_random(NULL, NULL, r, sizeof r, 0, NULL);
    char *tmp = yc_printf("%s.ycode-%02x%02x%02x%02x", target, r[0], r[1], r[2], r[3]);
    bool ok = false;
    int fd = uv_fs_open(NULL, &req, tmp, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_EXCL, 0600, NULL);
    uv_fs_req_cleanup(&req);
    if (fd >= 0) {
        ok = true;
        for (size_t at = 0; ok && at < n;) {
            size_t chunk = n - at > (1u << 30) ? (1u << 30) : n - at;
            uv_buf_t b = uv_buf_init((char *)data + at, (unsigned)chunk);
            int w = uv_fs_write(NULL, &req, fd, &b, 1, -1, NULL);
            uv_fs_req_cleanup(&req);
            if (w <= 0) ok = false; else at += (size_t)w;
        }
        if (ok) { ok = uv_fs_fsync(NULL, &req, fd, NULL) == 0; uv_fs_req_cleanup(&req); }
        if (uv_fs_close(NULL, &req, fd, NULL) != 0) ok = false;
        uv_fs_req_cleanup(&req);
        if (ok) { uv_fs_chmod(NULL, &req, tmp, mode, NULL); uv_fs_req_cleanup(&req); }
        if (ok) { ok = uv_fs_rename(NULL, &req, tmp, target, NULL) == 0; uv_fs_req_cleanup(&req); }
        if (!ok) { uv_fs_unlink(NULL, &req, tmp, NULL); uv_fs_req_cleanup(&req); }
    }
    free(tmp);
    free(real);
    return ok;
}

char *yc_expand_vars(const char *raw, const char *(*get)(const char *name, void *u), void *u, char **missing) {
    if (missing) *missing = NULL;
    yc_buf b = { 0 };
    for (const char *s = raw ? raw : ""; *s;) {
        const char *open = strstr(s, "${"), *close = open ? strchr(open + 2, '}') : NULL;
        if (!open || !close) { yc_buf_puts(&b, s); break; }   /* "${" with no "}": as it is */
        yc_buf_append(&b, s, (size_t)(open - s));
        char name[128];
        yc_snprintf(name, sizeof name, "%.*s", (int)(close - open - 2 < 127 ? close - open - 2 : 127), open + 2);
        const char *v = name[0] ? get(name, u) : NULL;
        if (!v) { if (missing) *missing = yc_strdup(name); yc_buf_free(&b); return NULL; }
        yc_buf_puts(&b, v);
        s = close + 1;
    }
    return b.len ? yc_buf_take(&b) : yc_strdup("");
}

bool yc_rmdir_empty(const char *path) {
#ifdef _WIN32
    return _rmdir(path) == 0;
#else
    return rmdir(path) == 0;
#endif
}

/* Worktrees go in the project: <project>/.worktrees/t<thread> (2026-12-03: one place per project, deleted with it,
 * not spread over the home folder; .worktrees/ is put in the repository's .git/info/exclude). The setting
 * worktree.location (or YCODE_WORKTREES_DIR in tests) sets one root for all instead: <root>/<repo>-<hash>/t<thread> */
static char *wt_setting;     /* worktree.location: under wt_lock (set on the core's loop, read by pool tasks) */
static uv_mutex_t wt_lock;
static uv_once_t wt_once = UV_ONCE_INIT;
static void wt_lock_init(void) { uv_mutex_init(&wt_lock); }

void yc_worktrees_dir_set(const char *dir) {
    uv_once(&wt_once, wt_lock_init);
    char *v = dir && *dir ? yc_strdup(dir) : NULL;
    uv_mutex_lock(&wt_lock);
    free(wt_setting);
    wt_setting = v;
    uv_mutex_unlock(&wt_lock);
}

char *yc_worktrees_dir(void) {
    const char *over = getenv("YCODE_WORKTREES_DIR");
    if (over && *over) return yc_path_fwd_dup(over);   /* (tests: before the setting) */
    uv_once(&wt_once, wt_lock_init);
    uv_mutex_lock(&wt_lock);
    char *set = wt_setting ? yc_path_fwd_dup(wt_setting) : NULL;
    uv_mutex_unlock(&wt_lock);
    return set;
}

char *yc_worktree_parent(const char *repo) {
    char *root = yc_worktrees_dir();
    if (!root) return yc_printf("%s/" YC_WORKTREES_SUBDIR, repo);
    unsigned h = 2166136261u;   /* <repo>-<6 hex of its path's hash>: two repositories of one name stay apart */
    for (const char *p = repo; *p; p++) { h ^= (unsigned char)*p; h *= 16777619u; }
    char *d = yc_printf("%s/%s-%06x", root, yc_basename(repo), h & 0xffffffu);
    free(root);
    return d;
}

bool yc_worktree_ours(const char *path) {
    if (!path || strstr(path, "..")) return false;
    char *root = yc_worktrees_dir();
    size_t n = root ? strlen(root) : 0;
    bool ok = root && !strncmp(path, root, n) && (path[n] == '/' || path[n] == '\\');
    free(root);
    if (ok) return true;
    const char *last = NULL, *prev = NULL;   /* the last two separators: <x>/.worktrees/<name> */
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') { prev = last; last = p; }
    size_t sl = strlen(YC_WORKTREES_SUBDIR);
    return prev && last && last[1] && (size_t)(last - prev - 1) == sl && !strncmp(prev + 1, YC_WORKTREES_SUBDIR, sl);
}

static char g_home[4096];
static uv_once_t g_home_once = UV_ONCE_INIT;   /* g_home written once under it, only read after */

static void home_init(void) {
    const char *h = getenv("HOME");
    size_t n = h ? strlen(h) : 0;
    if (n && n < sizeof g_home) { memcpy(g_home, h, n + 1); yc_path_fwd(g_home); return; }
    n = sizeof g_home;
    if (uv_os_homedir(g_home, &n) != 0) g_home[0] = 0;
    yc_path_fwd(g_home);   /* (Windows' USERPROFILE: "C:\\Users\\x") */
}

const char *yc_home_dir(void) {
    uv_once(&g_home_once, home_init);
    return g_home[0] ? g_home : NULL;
}

char *yc_path_expand(const char *p) {
    if (!p) return NULL;
    if (p[0] != '~' || (p[1] && p[1] != '/' && p[1] != '\\')) return yc_strdup(p);
    const char *home = yc_home_dir();
    return home ? yc_printf("%s%s", home, p + 1) : NULL;
}

/* The data directory: ~/.ycode on every platform (2026-12-03, as other developer tools keep theirs) */
char *yc_data_dir(void) {
    const char *over = getenv("YCODE_DATA_DIR");   /* tests and the self test use their own directory */
    if (over && *over) return yc_path_fwd_dup(over);
    const char *home = yc_home_dir();
    return yc_printf("%s/.ycode", home ? home : ".");
}

double yc_now(void) {
    uv_timeval64_t tv;
    uv_gettimeofday(&tv);
    return (double)tv.tv_sec + tv.tv_usec / 1e6;
}

char *yc_base64(const unsigned char *data, size_t len) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *out = malloc((len + 2) / 3 * 4 + 1), *o = out;
    size_t i = 0;
    for (; i + 2 < len; i += 3) {
        unsigned v = (unsigned)data[i] << 16 | (unsigned)data[i + 1] << 8 | data[i + 2];
        *o++ = T[v >> 18]; *o++ = T[(v >> 12) & 63]; *o++ = T[(v >> 6) & 63]; *o++ = T[v & 63];
    }
    if (i < len) {
        unsigned v = (unsigned)data[i] << 16 | (i + 1 < len ? (unsigned)data[i + 1] << 8 : 0);
        *o++ = T[v >> 18]; *o++ = T[(v >> 12) & 63];
        *o++ = i + 1 < len ? T[(v >> 6) & 63] : '=';
        *o++ = '=';
    }
    *o = 0;
    return out;
}

const char *yc_image_mime(const char *path) {
    static const char *map[][2] = { { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" },
                                    { ".gif", "image/gif" }, { ".webp", "image/webp" } };
    size_t n = strlen(path);
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        size_t m = strlen(map[i][0]);
        if (n < m) continue;
        bool same = true;
        for (size_t k = 0; k < m && same; k++) {
            char c = path[n - m + k];
            if (c >= 'A' && c <= 'Z') c += 32;
            same = c == map[i][0][k];
        }
        if (same) return map[i][1];
    }
    return NULL;
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

bool yc_path_resolve(const char *dir, const char *src, size_t n, char *out, size_t cap) {
    if (!src || !out || cap < 2 || n == 0 || n > 4096) return false;
    char s[4097];
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {   /* decoded, up to a query or a fragment */
        char c = src[i];
        if (c == '?' || c == '#') break;
        if (c == '%' && i + 2 < n && hexv(src[i + 1]) >= 0 && hexv(src[i + 2]) >= 0) { c = (char)(hexv(src[i + 1]) * 16 + hexv(src[i + 2])); i += 2; }
        if (c == 0 || c == '\\') return false;   /* a NUL; backslashes are not paths here */
        s[k++] = c;
    }
    s[k] = 0;
    if (!k) return false;
    for (size_t i = 0; i < k; i++) {   /* a scheme ("https:", "data:", "C:" too): not a file of the folder */
        if (s[i] == ':') return false;
        if (s[i] == '/') break;
    }
    if (s[0] == '/' && s[1] == '/') return false;
    /* the parts: the folder's (unless from the top), then the link's */
    size_t o = 0;
    out[0] = 0;
    const char *parts[2] = { s[0] == '/' ? "" : (dir ? dir : ""), s };
    for (int pi = 0; pi < 2; pi++) {
        const char *p = parts[pi];
        while (*p) {
            while (*p == '/') p++;
            const char *e = p;
            while (*e && *e != '/') e++;
            size_t len = (size_t)(e - p);
            if (len == 0) break;
            if (len == 1 && p[0] == '.') {}
            else if (len == 2 && p[0] == '.' && p[1] == '.') {   /* up one: out of the folder is refused */
                if (!o) return false;
                while (o > 0 && out[o - 1] != '/') o--;
                if (o > 0) o--;
                out[o] = 0;
            } else {
                if (o + (o ? 1 : 0) + len + 1 > cap) return false;
                if (o) out[o++] = '/';
                memcpy(out + o, p, len);
                o += len;
                out[o] = 0;
            }
            p = e;
        }
    }
    return o > 0;
}

void yc_localtime(int64_t t, struct tm *out) {
    time_t x = (time_t)t;
#ifdef _WIN32
    localtime_s(out, &x);
#else
    localtime_r(&x, out);
#endif
}

void yc_qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    if (n > 1) qsort(base, n, size, cmp);
}
