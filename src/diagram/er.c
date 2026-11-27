/* Mermaid entity relationship diagrams: relations (A ||--o{ B : label; ends || |o }o }| and mirrored,
 * -- identifying, .. not), entities with attribute blocks (A { type name PK, FK "comment" }), an
 * entity's label (a[Label]). An entity is a box: its name on a tinted header, then a row an attribute
 * (type, name, keys, comment in columns). Laid out by layered.c. */
#include "diagram/kinds.h"
#include "diagram/layered.h"
#include <stdlib.h>
#include <string.h>

#define ER_ATTRS 48

typedef struct { int f[4], fn[4]; } er_attr;   /* type, name, keys, comment */
typedef struct { int id, idn, label, ln; er_attr at[ER_ATTRS]; int nat; float col[4]; } er_ent;
typedef struct { int a, b, text, tn, end0, end1; bool dashed; } er_rel;

typedef struct {
    yc_dtext t;
    er_ent v[YC_LG_NODES];
    int nv;
    er_rel r[YC_LG_EDGES];
    int nr;
    int dir;
    bool cut;
    yc_lgraph g;
} er;

static int entity(er *d, const char *s, const char *e) {
    s = yc_dp_skip(s, e); e = yc_dp_rtrim(s, e);
    if (e - s >= 2 && *s == '"' && e[-1] == '"') { s++; e--; }
    const char *lab = memchr(s, '[', (size_t)(e - s)), *ie = lab ? yc_dp_rtrim(s, lab) : e;
    if (ie <= s) return -1;
    for (int i = 0; i < d->nv; i++) if (d->v[i].idn == ie - s && !memcmp(d->t.buf + d->v[i].id, s, (size_t)(ie - s))) return i;
    if (d->nv == YC_LG_NODES) { d->cut = true; return -1; }
    er_ent *v = &d->v[d->nv];
    memset(v, 0, sizeof *v);
    v->id = yc_dt_raw(&d->t, s, (int)(ie - s));
    if (v->id < 0) { d->cut = true; return -1; }
    v->idn = (int)(ie - s); v->label = v->id; v->ln = v->idn;
    if (lab) { const char *le = memchr(lab, ']', (size_t)(e - lab)); if (le) { int at = yc_dt_add(&d->t, lab + 1, le, &v->ln); if (at >= 0) v->label = at; else v->ln = v->idn; } }
    return d->nv++;
}

static int card(const char *s, int n) {   /* an end's marks, as written on either side */
    if (n != 2) return YC_DE_NONE;
    if ((s[0] == '|' && s[1] == '|')) return YC_DE_ER_ONE;
    if ((s[0] == '|' && s[1] == 'o') || (s[0] == 'o' && s[1] == '|')) return YC_DE_ER_ZERO_ONE;
    if ((s[0] == '}' && s[1] == 'o') || (s[0] == 'o' && s[1] == '{')) return YC_DE_ER_ZERO_MANY;
    if ((s[0] == '}' && s[1] == '|') || (s[0] == '|' && s[1] == '{')) return YC_DE_ER_MANY;
    return YC_DE_NONE;
}

static bool relation(er *d, const char *s, const char *e) {
    const char *c = memchr(s, ':', (size_t)(e - s)), *le = c ? c : e;
    for (const char *p = s + 2; p + 4 <= le; p++) {
        if (!((p[0] == '-' && p[1] == '-') || (p[0] == '.' && p[1] == '.'))) continue;
        int a0 = card(p - 2, 2), a1 = card(p + 2, 2);
        if (!a0 || !a1) continue;
        er_rel r;
        memset(&r, 0, sizeof r);
        r.a = entity(d, s, p - 2);
        r.b = entity(d, p + 4, le);
        if (r.a < 0 || r.b < 0) return true;
        r.end0 = a0; r.end1 = a1; r.dashed = p[0] == '.';
        r.text = c ? yc_dt_add(&d->t, c + 1, e, &r.tn) : -1;
        if (d->nr == YC_LG_EDGES) { d->cut = true; return true; }
        d->r[d->nr++] = r;
        return true;
    }
    return false;
}

static void attribute(er *d, int vi, const char *s, const char *e) {
    if (vi < 0) return;
    er_ent *v = &d->v[vi];
    if (v->nat == ER_ATTRS) { d->cut = true; return; }
    er_attr *a = &v->at[v->nat];
    for (int k = 0; k < 4; k++) a->f[k] = -1, a->fn[k] = 0;
    const char *p = yc_dp_skip(s, e);
    for (int k = 0; k < 3 && p < e; k++) {   /* type, name, then keys (PK, FK, UK, comma separated) */
        if (*p == '"') break;
        const char *w = p;
        if (k == 2) { while (p < e && *p != '"') p++; const char *we = yc_dp_rtrim(w, p); if (we > w) a->f[2] = yc_dt_add(&d->t, w, we, &a->fn[2]); break; }
        while (p < e && *p != ' ' && *p != '\t') p++;
        a->f[k] = yc_dt_add(&d->t, w, p, &a->fn[k]);
        p = yc_dp_skip(p, e);
    }
    const char *q = memchr(s, '"', (size_t)(e - s));
    if (q) { const char *q2 = memchr(q + 1, '"', (size_t)(e - q - 1)); if (q2) a->f[3] = yc_dt_add(&d->t, q + 1, q2, &a->fn[3]); }
    if (a->f[0] >= 0 || a->f[1] >= 0) v->nat++;
}

bool yc_dg_er(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *sc) {
    er *d = calloc(1, sizeof *d);
    if (!d) return false;
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    bool header = false;
    int body = -1;
    while (yc_dl_next(&L, &ln)) {
        const char *s = ln.s, *e = ln.e;
        if (!header) { header = true; continue; }
        if (body >= 0) { if (*s == '}') body = -1; else attribute(d, body, s, e[-1] == '}' ? e - 1 : e); if (e[-1] == '}') body = -1; continue; }
        if (yc_dp_word(s, e, "direction")) { const char *p = yc_dp_skip(s + 9, e); d->dir = yc_dp_starts(p, e, "LR") ? YC_LG_LR : yc_dp_starts(p, e, "RL") ? YC_LG_RL : yc_dp_starts(p, e, "BT") ? YC_LG_BT : YC_LG_TB; continue; }
        if (yc_dp_word(s, e, "title") || yc_dp_word(s, e, "accTitle") || yc_dp_word(s, e, "accDescr") || yc_dp_word(s, e, "style") || yc_dp_word(s, e, "classDef") || yc_dp_word(s, e, "class")) continue;
        if (relation(d, s, e)) continue;   /* first: its ends have braces (o{, }|) */
        const char *br = memchr(s, '{', (size_t)(e - s));
        if (br) {   /* ENTITY { attributes } */
            int vi = entity(d, s, br);
            const char *close = memchr(br, '}', (size_t)(e - br));
            if (close) { const char *p = br + 1; attribute(d, vi, p, close); } else body = vi;
            continue;
        }
        entity(d, s, e);
    }
    if (!d->nv) { free(d); return false; }
    yc_lgraph *g = &d->g;
    g->n = d->nv; g->e = d->nr; g->dir = d->dir; g->rank_sep = 60; g->node_sep = 50;
    static float head_h[YC_LG_NODES], row_h[YC_LG_NODES];
    for (int i = 0; i < d->nv; i++) {
        er_ent *v = &d->v[i];
        float tw, th;
        measure(user, d->t.buf + v->label, v->ln, YC_DT_BOLD, 0, &tw, &th);
        head_h[i] = th + 14;
        float w = tw + 32;
        row_h[i] = 0;
        for (int k = 0; k < 4; k++) v->col[k] = 0;
        for (int a = 0; a < v->nat; a++)
            for (int k = 0; k < 4; k++) {
                if (v->at[a].f[k] < 0) continue;
                float cw, ch;
                measure(user, d->t.buf + v->at[a].f[k], v->at[a].fn[k], k == 0 || k == 3 ? YC_DT_SMALL : YC_DT_NORMAL, 0, &cw, &ch);
                if (cw > v->col[k]) v->col[k] = cw;
                if (ch + 8 > row_h[i]) row_h[i] = ch + 8;
            }
        float cols = 16;
        for (int k = 0; k < 4; k++) if (v->col[k] > 0) cols += v->col[k] + 14;
        if (cols > w) w = cols;
        g->w[i] = w < 100 ? 100 : w;
        g->h[i] = head_h[i] + row_h[i] * (float)v->nat + (v->nat ? 4 : 0);
        g->cluster[i] = -1; g->bound[i] = 0;
    }
    for (int k = 0; k < d->nr; k++) {
        g->ea[k] = d->r[k].a; g->eb[k] = d->r[k].b; g->elw[k] = g->elh[k] = 0;
        if (d->r[k].text >= 0) { float tw, th; measure(user, d->t.buf + d->r[k].text, d->r[k].tn, YC_DT_SMALL, YC_DG_LABEL_WRAP, &tw, &th); g->elw[k] = tw + 10; g->elh[k] = th + 6; }
    }
    yc_lg_layout(g);
    yc_ds_init(sc);
    for (int k = 0; k < d->nr; k++) {
        if (g->enp[k] < 2) continue;
        yc_ds_line(sc, g->pt + g->ep[k] * 2, g->enp[k], YC_DC_LINE, d->r[k].dashed, false, d->r[k].end0, d->r[k].end1, true);
        if (d->r[k].text >= 0) yc_ds_box(sc, YC_DS_RECT, g->lx[k] - g->elw[k] / 2, g->ly[k] - g->elh[k] / 2, g->elw[k], g->elh[k], YC_DC_BG, YC_DC_NONE, d->t.buf + d->r[k].text, d->r[k].tn, YC_DT_SMALL, YC_DG_LABEL_WRAP);
    }
    for (int i = 0; i < d->nv; i++) {
        const er_ent *v = &d->v[i];
        float x = g->x[i], y = g->y[i], w = g->w[i];
        yc_ds_box(sc, YC_DS_RECT, x, y, w, g->h[i], YC_DC_BG, YC_DC_ACCENT, NULL, 0, 0, 0);
        yc_ds_box(sc, YC_DS_RECT, x, y, w, head_h[i], YC_DC_NODE, YC_DC_ACCENT, d->t.buf + v->label, v->ln, YC_DT_BOLD, 0);
        float yy = y + head_h[i] + 2;
        for (int a = 0; a < v->nat; a++) {
            float cx = x + 10;
            if (a) { float P[4] = { x, yy, x + w, yy }; yc_ds_line(sc, P, 2, YC_DC_GRID, false, false, YC_DE_NONE, YC_DE_NONE, false); }
            for (int k = 0; k < 4; k++) {
                if (v->col[k] <= 0) continue;
                if (v->at[a].f[k] >= 0)
                    yc_ds_text(sc, cx, yy, v->col[k] + 2, row_h[i], d->t.buf + v->at[a].f[k], v->at[a].fn[k], k == 0 || k == 3 ? YC_DT_SMALL : YC_DT_NORMAL, YC_DA_LEFT,
                               k == 1 ? YC_DC_TEXT : YC_DC_TEXT_MUTED);
                cx += v->col[k] + 14;
            }
            yy += row_h[i];
        }
    }
    if (d->cut || d->t.cut) sc->cut = true;
    yc_ds_finish(sc, 4);
    free(d);
    return true;
}
