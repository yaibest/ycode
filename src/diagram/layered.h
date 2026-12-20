/* A layered layout of a directed graph (Sugiyama's way, as dagre lays Mermaid's flowcharts out): cycles
 * broken, nodes ranked, long edges given points on the ranks between, the order in each rank swept to
 * have fewer crossings (a cluster's members kept together), then places relaxed toward their neighbors.
 * Edge labels get a place of their own on a middle rank. Flowcharts, class, state and ER diagrams use
 * it. Bounded (YC_LG_*): the caller keeps what it gives within them. */
#ifndef YB_DIAGRAM_LAYERED_H
#define YB_DIAGRAM_LAYERED_H
#include <stdbool.h>

#define YB_LG_NODES 256
#define YB_LG_EDGES 512
#define YB_LG_ALL 2048      /* nodes and the points long edges take; past it, edges are drawn straight */
#define YB_LG_POINTS 8192
#define YB_LG_CLUSTERS 64

enum { YB_LG_TB = 0, YB_LG_BT, YB_LG_LR, YB_LG_RL };

typedef struct {
    /* in */
    int n, e, dir;
    float rank_sep, node_sep;
    float w[YB_LG_NODES], h[YB_LG_NODES];
    int cluster[YB_LG_NODES];             /* the group it is drawn in (kept together in its ranks), -1 none */
    int bound[YB_LG_NODES];               /* its outline, where edges meet it: 0 a rectangle, 1 a diamond, 2 an ellipse */
    int ea[YB_LG_EDGES], eb[YB_LG_EDGES];
    float elw[YB_LG_EDGES], elh[YB_LG_EDGES];   /* its label's size, 0 none */
    /* out: boxes from a common origin (the scene moves them) */
    float x[YB_LG_NODES], y[YB_LG_NODES];
    float lx[YB_LG_EDGES], ly[YB_LG_EDGES];     /* a label's center */
    int ep[YB_LG_EDGES], enp[YB_LG_EDGES];       /* an edge's points in pt: from a's side to b's */
    float pt[YB_LG_POINTS * 2];
    int npt;
    /* work */
    int rank[YB_LG_ALL], pos[YB_LG_ALL], layer_of[YB_LG_ALL], all;
    float W[YB_LG_ALL], H[YB_LG_ALL], X[YB_LG_ALL], key[YB_LG_ALL];
    int up0[YB_LG_ALL + 1], dn0[YB_LG_ALL + 1], adj_up[YB_LG_ALL + YB_LG_EDGES], adj_dn[YB_LG_ALL + YB_LG_EDGES];
    int seg_a[YB_LG_ALL + YB_LG_EDGES], seg_b[YB_LG_ALL + YB_LG_EDGES], nseg;
    int chain0[YB_LG_EDGES], chainn[YB_LG_EDGES], chain[YB_LG_ALL];
    bool rev[YB_LG_EDGES];
    int lay[YB_LG_ALL], lay0[YB_LG_ALL + 1], nranks;
    int best[YB_LG_ALL];
} yb_lgraph;

void yb_lg_layout(yb_lgraph *g);

#endif
