/* Mermaid user journeys: title, sections, tasks "name: score: actor, actor". Tasks as columns under their
 * section's band (a hue each), each with a disc on a score track (5 at the top, 1 at the bottom) colored
 * by how it went, the discs joined; the actors under the task. */
#include "diagram/kinds.h"
#include "base/util.h"   /* yc_snprintf */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JR_TASKS 64
#define JR_SECTIONS 32
#define JR_COL 130.0f

typedef struct { int name, nn, actors, an, sec, score; } jr_task;

bool yc_dg_journey(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *sc) {
    static yc_dtext t;
    static jr_task T[JR_TASKS];
    t.used = 0; t.cut = false;
    int nt = 0, title = -1, titlen = 0, nsec = 0, sec[JR_SECTIONS], secn[JR_SECTIONS];
    bool cut = false;
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    bool header = false;
    while (yc_dl_next(&L, &ln)) {
        const char *s = ln.s, *e = ln.e;
        if (!header) { header = true; continue; }
        if (yc_dp_word(s, e, "title")) { title = yc_dt_add(&t, s + 5, e, &titlen); continue; }
        if (yc_dp_word(s, e, "section")) { if (nsec < JR_SECTIONS) { sec[nsec] = yc_dt_add(&t, s + 7, e, &secn[nsec]); nsec++; } else cut = true; continue; }
        const char *c1 = memchr(s, ':', (size_t)(e - s));
        if (!c1) continue;
        if (nt == JR_TASKS) { cut = true; continue; }
        const char *c2 = memchr(c1 + 1, ':', (size_t)(e - c1 - 1));
        jr_task *k = &T[nt];
        memset(k, 0, sizeof *k);
        k->sec = nsec - 1;
        k->name = yc_dt_add(&t, s, c1, &k->nn);
        if (k->name < 0) continue;
        const char *sp = yc_dp_skip(c1 + 1, c2 ? c2 : e);
        k->score = sp < e && *sp >= '0' && *sp <= '9' ? *sp - '0' : 3;
        if (k->score < 1) k->score = 1;
        if (k->score > 5) k->score = 5;
        k->actors = c2 ? yc_dt_add(&t, c2 + 1, e, &k->an) : -1;
        nt++;
    }
    if (!nt) return false;
    yc_ds_init(sc);
    float top = 0;
    if (title >= 0) {
        float tw, th;
        measure(user, t.buf + title, titlen, YC_DT_TITLE, 0, &tw, &th);
        yc_ds_text(sc, 0, 0, JR_COL * (float)nt, th, t.buf + title, titlen, YC_DT_TITLE, YC_DA_CENTER, YC_DC_TEXT);
        top = th + 14;
    }
    float sec_h = nsec ? 34 : 0, ty = top + sec_h, th_max = 0;
    for (int i = 0; i < nt; i++) { float tw, th; measure(user, t.buf + T[i].name, T[i].nn, YC_DT_NORMAL, JR_COL - 28, &tw, &th); if (th + 16 > th_max) th_max = th + 16; }
    for (int s = 0; s < nsec; s++) {
        int a = -1, b = -1;
        for (int i = 0; i < nt; i++) if (T[i].sec == s) { if (a < 0) a = i; b = i; }
        if (a < 0 || sec[s] < 0) continue;
        yc_ds_box(sc, YC_DS_ROUND, (float)a * JR_COL + 6, top, (float)(b - a + 1) * JR_COL - 12, sec_h - 8, YC_DC_PAL + s, YC_DC_PAL + s, t.buf + sec[s], secn[s], YC_DT_BOLD, 0);
    }
    float track = ty + th_max + 14, track_h = 120;
    for (int sc5 = 1; sc5 <= 5; sc5++) {   /* the track's lines, 5 to 1 */
        float gy = track + (5 - sc5) * track_h / 4, G[4] = { 0, gy, JR_COL * (float)nt, gy };
        yc_ds_line(sc, G, 2, YC_DC_GRID, true, false, YC_DE_NONE, YC_DE_NONE, false);
    }
    static float px[JR_TASKS], py[JR_TASKS];
    for (int i = 0; i < nt; i++) {
        int hue = YC_DC_PAL + (T[i].sec < 0 ? 0 : T[i].sec);
        float x = (float)i * JR_COL + 10, w = JR_COL - 20;
        yc_ds_box(sc, YC_DS_ROUND, x, ty, w, th_max, hue, hue, t.buf + T[i].name, T[i].nn, YC_DT_NORMAL, JR_COL - 28);
        px[i] = x + w / 2;
        py[i] = track + (float)(5 - T[i].score) * track_h / 4;
    }
    for (int i = 0; i + 1 < nt; i++) { float J[4] = { px[i], py[i], px[i + 1], py[i + 1] }; yc_ds_line(sc, J, 2, YC_DC_LINE, false, false, YC_DE_NONE, YC_DE_NONE, false); }
    for (int i = 0; i < nt; i++) {
        int c = T[i].score >= 4 ? YC_DC_PAL + 3 : T[i].score == 3 ? YC_DC_PAL + 2 : YC_DC_CRIT;
        char buf[4];
        int k = yc_snprintf(buf, sizeof buf, "%d", T[i].score);
        int b = yc_ds_box(sc, YC_DS_CIRCLE, px[i] - 13, py[i] - 13, 26, 26, c, c, buf, k, YC_DT_BOLD, 0);
        if (b >= 0) sc->item[b].bold_border = 1;
        if (T[i].actors >= 0) yc_ds_text(sc, px[i] - JR_COL / 2 + 8, track + track_h + 20, JR_COL - 16, 18, t.buf + T[i].actors, T[i].an, YC_DT_SMALL, YC_DA_CENTER, YC_DC_TEXT_MUTED);
    }
    if (cut || t.cut) sc->cut = true;
    yc_ds_finish(sc, 4);
    return true;
}
