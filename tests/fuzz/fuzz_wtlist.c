/* git's list of worktrees and an agent's command about them (core/git/wtparse.h), and EV_TREES' lines (proto/trees.h):
 * any bytes. The first byte picks which; what is read points into the input and is ended in it. */
#include "core/git/wtparse.h"
#include "proto/trees.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!size) return 0;
    int what = data[0] % 3;
    size_t n = size - 1;
    char *s = malloc(n + 1);
    if (!s) return 0;
    memcpy(s, data + 1, n);
    s[n] = 0;
    if (what == 0) {
        static yc_wt_listed e[64];
        int k = yc_wt_parse_list(s, n, e, 64);
        if (k < 0 || k > 64) abort();
        for (int i = 0; i < k; i++) {
            const char *t[3] = { e[i].path, e[i].branch, e[i].head };
            if (!t[0]) abort();
            for (int q = 0; q < 3; q++) if (t[q] && (t[q] < s || t[q] > s + n || t[q] + strlen(t[q]) > s + n)) abort();
        }
    } else if (what == 1) {
        size_t cut = strnlen(s, n);
        const char *name = cut < n ? s + cut + 1 : "x";
        bool adds = yc_wt_cmd_adds(s, cut, name);
        if (adds && !yc_wt_cmd_about(s, cut)) abort();
        yc_wt_within(s, name);
        const char *rel = cut < n ? s + cut + 1 + strnlen(name, n - cut - 1) : name;   /* (what is after a second NUL, or nothing) */
        if (cut < n && rel < s + n) rel++;
        char *seen = yc_wt_seen_from(s, name, rel);
        if (seen && strlen(seen) > 2 * cut) abort();   /* (two bytes at most for a folder's name) */
        free(seen);
    } else {
        static yc_tree_info t[YC_TREES_MAX];
        int k = yc_trees_read(s, n, t, YC_TREES_MAX);
        if (k < 0 || k > YC_TREES_MAX) abort();
        yb_buf b = { 0 };
        for (int i = 0; i < k; i++) {
            const yc_tree_text *x[3] = { &t[i].branch, &t[i].base, &t[i].path };
            if (t[i].id <= 0 || t[i].root <= 0) abort();
            for (int q = 0; q < 3; q++) if (x[q]->s < s || x[q]->s + x[q]->n > s + n) abort();
            yc_trees_put(&b, &t[i]);
        }
        static yc_tree_info again[YC_TREES_MAX];
        if (yc_trees_read(b.p, b.len, again, YC_TREES_MAX) != k) abort();   /* written and read: the same */
        for (int i = 0; i < k; i++) if (again[i].id != t[i].id || again[i].path.n != t[i].path.n) abort();
        yb_buf_free(&b);
    }
    free(s);
    return 0;
}
