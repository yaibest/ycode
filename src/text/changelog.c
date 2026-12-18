/* The changelog's files read, and the ones a build shows (changelog.h). */
#include "text/changelog.h"
#include "base/version.h"
#include <string.h>

/* the line at *at (to its '\n' or the end): [*ls, *le), *at past it */
static bool next_line(const char *t, size_t len, size_t *at, size_t *ls, size_t *le) {
    if (*at >= len) return false;
    *ls = *at;
    const char *nl = memchr(t + *at, '\n', len - *at);
    size_t end = nl ? (size_t)(nl - t) : len;
    *at = nl ? end + 1 : len;
    if (end > *ls && t[end - 1] == '\r') end--;
    *le = end;
    return true;
}

static bool is_fence(const char *t, size_t ls, size_t le) {
    while (le > ls && (t[le - 1] == ' ' || t[le - 1] == '\t')) le--;
    return le - ls == 3 && !memcmp(t + ls, "---", 3);
}

static bool blank(const char *t, size_t ls, size_t le) {
    for (size_t i = ls; i < le; i++) if (t[i] != ' ' && t[i] != '\t') return false;
    return true;
}

/* "key: value" → value's slice, quotes and spaces off */
static bool field(const char *t, size_t ls, size_t le, const char *key, const char **v, size_t *nv) {
    size_t nk = strlen(key);
    if (le - ls < nk + 1 || memcmp(t + ls, key, nk) || t[ls + nk] != ':') return false;
    size_t a = ls + nk + 1, b = le;
    while (a < b && (t[a] == ' ' || t[a] == '\t')) a++;
    while (b > a && (t[b - 1] == ' ' || t[b - 1] == '\t')) b--;
    if (b - a >= 2 && (t[a] == '"' || t[a] == '\'') && t[b - 1] == t[a]) { a++; b--; }
    *v = t + a;
    *nv = b - a;
    return true;
}

bool yc_changelog_parse(const char *text, size_t len, yc_changelog_entry *out) {
    memset(out, 0, sizeof *out);
    if (!text) return false;
    size_t at = 0, ls, le;
    if (len >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) at = 3;   /* a BOM */
    if (!next_line(text, len, &at, &ls, &le) || !is_fence(text, ls, le)) return false;
    bool closed = false;
    while (next_line(text, len, &at, &ls, &le)) {
        if (is_fence(text, ls, le)) { closed = true; break; }
        const char *v;
        size_t nv;
        if (field(text, ls, le, "version", &v, &nv)) { out->version = v; out->nversion = nv; }
        else if (field(text, ls, le, "date", &v, &nv)) { out->date = v; out->ndate = nv; }
        else if (field(text, ls, le, "released", &v, &nv)) out->released = nv == 4 && !memcmp(v, "true", 4);
    }
    if (!closed || !out->nversion) return false;
    /* the body: from its first line that is not blank */
    size_t body = at;
    while (next_line(text, len, &at, &ls, &le)) {
        if (!blank(text, ls, le)) { body = ls; break; }
        body = at;
    }
    size_t end = len;
    while (end > body && (text[end - 1] == '\n' || text[end - 1] == '\r' || text[end - 1] == ' ' || text[end - 1] == '\0')) end--;
    out->body = text + body;
    out->nbody = end > body ? end - body : 0;
    /* the summary: the body's first paragraph, unless the body starts with a heading or a list (then none) */
    at = body;
    size_t sum_end = body;
    bool first = true;
    while (next_line(text, end, &at, &ls, &le)) {
        if (blank(text, ls, le) || text[ls] == '#') break;
        if (first && (text[ls] == '-' || text[ls] == '*')) break;
        first = false;
        sum_end = le;
    }
    out->summary = text + body;
    out->nsummary = sum_end - body;
    return true;
}

/* current's MAJOR.MINOR.PATCH: a preview shows its release's file */
static bool release_of(const char *current, yc_version *v) {
    if (!current || !yc_version_parse(current, strlen(current), v)) return false;
    v->pre = NULL;
    v->npre = 0;
    return true;
}

int yc_changelog_pick(const yc_changelog_file *files, int n, const char *current, const char *lang, int *out, int max) {
    if (max > YC_CHANGELOG_SHOW) max = YC_CHANGELOG_SHOW;
    yc_version cur;
    if (!files || n <= 0 || max <= 0 || !release_of(current, &cur)) return 0;
    int got = 0;
    for (int i = 0; i < n; i++) {
        const yc_changelog_file *f = &files[i];
        yc_version v;
        if (!f->version || !f->lang || !yc_version_parse(f->version, strlen(f->version), &v) || yc_version_cmp(&v, &cur) > 0) continue;
        bool mine = lang && !strcmp(f->lang, lang), en = !strcmp(f->lang, "en");
        if (!mine && !en) continue;
        /* the version already taken: lang's file replaces an "en" one */
        int same = -1;
        for (int k = 0; k < got; k++) if (yc_version_cmp_text(files[out[k]].version, f->version) == 0) { same = k; break; }
        if (same >= 0) { if (mine && strcmp(files[out[same]].lang, lang)) out[same] = i; continue; }
        /* in order, newest first; past max the oldest drops */
        int at = got;
        while (at > 0 && yc_version_cmp_text(files[out[at - 1]].version, f->version) < 0) at--;
        if (at >= max) continue;
        int last = got < max ? got : max - 1;
        for (int k = last; k > at; k--) out[k] = out[k - 1];
        out[at] = i;
        if (got < max) got++;
    }
    return got;
}

int yc_changelog_is_update(const char *seen, const char *current) {
    if (!seen || !seen[0] || !current) return 0;
    return yc_version_cmp_text(current, seen) > 0;
}
