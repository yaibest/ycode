/* Line diff (linediff.h). Taken from CUI (third_party/cui/src/cui_diff.c, MIT: the line diff behind
 * cui_diff_compute) without the view, its allocator or the word marks, so the core can use it. Keep the
 * two in step: tests/unit/test_linediff.c checks they agree. */
#include "text/linediff.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define BUDGET (1LL << 24)   /* search steps, then coarse (as CUI__DIFF_BUDGET) */

static bool reserve(void **p, int *cap, int need, size_t sz) {
    if (need <= *cap) return true;
    int ncap = *cap ? *cap : 64;
    while (ncap < need) ncap = ncap > 0x3FFFFFFF ? need : ncap * 2;
    void *np = realloc(*p, (size_t)ncap * sz);
    if (!np) return false;
    *p = np;
    *cap = ncap;
    return true;
}

static uint32_t hash(const char *s, int n, uint32_t h) {
    for (int i = 0; i < n; i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
    return h;
}

/* ---- Myers ---- */

typedef struct {
    int *v; int vcap;              /* the forward and reverse frontiers */
    int *stack; int sn, scap;      /* ranges still to compare, 4 ints each */
    long long work, budget;
} myers;

/* The middle snake of a[0..n) and b[0..m) (Myers 1986, section 4b): 1 with the split point, 0 when
 * the two share nothing, -1 when the cost limit stopped the search (the split is then the furthest
 * point either end reached). */
static int bisect(myers *M, const int *a, int n, const int *b, int m, int dlim, int *sx, int *sy) {
    int max_d = (n + m + 1) / 2;
    int lim = max_d < dlim ? max_d : dlim;
    int off = lim + 1, len = 2 * lim + 3;
    int *v1 = M->v, *v2 = M->v + len;
    for (int i = 0; i < len; i++) v1[i] = v2[i] = -1;
    v1[off + 1] = 0;
    v2[off + 1] = 0;
    int delta = n - m;
    bool front = delta % 2 != 0;
    int k1s = 0, k1e = 0, k2s = 0, k2e = 0;
    bool cut = false;
    for (int d = 0; d < lim; d++) {
        for (int k1 = -d + k1s; k1 <= d - k1e; k1 += 2) {
            int ko = off + k1, x1;
            if (k1 == -d || (k1 != d && v1[ko - 1] < v1[ko + 1])) x1 = v1[ko + 1];
            else x1 = v1[ko - 1] + 1;
            int y1 = x1 - k1, x0 = x1;
            while (x1 < n && y1 < m && a[x1] == b[y1]) { x1++; y1++; }
            M->work += 1 + (x1 - x0);
            v1[ko] = x1;
            if (x1 > n) k1e += 2;
            else if (y1 > m) k1s += 2;
            else if (front) {
                int k2o = off + delta - k1;
                if (k2o >= 0 && k2o < len && v2[k2o] != -1 && x1 >= n - v2[k2o]) { *sx = x1; *sy = y1; return 1; }
            }
        }
        for (int k2 = -d + k2s; k2 <= d - k2e; k2 += 2) {
            int ko = off + k2, x2;
            if (k2 == -d || (k2 != d && v2[ko - 1] < v2[ko + 1])) x2 = v2[ko + 1];
            else x2 = v2[ko - 1] + 1;
            int y2 = x2 - k2, x0 = x2;
            while (x2 < n && y2 < m && a[n - x2 - 1] == b[m - y2 - 1]) { x2++; y2++; }
            M->work += 1 + (x2 - x0);
            v2[ko] = x2;
            if (x2 > n) k2e += 2;
            else if (y2 > m) k2s += 2;
            else if (!front) {
                int k1o = off + delta - k2;
                if (k1o >= 0 && k1o < len && v1[k1o] != -1) {
                    int x1 = v1[k1o], y1 = off + x1 - k1o;
                    if (x1 >= n - x2) { *sx = x1; *sy = y1; return 1; }
                }
            }
        }
        if (M->work > M->budget) { cut = true; break; }
    }
    if (!cut && lim == max_d) return 0;
    int best = -1, bx = 0, by = 0;   /* the cost limit: split where a search got furthest */
    for (int i = 0; i < len; i++) {
        int k = i - off;
        if (v1[i] >= 0) {
            int x = v1[i], y = x - k;
            if (x <= n && y >= 0 && y <= m && x + y > best) { best = x + y; bx = x; by = y; }
        }
        if (v2[i] >= 0) {
            int x = v2[i], y = x - k;
            if (x <= n && y >= 0 && y <= m && x + y > best) { best = x + y; bx = n - x; by = m - y; }
        }
    }
    *sx = bx;
    *sy = by;
    return -1;
}

static bool push(myers *M, int a0, int a1, int b0, int b1) {
    if (!reserve((void **)&M->stack, &M->scap, M->sn + 4, sizeof(int))) return false;
    int *s = M->stack + M->sn;
    s[0] = a0; s[1] = a1; s[2] = b0; s[3] = b1;
    M->sn += 4;
    return true;
}

/* marks (ca, cb) the items of a and b not in a longest common subsequence; past the budget the rest
 * is marked as replaced */
static bool run_myers(myers *M, const int *a, int na, const int *b, int nb, uint8_t *ca, uint8_t *cb) {
    int dlim = 256;
    while ((long long)dlim * dlim < (long long)na + nb) dlim *= 2;
    int full = (na + nb + 1) / 2;
    if (dlim > full) dlim = full;
    if (dlim < 1) dlim = 1;
    if (!reserve((void **)&M->v, &M->vcap, 2 * (2 * dlim + 3), sizeof(int))) return false;
    M->sn = 0;
    if (!push(M, 0, na, 0, nb)) return false;
    while (M->sn > 0) {
        M->sn -= 4;
        int *s = M->stack + M->sn;
        int a0 = s[0], a1 = s[1], b0 = s[2], b1 = s[3];
        int t0 = a0;
        while (a0 < a1 && b0 < b1 && a[a0] == b[b0]) { a0++; b0++; }
        while (a0 < a1 && b0 < b1 && a[a1 - 1] == b[b1 - 1]) { a1--; b1--; }
        M->work += 1 + (a0 - t0);
        if (a0 == a1) { if (b1 > b0) memset(cb + b0, 1, (size_t)(b1 - b0)); continue; }
        if (b0 == b1) { memset(ca + a0, 1, (size_t)(a1 - a0)); continue; }
        int x = 0, y = 0, r = 0;
        if (M->work < M->budget) r = bisect(M, a + a0, a1 - a0, b + b0, b1 - b0, dlim, &x, &y);
        if (r == 0 || (x == 0 && y == 0) || (x == a1 - a0 && y == b1 - b0)) {
            memset(ca + a0, 1, (size_t)(a1 - a0));
            memset(cb + b0, 1, (size_t)(b1 - b0));
            continue;
        }
        if (!push(M, a0 + x, a1, b0 + y, b1) || !push(M, a0, a0 + x, b0, b0 + y)) return false;
    }
    return true;
}

/* ---- change blocks ---- */

static int blocks(const uint8_t *ca, int na, const uint8_t *cb, int nb, yc_hunk *out) {
    int i = 0, j = 0, count = 0;
    while (i < na || j < nb) {
        if ((i < na && ca[i]) || (j < nb && cb[j]) || i >= na || j >= nb) {
            int i0 = i, j0 = j;
            while (i < na && ca[i]) i++;
            while (j < nb && cb[j]) j++;
            if (i == i0 && j == j0) { i = na; j = nb; }   /* unbalanced marks (never from the diff): the rest is a change */
            if (out) { out[count].old_start = i0; out[count].old_count = i - i0; out[count].new_start = j0; out[count].new_count = j - j0; }
            count++;
        } else { i++; j++; }
    }
    return count;
}

/* insertions and deletions slide along equal lines: as low as they go, then back up to the lowest
 * spot that ends on a blank line (an added function and the blank line after it) */
static void slide(yc_hunk *bl, int nbl, const int *ids[2], const uint8_t *blank[2], int n0) {
    for (int k = 0; k < nbl; k++) {
        yc_hunk *B = &bl[k];
        if ((B->old_count > 0) == (B->new_count > 0)) continue;
        int side = B->old_count ? 0 : 1, cnt = side ? B->new_count : B->old_count;
        const int *X = ids[side];
        int prev_end = k ? bl[k - 1].old_start + bl[k - 1].old_count : 0;
        int next_start = k + 1 < nbl ? bl[k + 1].old_start : n0;
        int before = B->old_start - prev_end, after = next_start - (B->old_start + B->old_count);
#define S_ (side ? B->new_start : B->old_start)
        while (before > 0 && X[S_ - 1] == X[S_ + cnt - 1]) { B->old_start--; B->new_start--; before--; after++; }
        int step = 0, best = blank[side][S_ + cnt - 1] ? 0 : -1;
        while (after > 0 && X[S_] == X[S_ + cnt]) {
            B->old_start++; B->new_start++; before++; after--; step++;
            if (blank[side][S_ + cnt - 1]) best = step;
        }
#undef S_
        if (best >= 0) { B->old_start -= step - best; B->new_start -= step - best; }
    }
}

/* ---- lines ---- */

typedef struct { uint32_t off, len; uint8_t eol; } line;   /* eol: 0 none, 1 "\n", 2 "\r\n"; len without it */

static int count_lines(const char *s, size_t n) {
    int count = 0;
    const char *p = s, *end = s + n;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        count++;
        if (!nl) break;
        p = nl + 1;
    }
    return count;
}

static void fill_lines(const char *s, size_t n, line *out) {
    size_t i = 0;
    int k = 0;
    while (i < n) {
        const char *nl = memchr(s + i, '\n', n - i);
        size_t e = nl ? (size_t)(nl - s) : n;
        line *L = &out[k++];
        L->off = (uint32_t)i;
        L->eol = nl ? 1 : 0;
        size_t len = e - i;
        if (nl && len > 0 && s[e - 1] == '\r') { len--; L->eol = 2; }
        L->len = (uint32_t)len;
        i = nl ? e + 1 : n;
    }
}

/* equal lines get equal ids (a hash table of the distinct lines) */
static bool intern(const char *const t[2], const line *const L[2], const int n[2], bool ignore_eol, int *const ids[2]) {
    size_t total = (size_t)n[0] + (size_t)n[1];
    size_t cap = 64;
    while (cap < total * 2) cap *= 2;
    int *slot = malloc(cap * sizeof(int) * 2);
    uint32_t *hs = malloc(cap * sizeof(uint32_t));
    if (!slot || !hs) { free(slot); free(hs); return false; }
    for (size_t i = 0; i < cap; i++) slot[2 * i] = 0;
    int next_id = 0;
    for (int side = 0; side < 2; side++) {
        for (int i = 0; i < n[side]; i++) {
            const line *l = &L[side][i];
            const char *s = t[side] + l->off;
            uint8_t eol = ignore_eol ? 0 : l->eol;
            uint32_t h = hash(s, (int)l->len, 2166136261u) ^ (uint32_t)eol * 0x9E3779B1u;
            size_t at = h & (cap - 1);
            for (;;) {
                int ref = slot[2 * at];
                if (!ref) {
                    slot[2 * at] = (int)(((unsigned)side << 30) | (unsigned)i) + 1;
                    slot[2 * at + 1] = next_id;
                    hs[at] = h;
                    ids[side][i] = next_id++;
                    break;
                }
                if (hs[at] == h) {
                    int rs = (ref - 1) >> 30, ri = (ref - 1) & 0x3FFFFFFF;
                    const line *o = &L[rs][ri];
                    uint8_t oe = ignore_eol ? 0 : o->eol;
                    if (o->len == l->len && oe == eol && memcmp(t[rs] + o->off, s, l->len) == 0) { ids[side][i] = slot[2 * at + 1]; break; }
                }
                at = (at + 1) & (cap - 1);
            }
        }
    }
    free(slot);
    free(hs);
    return true;
}

static bool is_blank(const char *s, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r') return false;
    return true;
}

/* the lines only one side has are changed outright; the rest go through Myers */
static bool myers_lines(myers *M, int *const ids[2], const int n[2], uint8_t *const chg[2]) {
    int nid = 0;
    for (int s = 0; s < 2; s++) for (int i = 0; i < n[s]; i++) if (ids[s][i] >= nid) nid = ids[s][i] + 1;
    uint8_t *seen = calloc((size_t)nid + 1, 1);
    int *f[2] = { NULL, NULL }, *map[2] = { NULL, NULL }, k[2] = { 0, 0 };
    uint8_t *fc[2] = { NULL, NULL };
    bool ok = seen != NULL;
    for (int s = 0; s < 2 && ok; s++) {
        for (int i = 0; i < n[s]; i++) seen[ids[s][i]] |= (uint8_t)(1 << s);
        f[s] = malloc(sizeof(int) * (size_t)(n[s] + 1));
        map[s] = malloc(sizeof(int) * (size_t)(n[s] + 1));
        fc[s] = calloc((size_t)n[s] + 1, 1);
        ok = f[s] && map[s] && fc[s];
    }
    if (ok) {
        for (int s = 0; s < 2; s++)
            for (int i = 0; i < n[s]; i++) {
                if (seen[ids[s][i]] == 3) { f[s][k[s]] = ids[s][i]; map[s][k[s]] = i; k[s]++; }
                else chg[s][i] = 1;
            }
        ok = run_myers(M, f[0], k[0], f[1], k[1], fc[0], fc[1]);
        for (int s = 0; s < 2 && ok; s++) for (int t = 0; t < k[s]; t++) if (fc[s][t]) chg[s][map[s][t]] = 1;
    }
    free(seen);
    for (int s = 0; s < 2; s++) { free(f[s]); free(map[s]); free(fc[s]); }
    return ok;
}

int yc_line_diff(const char *a, size_t an, const char *b, size_t bn, bool ignore_eol, yc_hunk *out, int cap) {
    const char *t[2] = { a ? a : "", b ? b : "" };
    size_t sl[2] = { a ? an : 0, b ? bn : 0 };
    int n[2];
    line *L[2] = { NULL, NULL };
    int *ids[2] = { NULL, NULL };
    uint8_t *chg[2] = { NULL, NULL }, *blank[2] = { NULL, NULL };
    myers M;
    memset(&M, 0, sizeof M);
    M.budget = BUDGET;
    yc_hunk *bl = NULL;
    int result = -1;
    for (int s = 0; s < 2; s++) {
        if (sl[s] > 0x3FFFFFF0u) sl[s] = 0x3FFFFFF0u;   /* as CUI: the first GiB */
        n[s] = count_lines(t[s], sl[s]);
        L[s] = malloc(sizeof(line) * (size_t)(n[s] + 1));
        ids[s] = malloc(sizeof(int) * (size_t)(n[s] + 1));
        chg[s] = calloc((size_t)n[s] + 1, 1);
        blank[s] = malloc((size_t)n[s] + 1);
        if (!L[s] || !ids[s] || !chg[s] || !blank[s]) goto done;
        fill_lines(t[s], sl[s], L[s]);
        for (int i = 0; i < n[s]; i++) blank[s][i] = (uint8_t)is_blank(t[s] + L[s][i].off, L[s][i].len);
    }
    const line *const ll[2] = { L[0], L[1] };
    if (!intern(t, ll, n, ignore_eol, ids) || !myers_lines(&M, ids, n, chg)) goto done;
    int nb = blocks(chg[0], n[0], chg[1], n[1], NULL);
    bl = malloc(sizeof(yc_hunk) * (size_t)(nb + 1));
    if (!bl) goto done;
    blocks(chg[0], n[0], chg[1], n[1], bl);
    const int *cid[2] = { ids[0], ids[1] };
    const uint8_t *cbl[2] = { blank[0], blank[1] };
    slide(bl, nb, cid, cbl, n[0]);
    /* slid blocks may now touch: marked again and merged */
    memset(chg[0], 0, (size_t)n[0]);
    memset(chg[1], 0, (size_t)n[1]);
    for (int k = 0; k < nb; k++) {
        if (bl[k].old_count) memset(chg[0] + bl[k].old_start, 1, (size_t)bl[k].old_count);
        if (bl[k].new_count) memset(chg[1] + bl[k].new_start, 1, (size_t)bl[k].new_count);
    }
    result = blocks(chg[0], n[0], chg[1], n[1], bl);
    for (int k = 0; k < result && k < cap && out; k++) out[k] = bl[k];
done:
    free(M.v);
    free(M.stack);
    free(bl);
    for (int s = 0; s < 2; s++) { free(L[s]); free(ids[s]); free(chg[s]); free(blank[s]); }
    return result;
}
