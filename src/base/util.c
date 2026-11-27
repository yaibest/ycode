#include "base/util.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <uv.h>
#ifdef _WIN32
#include <direct.h>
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
    snprintf(tmp, sizeof tmp, "%s", path);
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

char *yc_data_dir(void) {
    const char *over = getenv("YCODE_DATA_DIR");   /* tests and the self test use their own directory */
    if (over && *over) return yc_strdup(over);
    char home[4096];
    size_t n = sizeof home;
    if (uv_os_homedir(home, &n) != 0) snprintf(home, sizeof home, ".");
#if defined(__APPLE__)
    return yc_printf("%s/Library/Application Support/ycode", home);
#elif defined(_WIN32)
    const char *app = getenv("APPDATA");
    return app ? yc_printf("%s\\ycode", app) : yc_printf("%s\\ycode", home);
#else
    const char *x = getenv("XDG_DATA_HOME");
    return x && *x ? yc_printf("%s/ycode", x) : yc_printf("%s/.local/share/ycode", home);
#endif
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
