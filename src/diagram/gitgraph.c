/* Mermaid git graphs: commit (id: "x", tag: "v1", type: NORMAL | REVERSE | HIGHLIGHT), branch name
 * (order: n), checkout / switch name, merge name (id, tag, type), cherry-pick id: "x". A row per branch
 * (main first, then as made or by order), commits left to right in the order written (TB: top to
 * bottom), a branch's line in its hue; a new branch curves out of the commit it starts at, a merge comes
 * in from the head of the branch merged; tags above, explicit ids under. */
#include "diagram/kinds.h"
#include <stdlib.h>
#include <string.h>

#define GG_COMMITS 512
#define GG_BRANCHES 32
#define GG_STEP 46.0f
#define GG_ROW 52.0f

typedef struct { int branch, parent, merge, id, idn, tag, tagn, type; } gg_commit;
typedef struct { int name, nn, head, from, order, row; } gg_branch;

/* key: "value" or key: VALUE in the rest of a line */
static int opt(yc_dtext *t, const char *s, const char *e, const char *key, int *len) {
    const char *k = yc_dp_find(s, e, key);
    *len = 0;
    if (!k) return -1;
    const char *p = yc_dp_skip(k + strlen(key), e);
    if (p < e && *p == ':') p = yc_dp_skip(p + 1, e);
    const char *q;
    if (p < e && *p == '"') { q = memchr(p + 1, '"', (size_t)(e - p - 1)); if (!q) return -1; return yc_dt_add(t, p + 1, q, len); }
    q = p;
    while (q < e && *q != ' ') q++;
    return yc_dt_add(t, p, q, len);
}

static int branch_named(const gg_branch *B, int nb, const yc_dtext *t, const char *s, const char *e) {
    for (int i = 0; i < nb; i++) if (B[i].nn == e - s && !memcmp(t->buf + B[i].name, s, (size_t)(e - s))) return i;
    return -1;
}

static const char *word_end(const char *s, const char *e) { while (s < e && *s != ' ' && *s != '\t') s++; return s; }

bool yc_dg_git(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *sc) {
    static yc_dtext t;
    static gg_commit C[GG_COMMITS];
    static gg_branch B[GG_BRANCHES];
    t.used = 0; t.cut = false;
    int nc = 0, nb = 1, cur = 0;
    bool cut = false, tb = false;
    memset(&B[0], 0, sizeof B[0]);
    B[0].name = yc_dt_raw(&t, "main", 4); B[0].nn = 4; B[0].head = -1; B[0].from = -1; B[0].order = 0;
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    bool header = false;
    while (yc_dl_next(&L, &ln)) {
        const char *s = ln.s, *e = ln.e;
        if (!header) { header = true; tb = yc_dp_find(s, e, "TB") != NULL || yc_dp_find(s, e, "BT") != NULL; continue; }
        bool merge = yc_dp_word(s, e, "merge"), pick = yc_dp_word(s, e, "cherry-pick");
        if (yc_dp_word(s, e, "commit") || merge || pick) {
            if (nc == GG_COMMITS) { cut = true; continue; }
            gg_commit *c = &C[nc];
            memset(c, 0, sizeof *c);
            c->branch = cur; c->parent = B[cur].head; c->merge = -1;
            const char *rest = s + (merge ? 5 : pick ? 11 : 6);
            if (merge) {
                const char *p = yc_dp_skip(rest, e), *we = word_end(p, e);
                int other = branch_named(B, nb, &t, p, we);
                if (other < 0 || other == cur) continue;
                c->merge = B[other].head;
                rest = we;
            }
            int len;
            c->id = opt(&t, rest, e, pick ? "__none__" : "id", &len); c->idn = len;
            c->tag = opt(&t, rest, e, "tag", &len); c->tagn = len;
            c->type = yc_dp_find(rest, e, "HIGHLIGHT") ? 2 : yc_dp_find(rest, e, "REVERSE") ? 1 : 0;
            if (pick) { int pid = opt(&t, rest, e, "id", &len); c->id = pid; c->idn = len; c->type = 3; }
            B[cur].head = nc++;
            continue;
        }
        if (yc_dp_word(s, e, "branch")) {
            if (nb == GG_BRANCHES) { cut = true; continue; }
            const char *p = yc_dp_skip(s + 6, e), *we = word_end(p, e);
            if (branch_named(B, nb, &t, p, we) >= 0) continue;
            gg_branch *b = &B[nb];
            memset(b, 0, sizeof *b);
            b->name = yc_dt_add(&t, p, we, &b->nn);
            if (b->name < 0) continue;
            b->head = B[cur].head; b->from = B[cur].head; b->order = nb;
            int on;
            int o = opt(&t, we, e, "order", &on);
            if (o >= 0 && on > 0 && t.buf[o] >= '0' && t.buf[o] <= '9') b->order = atoi(t.buf + o) + 1;
            cur = nb++;
            continue;
        }
        if (yc_dp_word(s, e, "checkout") || yc_dp_word(s, e, "switch")) {
            const char *p = yc_dp_skip(s + (*s == 'c' ? 8 : 6), e), *we = word_end(p, e);
            int b = branch_named(B, nb, &t, p, we);
            if (b >= 0) cur = b;
            continue;
        }
    }
    if (!nc) return false;
    /* rows by order (main first) */
    int rows[GG_BRANCHES];
    for (int i = 0; i < nb; i++) rows[i] = i;
    for (int i = 1; i < nb; i++) { int v = rows[i], j = i - 1; while (j >= 0 && B[rows[j]].order > B[v].order) { rows[j + 1] = rows[j]; j--; } rows[j + 1] = v; }
    for (int r = 0; r < nb; r++) B[rows[r]].row = r;
    float label_w = 0;
    for (int i = 0; i < nb; i++) { float tw, th; measure(user, t.buf + B[i].name, B[i].nn, YC_DT_BOLD, 0, &tw, &th); if (tw > label_w) label_w = tw; }
    label_w += 20;
    yc_ds_init(sc);
    /* where a commit sits: (along, across) turned for TB */
    static float cx[GG_COMMITS], cy[GG_COMMITS];
    for (int i = 0; i < nc; i++) {
        float along = label_w + 30 + (float)i * GG_STEP, across = 20 + (float)B[C[i].branch].row * GG_ROW;
        cx[i] = tb ? across + 40 : along; cy[i] = tb ? along : across;
    }
    for (int b = 0; b < nb; b++) {   /* each branch's line and its name */
        int first = -1, last = -1;
        for (int i = 0; i < nc; i++) if (C[i].branch == b) { if (first < 0) first = i; last = i; }
        float across = 20 + (float)B[b].row * GG_ROW;
        float lx = tb ? across + 40 - label_w / 2 : 0, ly = tb ? 0 : across - 11;
        yc_ds_box(sc, YC_DS_ROUND, lx, ly, label_w, 22, YC_DC_PAL + b, YC_DC_PAL + b, t.buf + B[b].name, B[b].nn, YC_DT_BOLD, 0);
        if (first < 0) continue;
        float P[4] = { cx[first], cy[first], cx[last], cy[last] };
        if (first != last) yc_ds_line(sc, P, 2, YC_DC_SOLID + b, false, true, YC_DE_NONE, YC_DE_NONE, false);
    }
    for (int i = 0; i < nc; i++) {   /* out of a branch's start, in from a merge */
        const gg_commit *c = &C[i];
        int from[2] = { c->parent >= 0 && C[c->parent].branch != c->branch ? c->parent : -1, c->merge };
        for (int k = 0; k < 2; k++) {
            int f = from[k];
            if (f < 0) continue;
            int hue = YC_DC_SOLID + (k == 0 ? c->branch : C[f].branch);
            float P[8];
            if (tb) { float my = (cy[f] + cy[i]) / 2; P[0] = cx[f]; P[1] = cy[f]; P[2] = cx[f]; P[3] = my; P[4] = cx[i]; P[5] = my; P[6] = cx[i]; P[7] = cy[i]; }
            else { float mx = (cx[f] + cx[i]) / 2; P[0] = cx[f]; P[1] = cy[f]; P[2] = mx; P[3] = cy[f]; P[4] = mx; P[5] = cy[i]; P[6] = cx[i]; P[7] = cy[i]; }
            yc_ds_line(sc, P, 4, hue, false, true, YC_DE_NONE, YC_DE_NONE, 2);
        }
    }
    for (int i = 0; i < nc; i++) {
        const gg_commit *c = &C[i];
        int hue = YC_DC_PAL + c->branch;
        if (c->type == 2) yc_ds_box(sc, YC_DS_RECT, cx[i] - 8, cy[i] - 8, 16, 16, hue, hue, NULL, 0, 0, 0);
        else {
            int k = yc_ds_box(sc, YC_DS_CIRCLE, cx[i] - 8, cy[i] - 8, 16, 16, c->merge >= 0 || c->type == 3 ? YC_DC_BG : hue, hue, NULL, 0, 0, 0);
            if (k >= 0) sc->item[k].bold_border = 1;
        }
        if (c->type == 1) { float X1[4] = { cx[i] - 5, cy[i] - 5, cx[i] + 5, cy[i] + 5 }, X2[4] = { cx[i] - 5, cy[i] + 5, cx[i] + 5, cy[i] - 5 }; yc_ds_line(sc, X1, 2, YC_DC_BG, false, true, 0, 0, false); yc_ds_line(sc, X2, 2, YC_DC_BG, false, true, 0, 0, false); }
        if (c->tag >= 0) {
            float tw, th;
            measure(user, t.buf + c->tag, c->tagn, YC_DT_SMALL, 0, &tw, &th);
            yc_ds_box(sc, YC_DS_RECT, cx[i] - tw / 2 - 6, cy[i] - 34, tw + 12, th + 6, YC_DC_GRID, YC_DC_LINE, t.buf + c->tag, c->tagn, YC_DT_SMALL, 0);
        }
        if (c->id >= 0) {
            float tw, th;
            measure(user, t.buf + c->id, c->idn, YC_DT_SMALL, 0, &tw, &th);
            yc_ds_text(sc, cx[i] - tw / 2 - 2, cy[i] + 12, tw + 4, th, t.buf + c->id, c->idn, YC_DT_SMALL, YC_DA_CENTER, YC_DC_TEXT_MUTED);
        }
    }
    if (cut || t.cut) sc->cut = true;
    yc_ds_finish(sc, 4);
    return true;
}
