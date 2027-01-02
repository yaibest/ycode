/* The settings' Usage page (docs/design/product/usage.md Q10): two parts, picked at its top.
 * - Statistics: what the agent CLIs on this computer spent, from the core's index of their session files (RK_USAGE,
 *   RK_USAGE_HEAT): the figures of a day, week, month or year with the change from the one before, bars by bucket
 *   stacked by model (or source, provider, account, project) with the cached share over them, a year's calendar,
 *   and a ranking. Each answer is decoded once a version (ui_res_kind); a frame draws from that.
 * - Quota: each Claude or Codex agent's (and profile's) usage limits as it last said them (RK_AGENTOPTS
 *   "limits:<agent>", the same the status bar shows): a row a window, when it resets, a meter. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <yyjson.h>

#define USAGE_WAITING 64   /* accounts listed as not reported yet; past them not shown (a person has a few) */
#define USAGE_WINDOWS 8      /* a driver gives at most 8 (drv_claude.c); past them not shown */
#define USAGE_BAR_W 160.0f
#define SERIES 9             /* groups drawn apart, "the rest" included (uquery.c's SERIES_GROUPS + 1) */
#define LABEL_MAX 96
#define RANK_ROW 30.0f
#define RANK_ALL 30          /* rankings longer than this go in a list of their own that scrolls (virtualized) */
#define RANK_HIGH 420.0f
#define CHART_H 190.0f
#define XLABEL 12            /* a bucket's label ("23:00", "12-09", "2026-12") */
#define TILE_MIN 128.0f    /* a figure's tile at least this wide */
#define TILE_GAP 8.0f
#define HOLD 0.15            /* seconds the old figures stay while new ones are asked for (then placeholders) */

/* ---- the decoded answers ---- */

typedef struct { int64_t in, out, cr, cw, req, cost_n; double cost, hit; } sums;
typedef struct { char key[LABEL_MAX], name[LABEL_MAX]; sums s; } rank_row;

typedef struct {
    int64_t from, to;
    int bucket;                      /* 0 hour, 1 day, 2 week, 3 month */
    sums tot, prev;
    int ngroups;
    bool other;                      /* the last group is "the rest" */
    char group[SERIES][LABEL_MAX];
    int nb;
    int64_t t[KIT_BARS_MAX];
    int64_t v[KIT_BARS_MAX * SERIES];
    float hit[KIT_BARS_MAX];
    float hit_lo;                    /* the hit rate's scale: hit_lo..1 (a rate near the top keeps its shape) */
    char xlab[KIT_BARS_MAX][XLABEL]; /* each bucket's label, made once a version */
    int64_t gsum[SERIES];            /* each group's tokens over the range (the legend shows those with some) */
    rank_row *rank;
    int nrank, more;
    int state;
    int64_t done, total;
} stats;

typedef struct {
    int64_t from;
    int n;
    double v[KIT_HEAT_MAX];
    double q[4], max, total;
} heat;

static void take_sums(yyjson_val *o, sums *s) {
    s->in = yyjson_get_sint(yyjson_obj_get(o, "in"));
    s->out = yyjson_get_sint(yyjson_obj_get(o, "out"));
    s->cr = yyjson_get_sint(yyjson_obj_get(o, "cr"));
    s->cw = yyjson_get_sint(yyjson_obj_get(o, "cw"));
    s->req = yyjson_get_sint(yyjson_obj_get(o, "req"));
    s->cost_n = yyjson_get_sint(yyjson_obj_get(o, "cost_n"));
    s->cost = yyjson_get_num(yyjson_obj_get(o, "cost"));
    s->hit = yyjson_get_num(yyjson_obj_get(o, "hit"));
}

static void copy_str(char *dst, size_t cap, const char *s) { yb_snprintf(dst, cap, "%s", s ? s : ""); }

static void day_text(int64_t t, int bucket, char *out, size_t cap);

static void *stats_decode(const ui_res *r) {
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    if (!yyjson_is_obj(o)) { yyjson_doc_free(d); return NULL; }
    stats *s = calloc(1, sizeof *s);
    if (!s) abort();
    s->from = yyjson_get_sint(yyjson_obj_get(o, "from"));
    s->to = yyjson_get_sint(yyjson_obj_get(o, "to"));
    const char *b = yyjson_get_str(yyjson_obj_get(o, "bucket"));
    s->bucket = !b ? 1 : !strcmp(b, "hour") ? 0 : !strcmp(b, "week") ? 2 : !strcmp(b, "month") ? 3 : 1;
    take_sums(yyjson_obj_get(o, "totals"), &s->tot);
    take_sums(yyjson_obj_get(o, "prev"), &s->prev);
    yyjson_val *ix = yyjson_obj_get(o, "index");
    s->state = (int)yyjson_get_int(yyjson_obj_get(ix, "state"));
    s->done = yyjson_get_sint(yyjson_obj_get(ix, "done"));
    s->total = yyjson_get_sint(yyjson_obj_get(ix, "total"));
    size_t i, n;
    yyjson_val *e;
    yyjson_arr_foreach(yyjson_obj_get(o, "groups"), i, n, e) {
        if (s->ngroups >= SERIES) break;
        const char *name = yyjson_get_str(yyjson_obj_get(e, "name"));
        if (name && name[0] == '\x01') { s->other = true; copy_str(s->group[s->ngroups++], LABEL_MAX, TR(usage_other)); }
        else copy_str(s->group[s->ngroups++], LABEL_MAX, name && *name ? name : TR(usage_unknown));
    }
    yyjson_arr_foreach(yyjson_obj_get(o, "series"), i, n, e) {
        if (s->nb >= KIT_BARS_MAX) break;
        s->t[s->nb] = yyjson_get_sint(yyjson_obj_get(e, "t"));
        yyjson_val *v = yyjson_obj_get(e, "v");
        for (int g = 0; g < s->ngroups; g++) s->v[s->nb * s->ngroups + g] = yyjson_get_sint(yyjson_arr_get(v, (size_t)g));
        int64_t any = 0;
        for (int g = 0; g < s->ngroups; g++) any += s->v[s->nb * s->ngroups + g];
        s->hit[s->nb] = any > 0 ? (float)yyjson_get_num(yyjson_obj_get(e, "hit")) : -1;
        for (int g = 0; g < s->ngroups; g++) s->gsum[g] += s->v[s->nb * s->ngroups + g];
        s->nb++;
    }
    float lo = 1;
    for (int b = 0; b < s->nb; b++) {
        day_text(s->t[b], s->bucket, s->xlab[b], XLABEL);
        if (s->hit[b] >= 0 && s->hit[b] < lo) lo = s->hit[b];
    }
    s->hit_lo = floorf(lo * 10) / 10;   /* the tenth under the lowest: 0.95 -> 90..100% */
    if (s->hit_lo > 0.9f) s->hit_lo = 0.9f;
    if (s->hit_lo < 0) s->hit_lo = 0;
    yyjson_val *ra = yyjson_obj_get(o, "rank");
    s->nrank = (int)yyjson_arr_size(ra);
    s->rank = s->nrank ? calloc((size_t)s->nrank, sizeof *s->rank) : NULL;
    if (s->nrank && !s->rank) abort();
    int k = 0;
    yyjson_arr_foreach(ra, i, n, e) {
        const char *key = yyjson_get_str(yyjson_obj_get(e, "key")), *name = yyjson_get_str(yyjson_obj_get(e, "name"));
        copy_str(s->rank[k].key, LABEL_MAX, key);
        copy_str(s->rank[k].name, LABEL_MAX, name && *name ? name : TR(usage_unknown));
        take_sums(e, &s->rank[k].s);
        k++;
    }
    s->more = (int)yyjson_get_int(yyjson_obj_get(o, "more"));
    yyjson_doc_free(d);
    return s;
}

static void stats_free(void *p) {
    stats *s = p;
    if (s) free(s->rank);
    free(s);
}

static void *heat_decode(const ui_res *r) {
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    if (!yyjson_is_obj(o)) { yyjson_doc_free(d); return NULL; }
    heat *h = calloc(1, sizeof *h);
    if (!h) abort();
    h->from = yyjson_get_sint(yyjson_obj_get(o, "from"));
    size_t i, n;
    yyjson_val *e;
    yyjson_arr_foreach(yyjson_obj_get(o, "days"), i, n, e) { if (h->n < KIT_HEAT_MAX) h->v[h->n++] = yyjson_get_num(e); }
    for (int k = 0; k < 4; k++) h->q[k] = yyjson_get_num(yyjson_arr_get(yyjson_obj_get(o, "q"), (size_t)k));
    h->max = yyjson_get_num(yyjson_obj_get(o, "max"));
    h->total = yyjson_get_num(yyjson_obj_get(o, "total"));
    yyjson_doc_free(d);
    return h;
}

void ui_usage_kinds(void) {
    ui_res_kind_set(RK_USAGE, &(ui_res_kind){ .decode = stats_decode, .free_data = stats_free });
    ui_res_kind_set(RK_USAGE_HEAT, &(ui_res_kind){ .decode = heat_decode, .free_data = free });
}

/* ---- the page's state ---- */

static const char *const RANGES[] = { "day", "week", "month", "year", "all" };
static const char *const GROUPS[] = { "model", "src", "provider", "profile", "project" };
static const char *const SOURCES[] = { "", "claude", "codex", "omp", "opencode", "agy", "ycode" };

enum { R_DAY, R_WEEK, R_MONTH, R_YEAR, R_ALL, R_CUSTOM };

static struct {
    int part;                 /* 0 statistics, 1 quota */
    int range, back, group, source;   /* range: R_*; back: that many ranges before the one now is in (not R_CUSTOM) */
    cui_date_range custom;    /* R_CUSTOM: its first and last day, inclusive */
    char spec[160];
    const stats *shown;       /* (only within a frame: the resource's data) */
    double asked;             /* the spec changed: when (for the 150 ms hold) */
    int test_tiles, test_bars, test_rank, test_days;
    uint64_t last_frame;      /* the frame the page was drawn in last (a look for changed files when it is opened again) */
    int asks;                 /* self test: how many times it asked for that look */
} V = { .range = R_WEEK };

void ui_usage_test_stats(int *tiles, int *bars, int *rank, int *days) { *tiles = V.test_tiles; *bars = V.test_bars; *rank = V.test_rank; *days = V.test_days; }
void ui_usage_test_set(int range, int back, int group) { if (range >= 0) V.range = range, V.back = back; if (group >= 0) V.group = group; }
static int test_open_period;
static void preset_take(int k);
void ui_usage_test_period(int preset, bool open) { if (preset >= 0) preset_take(preset); test_open_period = open; }

/* ---- formatting ---- */

static void money(char *out, size_t cap, double usd) {
    if (usd >= 100) yb_snprintf(out, cap, "$%.0f", usd);
    else yb_snprintf(out, cap, "$%.2f", usd);
}

static void day_text(int64_t t, int bucket, char *out, size_t cap) {
    struct tm tm;
    yb_localtime(t, &tm);
    const char *f = bucket == 0 ? "%H:00" : bucket == 3 ? "%Y-%m" : "%m-%d";
    if (!strftime(out, cap, f, &tm)) out[0] = 0;
}

/* ---- the period: a preset (a day, week, month, year back from now, or all) or days picked ---- */

static int64_t day_start(cui_date d) {   /* a local day's first second */
    struct tm tm = { 0 };
    tm.tm_year = d.year - 1900;
    tm.tm_mon = d.month - 1;
    tm.tm_mday = d.day;
    tm.tm_isdst = -1;
    return (int64_t)mktime(&tm);
}

static cui_date date_of(int64_t t) {
    struct tm tm;
    yb_localtime(t, &tm);
    return (cui_date){ tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday };
}

static int today_days(void) { return cui_date_to_days(date_of((int64_t)time(NULL))); }

static void set_custom(int first, int last) {   /* days since 1970; one day is that day's range (its arrows go by days) */
    if (last < first) { int t = first; first = last; last = t; }
    int back = today_days() - first;
    if (first == last && back >= 0) { V.range = R_DAY; V.back = back; return; }
    V.range = R_CUSTOM;
    V.custom.start = cui_date_from_days(first);
    V.custom.end = cui_date_from_days(last);
}

static void range_text(const stats *s, char *out, size_t cap) {
    char x[32], y[32];
    if (V.range == R_ALL) { yb_snprintf(out, cap, "%s", TR(usage_range_all)); return; }
    if (V.range == R_CUSTOM) {   /* the year only when it is not this one */
        int year = date_of((int64_t)time(NULL)).year;
        const cui_date *a = &V.custom.start, *b = &V.custom.end;
        if (a->year == year && b->year == year) yb_snprintf(out, cap, "%02d-%02d – %02d-%02d", a->month, a->day, b->month, b->day);
        else yb_snprintf(out, cap, "%d-%02d-%02d – %d-%02d-%02d", a->year, a->month, a->day, b->year, b->month, b->day);
        return;
    }
    if (!s) { out[0] = 0; return; }
    struct tm a, b;
    yb_localtime(s->from, &a);
    yb_localtime(s->to - 1, &b);
    if (V.range == R_DAY) { strftime(x, sizeof x, "%Y-%m-%d", &a); yb_snprintf(out, cap, "%s", x); }
    else if (V.range == R_MONTH) { strftime(x, sizeof x, "%Y-%m", &a); yb_snprintf(out, cap, "%s", x); }
    else if (V.range == R_YEAR) { strftime(x, sizeof x, "%Y", &a); yb_snprintf(out, cap, "%s", x); }
    else { strftime(x, sizeof x, "%m-%d", &a); strftime(y, sizeof y, "%m-%d", &b); yb_snprintf(out, cap, "%s – %s", x, y); }
}

static void change_text(int64_t now, int64_t before, char *out, size_t cap, int *tone) {   /* "+12%" against the range before */
    *tone = KIT_TONE_DIM;
    out[0] = 0;
    if (V.range == R_ALL) return;
    if (before <= 0) { if (now > 0) yb_snprintf(out, cap, "%s", TR(usage_change_new)); return; }
    double pct = ((double)now - (double)before) * 100.0 / (double)before;
    TRF(out, cap, usage_change, TS("pct", pct >= 0 ? "+" : ""), TN("n", (long long)(pct >= 0 ? pct + 0.5 : pct - 0.5)));
}

/* ---- statistics ---- */

/* the presets of the period's popover, in its order */
enum { P_TODAY, P_YESTERDAY, P_7D, P_30D, P_90D, P_THIS_MONTH, P_LAST_MONTH, P_THIS_YEAR, P_ALLTIME, P_N };

static bool preset_is(int k) {
    int span = V.range == R_CUSTOM ? cui_date_to_days(V.custom.end) - cui_date_to_days(V.custom.start) + 1 : 0;
    bool to_today = V.range == R_CUSTOM && cui_date_to_days(V.custom.end) == today_days();
    switch (k) {
    case P_TODAY: return V.range == R_DAY && V.back == 0;
    case P_YESTERDAY: return V.range == R_DAY && V.back == 1;
    case P_7D: return to_today && span == 7;
    case P_30D: return to_today && span == 30;
    case P_90D: return to_today && span == 90;
    case P_THIS_MONTH: return V.range == R_MONTH && V.back == 0;
    case P_LAST_MONTH: return V.range == R_MONTH && V.back == 1;
    case P_THIS_YEAR: return V.range == R_YEAR && V.back == 0;
    default: return V.range == R_ALL;
    }
}

static void preset_take(int k) {
    int td = today_days();
    switch (k) {
    case P_TODAY: V.range = R_DAY; V.back = 0; break;
    case P_YESTERDAY: V.range = R_DAY; V.back = 1; break;
    case P_7D: set_custom(td - 6, td); break;
    case P_30D: set_custom(td - 29, td); break;
    case P_90D: set_custom(td - 89, td); break;
    case P_THIS_MONTH: V.range = R_MONTH; V.back = 0; break;
    case P_LAST_MONTH: V.range = R_MONTH; V.back = 1; break;
    case P_THIS_YEAR: V.range = R_YEAR; V.back = 0; break;
    default: V.range = R_ALL; V.back = 0; break;
    }
}

/* one row: the kind of period, the period itself (a click picks days or a preset) with its arrows, the agent, more */
static void controls(cui_ctx *ui, const stats *s) {
    const char *ranges[] = { TR(usage_range_day), TR(usage_range_week), TR(usage_range_month), TR(usage_range_year) };
    const char *sources[] = { TR(usage_source_all), "Claude Code", "Codex", "omp", "OpenCode", "Antigravity", TR(usage_source_direct) };
    cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER, .wrap = true) {
        int seg = V.range <= R_YEAR ? V.range : -1;   /* all time or days picked: no segment raised */
        if (kit_segmented(ui, "usage-range", ranges, 4, &seg)) { V.range = seg; V.back = 0; }
        cui_row(ui, .gap = 2, .align = CUI_ALIGN_CENTER) {
            bool arrows = V.range != R_ALL;
            if (arrows && kit_icon_button(ui, CUI_ICON_CHEVRON_LEFT, TR(usage_earlier))) {
                if (V.range == R_CUSTOM) {
                    int a = cui_date_to_days(V.custom.start), b = cui_date_to_days(V.custom.end), n = b - a + 1;
                    set_custom(a - n, b - n);
                } else V.back++;
            }
            char label[64];
            range_text(s, label, sizeof label);
            const char *pn[P_N] = { TR(usage_preset_today), TR(usage_preset_yesterday), TR(usage_preset_7d), TR(usage_preset_30d), TR(usage_preset_90d),
                                    TR(usage_preset_this_month), TR(usage_preset_last_month), TR(usage_preset_this_year), TR(usage_range_all) };
            kit_range_preset pr[P_N];
            for (int k = 0; k < P_N; k++) pr[k] = (kit_range_preset){ pn[k], preset_is(k) };
            cui_date_range shown = V.custom;   /* the months open on the period shown */
            if (V.range != R_CUSTOM && s && V.range != R_ALL) { shown.start = date_of(s->from); shown.end = date_of(s->to - 1); }
            if (test_open_period) { kit_date_range_open(ui, "usage-period"); test_open_period = 0; }
            int got = kit_date_range(ui, "usage-period", label, TR(usage_pick_range), &shown, pr, P_N);
            if (got >= 0 && got < P_N) preset_take(got);
            else if (got == P_N) set_custom(cui_date_to_days(shown.start), cui_date_to_days(shown.end));
            if (arrows) {
                bool later = V.range == R_CUSTOM ? cui_date_to_days(V.custom.end) < today_days() : V.back > 0;
                if (kit_icon_button_on(ui, CUI_ICON_CHEVRON_RIGHT, TR(usage_later), later)) {
                    if (V.range == R_CUSTOM) {
                        int a = cui_date_to_days(V.custom.start), b = cui_date_to_days(V.custom.end), n = b - a + 1;
                        set_custom(a + n, b + n);
                    } else V.back--;
                }
            }
        }
        cui_spacer(ui);
        kit_select(ui, "usage-source", sources, 7, &V.source, 100);   /* (narrow, "Antigravity" fits: the row fits a 900-wide window on one line) */
        kit_dropdown(ui, "usage-more", .icon = CUI_ICON_ELLIPSIS, .tip = TR(usage_more)) {
            if (kit_menu_item(ui, TR(usage_rebuild))) ui_cmd(CMD_USAGE, 0, 0, NULL, NULL, 1, 0);
        }
    }
}

static void hit_change(double now, double before, bool had, char *out, size_t cap, int *tone) {   /* "+0.4 pts" against the range before */
    *tone = KIT_TONE_DIM;
    out[0] = 0;
    if (V.range == R_ALL || !had) return;
    double pt = (now - before) * 100;
    char n[16];
    yb_snprintf(n, sizeof n, "%.1f", fabs(pt));
    TRF(out, cap, usage_change_pt, TS("pct", pt >= 0 ? "+" : "-"), TS("n", n));
}

/* five figures, each with its change on the range before; what else there is about one shows on hover */
static void tiles(cui_ctx *ui, const stats *s) {
    char v[5][48], note[5][96], tip[5][160];
    int tone[5];
    int64_t all = s->tot.in + s->tot.out + s->tot.cr + s->tot.cw, before = s->prev.in + s->prev.out + s->prev.cr + s->prev.cw;
    char a[32], b[32], c[32], d[32];
    kit_count_text(v[0], sizeof v[0], all);
    change_text(all, before, note[0], sizeof note[0], &tone[0]);
    kit_count_text(a, sizeof a, s->tot.in);
    kit_count_text(b, sizeof b, s->tot.out);
    kit_count_text(c, sizeof c, s->tot.cr);
    kit_count_text(d, sizeof d, s->tot.cw);
    TRF(tip[0], sizeof tip[0], usage_tip_total, TS("in", a), TS("out", b), TS("cr", c), TS("cw", d));
    kit_count_text(v[1], sizeof v[1], s->tot.in);
    change_text(s->tot.in, s->prev.in, note[1], sizeof note[1], &tone[1]);
    kit_count_text(a, sizeof a, s->tot.req);
    TRF(tip[1], sizeof tip[1], usage_requests, TS("n", a));
    kit_count_text(v[2], sizeof v[2], s->tot.out);
    change_text(s->tot.out, s->prev.out, note[2], sizeof note[2], &tone[2]);
    tip[2][0] = 0;
    yb_snprintf(v[3], sizeof v[3], "%.1f%%", s->tot.hit * 100);
    hit_change(s->tot.hit, s->prev.hit, s->prev.in + s->prev.cr > 0, note[3], sizeof note[3], &tone[3]);
    TRF(tip[3], sizeof tip[3], usage_cache_read, TS("n", c));
    money(v[4], sizeof v[4], s->tot.cost);
    if (s->tot.cost_n < s->tot.req) {   /* some had no price: said, and how many on hover */
        yb_snprintf(note[4], sizeof note[4], "%s", TR(usage_cost_partial));
        tone[4] = KIT_TONE_WARNING;
        TRF(tip[4], sizeof tip[4], usage_tip_cost_partial, TN("n", (long long)(s->tot.req - s->tot.cost_n)));
    } else {
        change_text((int64_t)(s->tot.cost * 100), (int64_t)(s->prev.cost * 100), note[4], sizeof note[4], &tone[4]);
        yb_snprintf(tip[4], sizeof tip[4], "%s", TR(usage_cost_api));
    }
    float trend[KIT_BARS_MAX];   /* the total a bucket, for the first tile's line */
    int nt = s->nb < 64 ? s->nb : 64;
    for (int bk = s->nb - nt, k = 0; bk < s->nb; bk++, k++) {
        int64_t sum = 0;
        for (int g = 0; g < s->ngroups; g++) sum += s->v[bk * s->ngroups + g];
        trend[k] = (float)sum;
    }
    const char *labels[5] = { TR(usage_total), TR(usage_input), TR(usage_output), TR(usage_hit), TR(usage_cost) };
    /* five across when each gets TILE_MIN, else as many as fit (a narrow window: two or three a row) */
    float w = cui_get_rect(ui, cui_make_id(ui, "usage-tiles")).w;
    int across = 5;
    while (across > 1 && w > 0 && (w - TILE_GAP * (across - 1)) / across < TILE_MIN) across--;
    if (across == 4) across = 3;   /* three and two, not four and one alone */
    float tw = w > 0 ? floorf((w - TILE_GAP * (across - 1)) / across) : TILE_MIN;
    cui_row(ui, .id = "usage-tiles", .width = CUI_FILL, .gap = TILE_GAP, .wrap = true) {
        for (int i = 0; i < 5; i++) {
            char id[16];
            yb_snprintf(id, sizeof id, "tile%d", i);
            kit_stat_tile(ui, id, labels[i], v[i], note[i], tone[i], tip[i], i == 0 ? trend : NULL, i == 0 ? nt : 0, tw);
        }
    }
    V.test_tiles = 5;
}

typedef struct { kit_color c; } swatch;
static void paint_swatch(cui_ctx *ui, cui_rect r, void *user) {
    const swatch *s = user;
    cui_draw_rect(ui, (cui_rect){ r.x, r.y + r.h / 2 - 4, 8, 8 }, CUI_CORNERS(2), kit_c(s->c));
}

static void legend(cui_ctx *ui, const stats *s) {   /* the groups with some tokens in the range (a group's color stays its own) */
    cui_row(ui, .width = CUI_FILL, .gap = 12, .wrap = true) {
        for (int g = 0; g < s->ngroups; g++) {
            if (s->gsum[g] <= 0) continue;
            cui_push_id_int(ui, g);
            cui_row(ui, .gap = 4, .align = CUI_ALIGN_CENTER) {
                swatch sw = { kit_series_color(s->other && g == s->ngroups - 1 ? -1 : g) };
                kit_painted(ui, "sw", CUI_PX(8), CUI_PX(14), paint_swatch, &sw, sizeof sw);
                cui_row(ui, .max_width = 220) { kit_text(ui, s->group[g], .small = true, .tone = KIT_TONE_MUTED, .nowrap = true); }   /* (a long name cut) */
            }
            cui_pop_id(ui);
        }
        cui_row(ui, .gap = 4, .align = CUI_ALIGN_CENTER) {
            swatch sw = { kit_pal()->warning };
            kit_painted(ui, "sw-hit", CUI_PX(8), CUI_PX(14), paint_swatch, &sw, sizeof sw);
            kit_text(ui, TR(usage_hit), .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);
        }
    }
}

static void chart(cui_ctx *ui, const stats *s) {
    char top[32] = "", rate[32];
    int64_t hi = 0;
    for (int b = 0; b < s->nb; b++) {
        int64_t sum = 0;
        for (int g = 0; g < s->ngroups; g++) sum += s->v[b * s->ngroups + g];
        if (sum > hi) hi = sum;
    }
    kit_count_text(top, sizeof top, hi);
    if (s->hit_lo > 0) yb_snprintf(rate, sizeof rate, "%.0f–100%%", s->hit_lo * 100);
    else yb_snprintf(rate, sizeof rate, "100%%");
    int64_t now = (int64_t)time(NULL);
    int future = 0;   /* the first bucket still to come (a period now is in) */
    if (s->nb && s->to > now)
        for (future = 0; future < s->nb && s->t[future] <= now; future++) {}
    kit_bars bars = { s->v, s->nb, s->ngroups, s->other, s->hit, s->hit_lo, rate, s->xlab[0], XLABEL, top, future };
    kit_chart_hit h = kit_bar_chart(ui, "usage-bars", &bars, CHART_H);
    V.test_bars = s->nb;
    if (h.hovered >= 0 && h.hovered < s->nb) {
        int64_t sum = 0;
        for (int g = 0; g < s->ngroups; g++) sum += s->v[h.hovered * s->ngroups + g];
        char tok[32], tip[160];
        kit_count_text(tok, sizeof tok, sum);
        TRF(tip, sizeof tip, usage_tip_bar, TS("when", s->xlab[h.hovered]), TS("n", tok), TN("hit", (long long)(s->hit[h.hovered] < 0 ? 0 : s->hit[h.hovered] * 100 + 0.5)));
        kit_tooltip_rect(ui, tip, 0, h.rect);
    }
    legend(ui, s);
}

/* the past year a day a cell, whatever the period above; a day clicked is shown above */
static void calendar(cui_ctx *ui, const char *filter) {
    char spec[96];
    yb_snprintf(spec, sizeof spec, "metric=tokens;days=371%s%s", filter[0] ? ";f.src=" : "", filter);
    const ui_res *r = ui_res_use((yc_rkey){ RK_USAGE_HEAT, 0, 0, spec }, YC_PRIO_VISIBLE);
    const heat *h = r->data;
    if (ui_res_wait(ui, r, "usage-heat-skel", 3, 24, 0) || !h) return;
    kit_heat k = { h->v, h->n, 0, { h->q[0], h->q[1], h->q[2], h->q[3] }, 0, { 0 }, { { 0 } } };
    struct tm tm;
    yb_localtime(h->from, &tm);
    k.first_wday = (tm.tm_wday + 6) % 7;
    int last_mon = -1;
    for (int i = 0; i < h->n && k.nmonths < 13; i++) {   /* a month's name over the week its first day is in */
        yb_localtime(h->from + (int64_t)i * 86400 + 43200, &tm);
        if (tm.tm_mon == last_mon) continue;
        last_mon = tm.tm_mon;
        if (i > 0 && tm.tm_mday > 7) continue;
        k.month_col[k.nmonths] = (i + k.first_wday) / 7;
        if (tm.tm_mon == 0) yb_snprintf(k.month[k.nmonths], sizeof k.month[0], "%d", tm.tm_year + 1900);
        else yb_snprintf(k.month[k.nmonths], sizeof k.month[0], "%s", kit_tr_month_short(tm.tm_mon));
        k.nmonths++;
    }
    kit_chart_hit hit = kit_heatmap(ui, "usage-heat", &k);
    V.test_days = h->n;
    if (hit.hovered >= 0) {
        char when[32], tok[32], tip[96];
        int64_t t = h->from + (int64_t)hit.hovered * 86400 + 43200;
        yb_localtime(t, &tm);
        strftime(when, sizeof when, "%Y-%m-%d", &tm);
        kit_count_text(tok, sizeof tok, (long long)h->v[hit.hovered]);
        TRF(tip, sizeof tip, usage_tip_day, TS("when", when), TS("n", tok));
        kit_tooltip_rect(ui, tip, 0, hit.rect);
        cui_set_cursor(ui, CUI_CURSOR_HAND);
        if (hit.clicked) { int d = cui_date_to_days(date_of(t)); set_custom(d, d); }
    }
}

typedef struct { float share; kit_color c; } share_paint;
static void paint_share(cui_ctx *ui, cui_rect r, void *user) {
    const share_paint *s = user;
    cui_draw_rect(ui, (cui_rect){ r.x, r.y + r.h / 2 - 3, r.w, 6 }, CUI_CORNERS(3), kit_c(kit_pal()->border));
    if (s->share > 0) cui_draw_rect(ui, (cui_rect){ r.x, r.y + r.h / 2 - 3, fmaxf(2, r.w * s->share), 6 }, CUI_CORNERS(3), kit_c(s->c));
}

#define COL_W 64.0f
#define SHARE_W 60.0f
#define NAME_MIN 110.0f
enum { C_REQ, C_IN, C_OUT, C_CR, C_HIT, C_COST, C_SHARE, C_N };
static const int COL_PRIORITY[C_N] = { C_COST, C_HIT, C_REQ, C_IN, C_OUT, C_CR, C_SHARE };   /* kept as the width allows, in this order */

static void rank_cell(cui_ctx *ui, const char *text, bool head) {
    cui_row(ui, .width = CUI_PX(COL_W), .align = CUI_ALIGN_CENTER) {
        cui_spacer(ui);
        kit_text(ui, text, .small = true, .mono = !head, .nowrap = true, .tone = head ? KIT_TONE_DIM : KIT_TONE_TEXT);
    }
}

/* which columns fit the ranking's width (last frame's): a narrow window keeps the cost and the hit rate, the rest
 * as there is room, never wider than it is (no row pushing the page past its edge) */
static void columns_for(float w, bool show[C_N]) {
    memset(show, 0, sizeof(bool) * C_N);
    float room = (w > 0 ? w : 600) - NAME_MIN - 30;
    for (int k = 0; k < C_N; k++) {
        float need = (COL_PRIORITY[k] == C_SHARE ? SHARE_W : COL_W) + 6;
        if (room < need) break;
        show[COL_PRIORITY[k]] = true;
        room -= need;
    }
}

static void rank_line(cui_ctx *ui, const stats *s, int i, int64_t all, const bool show[C_N]) {
    const rank_row *r = &s->rank[i];
    cui_push_id_int(ui, i);
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(RANK_ROW), .align = CUI_ALIGN_CENTER, .gap = 6) {
        swatch sw = { kit_series_color(i < s->ngroups - (s->other ? 1 : 0) ? i : -1) };
        kit_painted(ui, "sw", CUI_PX(8), CUI_PX(14), paint_swatch, &sw, sizeof sw);
        cui_row(ui, .width = CUI_FILL) { kit_text(ui, r->name, .small = true, .nowrap = true); }
        char a[32];
        if (show[C_REQ]) { kit_count_text(a, sizeof a, r->s.req); rank_cell(ui, a, false); }
        if (show[C_IN]) { kit_count_text(a, sizeof a, r->s.in); rank_cell(ui, a, false); }
        if (show[C_OUT]) { kit_count_text(a, sizeof a, r->s.out); rank_cell(ui, a, false); }
        if (show[C_CR]) { kit_count_text(a, sizeof a, r->s.cr); rank_cell(ui, a, false); }
        if (show[C_HIT]) { yb_snprintf(a, sizeof a, "%.0f%%", r->s.hit * 100); rank_cell(ui, a, false); }
        if (show[C_COST]) {
            if (r->s.cost_n) money(a, sizeof a, r->s.cost);
            else yb_snprintf(a, sizeof a, "—");
            rank_cell(ui, a, false);
        }
        if (show[C_SHARE]) {
            int64_t mine = r->s.in + r->s.out + r->s.cr + r->s.cw;
            share_paint sp = { all > 0 ? (float)((double)mine / (double)all) : 0, sw.c };
            kit_painted(ui, "share", CUI_PX(SHARE_W), CUI_PX(14), paint_share, &sp, sizeof sp);
        }
    }
    cui_pop_id(ui);
}

static void ranking(cui_ctx *ui, const stats *s) {
    int64_t all = s->tot.in + s->tot.out + s->tot.cr + s->tot.cw;
    bool show[C_N];
    columns_for(cui_get_rect(ui, cui_make_id(ui, "usage-rank-box")).w, show);
    cui_column(ui, .id = "usage-rank-box", .width = CUI_FILL) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(24), .align = CUI_ALIGN_CENTER, .gap = 6) {
            cui_gap(ui, 8);
            const char *groups[] = { TR(usage_group_model), TR(usage_group_src), TR(usage_group_provider), TR(usage_group_profile), TR(usage_group_project) };
            cui_row(ui, .width = CUI_FILL) { kit_text(ui, groups[V.group], .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
            if (show[C_REQ]) rank_cell(ui, TR(usage_col_req), true);
            if (show[C_IN]) rank_cell(ui, TR(usage_input), true);
            if (show[C_OUT]) rank_cell(ui, TR(usage_output), true);
            if (show[C_CR]) rank_cell(ui, TR(usage_col_cr), true);
            if (show[C_HIT]) rank_cell(ui, TR(usage_hit), true);
            if (show[C_COST]) rank_cell(ui, TR(usage_cost), true);
            if (show[C_SHARE]) cui_gap(ui, SHARE_W);
        }
        kit_separator(ui);
        V.test_rank = s->nrank;
        if (!s->nrank) kit_text(ui, TR(usage_none), .small = true, .tone = KIT_TONE_DIM);
        else if (s->nrank <= RANK_ALL) {
            for (int i = 0; i < s->nrank; i++) rank_line(ui, s, i, all, show);
        } else {   /* hundreds of projects: only the rows in view */
            float h = (float)s->nrank * RANK_ROW;
            if (h > RANK_HIGH) h = RANK_HIGH;
            int first = 0, last = 0;
            cui_virtual_list(ui, "usage-rank", s->nrank, RANK_ROW, CUI_PX(h), &first, &last) {
                for (int i = first; i < last; i++) rank_line(ui, s, i, all, show);
            }
        }
        if (s->more) { char m[64]; TRF(m, sizeof m, usage_more_rows, TN("n", s->more)); kit_text(ui, m, .small = true, .tone = KIT_TONE_DIM); }
    }
}

static void progress(cui_ctx *ui, const stats *s) {
    if (!s || s->state != 2 || s->total <= 0) return;   /* (indexing; a look for changed files is quick, not shown) */
    char done[32], total[32], line[160];
    bool gb = s->total >= 1000000000;   /* GB, or MB for a small one */
    yb_snprintf(done, sizeof done, gb ? "%.1f GB" : "%.0f MB", (double)s->done / (gb ? 1e9 : 1e6));
    yb_snprintf(total, sizeof total, gb ? "%.1f GB" : "%.0f MB", (double)s->total / (gb ? 1e9 : 1e6));
    TRF(line, sizeof line, usage_indexing, TS("done", done), TS("total", total));
    cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {   /* reading the logs: many files */
        kit_loader(ui, KIT_LOADER_GRID, 12);
        kit_shimmer(ui, line);
    }
}

static void statistics(cui_ctx *ui) {
    const char *filter = SOURCES[V.source < 0 || V.source > 6 ? 0 : V.source];
    char spec[160];
    if (V.range == R_CUSTOM)   /* days picked: their local midnights (the core's custom range; its buckets by the span) */
        yb_snprintf(spec, sizeof spec, "range=custom;from=%lld;to=%lld;group=%s%s%s", (long long)day_start(V.custom.start),
                    (long long)day_start(cui_date_from_days(cui_date_to_days(V.custom.end) + 1)), GROUPS[V.group], filter[0] ? ";f.src=" : "", filter);
    else yb_snprintf(spec, sizeof spec, "range=%s;back=%d;group=%s%s%s", RANGES[V.range < R_CUSTOM ? V.range : R_WEEK], V.back, GROUPS[V.group], filter[0] ? ";f.src=" : "", filter);
    if (strcmp(spec, V.spec)) { yb_snprintf(V.spec, sizeof V.spec, "%s", spec); V.asked = yb_now(); }
    const ui_res *r = ui_res_use((yc_rkey){ RK_USAGE, 0, 0, spec }, YC_PRIO_VISIBLE);
    const stats *s = r->data;
    /* the figures of the spec before, a moment, while the new ones come (no blank frame, no flash) */
    static uint64_t held_ver;
    static char held_spec[160];
    const stats *held = NULL;
    if (!s && held_spec[0] && yb_now() - V.asked < HOLD) {
        const ui_res *o = ui_res_peek((yc_rkey){ RK_USAGE, 0, 0, held_spec });
        if (o && o->ver == held_ver) held = o->data;
    }
    if (s) { yb_snprintf(held_spec, sizeof held_spec, "%s", spec); held_ver = r->ver; }
    const stats *show = s ? s : held;
    controls(ui, show);
    cui_gap(ui, 10);
    progress(ui, show);
    if (!show && ui_res_failed(ui, r, "usage-failed")) return;
    if (!show) {   /* nothing yet: placeholders in the shape of what comes */
        kit_skeleton_box(ui, "usage-skel-tiles", CUI_FILL, CUI_PX(84), KIT_SKELETON_TEXT, 20, KIT_AT_ONCE(r->loading_since));
        cui_gap(ui, 12);
        kit_skeleton_box(ui, "usage-skel-chart", CUI_FILL, CUI_PX(CHART_H), KIT_SKELETON_TEXT, 24, KIT_AT_ONCE(r->loading_since));
        return;
    }
    float in = cui_animate_ease(ui, cui_make_id(ui, "usage-fade"), s ? 1.0f : 0.6f, 0.15f);   /* the new figures fade in */
    const char *groups[] = { TR(usage_group_model), TR(usage_group_src), TR(usage_group_provider), TR(usage_group_profile), TR(usage_group_project) };
    cui_column(ui, .width = CUI_FILL, .opacity = in) {
        tiles(ui, show);
        cui_gap(ui, 14);
        kit_section_head_begin(ui, TR(usage_trend));
        kit_select(ui, "usage-group", groups, 5, &V.group, 110);   /* (the trend's stacks and the ranking's rows) */
        kit_section_head_end(ui);
        cui_column(ui, .width = CUI_FILL, .pad = 12, .gap = 8) { chart(ui, show); }
        kit_section_end(ui);
        cui_gap(ui, 14);
        kit_section(ui, TR(usage_ranking)) {
            cui_column(ui, .width = CUI_FILL, .pad_x = 6, .pad_y = 6) { ranking(ui, show); }
        }
        cui_gap(ui, 14);
        kit_section_head_begin(ui, TR(usage_calendar));
        kit_text(ui, TR(usage_calendar_note), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        kit_section_head_end(ui);
        cui_column(ui, .width = CUI_FILL, .pad = 12) { calendar(ui, filter); }
        kit_section_end(ui);
    }
}

/* ---- quota ---- */

void ui_quota_money(double amount, const char *currency, char *out, size_t cap) {
    const char *c = currency ? currency : "USD";
    if (!strcmp(c, "CNY")) yb_snprintf(out, cap, "\xc2\xa5%.2f", amount);
    else if (!strcmp(c, "USD")) yb_snprintf(out, cap, "$%.2f", amount);
    else yb_snprintf(out, cap, "%.2f %s", amount, c);
}


/* "week Gemini Models" (a window of a part of the plan: a model, a group, an account): "Weekly · Gemini Models" */
static bool scoped_name(const char *name, char *out, size_t cap) {
    const char *sp = strchr(name, ' ');
    if (!sp || !sp[1]) return false;
    char base[24];
    size_t n = (size_t)(sp - name);
    if (n >= sizeof base) return false;
    memcpy(base, name, n);
    base[n] = 0;
    if (strcmp(base, "5h") && strcmp(base, "week") && strcmp(base, "day") && strcmp(base, "month")) return false;
    char b[64];
    ui_quota_window_name(base, b, sizeof b);
    yb_snprintf(out, cap, "%s \xc2\xb7 %s", b, sp + 1);
    return true;
}

void ui_quota_window_name(const char *name, char *out, size_t cap) {
    if (scoped_name(name, out, cap)) return;
    if (!strcmp(name, "5h")) yb_snprintf(out, cap, "%s", TR(usage_window_5h));
    else if (!strcmp(name, "week")) yb_snprintf(out, cap, "%s", TR(usage_window_week));
    else if (!strcmp(name, "day")) yb_snprintf(out, cap, "%s", TR(usage_window_day));
    else if (!strcmp(name, "month")) yb_snprintf(out, cap, "%s", TR(usage_window_month));
    else if (!strcmp(name, "mcp")) yb_snprintf(out, cap, "%s", TR(usage_window_mcp));
    else if (!strcmp(name, "quota") || !strcmp(name, "limit") || !strcmp(name, "used") || !strcmp(name, "plan")) yb_snprintf(out, cap, "%s", TR(usage_window_quota));
    else TRF(out, cap, usage_window_other, TS("name", name));
}

static void reset_text(long long resets, char *out, size_t cap) {   /* "Resets in 2 h 13 min (14:30)"; past or unknown: "" */
    time_t now = time(NULL);
    out[0] = 0;
    if (resets <= (long long)now) return;
    long long left = resets - (long long)now;
    struct tm tm;
    yb_localtime(resets, &tm);
    char clock[32];
    if (left < 86400) strftime(clock, sizeof clock, "%H:%M", &tm);
    else strftime(clock, sizeof clock, "%m-%d %H:%M", &tm);
    if (left >= 86400) TRF(out, cap, usage_resets_days, TN("d", (int)(left / 86400)), TN("h", (int)(left % 86400 / 3600)), TS("at", clock));
    else if (left >= 3600) TRF(out, cap, usage_resets_hours, TN("h", (int)(left / 3600)), TN("m", (int)(left % 3600 / 60)), TS("at", clock));
    else TRF(out, cap, usage_resets_minutes, TN("m", (int)((left + 59) / 60)), TS("at", clock));
}

static int shown_agents, shown_windows, shown_balances;   /* self test */
static int shown_auth, shown_transient, shown_cli, shown_cli_errors;
void ui_usage_test(int *agents, int *windows) { *agents = shown_agents; *windows = shown_windows; }
void ui_usage_test_cli(int *answered, int *errors) { *answered = shown_cli; *errors = shown_cli_errors; }
void ui_usage_test_quota(int *agents, int *windows, int *balances, int *auth, int *transient) { *agents = shown_agents; *windows = shown_windows; *balances = shown_balances; *auth = shown_auth; *transient = shown_transient; }

static void amount_text(double v, const char *unit, char *out, size_t cap) {
    if (!unit || !strcmp(unit, "percent")) yb_snprintf(out, cap, "%.0f%%", v);
    else if (!strcmp(unit, "USD") || !strcmp(unit, "CNY")) ui_quota_money(v, unit, out, cap);
    else if (v >= 1000) kit_count_text(out, cap, (long long)v);
    else yb_snprintf(out, cap, "%.0f", v);
}

static void window_row(cui_ctx *ui, yyjson_val *w, int k) {
    double pct = yyjson_get_num(yyjson_obj_get(w, "used_pct")), used = yyjson_get_num(yyjson_obj_get(w, "used")), limit = yyjson_get_num(yyjson_obj_get(w, "limit"));
    const char *unit = yyjson_get_str(yyjson_obj_get(w, "unit"));
    char title[64], desc[96], right[64];
    ui_quota_window_name(yyjson_get_str(yyjson_obj_get(w, "name")), title, sizeof title);
    reset_text((long long)yyjson_get_sint(yyjson_obj_get(w, "resets")), desc, sizeof desc);
    if (used >= 0 && limit > 0 && unit && strcmp(unit, "percent")) {   /* "$3.20 / $20.00" */
        char a[32], b[32];
        amount_text(used, unit, a, sizeof a);
        amount_text(limit, unit, b, sizeof b);
        yb_snprintf(right, sizeof right, "%s / %s", a, b);
    } else if (pct >= 0) yb_snprintf(right, sizeof right, "%.0f%%", pct);
    else amount_text(used, unit, right, sizeof right);   /* spent, no limit */
    cui_push_id_int(ui, k);
    kit_setting_begin_ex(ui, "window", title, &(kit_setting_opts){ .description = desc[0] ? desc : NULL });
    cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
        if (pct >= 0) kit_meter(ui, "bar", (float)pct / 100.0f, USAGE_BAR_W);
        kit_text(ui, right, .small = true, .mono = true, .nowrap = true, .tone = pct >= KIT_METER_WARN * 100 ? KIT_TONE_WARNING : KIT_TONE_TEXT);
    }
    kit_setting_end(ui);
    cui_pop_id(ui);
}

static void error_line(cui_ctx *ui, yyjson_val *er, int64_t at) {
    const char *kind = yyjson_get_str(yyjson_obj_get(er, "kind")), *text = yyjson_get_str(yyjson_obj_get(er, "text"));
    char line[320], when[32] = "";
    if (at > 0) { struct tm tm; yb_localtime(at, &tm); strftime(when, sizeof when, "%m-%d %H:%M", &tm); }
    if (!kind) return;
    shown_auth += !strcmp(kind, "auth");
    shown_transient += !strcmp(kind, "transient");
    if (!strcmp(kind, "auth")) TRF(line, sizeof line, usage_quota_auth, TS("text", text ? text : ""));
    else if (!strcmp(kind, "api")) yb_snprintf(line, sizeof line, "%s", TR(usage_quota_api));
    else if (!strcmp(kind, "spent")) yb_snprintf(line, sizeof line, "%s", TR(usage_quota_spent));
    else if (!strcmp(kind, "unsupported")) yb_snprintf(line, sizeof line, "%s", TR(usage_quota_unsupported));
    else if (!strcmp(kind, "need_cred")) TRF(line, sizeof line, usage_quota_need_cred, TS("text", text ? text : ""));
    else if (!strcmp(kind, "shape")) TRF(line, sizeof line, usage_quota_shape, TS("text", text ? text : ""));
    else if (when[0]) TRF(line, sizeof line, usage_quota_stale, TS("at", when), TS("text", text ? text : ""));
    else TRF(line, sizeof line, usage_quota_failed, TS("text", text ? text : ""));
    kit_section_note(ui, line);
}

/* a profile's section: its plan's windows, its balance, when it ends; why there is nothing */
static bool profile_quota(cui_ctx *ui, const ui_agent *ag, int a, bool *waiting) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_QUOTA, 0, 0, ag->id }, YC_PRIO_VISIBLE);
    yyjson_doc *d = r->blob && r->n ? yyjson_read(r->blob, r->n, 0) : NULL;   /* (a few profiles: parsed as drawn) */
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *source = yyjson_get_str(yyjson_obj_get(o, "source"));
    if (!d || (source && !strcmp(source, "none"))) { yyjson_doc_free(d); return false; }
    if (yyjson_get_bool(yyjson_obj_get(o, "waiting"))) { yyjson_doc_free(d); *waiting = true; return false; }   /* (together, after) */
    shown_cli += source && !strcmp(source, "cli") && yyjson_arr_size(yyjson_obj_get(o, "windows")) > 0;
    char title[160];
    const char *plan = yyjson_get_str(yyjson_obj_get(o, "plan"));
    yb_snprintf(title, sizeof title, "%s%s%s", ag->name ? ag->name : ag->id, plan ? " \xc2\xb7 " : "", plan ? plan : "");
    cui_push_id_int(ui, a);
    kit_section(ui, title) {
        int rows = 0;
        size_t i, n;
        yyjson_val *w;
        yyjson_arr_foreach(yyjson_obj_get(o, "windows"), i, n, w) { if (rows < USAGE_WINDOWS) window_row(ui, w, rows++); }
        shown_windows += rows;
        yyjson_arr_foreach(yyjson_obj_get(o, "balance"), i, n, w) {
            const char *kind = yyjson_get_str(yyjson_obj_get(w, "kind"));
            char amount[48];
            ui_quota_money(yyjson_get_num(yyjson_obj_get(w, "amount")), yyjson_get_str(yyjson_obj_get(w, "currency")), amount, sizeof amount);
            cui_push_id_int(ui, 100 + (int)i);
            kit_setting_begin_ex(ui, "balance", kind && !strcmp(kind, "voucher") ? TR(usage_balance_voucher) : kind && !strcmp(kind, "wallet") ? TR(usage_balance_wallet)
                                                : kind && !strcmp(kind, "quota") ? TR(usage_balance_quota) : TR(usage_balance), &(kit_setting_opts){ 0 });
            kit_text(ui, amount, .mono = true, .nowrap = true);
            kit_setting_end(ui);
            cui_pop_id(ui);
            rows++;
            shown_balances++;
        }
        int64_t expires = yyjson_get_sint(yyjson_obj_get(o, "expires"));
        if (expires > 0) {
            char when[32];
            struct tm tm;
            yb_localtime(expires, &tm);
            strftime(when, sizeof when, "%Y-%m-%d", &tm);
            kit_setting_begin_ex(ui, "expires", TR(usage_expires), &(kit_setting_opts){ 0 });
            kit_text(ui, when, .small = true, .nowrap = true, .tone = KIT_TONE_MUTED);
            kit_setting_end(ui);
            rows++;
        }
        yyjson_val *er = yyjson_obj_get(o, "error");
        if (yyjson_get_bool(yyjson_obj_get(o, "asking")) && !rows) kit_skeleton(ui, "quota-skel", 2, 28, 14, KIT_AT_ONCE(r->loading_since));
        else if (!rows && !er) kit_setting_empty(ui, TR(usage_quota_empty));
        if (er) { error_line(ui, er, yyjson_get_sint(yyjson_obj_get(o, "at"))); shown_cli_errors += source && !strcmp(source, "cli"); }
        else if (source && !strcmp(source, "session") && rows) kit_section_note(ui, TR(usage_about));
    }
    cui_pop_id(ui);
    cui_gap(ui, 16);
    yyjson_doc_free(d);
    return true;
}

static void quota(cui_ctx *ui) {
    shown_agents = shown_windows = shown_balances = shown_auth = shown_transient = shown_cli = shown_cli_errors = 0;
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
        kit_text(ui, TR(usage_quota_about), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        if (kit_button(ui, "quota-refresh", TR(usage_quota_refresh), KIT_BUTTON_GHOST, true)) ui_cmd(CMD_QUOTA, 0, 0, "", NULL, 0, 0);
    }
    cui_gap(ui, 12);
    int waiting[USAGE_WAITING], nwaiting = 0;
    for (int pass = 0; pass < 2; pass++)   /* the CLIs' own accounts first, then the providers */
        for (int a = 0; a < M.nagents; a++) {
            const ui_agent *ag = &M.agents[a];
            if (ag->disabled || (pass == 0) != !ag->url) continue;
            if (!ag->url && !ag->available) continue;   /* (a CLI not installed; one with no way to tell: its RK_QUOTA's source is none) */
            bool wait = false;
            if (profile_quota(ui, ag, a, &wait)) shown_agents++;
            else if (wait && nwaiting < USAGE_WAITING) waiting[nwaiting++] = a;
        }
    if (nwaiting) {   /* the accounts whose sessions said nothing yet: a row each in one section, why under it once */
        kit_section(ui, TR(usage_group_waiting)) {
            for (int k = 0; k < nwaiting; k++) {
                const ui_agent *ag = &M.agents[waiting[k]];
                cui_push_id_int(ui, 10000 + waiting[k]);
                kit_setting_begin_ex(ui, "waiting", ag->name ? ag->name : ag->id, &(kit_setting_opts){ 0 });
                kit_text(ui, TR(usage_waiting), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                kit_setting_end(ui);
                cui_pop_id(ui);
            }
            kit_section_note(ui, TR(usage_waiting_note));
        }
        shown_agents += nwaiting;
    }
    if (!shown_agents) kit_section(ui, NULL) { kit_setting_empty(ui, TR(usage_no_agents)); }
}

/* a profile's quota in a few words ("5h 20% · Weekly 85%", "¥86.20"), for the provider cards; "" none. Made again only
 * when its answer's version changes (a small table of the profiles shown) */
#define SUMMARY_CACHE 32
void ui_quota_summary_of(const char *json, size_t len, char *out, size_t cap) {
    out[0] = 0;
    yyjson_doc *d = json ? yyjson_read(json, len, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d), *w;
    size_t i, n, at = 0;
    yyjson_arr_foreach(yyjson_obj_get(o, "windows"), i, n, w) {
        double pct = yyjson_get_num(yyjson_obj_get(w, "used_pct"));
        const char *name = yyjson_get_str(yyjson_obj_get(w, "name"));
        if (pct < 0 || !name || i >= 3 || at >= cap) continue;
        char nm[48];
        if (!strcmp(name, "quota") || !strcmp(name, "limit") || !strcmp(name, "used") || !strcmp(name, "plan")) {   /* the one, no name of its own */
            char pc[16];
            yb_snprintf(pc, sizeof pc, "%.0f", pct);
            TRF(nm, sizeof nm, usage_window_quota_used, TS("pct", pc));
            at += (size_t)yb_snprintf(out + at, cap - at, "%s%s", at ? " \xc2\xb7 " : "", nm);
            continue;
        }
        ui_quota_window_name(name, nm, sizeof nm);
        at += (size_t)yb_snprintf(out + at, cap - at, "%s%s %.0f%%", at ? " \xc2\xb7 " : "", nm, pct);
    }
    yyjson_val *b0 = yyjson_arr_get(yyjson_obj_get(o, "balance"), 0);
    if (b0 && at < cap) {
        char m[48];
        ui_quota_money(yyjson_get_num(yyjson_obj_get(b0, "amount")), yyjson_get_str(yyjson_obj_get(b0, "currency")), m, sizeof m);
        yb_snprintf(out + at, cap - at, "%s%s", at ? " \xc2\xb7 " : "", m);
    }
    yyjson_doc_free(d);
}

const char *ui_quota_summary(const char *agent) {
    static struct { char id[96]; uint64_t ver; char text[96]; } cache[SUMMARY_CACHE];
    static int next;
    const ui_res *r = ui_res_use((yc_rkey){ RK_QUOTA, 0, 0, (char *)agent }, YC_PRIO_PREFETCH);
    for (int i = 0; i < SUMMARY_CACHE; i++)
        if (cache[i].ver && cache[i].ver == r->ver && !strcmp(cache[i].id, agent)) return cache[i].text;
    if (!r->ver || !r->blob) return "";
    int k = next;
    next = (next + 1) % SUMMARY_CACHE;
    yb_snprintf(cache[k].id, sizeof cache[k].id, "%s", agent);
    cache[k].ver = r->ver;
    cache[k].text[0] = 0;
    ui_quota_summary_of(r->blob, r->n, cache[k].text, sizeof cache[k].text);
    return cache[k].text;
}

/* ---- the page ---- */

void ui_usage_page_part(int part) { V.part = part; }
int ui_usage_test_asks(void) { return V.asks; }

void ui_usage_page(cui_ctx *ui) {
    uint64_t f = cui_frame_count(ui);   /* (frames, not seconds: a window at rest draws none, and the mouse moving again is no opening) */
    if (!V.last_frame || f - V.last_frame > 2) { ui_cmd(CMD_USAGE, 0, 0, NULL, NULL, 0, 0); V.asks++; }   /* opened (again): the index looks for changed files */
    V.last_frame = f;
    const char *parts[] = { TR(usage_part_stats), TR(usage_part_quota) };
    kit_segmented(ui, "usage-part", parts, 2, &V.part);
    cui_gap(ui, 14);
    float in = cui_animate_ease(ui, cui_make_id(ui, V.part ? "usage-in-q" : "usage-in-s"), 1.0f, 0.15f);   /* the part switched to fades in */
    cui_column(ui, .width = CUI_FILL, .opacity = in) {
        if (V.part) quota(ui);
        else statistics(ui);
    }
}
