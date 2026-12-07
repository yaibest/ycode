/* Mermaid pie charts: "pie [showData] [title text]", title, then "label" : value lines. Wedges clockwise
 * from 12 o'clock in a hue each, their share written in the larger ones, a legend at the right (with the
 * values when showData). Values that are not positive numbers are left out. */
#include "diagram/kinds.h"
#include "base/util.h"   /* yc_snprintf */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PIE_SLICES 64
#define PIE_R 110.0f

typedef struct { int label, ln; double v; } slice;

bool yc_dg_pie(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *sc) {
    static yc_dtext t;
    t.used = 0; t.cut = false;
    static slice S[PIE_SLICES];
    int ns = 0, title = -1, titlen = 0;
    bool show = false, cut = false;
    double total = 0;
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    bool header = false;
    while (yc_dl_next(&L, &ln)) {
        const char *s = ln.s, *e = ln.e;
        if (!header) {
            header = true;
            const char *p = yc_dp_skip(s + 3, e);
            if (yc_dp_word(p, e, "showData")) { show = true; p = yc_dp_skip(p + 8, e); }
            if (yc_dp_word(p, e, "title")) title = yc_dt_add(&t, p + 5, e, &titlen);
            continue;
        }
        if (yc_dp_word(s, e, "title")) { title = yc_dt_add(&t, s + 5, e, &titlen); continue; }
        if (yc_dp_word(s, e, "showData")) { show = true; continue; }
        const char *c = NULL;
        for (const char *p = e - 1; p >= s; p--) if (*p == ':') { c = p; break; }
        if (!c) continue;
        char buf[48];
        const char *vs = yc_dp_skip(c + 1, e);
        int vn = (int)(e - vs) < 47 ? (int)(e - vs) : 47;
        memcpy(buf, vs, (size_t)vn); buf[vn] = 0;
        char *end;
        double v = strtod(buf, &end);
        if (end == buf || !isfinite(v) || v <= 0 || v > 1e15) continue;
        if (ns == PIE_SLICES) { cut = true; continue; }
        S[ns].label = yc_dt_add(&t, s, c, &S[ns].ln);
        if (S[ns].label < 0) continue;
        S[ns].v = v;
        total += v;
        ns++;
    }
    if (!ns || total <= 0) return false;
    yc_ds_init(sc);
    float top = 0;
    if (title >= 0) {
        float tw, th;
        measure(user, t.buf + title, titlen, YC_DT_TITLE, 0, &tw, &th);
        yc_ds_text(sc, 0, 0, 2 * PIE_R + 260, th, t.buf + title, titlen, YC_DT_TITLE, YC_DA_CENTER, YC_DC_TEXT);
        top = th + 14;
    }
    float cx = PIE_R, cy = top + PIE_R;
    double a = 0;
    for (int i = 0; i < ns; i++) {
        double da = S[i].v / total * 6.283185307;
        yc_ds_wedge(sc, cx, cy, PIE_R, (float)a, (float)(a + da), YC_DC_SOLID + i);
        a += da;
    }
    a = 0;
    for (int i = 0; i < ns; i++) {   /* the share in the wedge, when there is room */
        double da = S[i].v / total * 6.283185307, mid = a + da / 2;
        a += da;
        if (S[i].v / total < 0.05) continue;
        char buf[16];
        int k = yc_snprintf(buf, sizeof buf, "%.0f%%", S[i].v / total * 100);
        float tx = cx + (float)sin(mid) * PIE_R * 0.66f, ty = cy - (float)cos(mid) * PIE_R * 0.66f;
        yc_ds_text(sc, tx - 24, ty - 9, 48, 18, buf, k, YC_DT_BOLD, YC_DA_CENTER, YC_DC_TEXT);
    }
    float ly = cy - (float)ns * 11, lx = cx + PIE_R + 30;
    for (int i = 0; i < ns; i++) {   /* the legend */
        yc_ds_box(sc, YC_DS_RECT, lx, ly + 4, 12, 12, YC_DC_SOLID + i, YC_DC_SOLID + i, NULL, 0, 0, 0);
        char buf[600];
        int k = show ? yc_snprintf(buf, sizeof buf, "%.*s  [%g]", S[i].ln, t.buf + S[i].label, S[i].v) : yc_snprintf(buf, sizeof buf, "%.*s", S[i].ln, t.buf + S[i].label);
        if (k >= (int)sizeof buf) k = (int)sizeof buf - 1;
        float tw, th;
        measure(user, buf, k, YC_DT_NORMAL, 0, &tw, &th);
        yc_ds_text(sc, lx + 20, ly, tw + 4, 20, buf, k, YC_DT_NORMAL, YC_DA_LEFT, YC_DC_TEXT);
        ly += 22;
    }
    if (cut || t.cut) sc->cut = true;
    yc_ds_finish(sc, 4);
    return true;
}
