/* EV_TREES' lines, written and read (trees.h). */
#include "proto/trees.h"
#include <limits.h>
#include <string.h>

static void put_text(yb_buf *b, yc_tree_text t, char end) {
    for (size_t i = 0; i < t.n; i++) {
        char c = t.s[i] == '\t' || t.s[i] == '\n' || !t.s[i] ? ' ' : t.s[i];
        yb_buf_append(b, &c, 1);
    }
    yb_buf_append(b, &end, 1);
}

void yc_trees_put(yb_buf *b, const yc_tree_info *t) {
    char head[96];
    yb_snprintf(head, sizeof head, "%lld\t%d\t%d\t%d\t%d\t%d\t%d\t", (long long)t->id, t->root, t->state, t->managed, t->how, t->at, t->merging);
    yb_buf_puts(b, head);
    put_text(b, t->branch, '\t');
    put_text(b, t->base, '\t');
    put_text(b, t->path, '\n');
}

/* a number up to the next tab, its tab taken; false: not one */
static bool number(const char **p, const char *end, int64_t *v) {
    const char *s = *p;
    int64_t x = 0;
    int k = 0;
    for (; s < end && *s >= '0' && *s <= '9' && k < 18; s++, k++) x = x * 10 + (*s - '0');
    if (!k || s == end || *s != '\t') return false;
    *p = s + 1;
    *v = x;
    return true;
}

static bool text(const char **p, const char *end, yc_tree_text *t) {
    const char *tab = memchr(*p, '\t', (size_t)(end - *p));
    if (!tab) return false;
    *t = (yc_tree_text){ *p, (size_t)(tab - *p) };
    *p = tab + 1;
    return true;
}

int yc_trees_read(const char *blob, size_t n, yc_tree_info *out, int max) {
    int k = 0;
    for (const char *p = blob, *all = blob ? blob + n : NULL; p && p < all && k < max;) {
        const char *nl = memchr(p, '\n', (size_t)(all - p)), *end = nl ? nl : all;
        yc_tree_info t;
        memset(&t, 0, sizeof t);
        int64_t root, state, managed, how, at, merging;
        if (number(&p, end, &t.id) && number(&p, end, &root) && number(&p, end, &state) && number(&p, end, &managed) && number(&p, end, &how)
            && number(&p, end, &at) && number(&p, end, &merging) && text(&p, end, &t.branch) && text(&p, end, &t.base) && end > p
            && t.id > 0 && root > 0 && root <= INT_MAX && state <= 64 && how <= 64) {
            t.root = (int)root;
            t.state = (int)state;
            t.how = (int)how;
            t.managed = managed != 0;
            t.at = at != 0;
            t.merging = merging != 0;
            t.path = (yc_tree_text){ p, (size_t)(end - p) };
            out[k++] = t;
        }
        p = nl ? nl + 1 : all;
    }
    return k;
}
