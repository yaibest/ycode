/* A layered layout of a directed graph (Sugiyama's way, as dagre lays Mermaid's flowcharts out): cycles
 * broken, nodes ranked, long edges given points on the ranks between, the order in each rank swept to
 * have fewer crossings (a cluster's members kept together), then places relaxed toward their neighbors.
 * Edge labels get a place of their own on a middle rank. Flowcharts, class, state and ER diagrams use
 * it. Bounded (YC_LG_*): the caller keeps what it gives within them. */
#ifndef YC_DIAGRAM_LAYERED_H
#define YC_DIAGRAM_LAYERED_H
#include <stdbool.h>

#define YC_LG_NODES 256
#define YC_LG_EDGES 512
#define YC_LG_ALL 2048      /* nodes and the points long edges take; past it, edges are drawn straight */
#define YC_LG_POINTS 8192
#define YC_LG_CLUSTERS 64

enum { YC_LG_TB = 0, YC_LG_BT, YC_LG_LR, YC_LG_RL };

typedef struct {
    /* in */
    int n, e, dir;
    float rank_sep, node_sep;
    float w[YC_LG_NODES], h[YC_LG_NODES];
    int cluster[YC_LG_NODES];             /* the group it is drawn in (kept together in its ranks), -1 none */
    int bound[YC_LG_NODES];               /* its outline, where edges meet it: 0 a rectangle, 1 a diamond, 2 an ellipse */
    int ea[YC_LG_EDGES], eb[YC_LG_EDGES];
    float elw[YC_LG_EDGES], elh[YC_LG_EDGES];   /* its label's size, 0 none */
    /* out: boxes from a common origin (the scene moves them) */
    float x[YC_LG_NODES], y[YC_LG_NODES];
    float lx[YC_LG_EDGES], ly[YC_LG_EDGES];     /* a label's center */
    int ep[YC_LG_EDGES], enp[YC_LG_EDGES];       /* an edge's points in pt: from a's side to b's */
    float pt[YC_LG_POINTS * 2];
    int npt;
    /* work */
    int rank[YC_LG_ALL], pos[YC_LG_ALL], layer_of[YC_LG_ALL], all;
    float W[YC_LG_ALL], H[YC_LG_ALL], X[YC_LG_ALL], key[YC_LG_ALL];
    int up0[YC_LG_ALL + 1], dn0[YC_LG_ALL + 1], adj_up[YC_LG_ALL + YC_LG_EDGES], adj_dn[YC_LG_ALL + YC_LG_EDGES];
    int seg_a[YC_LG_ALL + YC_LG_EDGES], seg_b[YC_LG_ALL + YC_LG_EDGES], nseg;
    int chain0[YC_LG_EDGES], chainn[YC_LG_EDGES], chain[YC_LG_ALL];
    bool rev[YC_LG_EDGES];
    int lay[YC_LG_ALL], lay0[YC_LG_ALL + 1], nranks;
    int best[YC_LG_ALL];
} yc_lgraph;

void yc_lg_layout(yc_lgraph *g);

#endif
