/* The models.dev table in use (modelmeta.c parses and looks up): the cache under <data dir>/cache, the fetch on the
 * NET lane, and the options ycode offers from it. Everything here is the core's: the table is touched on the loop
 * only, counted so that a caller holding it is never left with a freed one, and a failed fetch keeps the old table. */
#include "core/core_internal.h"
#include "core/lanes.h"
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YC_META_URL "https://models.dev/api.json"
#define YC_META_TTL (7 * 24 * 3600)   /* how long a fetched file is used before another is asked for */
#define YC_META_SECONDS 35            /* the fetch job's deadline (the request's own deadline is shorter) */

static ya_meta *g_meta;          /* what is loaded, counted by ya_meta_ref */
static int g_loads, g_fetches, g_failures;
static int64_t g_fetched_at;     /* of the table in use, 0 not known */

ya_meta *ya_meta_ref(void) {
    if (g_meta) g_meta->refs++;
    return g_meta;
}

void yc_meta_unref(ya_meta *m) {
    if (!m) return;
    if (--m->refs <= 0 && m != g_meta) ya_meta_free(m);   /* an old table: the last one using it lets it go */
}

static void publish(ya_meta *m) {
    if (!m) return;
    ya_meta *old = g_meta;
    g_meta = m;
    g_fetched_at = m->fetched_at;
    if (old && old->refs <= 0) ya_meta_free(old);
}

void yc_meta_stats_get(ya_meta_stats *out) {
    memset(out, 0, sizeof *out);
    out->loads = g_loads;
    out->fetches = g_fetches;
    out->failures = g_failures;
    out->fetched_at = g_fetched_at;
    if (g_meta) {
        out->providers = g_meta->nproviders;
        out->models = g_meta->nmodels;
        out->dropped_providers = g_meta->dropped_providers;
        out->dropped_models = g_meta->dropped_models;
        out->bytes = g_meta->bytes;
    }
}

/* The table and the provider of an agent profile, counted (yc_meta_unref when done with it). NULL: not a provider
 * profile, or one ycode cannot place in models.dev: nothing to say, and nothing to let go. */
ya_meta *yc_meta_agent(const yc_agent *a, const ya_meta_provider **provider) {
    *provider = NULL;
    if (!a || !a->url) return NULL;
    ya_meta *m = ya_meta_ref();
    if (!m) return NULL;
    const ya_meta_provider *p = ya_meta_provider_of(m, a->url, a->provider);
    if (!p) { yc_meta_unref(m); return NULL; }
    *provider = p;
    return m;
}

/* A model's thinking levels as a configOption (JSON, malloc'd), the levels models.dev lists for it; NULL when it has
 * none to offer (a toggle, a token budget, nothing said, or a model ycode does not know). `current` is kept when it
 * is one of them, else the option has no value in effect. */
char *yc_meta_thought_option(const ya_meta *m, const ya_meta_provider *p, const char *model_id, const char *current) {
    const char *levels[YA_META_EFFORTS_MAX];
    int n = ya_meta_levels(m, p, model_id, levels, YA_META_EFFORTS_MAX);
    if (n <= 0) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *opts = yyjson_mut_arr(d);
    yyjson_mut_obj_add_str(d, o, "id", "thought_level");
    yyjson_mut_obj_add_str(d, o, "name", YC_T("core-thought-level"));
    yyjson_mut_obj_add_str(d, o, "category", "thought_level");
    yyjson_mut_obj_add_str(d, o, "type", "select");
    yyjson_mut_obj_add_str(d, o, "source", "models.dev");   /* the UI says where the levels come from */
    bool has = false;
    for (int i = 0; i < n; i++) {
        const char *lv = levels[i], *nm = yc_effort_name(lv);
        yyjson_mut_val *c = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, c, "value", lv);
        yyjson_mut_obj_add_strcpy(d, c, "name", nm ? nm : lv);
        yyjson_mut_arr_append(opts, c);
        has |= current && !strcmp(current, lv);
    }
    yyjson_mut_obj_add_strcpy(d, o, "currentValue", has ? current : "");
    yyjson_mut_obj_add_val(d, o, "options", opts);
    yyjson_mut_doc_set_root(d, o);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return json;
}

/* Why a model has no thinking levels to offer (a localized line, NULL when it has some or nothing is known about
 * it): ycode does not put a toggle or a token budget behind a levels menu. */
const char *yc_meta_levels_why(const ya_meta *m, const ya_meta_provider *p, const char *model_id) {
    if (!m || !p) return NULL;
    if (!ya_meta_model_of(m, p, model_id, NULL)) return YC_T("core-meta-unknown-model");
    int kind = ya_meta_kind(m, p, model_id, NULL, NULL);
    if (kind == YA_META_EFFORT_TOGGLE) return YC_T("core-meta-toggle");
    if (kind == YA_META_EFFORT_BUDGET) return YC_T("core-meta-budget");
    if (kind == YA_META_EFFORT_NONE) return YC_T("core-meta-no-reasoning");
    return NULL;
}

/* The context window of an agent profile's model as models.dev has it, 0 when it does not say (not a provider
 * profile, one ycode cannot place, or a model it does not know): what a driver falls back to before its own guess */
int yc_meta_window(const yc_agent *a, const char *model) {
    const ya_meta_provider *p = NULL;
    ya_meta *m = yc_meta_agent(a, &p);
    if (!m) return 0;
    int w = model && *model ? ya_meta_context(m, p, model) : 0;
    yc_meta_unref(m);
    return w;
}

typedef struct { char *dir, *err; ya_meta *m; bool stale; } meta_job;

static void job_free(meta_job *j) { free(j->dir); free(j->err); ya_meta_free(j->m); free(j); }

static void fetch_work(void *u) {   /* on the pool: the public file, no key */
    meta_job *j = u;
    char *out = NULL, *why = NULL;
    size_t body = 0;
    int64_t now = (int64_t)yb_now();
    int code = yc_api_get(YC_META_URL, NULL, &out, &body, &why);
    if (code == 200 && out && body) {
        j->m = ya_meta_parse(out, body);
        if (j->m) {
            j->m->fetched_at = now;
            if (!ya_meta_store(j->dir, out, body, now)) yb_replace(&j->err, "could not write the cache");
        } else yb_replace(&j->err, "the answer is not a models.dev list");
    } else yb_replace(&j->err, why ? why : "no answer");
    free(out);
    free(why);
}

static void fetch_after(void *u, bool ran) {   /* on the loop: the new table, or the old one kept */
    meta_job *j = u;
    if (ran && j->m) publish(j->m);
    else g_failures++;
    j->m = NULL;
    job_free(j);
}

static void load_work(void *u) {   /* on the pool: the cached file */
    meta_job *j = u;
    int64_t when = 0;
    j->m = ya_meta_load(j->dir, &when);
    j->stale = !when || (int64_t)yb_now() - when > YC_META_TTL;
}

static void load_after(void *u, bool ran) {   /* on the loop */
    meta_job *j = u;
    bool stale = j->stale;
    if (ran && j->m) publish(j->m);
    j->m = NULL;
    job_free(j);
    if (stale) yc_meta_refresh();   /* none, or a week old */
}

/* at start: the cached table, and a fetch when there is none or it is a week old (not on every launch) */
void yc_meta_start(void) {
    if (!CORE.data_dir) return;
    meta_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->dir = yb_strdup(CORE.data_dir);
    g_loads++;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .key = "models-dev-load" }, load_work, load_after, j);
}

/* fetch it now (a provider was added or changed; a person asked): one fetch at a time, the old table kept until the
 * new one is in */
void yc_meta_refresh(void) {
    if (!CORE.data_dir) return;
    meta_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->dir = yb_strdup(CORE.data_dir);
    g_fetches++;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_NET, .key = "models-dev-fetch", .seconds = YC_META_SECONDS }, fetch_work, fetch_after, j);
}
