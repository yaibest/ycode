/* Mermaid flowcharts ("flowchart" or "graph", then TB, TD, BT, LR or RL): nodes by id with a shape and a
 * text, links between them (chains A --> B --> C, groups A & B --> C), labels (-->|text|, -- text -->),
 * subgraph ... end. classDef, class, style, linkStyle, click and A@{...} are skipped. Laid out by
 * layered.c, subgraphs drawn as boxes around their members (kept together in their ranks). */
#include "diagram/kinds.h"
#include "diagram/layered.h"
#include <stdlib.h>
#include <string.h>

#define FC_SUBS 64

typedef struct { int id, idn, text, tn, shape, sub; } fc_node;
typedef struct { int a, b, text, tn, end0, end1; bool dotted, thick, hidden; } fc_edge;
typedef struct { int title, tn, parent; float x0, y0, x1, y1; bool any; } fc_sub;

typedef struct {
    yc_dtext t;
    fc_node node[YC_LG_NODES];
    int nn;
    fc_edge edge[YC_LG_EDGES];
    int ne;
    fc_sub sub[FC_SUBS];
    int nsub, cur;   /* the subgraph being read, -1 none */
    int dir;
    bool cut;
    yc_lgraph g;
} fc;

static int find_node(fc *f, const char *s, int n) {
    for (int i = 0; i < f->nn; i++) if (f->node[i].idn == n && !memcmp(f->t.buf + f->node[i].id, s, (size_t)n)) return i;
    return -1;
}

static int node_of(fc *f, const char *s, int n) {
    int i = find_node(f, s, n);
    if (i >= 0) return i;
    if (f->nn == YC_LG_NODES) { f->cut = true; return -1; }
    int id = yc_dt_raw(&f->t, s, n);
    if (id < 0) { f->cut = true; return -1; }
    fc_node *nd = &f->node[f->nn];
    nd->id = id; nd->idn = n; nd->text = id; nd->tn = n; nd->shape = YC_DS_RECT; nd->sub = f->cur;
    return f->nn++;
}

/* an id: letters, digits, _, UTF-8; a '-' or '.' inside it when a letter or digit follows */
static const char *read_id(const char *p, const char *e) {
    const char *s = p;
    while (p < e) {
        char c = *p;
        bool word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || (unsigned char)c >= 0x80;
        bool joint = (c == '-' || c == '.') && p > s && p + 1 < e && ((p[1] >= 'a' && p[1] <= 'z') || (p[1] >= 'A' && p[1] <= 'Z') || (p[1] >= '0' && p[1] <= '9'));
        if (!word && !joint) break;
        p++;
    }
    return p;
}

static const struct { const char *open, *close; int shape; } SHAPES[] = {
    { "(((", ")))", YC_DS_DCIRCLE }, { "((", "))", YC_DS_CIRCLE }, { "([", "])", YC_DS_STADIUM }, { "[[", "]]", YC_DS_SUBROUTINE },
    { "[(", ")]", YC_DS_CYLINDER }, { "[/", "/]", YC_DS_PARALLEL }, { "[/", "\\]", YC_DS_TRAPEZOID }, { "[\\", "\\]", YC_DS_PARALLEL_ALT },
    { "[\\", "/]", YC_DS_TRAPEZOID_ALT }, { "{{", "}}", YC_DS_HEXAGON }, { "(", ")", YC_DS_ROUND }, { "[", "]", YC_DS_RECT },
    { "{", "}", YC_DS_DIAMOND }, { ">", "]", YC_DS_ASYM } };

/* a node, with its shape and text if written here: its index, -1 none; *p past it */
static int read_node(fc *f, const char **pp, const char *e) {
    const char *p = yc_dp_skip(*pp, e), *ie = read_id(p, e);
    if (ie == p) return -1;
    int v = node_of(f, p, (int)(ie - p));
    p = ie;
    if (p + 1 < e && p[0] == '@' && p[1] == '{') { const char *c = memchr(p, '}', (size_t)(e - p)); p = c ? c + 1 : e; }   /* A@{...}: skipped */
    for (size_t k = 0; k < sizeof SHAPES / sizeof SHAPES[0]; k++) {
        if (!yc_dp_starts(p, e, SHAPES[k].open)) continue;
        const char *ts = p + strlen(SHAPES[k].open), *te = NULL;
        const char *q = yc_dp_skip(ts, e);
        if (q < e && *q == '"') {   /* "quoted": its closer after the quote */
            const char *qe = memchr(q + 1, '"', (size_t)(e - q - 1));
            if (qe) { const char *c = yc_dp_skip(qe + 1, e); if (yc_dp_starts(c, e, SHAPES[k].close)) te = c; }
        }
        if (!te) te = yc_dp_find(ts, e, SHAPES[k].close);
        if (!te) continue;
        /* [/a/] and [/a\]: the closer that comes first */
        if (SHAPES[k].shape == YC_DS_PARALLEL || SHAPES[k].shape == YC_DS_PARALLEL_ALT) {
            const char *other = yc_dp_find(ts, e, SHAPES[k].shape == YC_DS_PARALLEL ? "\\]" : "/]");
            if (other && other < te) continue;
        }
        if (v >= 0) {
            int len, at = yc_dt_add(&f->t, ts, te, &len);
            if (at >= 0) { f->node[v].text = at; f->node[v].tn = len; }
            f->node[v].shape = SHAPES[k].shape;
        }
        p = te + strlen(SHAPES[k].close);
        break;
    }
    if (yc_dp_starts(p, e, ":::")) p = read_id(p + 3, e);   /* a class: skipped */
    *pp = p;
    return v;
}

/* nodes joined by '&' */
static int read_group(fc *f, const char **pp, const char *e, int *out, int cap) {
    int n = 0;
    for (;;) {
        int v = read_node(f, pp, e);
        if (v < 0) break;
        if (n < cap) out[n++] = v;
        const char *p = yc_dp_skip(*pp, e);
        if (p < e && *p == '&') { *pp = p + 1; continue; }
        break;
    }
    return n;
}

static bool link_char(char c) { return c == '-' || c == '=' || c == '.' || c == '~'; }

/* a link and its label: true and *pp past it */
static bool read_link(fc *f, const char **pp, const char *e, fc_edge *ed) {
    const char *p = yc_dp_skip(*pp, e), *s = p;
    memset(ed, 0, sizeof *ed);
    ed->text = -1;
    if (p < e && (*p == '<' || *p == 'o' || *p == 'x') && p + 1 < e && (p[1] == '-' || p[1] == '=')) {
        ed->end0 = *p == '<' ? YC_DE_ARROW : *p == 'o' ? YC_DE_CIRCLE : YC_DE_CROSS;
        p++;
    }
    const char *b = p;
    while (p < e && link_char(*p)) p++;
    if (p - b < 2) return false;
    bool open = p < e && (*p == '>' || ((*p == 'o' || *p == 'x') && (p + 1 == e || p[1] == ' ' || p[1] == '|')));
    for (const char *q = b; q < p; q++) { if (*q == '=') ed->thick = true; if (*q == '.') ed->dotted = true; if (*q == '~') ed->hidden = true; }
    if (open) { ed->end1 = *p == '>' ? YC_DE_ARROW : *p == 'o' ? YC_DE_CIRCLE : YC_DE_CROSS; p++; }
    else if (p - b == 2 && !ed->hidden && p < e && *p == ' ') {   /* "-- text -->": the label, then the rest of the link */
        static const char *const ENDS[] = { "-->", "---", "==>", "===", ".->", "-.-", "--o", "--x", "==o", "==x" };
        const char *best = NULL, *bend = NULL;
        for (size_t k = 0; k < sizeof ENDS / sizeof ENDS[0]; k++) {
            const char *h = yc_dp_find(p, e, ENDS[k]);
            if (h && (!best || h < best)) { best = h; bend = h + strlen(ENDS[k]); }
        }
        if (best) {
            int len, at = yc_dt_add(&f->t, p, best, &len);
            ed->text = at; ed->tn = len;
            const char *q = best;
            while (q > p && link_char(q[-1])) q--;   /* the rest's dashes */
            p = bend;
            while (p < e && link_char(*p)) p++;
            char last = bend[-1];
            if (last == '>' || last == 'o' || last == 'x') ed->end1 = last == '>' ? YC_DE_ARROW : last == 'o' ? YC_DE_CIRCLE : YC_DE_CROSS;
            if (*best == '.' || best[1] == '.') ed->dotted = true;
            if (*best == '=') ed->thick = true;
        }
    }
    p = yc_dp_skip(p, e);
    if (p < e && *p == '|') {   /* -->|label| */
        const char *c = memchr(p + 1, '|', (size_t)(e - p - 1));
        if (c) { int len, at = yc_dt_add(&f->t, p + 1, c, &len); ed->text = at; ed->tn = len; p = c + 1; }
    }
    (void)s;
    *pp = p;
    return true;
}

static void statement(fc *f, const char *s, const char *e) {
    s = yc_dp_skip(s, e);
    e = yc_dp_rtrim(s, e);
    if (s >= e) return;
    if (yc_dp_word(s, e, "subgraph")) {
        if (f->nsub == FC_SUBS) { f->cut = true; return; }
        const char *p = yc_dp_skip(s + 8, e), *ie = read_id(p, e);
        fc_sub *sg = &f->sub[f->nsub];
        memset(sg, 0, sizeof *sg);
        sg->title = -1;
        sg->parent = f->cur;
        const char *ts = p, *te = e;
        const char *br = ie < e ? yc_dp_skip(ie, e) : e;
        if (br < e && *br == '[') { const char *c = memchr(br, ']', (size_t)(e - br)); ts = br + 1; te = c ? c : e; }
        int len, at = yc_dt_add(&f->t, ts, te, &len);
        sg->title = at; sg->tn = len;
        f->cur = f->nsub++;
        return;
    }
    if (yc_dp_word(s, e, "end")) { if (f->cur >= 0) f->cur = f->sub[f->cur].parent; return; }
    if (yc_dp_word(s, e, "direction") || yc_dp_word(s, e, "classDef") || yc_dp_word(s, e, "class") || yc_dp_word(s, e, "style") ||
        yc_dp_word(s, e, "linkStyle") || yc_dp_word(s, e, "click") || yc_dp_word(s, e, "accTitle") || yc_dp_word(s, e, "accDescr")) return;
    const char *p = s;
    int A[32], B[32], na = read_group(f, &p, e, A, 32);
    if (!na) return;
    for (;;) {
        fc_edge ed;
        const char *q = p;
        if (!read_link(f, &q, e, &ed)) break;
        int nb = read_group(f, &q, e, B, 32);
        if (!nb) break;
        for (int i = 0; i < na; i++)
            for (int j = 0; j < nb; j++) {
                if (f->ne == YC_LG_EDGES) { f->cut = true; continue; }
                fc_edge *x = &f->edge[f->ne++];
                *x = ed;
                x->a = A[i]; x->b = B[j];
            }
        memcpy(A, B, sizeof(int) * (size_t)nb);
        na = nb;
        p = q;
    }
}

/* a subgraph's top-level one: what its members are kept together by */
static int top_sub(const fc *f, int s) { int g = 0; while (s >= 0 && f->sub[s].parent >= 0 && g++ < FC_SUBS) s = f->sub[s].parent; return s; }

bool yc_dg_flowchart(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *sc) {
    fc *f = calloc(1, sizeof *f);
    if (!f) return false;
    f->cur = -1;
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    bool header = false;
    while (yc_dl_next(&L, &ln)) {
        if (!header) {   /* "flowchart LR" / "graph TD;" */
            header = true;
            const char *p = yc_dp_skip(ln.s + (yc_dp_starts(ln.s, ln.e, "graph") ? 5 : 9), ln.e);
            f->dir = yc_dp_starts(p, ln.e, "LR") ? YC_LG_LR : yc_dp_starts(p, ln.e, "RL") ? YC_LG_RL : yc_dp_starts(p, ln.e, "BT") ? YC_LG_BT : YC_LG_TB;
            continue;
        }
        const char *s = ln.s;   /* statements: ';' apart, outside quotes and brackets */
        int depth = 0;
        bool quote = false;
        for (const char *p = ln.s; p <= ln.e; p++) {
            if (p < ln.e) {
                if (*p == '"') quote = !quote;
                else if (!quote && (*p == '[' || *p == '(' || *p == '{')) depth++;
                else if (!quote && (*p == ']' || *p == ')' || *p == '}') && depth > 0) depth--;
            }
            if (p == ln.e || (*p == ';' && !quote && !depth)) { statement(f, s, p); s = p + 1; }
        }
    }
    if (!f->nn) { free(f); return false; }
    /* sizes, then the layout */
    yc_lgraph *g = &f->g;
    g->n = f->nn; g->e = f->ne; g->dir = f->dir; g->rank_sep = 50; g->node_sep = 40;
    for (int i = 0; i < f->nn; i++) {
        float tw = 0, th = 0;
        measure(user, f->t.buf + f->node[i].text, f->node[i].tn, YC_DT_NORMAL, YC_DG_WRAP, &tw, &th);
        yc_dg_shape_size(f->node[i].shape, tw, th, &g->w[i], &g->h[i], &g->bound[i]);
        g->cluster[i] = f->node[i].sub >= 0 ? top_sub(f, f->node[i].sub) : -1;
    }
    for (int k = 0; k < f->ne; k++) {
        g->ea[k] = f->edge[k].a; g->eb[k] = f->edge[k].b;
        g->elw[k] = g->elh[k] = 0;
        if (f->edge[k].text >= 0) {
            float tw, th;
            measure(user, f->t.buf + f->edge[k].text, f->edge[k].tn, YC_DT_SMALL, YC_DG_LABEL_WRAP, &tw, &th);
            g->elw[k] = tw + 10; g->elh[k] = th + 6;
        }
    }
    yc_lg_layout(g);
    /* subgraphs: boxes round their members and their own subgraphs', deepest first */
    for (int s = f->nsub - 1; s >= 0; s--) {
        fc_sub *sg = &f->sub[s];
        for (int i = 0; i < f->nn; i++) {
            if (f->node[i].sub != s) continue;
            float x0 = g->x[i], y0 = g->y[i], x1 = x0 + g->w[i], y1 = y0 + g->h[i];
            if (!sg->any || x0 < sg->x0) sg->x0 = x0;
            if (!sg->any || y0 < sg->y0) sg->y0 = y0;
            if (!sg->any || x1 > sg->x1) sg->x1 = x1;
            if (!sg->any || y1 > sg->y1) sg->y1 = y1;
            sg->any = true;
        }
        if (!sg->any) continue;
        float tw = 0, th = 0;
        if (sg->title >= 0) measure(user, f->t.buf + sg->title, sg->tn, YC_DT_BOLD, 0, &tw, &th);
        sg->x0 -= 16; sg->x1 += 16; sg->y1 += 14; sg->y0 -= 14 + th + 6;
        if (sg->x1 - sg->x0 < tw + 32) sg->x1 = sg->x0 + tw + 32;
        int pa = sg->parent;
        if (pa >= 0 && pa < s) {
            fc_sub *ps = &f->sub[pa];
            if (!ps->any || sg->x0 < ps->x0) ps->x0 = sg->x0;
            if (!ps->any || sg->y0 < ps->y0) ps->y0 = sg->y0;
            if (!ps->any || sg->x1 > ps->x1) ps->x1 = sg->x1;
            if (!ps->any || sg->y1 > ps->y1) ps->y1 = sg->y1;
            ps->any = true;
        }
    }
    yc_ds_init(sc);
    for (int s = 0; s < f->nsub; s++) {
        fc_sub *sg = &f->sub[s];
        if (!sg->any) continue;
        yc_ds_box(sc, YC_DS_RECT, sg->x0, sg->y0, sg->x1 - sg->x0, sg->y1 - sg->y0, YC_DC_CLUSTER, YC_DC_GRID, NULL, 0, YC_DT_BOLD, 0);
        if (sg->title >= 0) yc_ds_text(sc, sg->x0 + 12, sg->y0 + 8, sg->x1 - sg->x0 - 24, 18, f->t.buf + sg->title, sg->tn, YC_DT_BOLD, YC_DA_LEFT, YC_DC_TEXT);
    }
    for (int k = 0; k < f->ne; k++) {
        const fc_edge *ed = &f->edge[k];
        if (ed->hidden || g->enp[k] < 2) continue;
        yc_ds_line(sc, g->pt + g->ep[k] * 2, g->enp[k], YC_DC_LINE, ed->dotted, ed->thick, ed->end0, ed->end1, true);
    }
    for (int k = 0; k < f->ne; k++) {   /* labels over the lines */
        const fc_edge *ed = &f->edge[k];
        if (ed->hidden || ed->text < 0) continue;
        yc_ds_box(sc, YC_DS_RECT, g->lx[k] - g->elw[k] / 2, g->ly[k] - g->elh[k] / 2, g->elw[k], g->elh[k], YC_DC_BG, YC_DC_NONE,
                  f->t.buf + ed->text, ed->tn, YC_DT_SMALL, YC_DG_LABEL_WRAP);
    }
    for (int i = 0; i < f->nn; i++)
        yc_ds_box(sc, f->node[i].shape, g->x[i], g->y[i], g->w[i], g->h[i], YC_DC_NODE, YC_DC_ACCENT, f->t.buf + f->node[i].text, f->node[i].tn,
                  YC_DT_NORMAL, YC_DG_WRAP);
    if (f->cut || f->t.cut) sc->cut = true;
    yc_ds_finish(sc, 4);
    free(f);
    return true;
}
