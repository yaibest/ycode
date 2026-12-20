#include "diagram/mermaid.h"
#include "diagram/kinds.h"
#include "diagram/mindmap.h"
#include <stdlib.h>
#include <string.h>

static const struct { const char *word; int kind; } KINDS[] = {
    { "flowchart", YB_MERMAID_FLOWCHART }, { "graph", YB_MERMAID_FLOWCHART }, { "sequenceDiagram", YB_MERMAID_SEQUENCE },
    { "classDiagram-v2", YB_MERMAID_CLASS }, { "classDiagram", YB_MERMAID_CLASS }, { "stateDiagram-v2", YB_MERMAID_STATE },
    { "stateDiagram", YB_MERMAID_STATE }, { "erDiagram", YB_MERMAID_ER }, { "gantt", YB_MERMAID_GANTT }, { "pie", YB_MERMAID_PIE },
    { "journey", YB_MERMAID_JOURNEY }, { "timeline", YB_MERMAID_TIMELINE }, { "gitGraph", YB_MERMAID_GIT }, { "mindmap", YB_MERMAID_MINDMAP } };

int yb_mermaid_kind(const char *code, size_t n) {
    yb_dlines L;
    yb_dline ln;
    yb_dl_init(&L, code, n);
    if (!yb_dl_next(&L, &ln)) return YB_MERMAID_NONE;
    for (size_t k = 0; k < sizeof KINDS / sizeof KINDS[0]; k++)
        if (yb_dp_word(ln.s, ln.e, KINDS[k].word) || (KINDS[k].kind == YB_MERMAID_GIT && yb_dp_starts(ln.s, ln.e, "gitGraph"))) return KINDS[k].kind;
    return YB_MERMAID_NONE;
}

bool yb_mermaid_build(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *out) {
    static const yb_dkind_fn FN[] = { NULL, yb_dg_flowchart, yb_dg_sequence, yb_dg_class, yb_dg_state, yb_dg_er, yb_dg_gantt, yb_dg_pie,
                                      yb_dg_journey, yb_dg_timeline, yb_dg_git, yb_dg_mindmap };
    yb_ds_init(out);
    int k = yb_mermaid_kind(code, n);
    if (!k || !FN[k] || !measure) return false;
    if (!FN[k](code, n, measure, user, out)) { yb_ds_init(out); return false; }
    return out->n > 0 && out->width > 0;
}

void yb_dg_shape_size(int shape, float tw, float th, float *w, float *h, int *bound) {
    *bound = 0;
    switch (shape) {
    case YB_DS_CIRCLE: case YB_DS_DCIRCLE: { float d = (tw > th ? tw : th) + (shape == YB_DS_DCIRCLE ? 32 : 24); *w = *h = d; *bound = 2; break; }
    case YB_DS_DIAMOND: { float d = tw + th + 26; *w = *h = d; *bound = 1; break; }
    case YB_DS_STADIUM: *w = tw + 32 + th / 2; *h = th + 18; break;
    case YB_DS_HEXAGON: *w = tw + 32 + th; *h = th + 18; break;
    case YB_DS_PARALLEL: case YB_DS_PARALLEL_ALT: case YB_DS_TRAPEZOID: case YB_DS_TRAPEZOID_ALT: *w = tw + 32 + th; *h = th + 18; break;
    case YB_DS_SUBROUTINE: case YB_DS_ASYM: *w = tw + 48; *h = th + 18; break;
    case YB_DS_CYLINDER: *w = tw + 32; *h = th + 34; break;
    case YB_DS_DOT: *w = *h = 14; *bound = 2; break;
    case YB_DS_BULLSEYE: *w = *h = 18; *bound = 2; break;
    case YB_DS_NOTE: *w = tw + 24; *h = th + 16; break;
    case YB_DS_UNDERLINE: *w = tw + 12; *h = th + 8; break;
    case YB_DS_PLAIN: *w = tw + 8; *h = th + 4; break;
    default: *w = tw + 32; *h = th + 18; break;
    }
}

/* ---- mind maps (mindmap.c lays them out): its nodes and branches as a scene ---- */

typedef struct { yb_dmeasure m; void *u; } mm_ctx;
static int mm_role(int depth) { return depth == 0 ? YB_DT_TITLE : depth == 1 ? YB_DT_BOLD : YB_DT_NORMAL; }
static void mm_measure(void *user, const char *t, int len, int depth, float *w, float *h) { mm_ctx *c = user; c->m(c->u, t, len, mm_role(depth), YB_DG_WRAP, w, h); }

bool yb_dg_mindmap(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s) {
    yb_mindmap *m = malloc(sizeof *m);
    if (!m) return false;
    if (!yb_mindmap_parse(code, n, m)) { free(m); return false; }
    mm_ctx c = { measure, user };
    yb_mindmap_layout(m, mm_measure, &c, 36, 10);
    for (int i = 1; i < m->count; i++) {   /* branches: a curve from the parent's side (a plain one's line) */
        const yb_mm_node *nd = &m->n[i], *pa = &m->n[nd->parent < 0 ? 0 : nd->parent];
        float px = nd->side > 0 ? pa->x + pa->w : pa->x, py = pa->shape == YB_MM_PLAIN && nd->parent > 0 ? pa->y + pa->h : pa->y + pa->h / 2;
        float cx = nd->side > 0 ? nd->x : nd->x + nd->w, cy = nd->shape == YB_MM_PLAIN ? nd->y + nd->h : nd->y + nd->h / 2, mx = (px + cx) / 2;
        float P[8] = { px, py, mx, py, mx, cy, cx, cy };
        yb_ds_line(s, P, 4, YB_DC_SOLID + (nd->branch < 0 ? 0 : nd->branch), false, nd->depth == 1, YB_DE_NONE, YB_DE_NONE, 2);
    }
    for (int i = 0; i < m->count; i++) {
        const yb_mm_node *nd = &m->n[i];
        static const int SH[] = { YB_DS_UNDERLINE, YB_DS_RECT, YB_DS_ROUND, YB_DS_CIRCLE, YB_DS_STADIUM, YB_DS_STADIUM, YB_DS_HEXAGON };
        int shape = nd->shape >= 0 && nd->shape <= YB_MM_HEXAGON ? SH[nd->shape] : YB_DS_RECT;
        if (i == 0 && shape == YB_DS_UNDERLINE) shape = YB_DS_ROUND;
        int pal = YB_DC_PAL + (nd->branch < 0 ? 0 : nd->branch);
        int k = yb_ds_box(s, shape, nd->x, nd->y, nd->w, nd->h, i == 0 ? YB_DC_ACCENT : shape == YB_DS_UNDERLINE ? YB_DC_NONE : pal,
                          i == 0 ? YB_DC_ACCENT : pal, nd->text, nd->len, mm_role(nd->depth), YB_DG_WRAP);
        if (k >= 0 && i == 0) s->item[k].tcolor = YB_DC_ON_ACCENT;
        if (k >= 0 && nd->shape == YB_MM_BANG) s->item[k].bold_border = 1;
    }
    if (m->cut) s->cut = true;
    free(m);
    yb_ds_finish(s, 4);
    return true;
}
