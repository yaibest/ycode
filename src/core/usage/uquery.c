/* The usage statistics' queries (usage.h; docs/design/product/usage.md Q6): RK_USAGE and RK_USAGE_HEAT from the hourly
 * sums, on the pool with a read connection of their own. Days, weeks and months are the local ones (each hour at its
 * own offset, so a summer-time change falls right).
 *
 * RK_USAGE's path, "key=value" parts by ";":
 *   range=day|week|month|year|all|custom   (custom: from=, to= Unix seconds)   back=N   (N ranges before this one)
 *   bucket=hour|day|week|month   (default: day -> hour, week and month -> day, year -> week, all -> month)
 *   group=model|src|provider|profile|project   (default model)
 *   f.<dimension>=<name>   only that one (any of the five)
 * Its answer: {from, to, bucket, totals, prev, groups: [{key, name}], series: [{t, v: [tokens a group], hit}],
 *              rank: [{key, name, in, out, cr, cw, req, cost, cost_n}], more, index: {state, done, total}}
 * (tokens: in + out + cr + cw; cost in US dollars, cost_n the requests it covers; hit = cr / (in + cr + cw)).
 * RK_USAGE_HEAT's path: metric=tokens|cost|req; days=N (default 371: 53 weeks); f.<dimension>=<name>.
 * Its answer: {from (a local day's start), days: [values], max, total, q: [the four thresholds of five levels]} */
#include "core/usage/usage.h"
#include "base/util.h"
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

enum { G_MODEL = 0, G_SRC, G_PROVIDER, G_PROFILE, G_PROJECT, G_N };
static const char *const G_NAMES[G_N] = { "model", "src", "provider", "profile", "project" };
static const char *const G_COLS[G_N] = { "model", "src", "provider", "profile", "project" };
static const int G_KIND[G_N] = { 1, 0, 2, 3, 4 };   /* udb.c's dims kinds (src has none) */
static const int G_COLUMN[G_N] = { 2, 1, 3, 4, 5 };   /* each group's column in select_rows' rows */
enum { B_HOUR = 0, B_DAY, B_WEEK, B_MONTH };
#define SERIES_GROUPS 8   /* groups drawn apart in the series; the rest are "other" */

typedef struct { int64_t in, out, cr, cw, req, cost, cost_n; } sums;

static void add(sums *s, sqlite3_stmt *st) {
    s->in += sqlite3_column_int64(st, 6);
    s->out += sqlite3_column_int64(st, 7);
    s->cr += sqlite3_column_int64(st, 8);
    s->cw += sqlite3_column_int64(st, 9) + sqlite3_column_int64(st, 10);
    s->req += sqlite3_column_int64(st, 11);
    s->cost += sqlite3_column_int64(st, 12);
    s->cost_n += sqlite3_column_int64(st, 13);
}

static int64_t tokens(const sums *s) { return s->in + s->out + s->cr + s->cw; }

static double hit(const sums *s) {
    int64_t den = s->in + s->cr + s->cw;
    return den > 0 ? (double)s->cr / (double)den : 0;
}

static void put_sums(yyjson_mut_doc *d, yyjson_mut_val *o, const sums *s) {
    yyjson_mut_obj_add_int(d, o, "in", s->in);
    yyjson_mut_obj_add_int(d, o, "out", s->out);
    yyjson_mut_obj_add_int(d, o, "cr", s->cr);
    yyjson_mut_obj_add_int(d, o, "cw", s->cw);
    yyjson_mut_obj_add_int(d, o, "req", s->req);
    yyjson_mut_obj_add_real(d, o, "cost", (double)s->cost / 1e6);
    yyjson_mut_obj_add_int(d, o, "cost_n", s->cost_n);
    yyjson_mut_obj_add_real(d, o, "hit", hit(s));
}

/* ---- the spec ---- */

typedef struct {
    char range[16];
    int back, bucket, group;
    int64_t from, to;
    char *filter[G_N];   /* names, NULL none */
    char metric[16];
    int days;
} spec;

static void spec_free(spec *s) { for (int i = 0; i < G_N; i++) free(s->filter[i]); }

static void parse_spec(const char *text, spec *s) {
    memset(s, 0, sizeof *s);
    strcpy(s->range, "week");
    strcpy(s->metric, "tokens");
    s->bucket = -1;
    s->days = 371;
    char *copy = yc_strdup(text ? text : "");
    for (char *part = copy, *next; part && *part; part = next) {
        next = strchr(part, ';');
        if (next) *next++ = 0;
        char *eq = strchr(part, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = part, *v = eq + 1;
        if (!strcmp(k, "range")) yc_snprintf(s->range, sizeof s->range, "%s", v);
        else if (!strcmp(k, "back")) s->back = atoi(v) < 0 ? 0 : atoi(v) > 10000 ? 10000 : atoi(v);
        else if (!strcmp(k, "from")) s->from = atoll(v);
        else if (!strcmp(k, "to")) s->to = atoll(v);
        else if (!strcmp(k, "metric")) yc_snprintf(s->metric, sizeof s->metric, "%s", v);
        else if (!strcmp(k, "days")) s->days = atoi(v) < 1 ? 1 : atoi(v) > 3700 ? 3700 : atoi(v);
        else if (!strcmp(k, "bucket")) s->bucket = !strcmp(v, "hour") ? B_HOUR : !strcmp(v, "day") ? B_DAY : !strcmp(v, "week") ? B_WEEK : !strcmp(v, "month") ? B_MONTH : -1;
        else if (!strcmp(k, "group")) { for (int g = 0; g < G_N; g++) if (!strcmp(v, G_NAMES[g])) s->group = g; }
        else if (!strncmp(k, "f.", 2)) { for (int g = 0; g < G_N; g++) if (!strcmp(k + 2, G_NAMES[g]) && *v) { free(s->filter[g]); s->filter[g] = yc_strdup(v); } }
    }
    free(copy);
}

/* ---- local time ---- */

static int64_t local_mk(int y, int mon, int day) {   /* a local day's start (mon may run past 11, day past the month) */
    struct tm tm = { 0 };
    tm.tm_year = y - 1900;
    tm.tm_mon = mon;
    tm.tm_mday = day;
    tm.tm_isdst = -1;
    return (int64_t)mktime(&tm);
}

static int64_t bucket_start(int64_t t, int bucket) {
    struct tm tm;
    yc_localtime(t, &tm);
    switch (bucket) {
    case B_HOUR: return t - (t % 3600 + 3600) % 3600;
    case B_DAY: return local_mk(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday);
    case B_WEEK: return local_mk(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday - (tm.tm_wday + 6) % 7);   /* from Monday */
    default: return local_mk(tm.tm_year + 1900, tm.tm_mon, 1);
    }
}

static int64_t bucket_next(int64_t start, int bucket) {
    struct tm tm;
    yc_localtime(start, &tm);
    switch (bucket) {
    case B_HOUR: return start + 3600;
    case B_DAY: return local_mk(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday + 1);
    case B_WEEK: return local_mk(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday + 7);
    default: return local_mk(tm.tm_year + 1900, tm.tm_mon + 1, 1);
    }
}

/* the range's [from, to) and its bucket, back ranges before the one now is in */
static void range_of(spec *s, int64_t now) {
    struct tm tm;
    yc_localtime(now, &tm);
    int y = tm.tm_year + 1900, b = s->back;
    int def = B_DAY;
    if (!strcmp(s->range, "day")) { s->from = local_mk(y, tm.tm_mon, tm.tm_mday - b); s->to = local_mk(y, tm.tm_mon, tm.tm_mday - b + 1); def = B_HOUR; }
    else if (!strcmp(s->range, "month")) { s->from = local_mk(y, tm.tm_mon - b, 1); s->to = local_mk(y, tm.tm_mon - b + 1, 1); }
    else if (!strcmp(s->range, "year")) { s->from = local_mk(y - b, 0, 1); s->to = local_mk(y - b + 1, 0, 1); def = B_WEEK; }
    else if (!strcmp(s->range, "all")) { s->from = 0; s->to = now + 3600; def = B_MONTH; }
    else if (!strcmp(s->range, "custom")) {
        if (s->to <= s->from) s->to = s->from + 86400;
        int64_t span = s->to - s->from;
        def = span <= 2 * 86400 ? B_HOUR : span <= 120 * 86400 ? B_DAY : span <= 3 * 366 * 86400 ? B_WEEK : B_MONTH;
    } else {   /* week, from Monday */
        int monday = tm.tm_mday - (tm.tm_wday + 6) % 7;
        s->from = local_mk(y, tm.tm_mon, monday - 7 * b);
        s->to = local_mk(y, tm.tm_mon, monday - 7 * b + 7);
    }
    if (s->bucket < 0) s->bucket = def;
}

/* ---- names ---- */

typedef struct { int64_t id; char *text; int kind; } name_row;
typedef struct { name_row *r; int n; } names;

static int cmp_name(const void *a, const void *b) {
    int64_t x = ((const name_row *)a)->id, y = ((const name_row *)b)->id;
    return x < y ? -1 : x > y;
}

static void load_names(sqlite3 *db, names *out) {
    memset(out, 0, sizeof *out);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT id, text, kind FROM dims", -1, &st, NULL) != SQLITE_OK) return;
    int cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW && out->n < 5 * YC_USAGE_DIMS + 8) {
        if (out->n == cap) { cap = cap ? cap * 2 : 256; out->r = realloc(out->r, (size_t)cap * sizeof *out->r); if (!out->r) abort(); }
        const char *t = (const char *)sqlite3_column_text(st, 1);
        out->r[out->n++] = (name_row){ sqlite3_column_int64(st, 0), yc_strdup(t ? t : ""), sqlite3_column_int(st, 2) };
    }
    sqlite3_finalize(st);
    yc_qsort(out->r, (size_t)out->n, sizeof *out->r, cmp_name);
}

static void free_names(names *n) {
    for (int i = 0; i < n->n; i++) free(n->r[i].text);
    free(n->r);
}

static const char *name_of(const names *n, int64_t id) {
    name_row key = { id, NULL, 0 };
    const name_row *r = n->n ? bsearch(&key, n->r, (size_t)n->n, sizeof *n->r, cmp_name) : NULL;
    return r ? r->text : NULL;
}

/* a group's key (what a filter names) and what is shown for it */
static void label(int group, int64_t id, const names *nm, yyjson_val *extra, char *key, size_t kcap, char *shown, size_t scap) {
    if (group == G_SRC) {
        const char *s = id > 0 && id < YC_USRC_N ? YC_USRC_NAMES[id] : "";
        yc_snprintf(key, kcap, "%s", s);
        yc_snprintf(shown, scap, "%s", s);
        return;
    }
    const char *t = id ? name_of(nm, id) : NULL;
    yc_snprintf(key, kcap, "%s", t ? t : "");
    yc_snprintf(shown, scap, "%s", t ? t : "");
    if (!t) return;
    const char *list = group == G_PROFILE ? "profiles" : group == G_PROJECT ? "projects" : NULL;
    yyjson_val *arr = list ? yyjson_obj_get(extra, list) : NULL, *e;
    size_t i, n;
    yyjson_arr_foreach(arr, i, n, e) {
        const char *a = yyjson_get_str(yyjson_arr_get(e, 0)), *b = yyjson_get_str(yyjson_arr_get(e, 1));
        if (a && b && !strcmp(a, t)) { yc_snprintf(shown, scap, "%s", b); return; }
    }
}

/* the rows of [from, to) with the filters: "SELECT hour, src, model, provider, profile, project, sums..." */
static sqlite3_stmt *select_rows(sqlite3 *db, const spec *s, const names *nm, int64_t from, int64_t to, bool *none) {
    yc_buf q = { 0 };
    yc_buf_puts(&q, "SELECT hour, src, model, provider, profile, project, inp, outp, cr, cw5, cw1h, req, cost, cost_n FROM hourly WHERE hour >= ? AND hour < ?");
    int64_t want[G_N];
    *none = false;
    for (int g = 0; g < G_N; g++) {
        want[g] = -1;
        if (!s->filter[g]) continue;
        if (g == G_SRC) { for (int k = 1; k < YC_USRC_N; k++) if (!strcmp(s->filter[g], YC_USRC_NAMES[k])) want[g] = k; }
        else for (int i = 0; i < nm->n; i++) if (nm->r[i].kind == G_KIND[g] && !strcmp(nm->r[i].text, s->filter[g])) { want[g] = nm->r[i].id; break; }
        if (want[g] < 0) { *none = true; break; }
        char c[64];
        yc_snprintf(c, sizeof c, " AND %s = %lld", G_COLS[g], (long long)want[g]);
        yc_buf_puts(&q, c);
    }
    sqlite3_stmt *st = NULL;
    if (*none || sqlite3_prepare_v2(db, q.p, -1, &st, NULL) != SQLITE_OK) { yc_buf_free(&q); return NULL; }
    yc_buf_free(&q);
    sqlite3_bind_int64(st, 1, from / 3600);
    sqlite3_bind_int64(st, 2, (to + 3599) / 3600);
    return st;
}

static void put_index(yyjson_mut_doc *d, yyjson_mut_val *o, yyjson_val *extra) {
    yyjson_mut_val *ix = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, ix, "state", yyjson_get_int(yyjson_obj_get(extra, "state")));
    yyjson_mut_obj_add_int(d, ix, "done", yyjson_get_sint(yyjson_obj_get(extra, "done")));
    yyjson_mut_obj_add_int(d, ix, "total", yyjson_get_sint(yyjson_obj_get(extra, "total")));
    yyjson_mut_obj_add_val(d, o, "index", ix);
}

static char *finish(yyjson_mut_doc *d, size_t *n) {
    size_t len = 0;
    char *s = yyjson_mut_write(d, 0, &len);
    yyjson_mut_doc_free(d);
    if (!s) abort();
    *n = len;
    return s;
}

typedef struct { int64_t id; sums s; } grp;
static int cmp_grp(const void *a, const void *b) {
    int64_t x = tokens(&((const grp *)a)->s), y = tokens(&((const grp *)b)->s);
    return x < y ? 1 : x > y ? -1 : 0;
}

char *yc_usage_query(const char *db_path, const char *spec_text, const char *extra_text, int64_t now, size_t *n, char **err) {
    yc_udb *u = yc_udb_open(db_path, false, NULL);
    spec s;
    parse_spec(spec_text, &s);
    range_of(&s, now);
    yyjson_doc *ed = extra_text ? yyjson_read(extra_text, strlen(extra_text), 0) : NULL;
    yyjson_val *extra = yyjson_doc_get_root(ed);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "from", s.from);
    yyjson_mut_obj_add_int(d, o, "to", s.to);
    static const char *const BN[] = { "hour", "day", "week", "month" };
    yyjson_mut_obj_add_str(d, o, "bucket", BN[s.bucket]);
    yyjson_mut_obj_add_str(d, o, "group", G_NAMES[s.group]);
    put_index(d, o, extra);
    names nm = { 0 };
    if (u) load_names(yc_udb_sql(u), &nm);
    /* the buckets of the range (YC_USAGE_SERIES at most) */
    int64_t *bt = malloc(sizeof *bt * (YC_USAGE_SERIES + 1));
    if (!bt) abort();
    int nb = 0;
    int64_t first = s.from;
    if (!strcmp(s.range, "all") && u) {   /* from the first hour there is */
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(yc_udb_sql(u), "SELECT min(hour) FROM hourly", -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL)
            first = sqlite3_column_int64(st, 0) * 3600;
        sqlite3_finalize(st);
    }
    for (int64_t t = bucket_start(first, s.bucket); t < s.to && nb < YC_USAGE_SERIES; t = bucket_next(t, s.bucket)) bt[nb++] = t;
    /* the range's rows: totals, each group's, each bucket's */
    sums total = { 0 }, prev = { 0 };
    grp *g = NULL;
    int ng = 0, gcap = 0;
    sums *cell = NULL;   /* [bucket][SERIES_GROUPS + 1] once the groups are known: two passes over the rows */
    for (int pass = 0; pass < 2 && u; pass++) {
        bool none = false;
        sqlite3_stmt *st = select_rows(yc_udb_sql(u), &s, &nm, s.from, s.to, &none);
        if (!st) break;
        while (sqlite3_step(st) == SQLITE_ROW) {
            int64_t id = sqlite3_column_int64(st, G_COLUMN[s.group]);
            if (pass == 0) {
                add(&total, st);
                int k = 0;
                while (k < ng && g[k].id != id) k++;
                if (k == ng) {
                    if (ng == gcap) { gcap = gcap ? gcap * 2 : 32; g = realloc(g, (size_t)gcap * sizeof *g); if (!g) abort(); }
                    memset(&g[ng], 0, sizeof g[ng]);
                    g[ng++].id = id;
                }
                add(&g[k].s, st);
            } else {
                int64_t t = sqlite3_column_int64(st, 0) * 3600, start = bucket_start(t, s.bucket);
                int lo = 0, hi = nb - 1, b = -1;
                while (lo <= hi) { int mid = (lo + hi) / 2; if (bt[mid] <= start) { b = mid; lo = mid + 1; } else hi = mid - 1; }
                if (b < 0) continue;
                int k = 0;
                while (k < ng && k < SERIES_GROUPS && g[k].id != id) k++;
                add(&cell[b * (SERIES_GROUPS + 1) + (k < SERIES_GROUPS && k < ng ? k : SERIES_GROUPS)], st);
            }
        }
        sqlite3_finalize(st);
        if (pass == 0) {
            yc_qsort(g, (size_t)ng, sizeof *g, cmp_grp);
            cell = calloc((size_t)(nb ? nb : 1) * (SERIES_GROUPS + 1), sizeof *cell);
            if (!cell) abort();
        }
    }
    if (u && strcmp(s.range, "all")) {   /* the range before it, as long: the change */
        bool none = false;
        sqlite3_stmt *st = select_rows(yc_udb_sql(u), &s, &nm, s.from - (s.to - s.from), s.from, &none);
        while (st && sqlite3_step(st) == SQLITE_ROW) add(&prev, st);
        sqlite3_finalize(st);
    }
    yyjson_mut_val *tv = yyjson_mut_obj(d);
    put_sums(d, tv, &total);
    yyjson_mut_obj_add_val(d, o, "totals", tv);
    yyjson_mut_val *pv = yyjson_mut_obj(d);
    put_sums(d, pv, &prev);
    yyjson_mut_obj_add_val(d, o, "prev", pv);
    char key[512], shown[512];
    int drawn = ng < SERIES_GROUPS ? ng : SERIES_GROUPS;
    bool other = ng > SERIES_GROUPS;
    yyjson_mut_val *ga = yyjson_mut_arr(d);
    for (int k = 0; k < drawn; k++) {
        label(s.group, g[k].id, &nm, extra, key, sizeof key, shown, sizeof shown);
        yyjson_mut_val *e = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, e, "key", key);
        yyjson_mut_obj_add_strcpy(d, e, "name", shown);
        yyjson_mut_arr_append(ga, e);
    }
    if (other) {
        yyjson_mut_val *e = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, e, "key", "");
        yyjson_mut_obj_add_str(d, e, "name", "\x01other");
        yyjson_mut_arr_append(ga, e);
    }
    yyjson_mut_obj_add_val(d, o, "groups", ga);
    yyjson_mut_val *sa = yyjson_mut_arr(d);
    for (int b = 0; b < nb; b++) {
        yyjson_mut_val *e = yyjson_mut_obj(d), *v = yyjson_mut_arr(d);
        sums all = { 0 };
        for (int k = 0; k < drawn + (other ? 1 : 0); k++) {
            const sums *c = &cell[b * (SERIES_GROUPS + 1) + (k < drawn ? k : SERIES_GROUPS)];
            yyjson_mut_arr_add_int(d, v, tokens(c));
            all.in += c->in, all.out += c->out, all.cr += c->cr, all.cw += c->cw;
        }
        yyjson_mut_obj_add_int(d, e, "t", bt[b]);
        yyjson_mut_obj_add_val(d, e, "v", v);
        yyjson_mut_obj_add_real(d, e, "hit", hit(&all));
        yyjson_mut_arr_append(sa, e);
    }
    yyjson_mut_obj_add_val(d, o, "series", sa);
    yyjson_mut_val *ra = yyjson_mut_arr(d);
    for (int k = 0; k < ng && k < YC_USAGE_RANK; k++) {
        label(s.group, g[k].id, &nm, extra, key, sizeof key, shown, sizeof shown);
        yyjson_mut_val *e = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, e, "key", key);
        yyjson_mut_obj_add_strcpy(d, e, "name", shown);
        put_sums(d, e, &g[k].s);
        yyjson_mut_arr_append(ra, e);
    }
    yyjson_mut_obj_add_val(d, o, "rank", ra);
    yyjson_mut_obj_add_int(d, o, "more", ng > YC_USAGE_RANK ? ng - YC_USAGE_RANK : 0);
    free(g);
    free(cell);
    free(bt);
    free_names(&nm);
    spec_free(&s);
    yyjson_doc_free(ed);
    yc_udb_close(u);
    (void)err;
    return finish(d, n);
}

static int cmp_i64(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return x < y ? -1 : x > y;
}

char *yc_usage_heat(const char *db_path, const char *spec_text, const char *extra_text, int64_t now, size_t *n, char **err) {
    yc_udb *u = yc_udb_open(db_path, false, NULL);
    spec s;
    parse_spec(spec_text, &s);
    struct tm tm;
    yc_localtime(now, &tm);
    int64_t from = local_mk(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday - (s.days - 1)), to = local_mk(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday + 1);
    int metric = !strcmp(s.metric, "cost") ? 1 : !strcmp(s.metric, "req") ? 2 : 0;
    int64_t *day = calloc((size_t)s.days, sizeof *day), *sorted = calloc((size_t)s.days, sizeof *sorted);
    int64_t *starts = calloc((size_t)s.days + 1, sizeof *starts);
    if (!day || !sorted || !starts) abort();
    for (int i = 0; i <= s.days; i++) starts[i] = local_mk(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday - (s.days - 1) + i);
    names nm = { 0 };
    if (u) {
        load_names(yc_udb_sql(u), &nm);
        bool none = false;
        sqlite3_stmt *st = select_rows(yc_udb_sql(u), &s, &nm, from, to, &none);
        while (st && sqlite3_step(st) == SQLITE_ROW) {
            int64_t t = sqlite3_column_int64(st, 0) * 3600;
            int lo = 0, hi = s.days - 1, k = -1;
            while (lo <= hi) { int mid = (lo + hi) / 2; if (starts[mid] <= t) { k = mid; lo = mid + 1; } else hi = mid - 1; }
            if (k < 0 || t >= starts[k + 1]) continue;
            sums one = { 0 };
            add(&one, st);
            day[k] += metric == 1 ? one.cost : metric == 2 ? one.req : tokens(&one);
        }
        sqlite3_finalize(st);
    }
    yyjson_doc *ed = extra_text ? yyjson_read(extra_text, strlen(extra_text), 0) : NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "from", from);
    yyjson_mut_obj_add_str(d, o, "metric", metric == 1 ? "cost" : metric == 2 ? "req" : "tokens");
    yyjson_mut_val *a = yyjson_mut_arr(d);
    int64_t max = 0, total = 0;
    int nz = 0;
    for (int i = 0; i < s.days; i++) {
        if (metric == 1) yyjson_mut_arr_add_real(d, a, (double)day[i] / 1e6);
        else yyjson_mut_arr_add_int(d, a, day[i]);
        if (day[i] > max) max = day[i];
        total += day[i];
        if (day[i] > 0) sorted[nz++] = day[i];
    }
    yyjson_mut_obj_add_val(d, o, "days", a);
    yc_qsort(sorted, (size_t)nz, sizeof *sorted, cmp_i64);
    yyjson_mut_val *q = yyjson_mut_arr(d);   /* the days with any: quartiles, so five levels (none, and four) */
    for (int i = 1; i <= 4; i++) {
        int64_t v = nz ? sorted[(nz - 1) * i / 4] : 0;
        if (metric == 1) yyjson_mut_arr_add_real(d, q, (double)v / 1e6);
        else yyjson_mut_arr_add_int(d, q, v);
    }
    yyjson_mut_obj_add_val(d, o, "q", q);
    if (metric == 1) { yyjson_mut_obj_add_real(d, o, "max", (double)max / 1e6); yyjson_mut_obj_add_real(d, o, "total", (double)total / 1e6); }
    else { yyjson_mut_obj_add_int(d, o, "max", max); yyjson_mut_obj_add_int(d, o, "total", total); }
    put_index(d, o, yyjson_doc_get_root(ed));
    free(day);
    free(sorted);
    free(starts);
    free_names(&nm);
    spec_free(&s);
    yyjson_doc_free(ed);
    yc_udb_close(u);
    (void)err;
    return finish(d, n);
}
