/* Mermaid gantt charts: title, dateFormat (YYYY-MM-DD with an optional HH:mm, HH:mm alone, X for Unix
 * seconds), sections, tasks "name : [done|active|crit|milestone,] [id,] [start,] end" where start is a
 * date or "after a b" and end a date or a duration (ms s m h d w M y). A task with no start follows the
 * one before. excludes, axisFormat, todayMarker and the like are skipped. Names in a column at the left,
 * bars on a time axis whose ticks are picked to fit. Times are in days. */
#include "diagram/kinds.h"
#include "base/util.h"   /* yc_snprintf */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GT_TASKS 256
#define GT_SECTIONS 32
#define GT_WIDTH 640.0f

enum { TG_DONE = 1, TG_ACTIVE = 2, TG_CRIT = 4, TG_MILE = 8 };
typedef struct { int name, nn, id, idn, sec, tags; double start, end; bool ok; } gt_task;

typedef struct {
    yc_dtext t;
    gt_task k[GT_TASKS];
    int nk;
    int sec[GT_SECTIONS], secn[GT_SECTIONS], nsec;
    int title, titlen;
    bool unix_s, cut;
} gt;

/* days since 1970-01-01 of a civil date (Howard Hinnant's) */
static long days_of(long y, long m, long d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_of(long z, long *y, long *m, long *d) {
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1; *m = mp + (mp < 10 ? 3 : -9); *y = yoe + era * 400 + (*m <= 2);
}

static int num(const char *s, const char *e, int n, long *out) {   /* n digits exactly */
    if (e - s < n) return 0;
    long v = 0;
    for (int i = 0; i < n; i++) { if (s[i] < '0' || s[i] > '9') return 0; v = v * 10 + (s[i] - '0'); }
    *out = v;
    return n;
}

/* a date or time: true and *t in days */
static bool parse_time(const gt *g, const char *s, const char *e, double *t) {
    s = yc_dp_skip(s, e); e = yc_dp_rtrim(s, e);
    long y, mo, d, h = 0, mi = 0;
    if (g->unix_s) {
        char buf[32];
        int n = (int)(e - s) < 31 ? (int)(e - s) : 31;
        memcpy(buf, s, (size_t)n); buf[n] = 0;
        char *end;
        double v = strtod(buf, &end);
        if (end == buf) return false;
        *t = v / 86400.0;
        return isfinite(*t) && fabs(*t) < 1e7;
    }
    if (num(s, e, 4, &y) && s + 4 < e && s[4] == '-' && num(s + 5, e, 2, &mo) && s + 7 < e && s[7] == '-' && num(s + 8, e, 2, &d)) {
        if (mo < 1 || mo > 12 || d < 1 || d > 31) return false;
        const char *p = yc_dp_skip(s + 10, e);
        if (p < e && (*p == 'T' || *p == ' ')) p = yc_dp_skip(p + 1, e);
        if (num(p, e, 2, &h) && p + 2 < e && p[2] == ':' && num(p + 3, e, 2, &mi)) {} else { h = mi = 0; }
        *t = (double)days_of(y, mo, d) + (double)(h * 60 + mi) / 1440.0;
        return true;
    }
    const char *c = memchr(s, ':', (size_t)(e - s));
    if (c && c - s <= 2 && c > s) {   /* HH:mm */
        long hh = 0;
        for (const char *p = s; p < c; p++) { if (*p < '0' || *p > '9') return false; hh = hh * 10 + (*p - '0'); }
        if (!num(c + 1, e, 2, &mi)) return false;
        *t = (double)(hh * 60 + mi) / 1440.0;
        return true;
    }
    return false;
}

static bool parse_duration(const char *s, const char *e, double *days) {
    s = yc_dp_skip(s, e); e = yc_dp_rtrim(s, e);
    const char *p = s;
    double v = 0, frac = 0, scale = 1;
    bool dot = false, any = false;
    for (; p < e && ((*p >= '0' && *p <= '9') || *p == '.'); p++) {
        if (*p == '.') { if (dot) return false; dot = true; continue; }
        any = true;
        if (dot) { scale /= 10; frac += (*p - '0') * scale; } else v = v * 10 + (*p - '0');
        if (v > 1e7) return false;
    }
    if (!any) return false;
    v += frac;
    if (yc_dp_starts(p, e, "ms") && p + 2 == e) *days = v / 86400000.0;
    else if (p + 1 != e) return false;
    else switch (*p) {
        case 's': *days = v / 86400.0; break;
        case 'm': *days = v / 1440.0; break;
        case 'h': *days = v / 24.0; break;
        case 'd': *days = v; break;
        case 'w': *days = v * 7; break;
        case 'M': *days = v * 30; break;
        case 'y': *days = v * 365; break;
        default: return false;
        }
    return true;
}

static int task_by_id(const gt *g, const char *s, const char *e) {
    for (int i = 0; i < g->nk; i++) if (g->k[i].id >= 0 && g->k[i].idn == e - s && !memcmp(g->t.buf + g->k[i].id, s, (size_t)(e - s))) return i;
    return -1;
}

/* "after a b": the latest end of those */
static bool parse_after(const gt *g, const char *s, const char *e, double *t) {
    s = yc_dp_skip(s, e);
    if (!yc_dp_word(s, e, "after")) return false;
    const char *p = s + 5;
    bool any = false;
    double best = 0;
    for (;;) {
        p = yc_dp_skip(p, e);
        if (p >= e) break;
        const char *w = p;
        while (p < e && *p != ' ') p++;
        int k = task_by_id(g, w, p);
        if (k >= 0 && g->k[k].ok && (!any || g->k[k].end > best)) { best = g->k[k].end; any = true; }
    }
    if (any) *t = best;
    return any;
}

static void task(gt *g, const char *s, const char *c, const char *e) {
    if (g->nk == GT_TASKS) { g->cut = true; return; }
    gt_task *k = &g->k[g->nk];
    memset(k, 0, sizeof *k);
    k->id = -1; k->sec = g->nsec - 1;
    k->name = yc_dt_add(&g->t, s, c, &k->nn);
    if (k->name < 0) return;
    const char *f[8], *fe[8];
    int nf = 0;
    for (const char *p = c + 1; p <= e && nf < 8;) {
        const char *q = memchr(p, ',', (size_t)(e - p));
        if (!q) q = e;
        f[nf] = yc_dp_skip(p, q); fe[nf] = yc_dp_rtrim(f[nf], q); nf++;
        p = q + 1;
    }
    int i = 0;
    for (; i < nf; i++) {   /* the tags first */
        int len = (int)(fe[i] - f[i]);
        if (len == 4 && !memcmp(f[i], "done", 4)) k->tags |= TG_DONE;
        else if (len == 6 && !memcmp(f[i], "active", 6)) k->tags |= TG_ACTIVE;
        else if (len == 4 && !memcmp(f[i], "crit", 4)) k->tags |= TG_CRIT;
        else if (len == 9 && !memcmp(f[i], "milestone", 9)) k->tags |= TG_MILE;
        else break;
    }
    int rest = nf - i;
    double prev = g->nk ? g->k[g->nk - 1].end : 0;
    bool have_prev = g->nk && g->k[g->nk - 1].ok;
    const char *sf = NULL, *sfe = NULL, *ef = NULL, *efe = NULL;
    if (rest >= 3) { k->id = yc_dt_raw(&g->t, f[i], (int)(fe[i] - f[i])); k->idn = (int)(fe[i] - f[i]); sf = f[i + 1]; sfe = fe[i + 1]; ef = f[i + 2]; efe = fe[i + 2]; }
    else if (rest == 2) {
        double tmp;
        if (parse_time(g, f[i], fe[i], &tmp) || parse_after(g, f[i], fe[i], &tmp)) { sf = f[i]; sfe = fe[i]; }
        else { k->id = yc_dt_raw(&g->t, f[i], (int)(fe[i] - f[i])); k->idn = (int)(fe[i] - f[i]); }
        ef = f[i + 1]; efe = fe[i + 1];
    } else if (rest == 1) { ef = f[i]; efe = fe[i]; }
    double start = prev, dur;
    bool ok = sf ? (parse_time(g, sf, sfe, &start) || parse_after(g, sf, sfe, &start)) : have_prev;
    if (!sf && !have_prev) ok = false;
    double end = start;
    if (ef && parse_duration(ef, efe, &dur)) end = start + dur;
    else if (ef && parse_time(g, ef, efe, &end)) {}
    else if (!(k->tags & TG_MILE)) ok = false;
    if (end < start) end = start;
    k->start = start; k->end = end; k->ok = ok;
    g->nk++;
}

bool yc_dg_gantt(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *sc) {
    gt *g = calloc(1, sizeof *g);
    if (!g) return false;
    g->title = -1;
    yc_dlines L;
    yc_dline ln;
    yc_dl_init(&L, code, n);
    bool header = false;
    while (yc_dl_next(&L, &ln)) {
        const char *s = ln.s, *e = ln.e;
        if (!header) { header = true; continue; }
        if (yc_dp_word(s, e, "title")) { g->title = yc_dt_add(&g->t, s + 5, e, &g->titlen); continue; }
        if (yc_dp_word(s, e, "dateFormat")) { const char *p = yc_dp_skip(s + 10, e); g->unix_s = p < e && (*p == 'X' || *p == 'x'); continue; }
        if (yc_dp_word(s, e, "section")) {
            if (g->nsec < GT_SECTIONS) { g->sec[g->nsec] = yc_dt_add(&g->t, s + 7, e, &g->secn[g->nsec]); g->nsec++; } else g->cut = true;
            continue;
        }
        if (yc_dp_word(s, e, "axisFormat") || yc_dp_word(s, e, "excludes") || yc_dp_word(s, e, "includes") || yc_dp_word(s, e, "todayMarker") ||
            yc_dp_word(s, e, "tickInterval") || yc_dp_word(s, e, "weekday") || yc_dp_word(s, e, "inclusiveEndDates") || yc_dp_word(s, e, "topAxis") ||
            yc_dp_word(s, e, "displayMode") || yc_dp_word(s, e, "accTitle") || yc_dp_word(s, e, "accDescr") || yc_dp_word(s, e, "click")) continue;
        const char *c = memchr(s, ':', (size_t)(e - s));
        if (c) task(g, s, c, e);
    }
    double t0 = 1e30, t1 = -1e30;
    int shown = 0;
    for (int i = 0; i < g->nk; i++) if (g->k[i].ok) { shown++; if (g->k[i].start < t0) t0 = g->k[i].start; if (g->k[i].end > t1) t1 = g->k[i].end; }
    if (!shown) { free(g); return false; }
    if (t1 - t0 < 1e-6) t1 = t0 + 1;
    double span = t1 - t0, per = GT_WIDTH / span;
    /* the name column */
    float name_w = 0, row = 26;
    for (int i = 0; i < g->nk; i++) { float tw, th; measure(user, g->t.buf + g->k[i].name, g->k[i].nn, YC_DT_NORMAL, 0, &tw, &th); if (tw > name_w) name_w = tw; }
    for (int s = 0; s < g->nsec; s++) if (g->sec[s] >= 0) { float tw, th; measure(user, g->t.buf + g->sec[s], g->secn[s], YC_DT_BOLD, 0, &tw, &th); if (tw > name_w) name_w = tw; }
    if (name_w > 260) name_w = 260;
    float x0 = name_w + 20, top = 0;
    yc_ds_init(sc);
    if (g->title >= 0) {
        float tw, th;
        measure(user, g->t.buf + g->title, g->titlen, YC_DT_TITLE, 0, &tw, &th);
        yc_ds_text(sc, 0, 0, x0 + GT_WIDTH, th, g->t.buf + g->title, g->titlen, YC_DT_TITLE, YC_DA_CENTER, YC_DC_TEXT);
        top = th + 12;
    }
    /* rows: a section's name, then its tasks */
    static float ty[GT_TASKS], sy[GT_SECTIONS], se[GT_SECTIONS];
    float y = top;
    int cur = -2;
    for (int i = 0; i < g->nk; i++) {
        if (g->k[i].sec != cur) {
            cur = g->k[i].sec;
            if (cur >= 0) { if (cur > 0) se[cur - 1] = y; sy[cur] = y; y += row; }
        }
        ty[i] = y;
        y += row;
    }
    if (cur >= 0) se[cur] = y;
    float bottom = y;
    for (int s = 0; s < g->nsec; s++) {   /* sections' bands, every other tinted */
        if (sy[s] >= se[s]) continue;
        if (s % 2 == 0) yc_ds_box(sc, YC_DS_RECT, 0, sy[s], x0 + GT_WIDTH, se[s] - sy[s], YC_DC_CLUSTER, YC_DC_NONE, NULL, 0, 0, 0);
        if (g->sec[s] >= 0) yc_ds_text(sc, 6, sy[s] + 3, name_w + 10, row - 6, g->t.buf + g->sec[s], g->secn[s], YC_DT_BOLD, YC_DA_LEFT, YC_DC_TEXT);
    }
    /* the axis: ticks a day, a week, a month... apart, as many as fit */
    static const double STEPS[] = { 1.0 / 1440 * 15, 1.0 / 24, 1.0 / 6, 0.5, 1, 2, 7, 14, 30.44, 91.31, 182.62, 365.25, 730.5, 1826.25 };
    double step = STEPS[sizeof STEPS / sizeof STEPS[0] - 1];
    for (size_t k = 0; k < sizeof STEPS / sizeof STEPS[0]; k++) if (span / STEPS[k] <= 9) { step = STEPS[k]; break; }
    double first = ceil(t0 / step) * step;
    for (int k = 0; k < 40; k++) {
        double t = first + step * k;
        if (t > t1 + 1e-9) break;
        float gx = x0 + (float)((t - t0) * per), P[4] = { gx, top, gx, bottom };
        yc_ds_line(sc, P, 2, YC_DC_GRID, false, false, YC_DE_NONE, YC_DE_NONE, false);
        char buf[24];
        long yy, mm, dd;
        civil_of((long)floor(t), &yy, &mm, &dd);
        double frac = t - floor(t);
        if (step < 1) yc_snprintf(buf, sizeof buf, "%02d:%02d", (int)(frac * 24), (int)(fmod(frac * 1440, 60)));
        else if (span > 400) yc_snprintf(buf, sizeof buf, "%04ld-%02ld", yy, mm);
        else yc_snprintf(buf, sizeof buf, "%02ld-%02ld", mm, dd);
        yc_ds_text(sc, gx - 40, bottom + 4, 80, 16, buf, (int)strlen(buf), YC_DT_SMALL, YC_DA_CENTER, YC_DC_TEXT_MUTED);
    }
    float P[4] = { x0, bottom, x0 + GT_WIDTH, bottom };
    yc_ds_line(sc, P, 2, YC_DC_LINE, false, false, YC_DE_NONE, YC_DE_NONE, false);
    for (int i = 0; i < g->nk; i++) {
        const gt_task *k = &g->k[i];
        yc_ds_text(sc, 16, ty[i] + 3, name_w, row - 6, g->t.buf + k->name, k->nn, YC_DT_NORMAL, YC_DA_LEFT, YC_DC_TEXT);
        if (!k->ok) continue;
        float bx = x0 + (float)((k->start - t0) * per), bw = (float)((k->end - k->start) * per);
        int fill = k->tags & TG_CRIT ? YC_DC_CRIT : k->tags & TG_DONE ? YC_DC_DONE : k->tags & TG_ACTIVE ? YC_DC_ACTIVE : YC_DC_ACCENT;
        if (k->tags & TG_MILE) { yc_ds_box(sc, YC_DS_DIAMOND, bx - 8, ty[i] + 5, 16, 16, fill, fill == YC_DC_ACCENT ? YC_DC_ACCENT : YC_DC_LINE, NULL, 0, 0, 0); continue; }
        yc_ds_box(sc, YC_DS_ROUND, bx, ty[i] + 4, bw > 3 ? bw : 3, row - 8, fill, YC_DC_NONE, NULL, 0, 0, 0);
    }
    if (g->cut || g->t.cut) sc->cut = true;
    yc_ds_finish(sc, 4);
    free(g);
    return true;
}
