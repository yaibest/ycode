/* Quick open's ranking: the query must be a subsequence of the path (case
 * and \ vs / ignored, spaces dropped); points for each character at a word
 * start, in a run, in the file name, a query wholly in the name; a bonus for
 * matches near the start and close together; a penalty for long paths. The
 * positions are aligned twice (as far forward as they go, and back from the
 * end) and the better score wins.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc),
 * crates/winc-editor/src/workspace/picker/fuzzy.rs (normalize, align, rate),
 * Apache-2.0. Modified: C over bytes; letters fold to lower case for ASCII
 * only. */
#include "text/fuzzy.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define MAX_QUERY 128
#define MAX_PATH_LEN 1024

static uint32_t fold(uint32_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static size_t decode(const char *s, uint32_t *out, size_t cap) {
    const unsigned char *p = (const unsigned char *)s;
    size_t n = 0;
    while (*p && n < cap) {
        uint32_t c = *p++;
        int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 0;
        if (extra) c &= 0x3Fu >> extra;
        for (int k = 0; k < extra && (*p & 0xC0) == 0x80; k++) c = c << 6 | (*p++ & 0x3F);
        out[n++] = c;
    }
    return n;
}

/* the query as it is matched (UTF-8): no white space, \ as /, ASCII in lower case */
size_t yc_fuzzy_normalize(const char *query, char *out, size_t cap) {
    size_t n = 0, chars = 0;
    for (const unsigned char *p = (const unsigned char *)query; *p && n + 1 < cap; p++) {
        if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') continue;
        if ((*p & 0xC0) != 0x80 && ++chars > MAX_QUERY) break;
        out[n++] = (char)(*p == '\\' ? '/' : *p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    }
    out[n] = 0;
    return n;
}

static bool is_upper(uint32_t c) { return c >= 'A' && c <= 'Z'; }
static bool is_lower(uint32_t c) { return c >= 'a' && c <= 'z'; }
static bool is_sep(uint32_t c) { return c == '/' || c == '_' || c == '-' || c == '.' || c == ' '; }

static uint32_t rate(const size_t *pos, size_t n, const uint32_t *lower, const uint32_t *orig, size_t len, size_t name_start) {
    uint32_t total = 0, run = 0;
    bool whole_name = pos[0] >= name_start;
    for (size_t i = 0; i < n; i++) {
        size_t p = pos[i];
        uint32_t points = 10;
        /* a word start: the path's start, after a separator, or a lower to upper case change (fooBar's B) */
        if (p == 0 || is_sep(lower[p - 1]) || (is_upper(orig[p]) && is_lower(orig[p - 1]))) points += 15;
        if (i > 0 && pos[i - 1] + 1 == p) { run++; points += 15 * run; }
        else run = 0;
        if (p >= name_start) points += 10;
        if (whole_name) points += 5;
        total += points;
    }
    size_t span = pos[n - 1] - pos[0] + 1;
    uint32_t density = (uint32_t)(n * 20 / (span ? span : 1));
    if (density > 20) density = 20;
    uint32_t start_bonus = pos[0] < 20 ? (uint32_t)(20 - pos[0]) : 0;
    uint32_t length_penalty = (uint32_t)(len / 8 < 30 ? len / 8 : 30);
    uint32_t sum = total + density + start_bonus;
    return sum > length_penalty ? sum - length_penalty : 0;
}

/* the score of path for the normalized query (UTF-8), or -1 when it does not
 * match; matched (may be NULL, room for the query's characters) gets the code
 * point positions of the best alignment */
long yc_fuzzy_score(const char *needle_utf8, size_t nbytes, const char *path, size_t *matched) {
    (void)nbytes;
    uint32_t needle[MAX_QUERY], orig[MAX_PATH_LEN], lower[MAX_PATH_LEN];
    size_t nq = decode(needle_utf8, needle, MAX_QUERY);
    if (!nq) return 0;
    size_t len = decode(path, orig, MAX_PATH_LEN);
    if (path[0] && len == MAX_PATH_LEN) return -1;
    size_t name_start = 0;
    for (size_t i = 0; i < len; i++) { lower[i] = fold(orig[i]); if (orig[i] == '/') name_start = i + 1; }
    size_t pos[MAX_QUERY], hay = 0;
    for (size_t i = 0; i < nq; i++) {
        while (hay < len && lower[hay] != needle[i]) hay++;
        if (hay >= len) return -1;   /* not a subsequence */
        pos[i] = hay++;
    }
    /* two alignments, the better wins: as far forward as they go, and back from the path's end */
    size_t limits[2] = { hay, len };
    long best = -1;
    for (int k = 0; k < 2; k++) {
        size_t limit = limits[k], p2[MAX_QUERY];
        bool ok = true;
        for (size_t i = nq; i-- > 0;) {
            size_t q = limit;
            while (q > 0 && lower[q - 1] != needle[i]) q--;
            if (q == 0) { ok = false; break; }
            p2[i] = q - 1;
            limit = q - 1;
        }
        if (!ok) continue;
        long points = (long)rate(p2, nq, lower, orig, len, name_start);
        if (points > best) {
            best = points;
            if (matched) memcpy(matched, p2, sizeof p2[0] * nq);
        }
    }
    (void)pos;
    return best;
}

/* the cap best (score, item) pairs, best first, kept by insertion (a tie keeps the one added first): one sorted array
 * of scores beside the caller's items; past cap a score no better than the last is dropped */
void yc_topk_add(long *best, int *items, int *n, int cap, long score, int item) {
    if (cap <= 0 || (*n == cap && score <= best[cap - 1])) return;
    int at = *n < cap ? (*n)++ : cap - 1;
    while (at > 0 && score > best[at - 1]) { best[at] = best[at - 1]; items[at] = items[at - 1]; at--; }
    best[at] = score;
    items[at] = item;
}
