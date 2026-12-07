/* Mermaid class diagrams: classes (class X, class X~T~, class X["label"], a { body }, X : member),
 * annotations (<<interface>>), relations between two classes (<|-- *-- o-- --> -- ..> ..|> .. and the
 * mirrored ones), cardinalities ("1" --> "*"), a label after ':', namespaces (drawn round their
 * classes), note for X. A class is a box: its name, its attributes, its methods (a '(' in them).
 * Laid out by layered.c in the order relations are written (a parent above its children). */
#include "diagram/kinds.h"
#include "base/util.h"   /* yc_snprintf */
#include "diagram/layered.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CL_MEMBERS 32
#define CL_SPACES 32

typedef struct { int id, idn, label, ln, note, notel, anno, annol; int mem[CL_MEMBERS], memn[CL_MEMBERS], nmem; int space; bool is_note; } cl_class;
typedef struct { int a, b, text, tn, ca, can, cb, cbn, end0, end1; bool dashed; } cl_rel;

typedef struct {
    yc_dtext t;
    cl_class c[YC_LG_NODES];
    int nc;
    cl_rel r[YC_LG_EDGES];
    int nr;
    int space[CL_SPACES], spacen[CL_SPACES], nspace, cur_space;
    int dir;
    bool cut;
    yc_lgraph g;
} cl;

static const char *name_end(const char *p, const char *e) { while (p < e && (yc_dp_ident(*p) && *p != '-' && *p != '.')) p++; return p; }

static int class_of(cl *d, const char *s, const char *e) {
    s = yc_dp_skip(s, e); e = yc_dp_rtrim(s, e);
    const char *ne = name_end(s, e);
    if (ne == s) return -1;
    for (int i = 0; i < d->nc; i++) if (!d->c[i].is_note && d->c[i].idn == ne - s && !memcmp(d->t.buf + d->c[i].id, s, (size_t)(ne - s))) return i;
    if (d->nc == YC_LG_NODES) { d->cut = true; return -1; }
    cl_class *c = &d->c[d->nc];
    memset(c, 0, sizeof *c);
    c->id = yc_dt_raw(&d->t, s, (int)(ne - s));
    if (c->id < 0) { d->cut = true; return -1; }
    c->idn = (int)(ne - s);
    c->label = c->id; c->ln = c->idn; c->anno = -1; c->note = -1; c->space = d->cur_space;
    if (ne < e && *ne == '~') {   /* Name~T~: shown Name<T> */
        const char *g2 = memchr(ne + 1, '~', (size_t)(e - ne - 1));
        if (g2) {
            char buf[256];
            int k = yc_snprintf(buf, sizeof buf, "%.*s<%.*s>", c->idn, s, (int)(g2 - ne - 1), ne + 1);
            int at = yc_dt_raw(&d->t, buf, k < (int)sizeof buf ? k : (int)sizeof buf - 1);
            if (at >= 0) { c->label = at; c->ln = k; }
        }
    }
    return d->nc++;
}

static void member(cl *d, int ci, const char *s, const char *e) {
    if (ci < 0) return;
    s = yc_dp_skip(s, e); e = yc_dp_rtrim(s, e);
    if (s >= e) return;
    cl_class *c = &d->c[ci];
    if (e - s > 4 && yc_dp_starts(s, e, "<<") && e[-1] == '>' && e[-2] == '>') { c->anno = yc_dt_add(&d->t, s, e, &c->annol); return; }
    if (c->nmem == CL_MEMBERS) { d->cut = true; return; }
    char buf[300];   /* ~T~ in a member: <T> */
    int k = 0;
    bool open = true;
    for (const char *p = s; p < e && k < (int)sizeof buf - 1; p++) {
        if (*p == '~') { buf[k++] = open ? '<' : '>'; open = !open; } else buf[k++] = *p;
    }
    int at = yc_dt_raw(&d->t, buf, k);
    if (at < 0) return;
    c->mem[c->nmem] = at; c->memn[c->nmem] = k; c->nmem++;
}

/* a relation's operator: [<|, *, o, <] (-- or ..) [|>, *, o, >], blanks or quotes around it */
static bool relation(cl *d, const char *s, const char *e) {
    const char *c = memchr(s, ':', (size_t)(e - s)), *le = c ? c : e;
    for (const char *p = s; p + 1 < le; p++) {
        if (!((p[0] == '-' && p[1] == '-') || (p[0] == '.' && p[1] == '.'))) continue;
        const char *a = p, *b = p + 2;
        while (a > s && (a[-1] == '<' || a[-1] == '|' || a[-1] == '*' || a[-1] == 'o')) a--;
        while (b < le && (*b == '|' || *b == '>' || *b == '*' || *b == 'o')) b++;
        if (a > s && a[-1] != ' ' && a[-1] != '"') { /* "o" of a name: not a marker */
            while (a < p && *a == 'o') a++;
            if (a > s && a[-1] != ' ' && a[-1] != '"' && a[-1] != '|' && a[-1] != '<' && a[-1] != '*') continue;
        }
        cl_rel r;
        memset(&r, 0, sizeof r);
        r.text = r.ca = r.cb = -1;
        r.dashed = p[0] == '.';
        if (yc_dp_starts(a, p, "<|")) r.end0 = YC_DE_TRIANGLE; else if (a < p && *a == '*') r.end0 = YC_DE_DIAMOND; else if (a < p && *a == 'o') r.end0 = YC_DE_DIAMOND_O; else if (a < p && *a == '<') r.end0 = YC_DE_ARROW;
        const char *bs = p + 2;
        if (yc_dp_starts(bs, b, "|>")) r.end1 = YC_DE_TRIANGLE; else if (bs < b && *bs == '*') r.end1 = YC_DE_DIAMOND; else if (bs < b && *bs == 'o') r.end1 = YC_DE_DIAMOND_O; else if (bs < b && *bs == '>') r.end1 = YC_DE_ARROW;
        /* "card" next to the operator, then the classes */
        const char *ls = s, *lend = yc_dp_rtrim(s, a), *rs = yc_dp_skip(b, le), *rend = le;
        if (lend > ls && lend[-1] == '"') { const char *q = lend - 2; while (q > ls && *q != '"') q--; if (*q == '"') { r.ca = yc_dt_add(&d->t, q + 1, lend - 1, &r.can); lend = q; } }
        if (rs < rend && *rs == '"') { const char *q = memchr(rs + 1, '"', (size_t)(rend - rs - 1)); if (q) { r.cb = yc_dt_add(&d->t, rs + 1, q, &r.cbn); rs = q + 1; } }
        r.a = class_of(d, ls, lend);
        r.b = class_of(d, rs, rend);
        if (r.a < 0 || r.b < 0) return true;
        if (c) r.text = yc_dt_add(&d->t, c + 1, e, &r.tn);
        if (d->nr == YC_LG_EDGES) { d->cut = true; return true; }
        d->r[d->nr++] = r;
        return true;
    }
    return false;
}

bool yc_dg_class(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *sc) {
    cl *d = calloc(1, sizeof *d);
    if (!d) return false;
    d->cur_space = -1;
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    bool header = false;
    int body = -1;   /* the class whose { body } is being read */
    while (yc_dl_next(&L, &ln)) {
        const char *s = ln.s, *e = ln.e;
        if (!header) { header = true; continue; }
        if (body >= 0) {
            if (*s == '}') { body = -1; continue; }
            const char *close = e[-1] == '}' ? e - 1 : NULL;
            member(d, body, s, close ? close : e);
            if (close) body = -1;
            continue;
        }
        if (yc_dp_word(s, e, "direction")) { const char *p = yc_dp_skip(s + 9, e); d->dir = yc_dp_starts(p, e, "LR") ? YC_LG_LR : yc_dp_starts(p, e, "RL") ? YC_LG_RL : yc_dp_starts(p, e, "BT") ? YC_LG_BT : YC_LG_TB; continue; }
        if (yc_dp_word(s, e, "namespace")) {
            if (d->nspace < CL_SPACES) { const char *p = yc_dp_skip(s + 9, e), *ne = name_end(p, e); d->space[d->nspace] = yc_dt_raw(&d->t, p, (int)(ne - p)); d->spacen[d->nspace] = (int)(ne - p); d->cur_space = d->nspace++; }
            continue;
        }
        if (*s == '}') { d->cur_space = -1; continue; }
        if (yc_dp_word(s, e, "classDef") || yc_dp_word(s, e, "cssClass") || yc_dp_word(s, e, "style") || yc_dp_word(s, e, "click") ||
            yc_dp_word(s, e, "link") || yc_dp_word(s, e, "callback") || yc_dp_word(s, e, "accTitle") || yc_dp_word(s, e, "accDescr")) continue;
        if (yc_dp_word(s, e, "note")) {   /* note for X "text": a note box tied to X; a lone note too */
            const char *p = yc_dp_skip(s + 4, e), *q1 = memchr(p, '"', (size_t)(e - p)), *q2 = q1 ? memchr(q1 + 1, '"', (size_t)(e - q1 - 1)) : NULL;
            if (!q1 || !q2 || d->nc == YC_LG_NODES) continue;
            int target = yc_dp_word(p, e, "for") ? class_of(d, p + 3, q1) : -1;
            cl_class *c = &d->c[d->nc];
            memset(c, 0, sizeof *c);
            c->is_note = true; c->anno = -1; c->space = d->cur_space;
            c->label = yc_dt_add(&d->t, q1 + 1, q2, &c->ln);
            if (c->label < 0) continue;
            int ni = d->nc++;
            if (target >= 0 && d->nr < YC_LG_EDGES) { cl_rel r; memset(&r, 0, sizeof r); r.text = r.ca = r.cb = -1; r.a = ni; r.b = target; r.dashed = true; d->r[d->nr++] = r; }
            continue;
        }
        if (yc_dp_starts(s, e, "<<")) {   /* <<interface>> Name */
            const char *gt = yc_dp_find(s, e, ">>");
            if (gt) { int ci = class_of(d, gt + 2, e); if (ci >= 0) d->c[ci].anno = yc_dt_add(&d->t, s, gt + 2, &d->c[ci].annol); }
            continue;
        }
        if (yc_dp_word(s, e, "class")) {
            const char *p = yc_dp_skip(s + 5, e), *br = memchr(p, '{', (size_t)(e - p));
            const char *lab = memchr(p, '[', (size_t)(e - p));
            int ci = class_of(d, p, lab && (!br || lab < br) ? lab : br ? br : e);
            if (ci < 0) continue;
            if (lab && (!br || lab < br)) { const char *le = memchr(lab, ']', (size_t)(e - lab)); if (le) { int at = yc_dt_add(&d->t, lab + 1, le, &d->c[ci].ln); if (at >= 0) d->c[ci].label = at; } }
            if (br) {   /* { members } on this line or the next ones */
                const char *close = memchr(br, '}', (size_t)(e - br));
                if (close) member(d, ci, br + 1, close); else { if (yc_dp_skip(br + 1, e) < e) member(d, ci, br + 1, e); body = ci; }
            }
            continue;
        }
        if (relation(d, s, e)) continue;
        const char *c = memchr(s, ':', (size_t)(e - s));   /* Name : member */
        if (c) member(d, class_of(d, s, c), c + 1, e);
        else class_of(d, s, e);
    }
    if (!d->nc) { free(d); return false; }
    /* boxes: the name, then attributes, then methods */
    yc_lgraph *g = &d->g;
    g->n = d->nc; g->e = d->nr; g->dir = d->dir; g->rank_sep = 56; g->node_sep = 44;
    static float head_h[YC_LG_NODES], attr_h[YC_LG_NODES], meth_h[YC_LG_NODES], anno_h[YC_LG_NODES];
    for (int i = 0; i < d->nc; i++) {
        cl_class *c = &d->c[i];
        float w = 0, h = 0, tw, th;
        measure(user, d->t.buf + c->label, c->ln, c->is_note ? YC_DT_SMALL : YC_DT_BOLD, c->is_note ? 200 : 0, &tw, &th);
        w = tw; head_h[i] = th + 12; anno_h[i] = 0;
        if (c->anno >= 0) { measure(user, d->t.buf + c->anno, c->annol, YC_DT_SMALL, 0, &tw, &th); if (tw > w) w = tw; anno_h[i] = th; head_h[i] += th; }
        attr_h[i] = meth_h[i] = 0;
        for (int m = 0; m < c->nmem; m++) {
            measure(user, d->t.buf + c->mem[m], c->memn[m], YC_DT_NORMAL, 0, &tw, &th);
            if (tw > w) w = tw;
            if (memchr(d->t.buf + c->mem[m], '(', (size_t)c->memn[m])) meth_h[i] += th; else attr_h[i] += th;
        }
        if (!c->is_note) { attr_h[i] += 12; meth_h[i] += 12; }
        h = head_h[i] + attr_h[i] + meth_h[i];
        g->w[i] = (w + 28 < 100 ? 100 : w + 28);
        g->h[i] = c->is_note ? head_h[i] + 4 : h;
        g->cluster[i] = c->space;
        g->bound[i] = 0;
    }
    for (int k = 0; k < d->nr; k++) {
        g->ea[k] = d->r[k].a; g->eb[k] = d->r[k].b; g->elw[k] = g->elh[k] = 0;
        if (d->r[k].text >= 0) { float tw, th; measure(user, d->t.buf + d->r[k].text, d->r[k].tn, YC_DT_SMALL, YC_DG_LABEL_WRAP, &tw, &th); g->elw[k] = tw + 10; g->elh[k] = th + 6; }
    }
    yc_lg_layout(g);
    yc_ds_init(sc);
    for (int sp = 0; sp < d->nspace; sp++) {   /* namespaces round their classes */
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (int i = 0; i < d->nc; i++) if (d->c[i].space == sp) { if (g->x[i] < x0) x0 = g->x[i]; if (g->y[i] < y0) y0 = g->y[i]; if (g->x[i] + g->w[i] > x1) x1 = g->x[i] + g->w[i]; if (g->y[i] + g->h[i] > y1) y1 = g->y[i] + g->h[i]; }
        if (x0 > x1) continue;
        yc_ds_box(sc, YC_DS_RECT, x0 - 16, y0 - 38, x1 - x0 + 32, y1 - y0 + 54, YC_DC_CLUSTER, YC_DC_GRID, NULL, 0, YC_DT_BOLD, 0);
        if (d->space[sp] >= 0) yc_ds_text(sc, x0 - 4, y0 - 30, x1 - x0 + 8, 18, d->t.buf + d->space[sp], d->spacen[sp], YC_DT_BOLD, YC_DA_LEFT, YC_DC_TEXT);
    }
    for (int k = 0; k < d->nr; k++) {
        const cl_rel *r = &d->r[k];
        if (g->enp[k] < 2) continue;
        const float *P = g->pt + g->ep[k] * 2;
        int np = g->enp[k];
        yc_ds_line(sc, P, np, YC_DC_LINE, r->dashed, false, r->end0, r->end1, true);
        if (r->ca >= 0) yc_ds_text(sc, P[0] + 6, P[1] + 2, 40, 16, d->t.buf + r->ca, r->can, YC_DT_SMALL, YC_DA_LEFT, YC_DC_TEXT_MUTED);
        if (r->cb >= 0) yc_ds_text(sc, P[(np - 1) * 2] + 6, P[(np - 1) * 2 + 1] - 18, 40, 16, d->t.buf + r->cb, r->cbn, YC_DT_SMALL, YC_DA_LEFT, YC_DC_TEXT_MUTED);
        if (r->text >= 0) yc_ds_box(sc, YC_DS_RECT, g->lx[k] - g->elw[k] / 2, g->ly[k] - g->elh[k] / 2, g->elw[k], g->elh[k], YC_DC_BG, YC_DC_NONE, d->t.buf + r->text, r->tn, YC_DT_SMALL, YC_DG_LABEL_WRAP);
    }
    for (int i = 0; i < d->nc; i++) {
        const cl_class *c = &d->c[i];
        float x = g->x[i], y = g->y[i], w = g->w[i];
        if (c->is_note) { yc_ds_box(sc, YC_DS_NOTE, x, y, w, g->h[i], YC_DC_NOTE, YC_DC_NOTE, d->t.buf + c->label, c->ln, YC_DT_SMALL, 200); continue; }
        yc_ds_box(sc, YC_DS_RECT, x, y, w, g->h[i], YC_DC_NODE, YC_DC_ACCENT, NULL, 0, YC_DT_NORMAL, 0);
        float ty = y + 6;
        if (c->anno >= 0) { yc_ds_text(sc, x, ty, w, anno_h[i], d->t.buf + c->anno, c->annol, YC_DT_SMALL, YC_DA_CENTER, YC_DC_TEXT_MUTED); ty += anno_h[i]; }
        yc_ds_text(sc, x, ty, w, head_h[i] - 12 - anno_h[i], d->t.buf + c->label, c->ln, YC_DT_BOLD, YC_DA_CENTER, YC_DC_TEXT);
        float yy = y + head_h[i];
        for (int part = 0; part < 2; part++) {   /* attributes, then methods, each under a rule */
            float P[4] = { x, yy, x + w, yy };
            yc_ds_line(sc, P, 2, YC_DC_ACCENT, false, false, YC_DE_NONE, YC_DE_NONE, false);
            yy += 6;
            for (int m = 0; m < c->nmem; m++) {
                bool meth = memchr(d->t.buf + c->mem[m], '(', (size_t)c->memn[m]) != NULL;
                if (meth != (part == 1)) continue;
                float tw, th;
                measure(user, d->t.buf + c->mem[m], c->memn[m], YC_DT_NORMAL, 0, &tw, &th);
                yc_ds_text(sc, x + 12, yy, w - 24, th, d->t.buf + c->mem[m], c->memn[m], YC_DT_NORMAL, YC_DA_LEFT, YC_DC_TEXT);
                yy += th;
            }
            yy += 6;
        }
    }
    if (d->cut || d->t.cut) sc->cut = true;
    yc_ds_finish(sc, 4);
    free(d);
    return true;
}
