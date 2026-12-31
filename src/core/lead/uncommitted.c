/* What is not committed in a folder, read from git's lists: what a conversation had a part in; what of an item is committed by the program (commit.c), and what is
 * left to the one that did it; the message it wrote for that. Pure. */
#include "core/lead/lead.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

/* ---- what a conversation leaves uncommitted ---- */

typedef struct { const char **at; size_t n; } paths;

static int by_path(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

static paths paths_of(const char *list, size_t n) {   /* sorted; they stand in the list */
    paths p = { 0 };
    size_t cap = 0;
    for (size_t at = 0; list && at < n;) {
        const char *row = list + at, *end = memchr(row, 0, n - at);
        if (!end) break;   /* (cut short: no whole path) */
        if (end > row) {
            if (p.n == cap) { cap = cap ? 2 * cap : 64; p.at = yb_realloc(p.at, cap * sizeof *p.at); }
            p.at[p.n++] = row;
        }
        at = (size_t)(end - list) + 1;
    }
    if (p.n > 1) yb_qsort(p.at, p.n, sizeof *p.at, by_path);
    return p;
}

/* one of them is path, or (in) is in the folder path */
static bool path_there(const paths *p, const char *path, bool in) {
    size_t len = strlen(path), lo = 0, hi = p->n;
    while (len && path[len - 1] == '/') len--;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const char *at = p->at[mid];
        int c = strncmp(at, path, len);
        if (!c) { const int next = (unsigned char)at[len], want = in ? '/' : 0; c = next - want; }
        if (!c) return true;
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return false;
}

static void one_unsaved(yb_buf *b, const char *path, int *n) {
    if ((*n)++ >= YC_LEAD_UNSAVED) return;
    char *name = yc_lead_path(path, strlen(path));
    if (name && b->len + strlen(name) < YC_LEAD_TEXT) { if (b->len) yb_buf_puts(b, "\n"); yb_buf_puts(b, name); }   /* (no room for it: counted) */
    free(name);
}

void yc_work_unsaved(const char *dirty, size_t ndirty, const char *wrote, size_t nwrote, const char *changed, size_t nchanged, yc_unsaved *out) {
    const paths w = paths_of(wrote, nwrote), c = paths_of(changed, nchanged);
    yb_buf its = { 0 }, maybe = { 0 };
    memset(out, 0, sizeof *out);
    for (size_t at = 0; dirty && at < ndirty;) {
        const char *row = dirty + at, *end = memchr(row, 0, ndirty - at);
        if (!end) break;
        if (end == row) {}
        else if (path_there(&w, row, false) || path_there(&w, row, true)) one_unsaved(&its, row, &out->nits);
        else if (path_there(&c, row, false) || path_there(&c, row, true)) one_unsaved(&maybe, row, &out->nmaybe);
        at = (size_t)(end - dirty) + 1;
    }
    out->its = its.len ? yb_buf_take(&its) : NULL;
    out->maybe = maybe.len ? yb_buf_take(&maybe) : NULL;
    free(w.at);
    free(c.at);
}

/* ---- what is committed for the one that did an item ---- */

static const char *base_of(const char *path) { const char *s = strrchr(path, '/'); return s ? s + 1 : path; }
static bool ends(const char *s, const char *with) { const size_t n = strlen(s), k = strlen(with); return n >= k && !strcmp(s + n - k, with); }

/* a new file whose name says that a key or a password is in it: that is not put into a repository unasked */
static bool secret(const char *path) {
    static const char *const names[] = { ".env", ".netrc", "id_rsa", "id_dsa", "id_ecdsa", "id_ed25519", "credentials.json" }, *const kinds[] = { ".pem", ".p12", ".pfx", ".jks", ".keystore" },
                     *const samples[] = { ".example", ".sample", ".template", ".dist", ".defaults" };
    const char *name = base_of(path);
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (!strcmp(name, names[i])) return true;
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++) if (ends(name, kinds[i])) return true;
    if (strncmp(name, ".env.", 5)) return false;
    for (size_t i = 0; i < sizeof samples / sizeof *samples; i++) if (ends(name, samples[i])) return false;
    return true;
}

static void leave(yb_buf *b, yc_picked *out, const char *path, const char *why) {
    if (out->nleft++ >= YC_LEAD_UNSAVED) return;
    char *name = yc_lead_path(path, strlen(path)), *row = name ? yb_printf("%s%s: %s", b->len ? "\n" : "", name, why) : NULL;
    if (row && b->len + strlen(row) < YC_LEAD_TEXT) yb_buf_puts(b, row);   /* (no room for it: counted) */
    free(row);
    free(name);
}

static const char *nth(const char *row, int fields) {   /* what stands after so many of its words; NULL: it has not so many */
    while (fields-- && row) { row = strchr(row, ' '); if (row) row++; }
    return row;
}

void yc_work_pick(const char *status, size_t n, const char *since, size_t nsince, bool known, int64_t (*size)(void *u, const char *path), void *u, yc_picked *out) {
    const paths c = paths_of(since, nsince);
    yb_buf take = { 0 }, left = { 0 }, fresh = { 0 };
    int nfresh = 0;
    memset(out, 0, sizeof *out);
    for (size_t at = 0; status && at < n;) {
        const char *row = status + at, *end = memchr(row, 0, n - at);
        if (!end) break;   /* (cut short: no whole path) */
        at = (size_t)(end - status) + 1;
        const bool new = row[0] == '?' && row[1] == ' ', moved = row[0] == '2' && row[1] == ' ';
        const char *path = new ? row + 2 : row[0] == '1' && row[1] == ' ' ? nth(row, 8) : moved ? nth(row, 9) : row[0] == 'u' && row[1] == ' ' ? nth(row, 10) : NULL, *sub = new ? NULL : nth(row, 2);
        if (!path || !*path) continue;   /* (another kind of row) */
        if (moved) {   /* (its old name comes after it) */
            const char *old = status + at, *stop = at < n ? memchr(old, 0, n - at) : NULL;
            if (!stop) break;
            at = (size_t)(stop - status) + 1;
            if (*old) { yb_buf_append(&take, old, (size_t)(stop - old) + 1); out->ntake++; }
        }
        if (row[0] == 'u') { out->merging = true; leave(&left, out, path, "a conflict that is not settled"); continue; }
        if (sub && sub[0] == 'S' && (sub[2] == 'M' || sub[3] == 'U')) { leave(&left, out, path, "a submodule, with changes in it that are not committed there"); continue; }
        if (known && !path_there(&c, path, false) && !path_there(&c, path, true)) { out->before++; continue; }
        if (new && path[strlen(path) - 1] == '/') { leave(&left, out, path, "a repository of its own"); continue; }
        if (new && secret(path)) { leave(&left, out, path, "by its name, a key or a password is in it"); continue; }
        if (new && size && size(u, path) > YC_LEAD_TAKE_SIZE) { leave(&left, out, path, "larger than 10 MB"); continue; }
        if (new) { yb_buf_append(&fresh, path, strlen(path) + 1); nfresh++; }
        else { yb_buf_append(&take, path, strlen(path) + 1); out->ntake++; }
    }
    if (nfresh > YC_LEAD_TAKE_NEW) {   /* none of the item's making, but something that should be ignored */
        char *why = yb_printf("one of %d new files, too many to be committed unasked: what is made by a tool belongs in .gitignore", nfresh);
        for (const char *p = fresh.p; p < fresh.p + fresh.len; p += strlen(p) + 1) leave(&left, out, p, why);
        free(why);
    } else if (nfresh) {
        yb_buf_append(&take, fresh.p, fresh.len);
        out->ntake += nfresh;
    }
    yb_buf_free(&fresh);
    out->ntaken = take.len;
    out->take = take.len ? yb_buf_take(&take) : NULL;
    out->left = left.len ? yb_buf_take(&left) : NULL;
    free(c.at);
}

void yc_work_own(char *rows, size_t *n, int tabs, const char *since, size_t nsince) {
    const paths c = paths_of(since, nsince);
    size_t to = 0;
    for (size_t at = 0; rows && at < *n;) {
        char *row = rows + at, *end = memchr(row, 0, *n - at), *path = row;
        if (!end) break;
        for (int i = 0; path && i < tabs; i++) { path = strchr(path, '\t'); if (path) path++; }
        const size_t len = (size_t)(end - row) + 1;
        at += len;
        if (!path || (!path_there(&c, path, false) && !path_there(&c, path, true))) continue;
        memmove(rows + to, row, len);
        to += len;
    }
    *n = to;
    free(c.at);
}

/* ---- the message for it ---- */

/* the line says that the message comes after it: "Commit message:", as a heading, in bold, in Chinese. *on: what of the message stands on it already */
static bool announces(const char *s, size_t n, size_t *on) {
    static const char *const names[] = { "commit message", "commit msg", "\xe6\x8f\x90\xe4\xba\xa4\xe8\xaf\xb4\xe6\x98\x8e", "\xe6\x8f\x90\xe4\xba\xa4\xe4\xbf\xa1\xe6\x81\xaf", "\xe6\x8f\x90\xe4\xba\xa4\xe6\xb6\x88\xe6\x81\xaf" };
    size_t i = 0;
    while (i < n && strchr(" \t#*_`", s[i])) i++;
    for (size_t k = 0; k < sizeof names / sizeof *names; k++) {
        const size_t len = strlen(names[k]);
        size_t j = 0;
        while (j < len && i + j < n && (s[i + j] == names[k][j] || (s[i + j] >= 'A' && s[i + j] <= 'Z' && s[i + j] - 'A' + 'a' == names[k][j]))) j++;
        if (j < len) continue;
        i += len;
        const size_t after = i;
        while (i < n && strchr(" \t*_`", s[i])) i++;
        const bool colon = i < n && (s[i] == ':' || (n - i >= 3 && !memcmp(s + i, "\xef\xbc\x9a", 3)));
        if (colon) i += s[i] == ':' ? 1 : 3;
        while (i < n && strchr("*_", s[i])) i++;   /* (the end of what made it bold) */
        while (i < n && strchr(" \t\r", s[i])) i++;
        *on = i;
        return i == n || (colon && i > after);   /* (a sentence that begins with these words is none) */
    }
    return false;
}

static void trim(const char **s, size_t *n) {
    while (*n && strchr(" \t\r\n", **s)) { (*s)++; (*n)--; }
    while (*n && strchr(" \t\r\n", (*s)[*n - 1])) (*n)--;
}

static void unwrap(const char **s, size_t *n) {   /* a line in quotes, as code, in bold: what is in them */
    while (*n > 2 && strchr("`\"'*_", **s) && (*s)[*n - 1] == **s && !memchr(*s, '\n', *n)) { (*s)++; *n -= 2; }
    trim(s, n);
}

char *yc_work_message(const char *said, char **account) {
    const char *from = NULL, *text = NULL, *all = said ? said + strlen(said) : NULL;
    for (const char *p = said; p && *p;) {   /* the last one that does */
        const size_t n = strcspn(p, "\n");
        size_t on;
        if (announces(p, n, &on)) { from = p; text = p + on; }
        p += n + (p[n] == '\n');
    }
    *account = NULL;
    if (!from) { *account = said ? yb_strdup(said) : NULL; return NULL; }
    const char *rest = all;   /* what stands after it: only when it is fenced is its end known */
    size_t n = (size_t)(all - text);
    trim(&text, &n);
    if (n > 3 && !strncmp(text, "```", 3)) {
        const char *first = memchr(text, '\n', n), *shut = first ? strstr(first, "\n```") : NULL;
        if (first && shut) {
            rest = shut + 4 + strcspn(shut + 4, "\n");
            text = first + 1;
            n = shut > text ? (size_t)(shut - text) : 0;
        } else if (first) { text = first + 1; n = (size_t)(all - text); }
        trim(&text, &n);
    } else unwrap(&text, &n);
    const char *before = said;
    size_t nbefore = (size_t)(from - said), nrest = (size_t)(all - rest);
    trim(&before, &nbefore);
    trim(&rest, &nrest);
    if (nbefore || nrest) *account = yb_printf("%.*s%s%.*s", (int)nbefore, before, nbefore && nrest ? "\n\n" : "", (int)nrest, rest);
    return n ? yb_strndup(text, yb_utf8_cut(text, n, YC_WORK_MESSAGE)) : NULL;
}

/* ---- what is merged (land.c) ---- */

bool yc_lead_marks(const char *text, size_t n) {
    static const char marks[] = "<=>";
    int at = 0;
    for (size_t i = 0; i < n && at < 3;) {
        const char *line = text + i, *nl = memchr(line, '\n', n - i);
        const size_t len = nl ? (size_t)(nl - line) : n - i;
        size_t k = 0;
        while (k < len && k < 8 && line[k] == marks[at]) k++;
        if (k == 7 && (len == 7 || line[7] == ' ' || line[7] == '\r')) at++;
        i += len + 1;
    }
    return at == 3;
}

int yc_lead_subs(const char *raw, size_t n, yc_sub_at *out, int max) {
    int k = 0;
    for (size_t i = 0; raw && i < n && k < max;) {   /* ":<mode> <mode> <name> <name> <letter>", a NUL, the path, a NUL */
        const char *head = raw + i, *end = memchr(head, 0, n - i), *path = end ? end + 1 : NULL, *stop = path && path < raw + n ? memchr(path, 0, (size_t)(raw + n - path)) : NULL;
        if (!stop) break;
        i = (size_t)(stop - raw) + 1;
        if (*head != ':' || end - head < 19 || head[7] != ' ' || head[14] != ' ' || stop == path) continue;
        const bool was = !memcmp(head + 1, "160000", 6), is = !memcmp(head + 8, "160000", 6);
        const char *a = head + 15, *b = strchr(a, ' ');
        const size_t na = b ? (size_t)(b - a) : 0, nb = b ? strcspn(b + 1, " ") : 0;
        if ((!was && !is) || !na || na > 64 || !nb || nb > 64) continue;
        yc_sub_at *s = &out[k++];
        memset(s, 0, sizeof *s);
        s->path = path;
        if (was && strspn(a, "0") < na) memcpy(s->was, a, na);
        if (is && strspn(b + 1, "0") < nb) memcpy(s->is, b + 1, nb);
    }
    return k;
}

static bool sub_name_ok(const char *name, size_t n) {
    if (!n || n > 1024 || name[0] == '/' || name[n - 1] == '/') return false;
    for (size_t i = 0, from = 0; i <= n; i++) {
        if (i < n && ((unsigned char)name[i] < 0x20 || name[i] == '\\' || name[i] == ':')) return false;
        if (i < n && name[i] != '/') continue;
        if (i == from || (i - from == 1 && name[from] == '.') || (i - from == 2 && name[from] == '.' && name[from + 1] == '.')) return false;
        from = i + 1;
    }
    return true;
}

void yc_lead_sub_named(const char *rows, size_t n, const char *path, char **name, char **url) {
    *name = *url = NULL;
    for (int k = 0; k < 2 && (!k || *name); k++)
        for (size_t at = 0; rows && at < n;) {   /* "submodule.<name>.path", a newline, what it is, a NUL */
            const char *row = rows + at, *end = memchr(row, 0, n - at), *nl = end ? memchr(row, '\n', (size_t)(end - row)) : NULL;
            if (!end) break;
            at = (size_t)(end - rows) + 1;
            const size_t tail = k ? 4 : 5, key = nl ? (size_t)(nl - row) : 0;
            if (key <= 10 + tail || strncmp(row, "submodule.", 10) || memcmp(nl - tail, k ? ".url" : ".path", tail)) continue;
            const char *its = row + 10;
            const size_t len = key - 10 - tail;
            if (!k && !strcmp(nl + 1, path) && sub_name_ok(its, len)) { free(*name); *name = yb_strndup(its, len); }
            if (k && nl[1] && strlen(*name) == len && !memcmp(*name, its, len)) yb_replace(url, nl + 1);
        }
}

char *yc_lead_in_both(const char *a, size_t na, const char *b, size_t nb, int most, int *n) {
    const paths c = paths_of(b, nb);
    yb_buf out = { 0 };
    *n = 0;
    for (size_t at = 0; a && at < na;) {
        const char *row = a + at, *end = memchr(row, 0, na - at);
        if (!end) break;
        at = (size_t)(end - a) + 1;
        if (end == row || (!path_there(&c, row, false) && !path_there(&c, row, true))) continue;
        char *line = ++*n <= most ? yc_lead_path(row, strlen(row)) : NULL;
        if (line) { if (out.len) yb_buf_puts(&out, "\n"); yb_buf_puts(&out, line); }
        free(line);
    }
    free(c.at);
    return out.len ? yb_buf_take(&out) : NULL;
}
