/* Mermaid timelines: title, sections, periods with their events ("2004 : Facebook : Google", and lines
 * ": event" adding to the period before). Periods as columns from left to right on a line, a hue each
 * (a section's when there are sections), their events stacked under them; a section's name over its
 * periods. */
#include "diagram/kinds.h"
#include <stdlib.h>
#include <string.h>

#define TL_PERIODS 64
#define TL_EVENTS 16
#define TL_SECTIONS 32
#define TL_COL 150.0f

typedef struct { int label, ln, sec; int ev[TL_EVENTS], evn[TL_EVENTS], nev; } tl_period;

bool yc_dg_timeline(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *sc) {
    static yc_dtext t;
    static tl_period P[TL_PERIODS];
    t.used = 0; t.cut = false;
    int np = 0, title = -1, titlen = 0, nsec = 0, sec[TL_SECTIONS], secn[TL_SECTIONS];
    bool cut = false;
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    bool header = false;
    while (yc_dl_next(&L, &ln)) {
        const char *s = ln.s, *e = ln.e;
        if (!header) { header = true; continue; }
        if (yc_dp_word(s, e, "title")) { title = yc_dt_add(&t, s + 5, e, &titlen); continue; }
        if (yc_dp_word(s, e, "section")) { if (nsec < TL_SECTIONS) { sec[nsec] = yc_dt_add(&t, s + 7, e, &secn[nsec]); nsec++; } else cut = true; continue; }
        const char *p = s;
        tl_period *cur = NULL;
        if (*s != ':') {   /* a period, then its events */
            if (np == TL_PERIODS) { cut = true; continue; }
            const char *c = memchr(s, ':', (size_t)(e - s));
            cur = &P[np];
            memset(cur, 0, sizeof *cur);
            cur->sec = nsec - 1;
            cur->label = yc_dt_add(&t, s, c ? c : e, &cur->ln);
            if (cur->label < 0) continue;
            np++;
            p = c ? c : e;
        } else if (np) cur = &P[np - 1];
        if (!cur) continue;
        while (p < e && *p == ':') {
            const char *q = memchr(p + 1, ':', (size_t)(e - p - 1));
            if (!q) q = e;
            if (cur->nev < TL_EVENTS) { int at = yc_dt_add(&t, p + 1, q, &cur->evn[cur->nev]); if (at >= 0) cur->ev[cur->nev++] = at; } else cut = true;
            p = q;
        }
    }
    if (!np) return false;
    yc_ds_init(sc);
    float top = 0;
    if (title >= 0) {
        float tw, th;
        measure(user, t.buf + title, titlen, YC_DT_TITLE, 0, &tw, &th);
        yc_ds_text(sc, 0, 0, TL_COL * (float)np, th, t.buf + title, titlen, YC_DT_TITLE, YC_DA_CENTER, YC_DC_TEXT);
        top = th + 14;
    }
    float sec_h = nsec ? 34 : 0, py = top + sec_h, ph = 0;
    for (int i = 0; i < np; i++) { float tw, th; measure(user, t.buf + P[i].label, P[i].ln, YC_DT_BOLD, TL_COL - 30, &tw, &th); if (th + 18 > ph) ph = th + 18; }
    float line_y = py + ph / 2, P0[4] = { 0, line_y, TL_COL * (float)np, line_y };
    yc_ds_line(sc, P0, 2, YC_DC_LINE, false, true, YC_DE_NONE, YC_DE_ARROW, false);
    for (int s = 0; s < nsec; s++) {   /* a section over its periods */
        int a = -1, b = -1;
        for (int i = 0; i < np; i++) if (P[i].sec == s) { if (a < 0) a = i; b = i; }
        if (a < 0 || sec[s] < 0) continue;
        yc_ds_box(sc, YC_DS_ROUND, (float)a * TL_COL + 6, top, (float)(b - a + 1) * TL_COL - 12, sec_h - 8, YC_DC_PAL + s, YC_DC_PAL + s, t.buf + sec[s], secn[s], YC_DT_BOLD, 0);
    }
    for (int i = 0; i < np; i++) {
        int hue = YC_DC_PAL + (nsec ? (P[i].sec < 0 ? 0 : P[i].sec) : i);
        float x = (float)i * TL_COL + 12, w = TL_COL - 24;
        yc_ds_box(sc, YC_DS_ROUND, x, py, w, ph, hue, hue, t.buf + P[i].label, P[i].ln, YC_DT_BOLD, TL_COL - 30);
        float y = py + ph + 16, vx = x + w / 2, V[4] = { vx, py + ph, vx, py + ph + 10 };
        if (P[i].nev) yc_ds_line(sc, V, 2, hue, true, false, YC_DE_NONE, YC_DE_NONE, false);
        for (int k = 0; k < P[i].nev; k++) {
            float tw, th;
            measure(user, t.buf + P[i].ev[k], P[i].evn[k], YC_DT_NORMAL, TL_COL - 40, &tw, &th);
            yc_ds_box(sc, YC_DS_ROUND, x + 4, y, w - 8, th + 14, YC_DC_BG, hue, t.buf + P[i].ev[k], P[i].evn[k], YC_DT_NORMAL, TL_COL - 40);
            y += th + 22;
        }
    }
    if (cut || t.cut) sc->cut = true;
    yc_ds_finish(sc, 4);
    return true;
}
