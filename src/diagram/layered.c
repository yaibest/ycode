#include "diagram/layered.h"
#include <math.h>
#include <string.h>

static bool horiz(const yc_lgraph *g) { return g->dir == YC_LG_LR || g->dir == YC_LG_RL; }

/* ---- cycles: a DFS's back edges turned round ---- */
static void break_cycles(yc_lgraph *g) {
    static int out0[YC_LG_NODES + 1], oute[YC_LG_EDGES], state[YC_LG_NODES], stack[YC_LG_NODES], next[YC_LG_NODES];
    memset(out0, 0, sizeof(int) * (size_t)(g->n + 1));
    for (int e = 0; e < g->e; e++) { g->rev[e] = false; if (g->ea[e] != g->eb[e]) out0[g->ea[e] + 1]++; }
    for (int v = 0; v < g->n; v++) out0[v + 1] += out0[v];
    int fill[YC_LG_NODES];
    memcpy(fill, out0, sizeof(int) * (size_t)g->n);
    for (int e = 0; e < g->e; e++) if (g->ea[e] != g->eb[e]) oute[fill[g->ea[e]]++] = e;
    memset(state, 0, sizeof(int) * (size_t)g->n);
    for (int r = 0; r < g->n; r++) {
        if (state[r]) continue;
        int sp = 0;
        stack[sp++] = r; state[r] = 1; next[r] = out0[r];
        while (sp) {
            int v = stack[sp - 1];
            if (next[v] < out0[v + 1]) {
                int e = oute[next[v]++], w = g->eb[e];
                if (state[w] == 1) g->rev[e] = true;   /* back to a node on the stack: a cycle */
                else if (!state[w]) { state[w] = 1; next[w] = out0[w]; stack[sp++] = w; }
            } else { state[v] = 2; sp--; }
        }
    }
}

static void oriented(const yc_lgraph *g, int e, int *u, int *v) { *u = g->rev[e] ? g->eb[e] : g->ea[e]; *v = g->rev[e] ? g->ea[e] : g->eb[e]; }

/* ---- ranks: the longest path from the sources ---- */
static void ranks(yc_lgraph *g, int minlen) {
    static int indeg[YC_LG_NODES], q[YC_LG_NODES];
    memset(indeg, 0, sizeof(int) * (size_t)g->n);
    for (int v = 0; v < g->n; v++) g->rank[v] = 0;
    for (int e = 0; e < g->e; e++) { int u, v; oriented(g, e, &u, &v); if (u != v) indeg[v]++; }
    int qh = 0, qt = 0;
    for (int v = 0; v < g->n; v++) if (!indeg[v]) q[qt++] = v;
    while (qh < qt) {
        int u = q[qh++];
        for (int e = 0; e < g->e; e++) {   /* small graphs: the edges looked through each time */
            int a, b;
            oriented(g, e, &a, &b);
            if (a != u || a == b) continue;
            if (g->rank[b] < g->rank[u] + minlen) g->rank[b] = g->rank[u] + minlen;
            if (--indeg[b] == 0) q[qt++] = b;
        }
    }
}

static void seg(yc_lgraph *g, int a, int b) { if (g->nseg < YC_LG_ALL + YC_LG_EDGES) { g->seg_a[g->nseg] = a; g->seg_b[g->nseg] = b; g->nseg++; } }

static int cluster_of(const yc_lgraph *g, int v) { return v < g->n ? g->cluster[v] : -1; }

/* a rank's nodes sorted by key, a cluster's together (at its members' mean), else stable */
static void sort_layer(yc_lgraph *g, int r) {
    int a = g->lay0[r], m = g->lay0[r + 1] - a, *L = g->lay + a;
    float ck[YC_LG_CLUSTERS];
    int cn[YC_LG_CLUSTERS];
    memset(cn, 0, sizeof cn);
    for (int c = 0; c < YC_LG_CLUSTERS; c++) ck[c] = 0;
    for (int i = 0; i < m; i++) { int c = cluster_of(g, L[i]); if (c >= 0 && c < YC_LG_CLUSTERS) { ck[c] += g->key[L[i]]; cn[c]++; } }
    for (int c = 0; c < YC_LG_CLUSTERS; c++) if (cn[c]) ck[c] /= (float)cn[c];
    for (int i = 1; i < m; i++) {
        int v = L[i], j = i - 1;
        for (; j >= 0; j--) {
            int u = L[j], cu = cluster_of(g, u), cv = cluster_of(g, v);
            float gu = cu >= 0 && cu < YC_LG_CLUSTERS ? ck[cu] : g->key[u], gv = cv >= 0 && cv < YC_LG_CLUSTERS ? ck[cv] : g->key[v];
            bool after = gu < gv || (gu == gv && (cu < cv || (cu == cv && (g->key[u] < g->key[v] || (g->key[u] == g->key[v] && g->pos[u] < g->pos[v])))));
            if (after) break;
            L[j + 1] = u;
        }
        L[j + 1] = v;
    }
    for (int i = 0; i < m; i++) g->pos[L[i]] = i;
}

static long crossings(const yc_lgraph *g) {
    long c = 0;
    static int sa[1024], sb[1024];
    for (int r = 0; r + 1 < g->nranks; r++) {
        int k = 0;
        for (int s = 0; s < g->nseg && k < 1024; s++)
            if (g->rank[g->seg_a[s]] == r && g->rank[g->seg_b[s]] == r + 1) { sa[k] = g->pos[g->seg_a[s]]; sb[k] = g->pos[g->seg_b[s]]; k++; }
        if (k > 400) continue;   /* too many to count each pair: not counted */
        for (int i = 0; i < k; i++) for (int j = i + 1; j < k; j++) c += (long)((sa[i] - sa[j]) * (sb[i] - sb[j]) < 0);
    }
    return c;
}

static float sep_of(const yc_lgraph *g, int v) { return v < g->n ? g->node_sep : g->node_sep * 0.6f; }   /* an edge's point: room enough that the line does not graze a box */

/* the room between two neighbors of a rank: their own, and between boxes of different clusters the room
 * the clusters' boxes take round them (sideways, across the ranks is where a box's title is) */
#define CLUSTER_GAP_TB 20.0f   /* their boxes' sides (16 each), then about 24 between them */
#define CLUSTER_GAP_LR 40.0f   /* a box's bottom (14), the next one's top with its title (40), then about 24 */
static float gap_of(const yc_lgraph *g, int u, int v) {
    float gap = (sep_of(g, u) + sep_of(g, v)) / 2;
    if (u < g->n && v < g->n && g->cluster[u] != g->cluster[v]) gap += horiz(g) ? CLUSTER_GAP_LR : CLUSTER_GAP_TB;
    return gap;
}

/* a rank's nodes put as near to where they want to be as their order and gaps allow */
static void place_layer(yc_lgraph *g, int r, const float *want) {
    int a = g->lay0[r], m = g->lay0[r + 1] - a, *L = g->lay + a;
    static float A[YC_LG_ALL], B[YC_LG_ALL];
    for (int i = 0; i < m; i++) {
        A[i] = want[i];
        if (i) { float gap = gap_of(g, L[i - 1], L[i]), lo = A[i - 1] + g->W[L[i - 1]] + gap; if (A[i] < lo) A[i] = lo; }
    }
    for (int i = m - 1; i >= 0; i--) {
        B[i] = want[i];
        if (i < m - 1) { float gap = gap_of(g, L[i], L[i + 1]), hi = B[i + 1] - gap - g->W[L[i]]; if (B[i] > hi) B[i] = hi; }
    }
    for (int i = 0; i < m; i++) {
        float x = (A[i] + B[i]) / 2;
        if (i) { float gap = gap_of(g, L[i - 1], L[i]), lo = g->X[L[i - 1]] + g->W[L[i - 1]] + gap; if (x < lo) x = lo; }
        g->X[L[i]] = x;
    }
}

/* An edge's end: the middle of the side that faces the rank it goes to (out: the next rank's, in: the
 * one before), so an edge leaves down the middle of a box's bottom (sideways: of its right side) and
 * comes in at the top; several on one side are spread along it after (spread_ports) */
static void side_port(const yc_lgraph *g, float cx, float cy, float w, float h, bool out, float *ox, float *oy) {
    switch (g->dir) {
    case YC_LG_BT: *ox = cx; *oy = out ? cy - h / 2 : cy + h / 2; break;
    case YC_LG_LR: *ox = out ? cx + w / 2 : cx - w / 2; *oy = cy; break;
    case YC_LG_RL: *ox = out ? cx - w / 2 : cx + w / 2; *oy = cy; break;
    default: *ox = cx; *oy = out ? cy + h / 2 : cy - h / 2; break;
    }
}

/* Edges meeting one side of a box at one point: spread along the middle of that side, in the order
 * their next points come in (so they do not cross there), each arrow on its own */
typedef struct { int e, end, side; float key; } port;
static int port_cmp_key(const port *a, const port *b) { return a->key < b->key ? -1 : a->key > b->key; }

static void spread_ports(yc_lgraph *g) {
    static port P[YC_LG_EDGES * 2];
    for (int v = 0; v < g->n; v++) {
        if (g->bound[v] != 0) continue;   /* a diamond's or a circle's points stay where the lines meet it */
        int n = 0;
        float x0 = g->x[v], y0 = g->y[v], x1 = x0 + g->w[v], y1 = y0 + g->h[v];
        for (int e = 0; e < g->e; e++) {
            if (g->ea[e] == g->eb[e] || g->enp[e] < 2) continue;
            for (int end = 0; end < 2; end++) {
                if ((end ? g->eb[e] : g->ea[e]) != v) continue;
                float *q = g->pt + (g->ep[e] + (end ? g->enp[e] - 1 : 0)) * 2, *nb = g->pt + (g->ep[e] + (end ? g->enp[e] - 2 : 1)) * 2;
                int side = fabsf(q[1] - y0) < 0.5f ? 0 : fabsf(q[1] - y1) < 0.5f ? 1 : fabsf(q[0] - x0) < 0.5f ? 2 : 3;
                P[n++] = (port){ e, end, side, side < 2 ? nb[0] : nb[1] };
            }
        }
        for (int side = 0; side < 4; side++) {
            port S[YC_LG_EDGES * 2];
            int m = 0;
            for (int i = 0; i < n; i++) if (P[i].side == side) S[m++] = P[i];
            if (m < 2) continue;
            for (int i = 1; i < m; i++) { port t = S[i]; int j = i - 1; while (j >= 0 && port_cmp_key(&S[j], &t) > 0) { S[j + 1] = S[j]; j--; } S[j + 1] = t; }
            float a = side < 2 ? x0 : y0, len = side < 2 ? x1 - x0 : y1 - y0;
            for (int i = 0; i < m; i++) {
                float at = a + len * (0.2f + 0.6f * (float)(i + 1) / (float)(m + 1));
                float *q = g->pt + (g->ep[S[i].e] + (S[i].end ? g->enp[S[i].e] - 1 : 0)) * 2;
                if (side < 2) q[0] = at; else q[1] = at;
            }
        }
    }
}

void yc_lg_layout(yc_lgraph *g) {
    if (g->n > YC_LG_NODES) g->n = YC_LG_NODES;
    if (g->e > YC_LG_EDGES) g->e = YC_LG_EDGES;
    for (int e = 0; e < g->e; e++) if (g->ea[e] < 0 || g->ea[e] >= g->n || g->eb[e] < 0 || g->eb[e] >= g->n) g->ea[e] = g->eb[e] = 0;
    g->npt = 0;
    if (g->n == 0) return;
    bool labels = false;
    for (int e = 0; e < g->e; e++) labels |= g->elw[e] > 0 && g->ea[e] != g->eb[e];
    bool hz = horiz(g);
    break_cycles(g);
    ranks(g, labels ? 2 : 1);
    /* the boxes in the layout's own axes (a sideways graph laid out downward, then turned) */
    g->all = g->n;
    for (int v = 0; v < g->n; v++) { g->W[v] = hz ? g->h[v] : g->w[v]; g->H[v] = hz ? g->w[v] : g->h[v]; }
    g->nseg = 0;
    int nchain = 0;
    for (int e = 0; e < g->e; e++) {
        int u, v;
        oriented(g, e, &u, &v);
        g->chain0[e] = nchain; g->chainn[e] = 0;
        if (u == v) continue;
        int ru = g->rank[u], rv = g->rank[v], mid = ru + (rv - ru) / 2, prev = u;
        for (int r = ru + 1; r < rv && g->all < YC_LG_ALL; r++) {
            int d = g->all++;
            bool lab = r == mid && g->elw[e] > 0;
            g->rank[d] = r;
            g->W[d] = lab ? (hz ? g->elh[e] : g->elw[e]) : 1;
            g->H[d] = lab ? (hz ? g->elw[e] : g->elh[e]) : 1;
            g->chain[nchain++] = d; g->chainn[e]++;
            seg(g, prev, d);
            prev = d;
        }
        seg(g, prev, v);
    }
    g->nranks = 0;
    for (int v = 0; v < g->all; v++) if (g->rank[v] + 1 > g->nranks) g->nranks = g->rank[v] + 1;
    /* the ranks' lists, in the nodes' order */
    memset(g->lay0, 0, sizeof(int) * (size_t)(g->nranks + 1));
    for (int v = 0; v < g->all; v++) g->lay0[g->rank[v] + 1]++;
    for (int r = 0; r < g->nranks; r++) g->lay0[r + 1] += g->lay0[r];
    static int fill[YC_LG_ALL + 1];
    memcpy(fill, g->lay0, sizeof(int) * (size_t)(g->nranks + 1));
    for (int v = 0; v < g->all; v++) { g->pos[v] = fill[g->rank[v]] - g->lay0[g->rank[v]]; g->lay[fill[g->rank[v]]++] = v; }
    /* neighbors up and down */
    memset(g->up0, 0, sizeof(int) * (size_t)(g->all + 1));
    memset(g->dn0, 0, sizeof(int) * (size_t)(g->all + 1));
    for (int s = 0; s < g->nseg; s++) { g->up0[g->seg_b[s] + 1]++; g->dn0[g->seg_a[s] + 1]++; }
    for (int v = 0; v < g->all; v++) { g->up0[v + 1] += g->up0[v]; g->dn0[v + 1] += g->dn0[v]; }
    static int fu[YC_LG_ALL], fd[YC_LG_ALL];
    memcpy(fu, g->up0, sizeof(int) * (size_t)g->all);
    memcpy(fd, g->dn0, sizeof(int) * (size_t)g->all);
    for (int s = 0; s < g->nseg; s++) { g->adj_up[fu[g->seg_b[s]]++] = g->seg_a[s]; g->adj_dn[fd[g->seg_a[s]]++] = g->seg_b[s]; }
    /* fewer crossings: sweeps down and up by the neighbors' mean place, the best order kept */
    long bestc = crossings(g);
    memcpy(g->best, g->lay, sizeof(int) * (size_t)g->all);
    for (int it = 0; it < 8; it++) {
        bool down = !(it & 1);
        for (int k = 1; k < g->nranks; k++) {
            int r = down ? k : g->nranks - 1 - k;
            for (int i = g->lay0[r]; i < g->lay0[r + 1]; i++) {
                int v = g->lay[i], c = 0;
                float sum = 0;
                const int *nb = down ? g->adj_up + g->up0[v] : g->adj_dn + g->dn0[v];
                int nn = down ? g->up0[v + 1] - g->up0[v] : g->dn0[v + 1] - g->dn0[v];
                for (int j = 0; j < nn; j++) { sum += (float)g->pos[nb[j]]; c++; }
                g->key[v] = c ? sum / (float)c : (float)g->pos[v];
            }
            sort_layer(g, r);
        }
        long c = crossings(g);
        if (c < bestc) { bestc = c; memcpy(g->best, g->lay, sizeof(int) * (size_t)g->all); }
    }
    memcpy(g->lay, g->best, sizeof(int) * (size_t)g->all);
    for (int r = 0; r < g->nranks; r++) for (int i = g->lay0[r]; i < g->lay0[r + 1]; i++) g->pos[g->lay[i]] = i - g->lay0[r];
    /* places across: packed, then relaxed toward the neighbors, down and up */
    for (int r = 0; r < g->nranks; r++) {
        float x = 0;
        for (int i = g->lay0[r]; i < g->lay0[r + 1]; i++) {
            int v = g->lay[i];
            g->X[v] = x;
            x += g->W[v] + (i + 1 < g->lay0[r + 1] ? gap_of(g, v, g->lay[i + 1]) : 0);
        }
    }
    static float want[YC_LG_ALL];
    for (int pass = 0; pass < 10; pass++) {
        bool down = !(pass & 1);
        for (int k = 1; k < g->nranks; k++) {
            int r = down ? k : g->nranks - 1 - k;
            int a = g->lay0[r];
            for (int i = a; i < g->lay0[r + 1]; i++) {
                int v = g->lay[i], c = 0;
                float sum = 0;
                const int *nb = down ? g->adj_up + g->up0[v] : g->adj_dn + g->dn0[v];
                int nn = down ? g->up0[v + 1] - g->up0[v] : g->dn0[v + 1] - g->dn0[v];
                for (int j = 0; j < nn; j++) { sum += g->X[nb[j]] + g->W[nb[j]] / 2; c++; }
                want[i - a] = (c ? sum / (float)c : g->X[v] + g->W[v] / 2) - g->W[v] / 2;
            }
            place_layer(g, r, want);
        }
    }
    /* clusters: no other box within one's span on the ranks it covers (its members are together in
     * each rank, but a rank with fewer of them could have others under its box); room for its title */
    int cr0[YC_LG_CLUSTERS], cr1[YC_LG_CLUSTERS];
    for (int c = 0; c < YC_LG_CLUSTERS; c++) cr0[c] = cr1[c] = -1;
    for (int v = 0; v < g->n; v++) {
        int c = g->cluster[v];
        if (c < 0 || c >= YC_LG_CLUSTERS) continue;
        if (cr0[c] < 0 || g->rank[v] < cr0[c]) cr0[c] = g->rank[v];
        if (g->rank[v] > cr1[c]) cr1[c] = g->rank[v];
    }
    for (int c = 0; c < YC_LG_CLUSTERS; c++) {
        if (cr0[c] < 0) continue;
        float x0 = 1e30f, x1 = -1e30f, pad = 20, pad_lo = horiz(g) ? 50 : 20;   /* sideways, the box's title is on its low side */
        for (int v = 0; v < g->n; v++) if (g->cluster[v] == c) { if (g->X[v] < x0) x0 = g->X[v]; if (g->X[v] + g->W[v] > x1) x1 = g->X[v] + g->W[v]; }
        for (int r = cr0[c]; r <= cr1[c]; r++)
            for (int i = g->lay0[r]; i < g->lay0[r + 1]; i++) {
                int v = g->lay[i];
                if (v >= g->n || g->cluster[v] == c) continue;   /* edges' points may cross it */
                if (!(g->X[v] < x1 + pad && g->X[v] + g->W[v] > x0 - pad_lo)) continue;
                if (g->X[v] + g->W[v] / 2 < (x0 + x1) / 2) {   /* out to the left, with what is left of it */
                    float d = (x0 - pad_lo - g->node_sep / 2) - (g->X[v] + g->W[v]);
                    for (int j = g->lay0[r]; j <= i; j++) g->X[g->lay[j]] += d;
                } else {
                    float d = (x1 + pad + g->node_sep / 2) - g->X[v];
                    for (int j = i; j < g->lay0[r + 1]; j++) g->X[g->lay[j]] += d;
                }
            }
    }
    float minx = 1e30f;
    for (int v = 0; v < g->all; v++) if (g->X[v] < minx) minx = g->X[v];
    /* ranks down: each as high as its highest box */
    static float rank_y[YC_LG_ALL], rank_h[YC_LG_ALL];
    for (int r = 0; r < g->nranks; r++) rank_h[r] = 0;
    for (int v = 0; v < g->all; v++) if (g->H[v] > rank_h[g->rank[v]]) rank_h[g->rank[v]] = g->H[v];
    static float before[YC_LG_ALL], after[YC_LG_ALL];   /* a cluster's title above its first rank, its edge below its last */
    for (int r = 0; r < g->nranks; r++) before[r] = after[r] = 0;
    for (int c = 0; c < YC_LG_CLUSTERS; c++)   /* down the ranks the title is before the first; sideways only the box's edge */
        if (cr0[c] >= 0) { before[cr0[c]] = horiz(g) ? 22 : 40; if (after[cr1[c]] < 20) after[cr1[c]] = 20; }
    float y = 0;
    for (int r = 0; r < g->nranks; r++) { y += before[r]; rank_y[r] = y; y += rank_h[r] + after[r] + (labels ? g->rank_sep / 2 : g->rank_sep); }
    /* turned to the graph's direction: centers */
    static float cx[YC_LG_ALL], cy[YC_LG_ALL];
    for (int v = 0; v < g->all; v++) {
        float ix = g->X[v] - minx + g->W[v] / 2, iy = rank_y[g->rank[v]] + rank_h[g->rank[v]] / 2;
        switch (g->dir) {
        case YC_LG_BT: cx[v] = ix; cy[v] = -iy; break;
        case YC_LG_LR: cx[v] = iy; cy[v] = ix; break;
        case YC_LG_RL: cx[v] = -iy; cy[v] = ix; break;
        default: cx[v] = ix; cy[v] = iy; break;
        }
    }
    for (int v = 0; v < g->n; v++) { g->x[v] = cx[v] - g->w[v] / 2; g->y[v] = cy[v] - g->h[v] / 2; }
    /* the edges' points: from the first node's outline, through its ranks' points, to the last's */
    for (int e = 0; e < g->e; e++) {
        g->ep[e] = g->npt; g->enp[e] = 0;
        g->lx[e] = g->ly[e] = 0;
        int a = g->ea[e], b = g->eb[e];
        if (a == b) {   /* a loop on its right */
            float x = g->x[a] + g->w[a], m = cy[a], hh = g->h[a] / 4 > 6 ? g->h[a] / 4 : 6;
            float P[8] = { x, m - hh, x + 26, m - hh - 4, x + 26, m + hh + 4, x, m + hh };
            if (g->npt + 4 <= YC_LG_POINTS) { memcpy(g->pt + g->npt * 2, P, sizeof P); g->npt += 4; g->enp[e] = 4; }
            g->lx[e] = x + 30 + g->elw[e] / 2;
            g->ly[e] = m;
            continue;
        }
        int u, v;
        oriented(g, e, &u, &v);
        int nc = g->chainn[e], np = nc + 2;
        if (g->npt + np > YC_LG_POINTS) continue;
        float *P = g->pt + g->npt * 2;
        for (int k = 0; k < nc; k++) { int d = g->chain[g->chain0[e] + k]; P[(k + 1) * 2] = cx[d]; P[(k + 1) * 2 + 1] = cy[d]; }
        float nx = nc ? P[2] : cx[v], ny = nc ? P[3] : cy[v], lx = nc ? P[nc * 2] : cx[u], ly = nc ? P[nc * 2 + 1] : cy[u];
        (void)nx; (void)ny; (void)lx; (void)ly;
        side_port(g, cx[u], cy[u], g->w[u], g->h[u], true, &P[0], &P[1]);
        side_port(g, cx[v], cy[v], g->w[v], g->h[v], false, &P[(np - 1) * 2], &P[(np - 1) * 2 + 1]);
        if (g->rev[e]) for (int k = 0; k < np / 2; k++) {   /* drawn the way it was written */
            float tx = P[k * 2], ty = P[k * 2 + 1];
            P[k * 2] = P[(np - 1 - k) * 2]; P[k * 2 + 1] = P[(np - 1 - k) * 2 + 1];
            P[(np - 1 - k) * 2] = tx; P[(np - 1 - k) * 2 + 1] = ty;
        }
        g->enp[e] = np;
        g->npt += np;
        if (g->elw[e] > 0) {
            if (nc) { int d = g->chain[g->chain0[e] + (nc - 1) / 2]; g->lx[e] = cx[d]; g->ly[e] = cy[d]; }
            else { g->lx[e] = (P[0] + P[(np - 1) * 2]) / 2; g->ly[e] = (P[1] + P[(np - 1) * 2 + 1]) / 2; }
        }
    }
    spread_ports(g);
}
