#include "diagram/mermaid.h"
#include "diagram/kinds.h"
#include "diagram/mindmap.h"
#include <stdlib.h>
#include <string.h>

static const struct { const char *word; int kind; } KINDS[] = {
    { "flowchart", YC_MERMAID_FLOWCHART }, { "graph", YC_MERMAID_FLOWCHART }, { "sequenceDiagram", YC_MERMAID_SEQUENCE },
    { "classDiagram-v2", YC_MERMAID_CLASS }, { "classDiagram", YC_MERMAID_CLASS }, { "stateDiagram-v2", YC_MERMAID_STATE },
    { "stateDiagram", YC_MERMAID_STATE }, { "erDiagram", YC_MERMAID_ER }, { "gantt", YC_MERMAID_GANTT }, { "pie", YC_MERMAID_PIE },
    { "journey", YC_MERMAID_JOURNEY }, { "timeline", YC_MERMAID_TIMELINE }, { "gitGraph", YC_MERMAID_GIT }, { "mindmap", YC_MERMAID_MINDMAP } };

int yc_mermaid_kind(const char *code, size_t n) {
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    if (!yc_dl_next(&L, &ln)) return YC_MERMAID_NONE;
    for (size_t k = 0; k < sizeof KINDS / sizeof KINDS[0]; k++)
        if (yc_dp_word(ln.s, ln.e, KINDS[k].word) || (KINDS[k].kind == YC_MERMAID_GIT && yc_dp_starts(ln.s, ln.e, "gitGraph"))) return KINDS[k].kind;
    return YC_MERMAID_NONE;
}

bool yc_mermaid_build(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *out) {
    static const yc_dkind_fn FN[] = { NULL, yc_dg_flowchart, yc_dg_sequence, yc_dg_class, yc_dg_state, yc_dg_er, yc_dg_gantt, yc_dg_pie,
                                      yc_dg_journey, yc_dg_timeline, yc_dg_git, yc_dg_mindmap };
    yc_ds_init(out);
    int k = yc_mermaid_kind(code, n);
    if (!k || !FN[k] || !measure) return false;
    if (!FN[k](code, n, measure, user, out)) { yc_ds_init(out); return false; }
    return out->n > 0 && out->width > 0;
}

void yc_dg_shape_size(int shape, float tw, float th, float *w, float *h, int *bound) {
    *bound = 0;
    switch (shape) {
    case YC_DS_CIRCLE: case YC_DS_DCIRCLE: { float d = (tw > th ? tw : th) + (shape == YC_DS_DCIRCLE ? 32 : 24); *w = *h = d; *bound = 2; break; }
    case YC_DS_DIAMOND: { float d = tw + th + 26; *w = *h = d; *bound = 1; break; }
    case YC_DS_STADIUM: *w = tw + 32 + th / 2; *h = th + 18; break;
    case YC_DS_HEXAGON: *w = tw + 32 + th; *h = th + 18; break;
    case YC_DS_PARALLEL: case YC_DS_PARALLEL_ALT: case YC_DS_TRAPEZOID: case YC_DS_TRAPEZOID_ALT: *w = tw + 32 + th; *h = th + 18; break;
    case YC_DS_SUBROUTINE: case YC_DS_ASYM: *w = tw + 48; *h = th + 18; break;
    case YC_DS_CYLINDER: *w = tw + 32; *h = th + 34; break;
    case YC_DS_DOT: *w = *h = 14; *bound = 2; break;
    case YC_DS_BULLSEYE: *w = *h = 18; *bound = 2; break;
    case YC_DS_NOTE: *w = tw + 24; *h = th + 16; break;
    case YC_DS_UNDERLINE: *w = tw + 12; *h = th + 8; break;
    case YC_DS_PLAIN: *w = tw + 8; *h = th + 4; break;
    default: *w = tw + 32; *h = th + 18; break;
    }
}

/* ---- mind maps (mindmap.c lays them out): its nodes and branches as a scene ---- */

typedef struct { yc_dmeasure m; void *u; } mm_ctx;
static int mm_role(int depth) { return depth == 0 ? YC_DT_TITLE : depth == 1 ? YC_DT_BOLD : YC_DT_NORMAL; }
static void mm_measure(void *user, const char *t, int len, int depth, float *w, float *h) { mm_ctx *c = user; c->m(c->u, t, len, mm_role(depth), YC_DG_WRAP, w, h); }

bool yc_dg_mindmap(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s) {
    yc_mindmap *m = malloc(sizeof *m);
    if (!m) return false;
    if (!yc_mindmap_parse(code, n, m)) { free(m); return false; }
    mm_ctx c = { measure, user };
    yc_mindmap_layout(m, mm_measure, &c, 36, 10);
    for (int i = 1; i < m->count; i++) {   /* branches: a curve from the parent's side (a plain one's line) */
        const yc_mm_node *nd = &m->n[i], *pa = &m->n[nd->parent < 0 ? 0 : nd->parent];
        float px = nd->side > 0 ? pa->x + pa->w : pa->x, py = pa->shape == YC_MM_PLAIN && nd->parent > 0 ? pa->y + pa->h : pa->y + pa->h / 2;
        float cx = nd->side > 0 ? nd->x : nd->x + nd->w, cy = nd->shape == YC_MM_PLAIN ? nd->y + nd->h : nd->y + nd->h / 2, mx = (px + cx) / 2;
        float P[8] = { px, py, mx, py, mx, cy, cx, cy };
        yc_ds_line(s, P, 4, YC_DC_SOLID + (nd->branch < 0 ? 0 : nd->branch), false, nd->depth == 1, YC_DE_NONE, YC_DE_NONE, 2);
    }
    for (int i = 0; i < m->count; i++) {
        const yc_mm_node *nd = &m->n[i];
        static const int SH[] = { YC_DS_UNDERLINE, YC_DS_RECT, YC_DS_ROUND, YC_DS_CIRCLE, YC_DS_STADIUM, YC_DS_STADIUM, YC_DS_HEXAGON };
        int shape = nd->shape >= 0 && nd->shape <= YC_MM_HEXAGON ? SH[nd->shape] : YC_DS_RECT;
        if (i == 0 && shape == YC_DS_UNDERLINE) shape = YC_DS_ROUND;
        int pal = YC_DC_PAL + (nd->branch < 0 ? 0 : nd->branch);
        int k = yc_ds_box(s, shape, nd->x, nd->y, nd->w, nd->h, i == 0 ? YC_DC_ACCENT : shape == YC_DS_UNDERLINE ? YC_DC_NONE : pal,
                          i == 0 ? YC_DC_ACCENT : pal, nd->text, nd->len, mm_role(nd->depth), YC_DG_WRAP);
        if (k >= 0 && i == 0) s->item[k].tcolor = YC_DC_ON_ACCENT;
        if (k >= 0 && nd->shape == YC_MM_BANG) s->item[k].bold_border = 1;
    }
    if (m->cut) s->cut = true;
    free(m);
    yc_ds_finish(s, 4);
    return true;
}
