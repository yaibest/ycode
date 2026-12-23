/* See spaces.h. */
#include "client/spaces.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

int ycs_read(const char *blob, size_t n, ycs_space *out, int cap) {
    int k = 0;
    size_t at = 0;
    while (blob && at < n && k < cap) {
        const char *line = blob + at, *nl = memchr(line, '\n', n - at);
        size_t len = nl ? (size_t)(nl - line) : n - at;
        at += len + 1;
        int64_t id = 0;
        size_t i = 0;
        while (i < len && i < 18 && line[i] >= '0' && line[i] <= '9') id = id * 10 + (line[i++] - '0');
        if (id <= 0 || i >= len || line[i] != '\t') continue;
        i++;
        size_t name = yb_utf8_cut(line + i, len - i, YCS_NAME_CAP - 1);
        if (!name || memchr(line + i, 0, name)) continue;
        out[k].id = id;
        memcpy(out[k].name, line + i, name);
        out[k].name[name] = 0;
        k++;
    }
    return k;
}

static bool drive(const char *p) { return ((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z') && p[1] == ':'; }
static bool windows_path(const char *p) { return drive(p) || (p[0] == '\\' && p[1] == '\\'); }
static bool sep(const char *path, char c) { return c == '/' || (c == '\\' && windows_path(path)); }   /* (elsewhere "\" is a name's) */

bool ycs_parent(const char *path, size_t *len) {
    size_t n = path ? strlen(path) : 0;
    while (n && sep(path, path[n - 1])) n--;
    while (n && !sep(path, path[n - 1])) n--;   /* its own name off */
    while (n && sep(path, path[n - 1])) n--;
    if (!n || (n == 2 && drive(path))) return false;
    *len = n;
    return true;
}

void ycs_parent_name(const char *path, char out[YCS_NAME_CAP]) {
    out[0] = 0;
    size_t n = 0;
    if (!ycs_parent(path, &n)) return;
    size_t from = n;
    while (from && !sep(path, path[from - 1])) from--;
    size_t len = n - from, i = 0;
    int chars = 0;
    while (i < len) {
        if (((unsigned char)path[from + i] & 0xc0) != 0x80 && ++chars > YC_SPACE_NAME) break;
        i++;
    }
    i = yb_utf8_cut(path + from, i, YCS_NAME_CAP - 1);
    memcpy(out, path + from, i);
    out[i] = 0;
}

static bool same_parent(const char *a, size_t na, const char *b, size_t nb) {
    if (na != nb) return false;
    bool win = windows_path(a) && windows_path(b);
    for (size_t i = 0; i < na; i++) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (win) {
            if (x == '\\') x = '/';
            if (y == '\\') y = '/';
            if (x >= 'A' && x <= 'Z') x += 32;
            if (y >= 'A' && y <= 'Z') y += 32;
        }
        if (x != y) return false;
    }
    return true;
}

int ycs_chars(const char *s) {
    int n = 0;
    for (; *s; s++) n += ((unsigned char)*s & 0xc0) != 0x80;
    return n;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
bool ycs_same_name(const char *a, const char *b) {
    while (*a && lower((unsigned char)*a) == lower((unsigned char)*b)) { a++; b++; }
    return !*a && !*b;
}

void ycs_free_name(const char *want, const char *const *taken, int ntaken, char out[YCS_NAME_CAP]) {
    for (int k = 1; k <= ntaken + 1; k++) {
        char tail[16] = "";
        if (k > 1) yb_snprintf(tail, sizeof tail, " %d", k);
        int room = YC_SPACE_NAME - (int)strlen(tail), chars = 0;
        size_t n = 0;
        while (want[n]) {
            if (((unsigned char)want[n] & 0xc0) != 0x80 && ++chars > room) break;
            n++;
        }
        n = yb_utf8_cut(want, n, YCS_NAME_CAP - 1 - strlen(tail));
        while (n && want[n - 1] == ' ') n--;
        memcpy(out, want, n);
        memcpy(out + n, tail, strlen(tail) + 1);
        bool is = false;
        for (int i = 0; i < ntaken && !is; i++) is = ycs_same_name(taken[i], out);
        if (!is) return;
    }
}

int ycs_tidy(const char *const *paths, const bool *in_space, int n, const char *const *taken, int ntaken, int *group_of, ycs_group *out, int cap) {
    int g = 0;
    for (int i = 0; i < n; i++) group_of[i] = -1;
    for (int i = 0; i < n && g < cap; i++) {
        size_t li = 0;
        if (group_of[i] >= 0 || in_space[i] || !ycs_parent(paths[i], &li)) continue;
        int count = 1;
        for (int j = i + 1; j < n; j++) {
            size_t lj = 0;
            if (in_space[j] || group_of[j] >= 0 || !ycs_parent(paths[j], &lj) || !same_parent(paths[i], li, paths[j], lj)) continue;
            group_of[j] = g;
            count++;
        }
        if (count < 2) continue;
        group_of[i] = g;
        const char *names[2 * YC_SPACES_MAX];
        int nn = 0;
        for (int k = 0; k < ntaken && nn < YC_SPACES_MAX; k++) names[nn++] = taken[k];
        for (int k = 0; k < g && nn < 2 * YC_SPACES_MAX; k++) names[nn++] = out[k].name;
        char want[YCS_NAME_CAP];
        ycs_parent_name(paths[i], want);
        ycs_free_name(want, names, nn, out[g].name);
        out[g].count = count;
        out[g].first = i;
        g++;
    }
    return g;
}

int64_t ycs_beside(const char *path, const char *const *paths, const int64_t *spaces, int n) {
    size_t lp = 0;
    if (!ycs_parent(path, &lp)) return 0;
    int64_t ids[YC_SPACES_MAX];
    int counts[YC_SPACES_MAX], k = 0;
    for (int i = 0; i < n; i++) {
        size_t l = 0;
        if (!spaces[i] || !ycs_parent(paths[i], &l) || !same_parent(path, lp, paths[i], l)) continue;
        int at = 0;
        while (at < k && ids[at] != spaces[i]) at++;
        if (at == k) { if (k == YC_SPACES_MAX) continue; ids[k] = spaces[i]; counts[k++] = 0; }
        counts[at]++;
    }
    int best = 0;
    int64_t id = 0;
    for (int i = 0; i < k; i++) {
        if (counts[i] > best) { best = counts[i]; id = ids[i]; }
        else if (counts[i] == best) id = 0;
    }
    return id;
}

static int char_len(const char *s) { int n = 1; while (((unsigned char)s[n] & 0xc0) == 0x80 && n < 4) n++; return n; }
static bool between_words(char c) { return c == ' ' || c == '-' || c == '_' || c == '.' || c == '/'; }

/* the start of s, up to cols wide */
static void short_start(const char *s, int cols, char out[YCS_SHORT_CAP]) {
    size_t at = 0;
    int w = 0;
    while (s[at]) {
        int n = char_len(s + at), c = (unsigned char)s[at] < 0x80 ? 1 : 2;
        if (w + c > cols || at + (size_t)n >= YCS_SHORT_CAP) break;
        at += (size_t)n; w += c;
    }
    memcpy(out, s, at);
    out[at] = 0;
}

void ycs_short(const char *name, char out[YCS_SHORT_CAP]) {
    const char *s = name ? name : "";
    while (between_words(*s)) s++;
    short_start(s, YCS_SHORT_COLS, out);
    if (!s[strlen(out)]) return;
    char ini[YCS_SHORT_CAP] = "";
    size_t at = 0;
    int words = 0, w = 0;
    for (const char *c = s; *c;) {
        while (between_words(*c)) c++;
        if (!*c) break;
        words++;
        int n = char_len(c);
        if (*c >= '0' && *c <= '9') while (c[n] >= '0' && c[n] <= '9') n++;
        int cw = (unsigned char)*c < 0x80 ? n : 2;
        if (w + cw <= 4 && at + (size_t)n < sizeof ini) {
            for (int i = 0; i < n; i++) ini[at++] = c[i] >= 'a' && c[i] <= 'z' ? (char)(c[i] - 32) : c[i];
            ini[at] = 0;
            w += cw;
        }
        while (*c && !between_words(*c)) c++;
    }
    if (words > 1 && at) memcpy(out, ini, at + 1);
    else short_start(s, 4, out);
}
