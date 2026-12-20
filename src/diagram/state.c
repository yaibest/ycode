/* Mermaid state diagrams (stateDiagram, stateDiagram-v2): states (s, s : text, state "text" as s),
 * transitions (a --> b : label), [*] as a start (its scope's) or an end, composite states
 * (state X { ... }, drawn round their states, nested), <<fork>> <<join>> (bars), <<choice>> (a small
 * diamond), notes (left of / right of, one line or up to "end note"), direction. A transition to or
 * from a composite state goes to its start (or first state). Laid out by layered.c. */
#include "diagram/kinds.h"
#include "diagram/layered.h"
#include <stdlib.h>
#include <string.h>

#define ST_SCOPES 64

enum { SK_STATE, SK_START, SK_END, SK_FORK, SK_CHOICE, SK_NOTE };
typedef struct { int id, idn, text, tn, desc, dn, kind, scope; } st_node;
typedef struct { int a, b, text, tn; bool dashed; } st_edge;
typedef struct { int name, nn, parent, node; float x0, y0, x1, y1; bool any; } st_scope;   /* node: the composite's own name in the graph, -1 */

typedef struct {
    yb_dtext t;
    st_node v[YB_LG_NODES];
    int nv;
    st_edge e[YB_LG_EDGES];
    int ne;
    st_scope sc[ST_SCOPES];
    int nsc, cur;
    int dir;
    bool cut;
    yb_lgraph g;
} st;

static const char *id_end(const char *p, const char *e) { while (p < e && (yb_dp_ident(*p) && *p != '-' && *p != '.')) p++; return p; }

static int node_new(st *d, const char *s, int n, int kind, int scope) {
    if (d->nv == YB_LG_NODES) { d->cut = true; return -1; }
    st_node *v = &d->v[d->nv];
    memset(v, 0, sizeof *v);
    v->id = yb_dt_raw(&d->t, s, n);
    v->idn = n; v->text = v->id; v->tn = n; v->desc = -1; v->kind = kind; v->scope = scope;
    if (v->id < 0) { d->cut = true; return -1; }
    return d->nv++;
}

/* a state by name, made in the current scope when new; "[*]": this scope's start (from) or end (to) */
static int state_of(st *d, const char *s, const char *e, bool to) {
    s = yb_dp_skip(s, e); e = yb_dp_rtrim(s, e);
    if (yb_dp_starts(s, e, "[*]")) {
        int kind = to ? SK_END : SK_START;
        for (int i = 0; i < d->nv; i++) if (d->v[i].kind == kind && d->v[i].scope == d->cur) return i;
        return node_new(d, to ? "[end]" : "[start]", to ? 5 : 7, kind, d->cur);
    }
    const char *ie = id_end(s, e);
    if (ie == s) return -1;
    if (yb_dp_starts(ie, e, ":::")) {}   /* a class: off */
    for (int i = 0; i < d->nv; i++)
        if (d->v[i].kind != SK_START && d->v[i].kind != SK_END && d->v[i].kind != SK_NOTE && d->v[i].idn == ie - s && !memcmp(d->t.buf + d->v[i].id, s, (size_t)(ie - s))) return i;
    return node_new(d, s, (int)(ie - s), SK_STATE, d->cur);
}

/* a composite state named [s, e): its scope, -1 none */
static int scope_named(const st *d, int node) {
    for (int k = 0; k < d->nsc; k++) if (d->sc[k].node == node) return k;
    return -1;
}

bool yb_dg_state(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *sc) {
    st *d = calloc(1, sizeof *d);
    if (!d) return false;
    d->cur = -1;
    yb_dlines L;
    yb_dline ln;
    yb_dl_init(&L, code, n);
    bool header = false;
    int note_for = -1, note_side = 1;   /* a note's lines, up to "end note" */
    const char *note_s = NULL, *note_e = NULL;
    while (yb_dl_next(&L, &ln)) {
        const char *s = ln.s, *e = ln.e;
        if (!header) { header = true; continue; }
        if (note_for >= 0 || note_s) {
            if (yb_dp_starts(s, e, "end note")) {
                if (note_s) {
                    int k = node_new(d, "note", 4, SK_NOTE, d->cur);
                    if (k >= 0) { d->v[k].text = yb_dt_add(&d->t, note_s, note_e, &d->v[k].tn); if (d->v[k].text < 0) { d->v[k].text = d->v[k].id; d->v[k].tn = 0; } }
                    if (k >= 0 && note_for >= 0 && d->ne < YB_LG_EDGES) { st_edge *x = &d->e[d->ne++]; memset(x, 0, sizeof *x); x->text = -1; x->a = note_side ? note_for : k; x->b = note_side ? k : note_for; x->dashed = true; }
                }
                note_for = -1; note_s = NULL;
                continue;
            }
            if (!note_s) note_s = s;
            note_e = e;
            continue;
        }
        if (yb_dp_word(s, e, "direction")) { const char *p = yb_dp_skip(s + 9, e); d->dir = yb_dp_starts(p, e, "LR") ? YB_LG_LR : yb_dp_starts(p, e, "RL") ? YB_LG_RL : yb_dp_starts(p, e, "BT") ? YB_LG_BT : YB_LG_TB; continue; }
        if (yb_dp_word(s, e, "classDef") || yb_dp_word(s, e, "class") || yb_dp_word(s, e, "style") || (e - s == 2 && !memcmp(s, "--", 2)) || yb_dp_word(s, e, "accTitle") || yb_dp_word(s, e, "accDescr")) continue;
        if (*s == '}') { if (d->cur >= 0) d->cur = d->sc[d->cur].parent; continue; }
        if (yb_dp_word(s, e, "note")) {
            const char *p = yb_dp_skip(s + 4, e);
            int side = yb_dp_word(p, e, "left") ? 0 : 1, skip = !side ? 4 : yb_dp_word(p, e, "right") ? 5 : 0;   /* only the word that is there */
            p = yb_dp_skip(p + skip, e);
            if (yb_dp_word(p, e, "of")) p = yb_dp_skip(p + 2, e);
            const char *c = memchr(p, ':', (size_t)(e - p));
            int target = state_of(d, p, c ? c : e, false);
            if (!c) { note_for = target; note_side = side; note_s = NULL; if (target < 0) note_for = 0; continue; }   /* up to "end note" */
            int k = node_new(d, "note", 4, SK_NOTE, d->cur);
            if (k < 0) continue;
            d->v[k].text = yb_dt_add(&d->t, c + 1, e, &d->v[k].tn);
            if (d->v[k].text < 0) { d->v[k].text = d->v[k].id; d->v[k].tn = 0; }
            if (target >= 0 && d->ne < YB_LG_EDGES) { st_edge *x = &d->e[d->ne++]; memset(x, 0, sizeof *x); x->text = -1; x->a = side ? target : k; x->b = side ? k : target; x->dashed = true; }
            continue;
        }
        if (yb_dp_word(s, e, "state")) {
            const char *p = yb_dp_skip(s + 5, e), *br = e[-1] == '{' ? e - 1 : NULL, *end = br ? yb_dp_rtrim(p, br) : e;
            int v = -1;
            if (p < end && *p == '"') {   /* state "text" as id */
                const char *q = memchr(p + 1, '"', (size_t)(end - p - 1)), *as = q ? yb_dp_find(q, end, " as ") : NULL;
                if (!q) continue;
                v = as ? state_of(d, as + 4, end, false) : state_of(d, p + 1, q, false);
                if (v >= 0) d->v[v].text = yb_dt_add(&d->t, p + 1, q, &d->v[v].tn);
                if (v >= 0 && d->v[v].text < 0) { d->v[v].text = d->v[v].id; d->v[v].tn = d->v[v].idn; }
            } else {
                const char *kind = yb_dp_find(p, end, "<<");
                v = state_of(d, p, kind ? kind : end, false);
                if (v >= 0 && kind) {
                    if (yb_dp_starts(kind, end, "<<fork>>") || yb_dp_starts(kind, end, "<<join>>")) d->v[v].kind = SK_FORK;
                    else if (yb_dp_starts(kind, end, "<<choice>>")) d->v[v].kind = SK_CHOICE;
                }
            }
            if (br && v >= 0 && d->nsc < ST_SCOPES) {   /* composite: what follows is inside, up to } */
                st_scope *k = &d->sc[d->nsc];
                k->name = d->v[v].text; k->nn = d->v[v].tn; k->parent = d->cur; k->node = v; k->any = false;
                d->cur = d->nsc++;
            }
            continue;
        }
        const char *arrow = yb_dp_find(s, e, "-->");
        if (arrow) {
            const char *c = memchr(arrow, ':', (size_t)(e - arrow));
            int a = state_of(d, s, arrow, false), b = state_of(d, arrow + 3, c ? c : e, true);
            if (a < 0 || b < 0 || d->ne == YB_LG_EDGES) continue;
            st_edge *x = &d->e[d->ne++];
            memset(x, 0, sizeof *x);
            x->a = a; x->b = b; x->text = c ? yb_dt_add(&d->t, c + 1, e, &x->tn) : -1;
            continue;
        }
        const char *c = memchr(s, ':', (size_t)(e - s));   /* s : description */
        int v = state_of(d, s, c ? c : e, false);
        if (v >= 0 && c) d->v[v].desc = yb_dt_add(&d->t, c + 1, e, &d->v[v].dn);
    }
    if (!d->nv) { free(d); return false; }
    /* composites are boxes, not nodes: their transitions go to their start (else their first state) */
    for (int k = 0; k < d->ne; k++)
        for (int end = 0; end < 2; end++) {
            int *x = end ? &d->e[k].b : &d->e[k].a;
            for (int guard = 0; guard < ST_SCOPES; guard++) {   /* into one: its start; out of one: its end, else its last state */
                int s = scope_named(d, *x);
                if (s < 0) break;
                int to = -1;
                for (int i = 0; i < d->nv && to < 0; i++) if (d->v[i].scope == s && d->v[i].kind == (end ? SK_START : SK_END)) to = i;
                if (end) { for (int i = 0; i < d->nv && to < 0; i++) if (d->v[i].scope == s && scope_named(d, i) < 0 && d->v[i].kind != SK_NOTE) to = i; }
                else for (int i = d->nv - 1; i >= 0 && to < 0; i--) if (d->v[i].scope == s && scope_named(d, i) < 0 && d->v[i].kind != SK_NOTE && d->v[i].kind != SK_START) to = i;
                if (to < 0) break;
                *x = to;
            }
        }
    yb_lgraph *g = &d->g;
    static int map[YB_LG_NODES];   /* graph node of each state, -1 a composite (a box) */
    int gn = 0;
    for (int i = 0; i < d->nv; i++) map[i] = scope_named(d, i) >= 0 ? -1 : gn++;
    static int back[YB_LG_NODES];
    g->n = gn; g->dir = d->dir; g->rank_sep = 46; g->node_sep = 40;
    bool hz = d->dir == YB_LG_LR || d->dir == YB_LG_RL;
    for (int i = 0; i < d->nv; i++) {
        if (map[i] < 0) continue;
        int j = map[i];
        back[j] = i;
        st_node *v = &d->v[i];
        float tw = 0, th = 0;
        switch (v->kind) {
        case SK_START: g->w[j] = g->h[j] = 14; g->bound[j] = 2; break;
        case SK_END: g->w[j] = g->h[j] = 18; g->bound[j] = 2; break;
        case SK_FORK: g->w[j] = hz ? 8 : 70; g->h[j] = hz ? 70 : 8; g->bound[j] = 0; break;
        case SK_CHOICE: g->w[j] = g->h[j] = 26; g->bound[j] = 1; break;
        case SK_NOTE: measure(user, d->t.buf + v->text, v->tn, YB_DT_SMALL, 200, &tw, &th); g->w[j] = tw + 22; g->h[j] = th + 14; g->bound[j] = 0; break;
        default: {
            measure(user, d->t.buf + v->text, v->tn, YB_DT_NORMAL, YB_DG_WRAP, &tw, &th);
            if (v->desc >= 0) { float dw, dh; measure(user, d->t.buf + v->desc, v->dn, YB_DT_SMALL, YB_DG_WRAP, &dw, &dh); if (dw > tw) tw = dw; th += dh + 8; }
            g->w[j] = tw + 28 < 60 ? 60 : tw + 28; g->h[j] = th + 16; g->bound[j] = 0;
        }
        }
        int s0 = v->scope;   /* kept together by its top composite */
        for (int guard = 0; s0 >= 0 && d->sc[s0].parent >= 0 && guard < ST_SCOPES; guard++) s0 = d->sc[s0].parent;
        g->cluster[j] = s0;
    }
    g->e = 0;
    static int emap[YB_LG_EDGES];
    for (int k = 0; k < d->ne; k++) {
        int a = map[d->e[k].a], b = map[d->e[k].b];
        if (a < 0 || b < 0) { emap[k] = -1; continue; }
        int x = g->e++;
        emap[k] = x;
        g->ea[x] = a; g->eb[x] = b; g->elw[x] = g->elh[x] = 0;
        if (d->e[k].text >= 0) { float tw, th; measure(user, d->t.buf + d->e[k].text, d->e[k].tn, YB_DT_SMALL, YB_DG_LABEL_WRAP, &tw, &th); g->elw[x] = tw + 10; g->elh[x] = th + 6; }
    }
    if (!g->n) { free(d); return false; }
    yb_lg_layout(g);
    /* composites: round their states and inner composites, deepest first */
    for (int k = d->nsc - 1; k >= 0; k--) {
        st_scope *s = &d->sc[k];
        for (int i = 0; i < d->nv; i++) {
            if (d->v[i].scope != k || map[i] < 0) continue;
            int j = map[i];
            float x0 = g->x[j], y0 = g->y[j], x1 = x0 + g->w[j], y1 = y0 + g->h[j];
            if (!s->any || x0 < s->x0) s->x0 = x0;
            if (!s->any || y0 < s->y0) s->y0 = y0;
            if (!s->any || x1 > s->x1) s->x1 = x1;
            if (!s->any || y1 > s->y1) s->y1 = y1;
            s->any = true;
        }
        if (!s->any) continue;
        s->x0 -= 16; s->x1 += 16; s->y0 -= 36; s->y1 += 14;
        if (s->parent >= 0) {
            st_scope *p = &d->sc[s->parent];
            if (!p->any || s->x0 < p->x0) p->x0 = s->x0;
            if (!p->any || s->y0 < p->y0) p->y0 = s->y0;
            if (!p->any || s->x1 > p->x1) p->x1 = s->x1;
            if (!p->any || s->y1 > p->y1) p->y1 = s->y1;
            p->any = true;
        }
    }
    yb_ds_init(sc);
    for (int k = 0; k < d->nsc; k++) {
        const st_scope *s = &d->sc[k];
        if (!s->any) continue;
        yb_ds_box(sc, YB_DS_ROUND, s->x0, s->y0, s->x1 - s->x0, s->y1 - s->y0, YB_DC_CLUSTER, YB_DC_ACCENT, NULL, 0, YB_DT_BOLD, 0);
        if (s->name >= 0) yb_ds_text(sc, s->x0 + 12, s->y0 + 8, s->x1 - s->x0 - 24, 18, d->t.buf + s->name, s->nn, YB_DT_BOLD, YB_DA_LEFT, YB_DC_TEXT);
    }
    for (int k = 0; k < d->ne; k++) {
        int x = emap[k];
        if (x < 0 || g->enp[x] < 2) continue;
        bool note = d->v[d->e[k].a].kind == SK_NOTE || d->v[d->e[k].b].kind == SK_NOTE;
        yb_ds_line(sc, g->pt + g->ep[x] * 2, g->enp[x], YB_DC_LINE, d->e[k].dashed, false, YB_DE_NONE, note ? YB_DE_NONE : YB_DE_ARROW, true);
        if (d->e[k].text >= 0) yb_ds_box(sc, YB_DS_RECT, g->lx[x] - g->elw[x] / 2, g->ly[x] - g->elh[x] / 2, g->elw[x], g->elh[x], YB_DC_BG, YB_DC_NONE, d->t.buf + d->e[k].text, d->e[k].tn, YB_DT_SMALL, YB_DG_LABEL_WRAP);
    }
    for (int j = 0; j < g->n; j++) {
        const st_node *v = &d->v[back[j]];
        float x = g->x[j], y = g->y[j], w = g->w[j], h = g->h[j];
        switch (v->kind) {
        case SK_START: yb_ds_box(sc, YB_DS_DOT, x, y, w, h, YB_DC_TEXT, YB_DC_NONE, NULL, 0, 0, 0); break;
        case SK_END: yb_ds_box(sc, YB_DS_BULLSEYE, x, y, w, h, YB_DC_TEXT, YB_DC_NONE, NULL, 0, 0, 0); break;
        case SK_FORK: yb_ds_box(sc, YB_DS_BAR, x, y, w, h, YB_DC_TEXT, YB_DC_NONE, NULL, 0, 0, 0); break;
        case SK_CHOICE: yb_ds_box(sc, YB_DS_DIAMOND, x, y, w, h, YB_DC_NODE, YB_DC_ACCENT, NULL, 0, 0, 0); break;
        case SK_NOTE: yb_ds_box(sc, YB_DS_NOTE, x, y, w, h, YB_DC_NOTE, YB_DC_NOTE, d->t.buf + v->text, v->tn, YB_DT_SMALL, 200); break;
        default:
            if (v->desc < 0) { yb_ds_box(sc, YB_DS_ROUND, x, y, w, h, YB_DC_NODE, YB_DC_ACCENT, d->t.buf + v->text, v->tn, YB_DT_NORMAL, YB_DG_WRAP); break; }
            yb_ds_box(sc, YB_DS_ROUND, x, y, w, h, YB_DC_NODE, YB_DC_ACCENT, NULL, 0, 0, 0);   /* its name, a rule, its description */
            float tw, th;
            measure(user, d->t.buf + v->text, v->tn, YB_DT_NORMAL, YB_DG_WRAP, &tw, &th);
            yb_ds_text(sc, x, y + 6, w, th, d->t.buf + v->text, v->tn, YB_DT_NORMAL, YB_DA_CENTER, YB_DC_TEXT);
            float P[4] = { x, y + th + 12, x + w, y + th + 12 };
            yb_ds_line(sc, P, 2, YB_DC_ACCENT, false, false, YB_DE_NONE, YB_DE_NONE, false);
            yb_ds_text(sc, x + 8, y + th + 16, w - 16, h - th - 20, d->t.buf + v->desc, v->dn, YB_DT_SMALL, YB_DA_CENTER, YB_DC_TEXT_MUTED);
        }
    }
    if (d->cut || d->t.cut) sc->cut = true;
    yb_ds_finish(sc, 4);
    free(d);
    return true;
}
