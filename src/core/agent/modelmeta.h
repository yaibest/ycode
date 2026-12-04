/* What a provider's models can do, from models.dev (modelmeta.c parses and looks up, pure; modelmeta_state.c keeps
 * the table in use and fetches it). The bounds and the table are here so both see them. */
#ifndef YC_MODELMETA_H
#define YC_MODELMETA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_META_FILE_MAX (8u << 20)   /* the file's bytes read at most; a larger one is refused, as a provider's list */
#define YC_META_PROVIDERS_MAX 512     /* providers kept; past it the rest are left out (dropped_providers) */
#define YC_META_MODELS_MAX 6000       /* models kept over all providers; past it the rest are left out (dropped_models) */
#define YC_META_EFFORTS_MAX 8         /* thinking levels kept per model; more are left out */
#define YC_META_ID_MAX 96             /* a provider's or model's id, bytes; a longer one is not kept */
#define YC_META_NAME_MAX 64           /* a display name, bytes */
#define YC_META_URL_MAX 200           /* a provider's API URL, bytes */
#define YC_META_LIMIT_MAX 100000000   /* a limit above this is not believed (as Claude Code's context window) */
#define YC_META_TRUNCATE 10000        /* a generated Codex catalog's tool-output truncation, tokens */

enum { YC_META_EFFORT_NONE = 0, YC_META_EFFORT_LEVELS, YC_META_EFFORT_TOGGLE, YC_META_EFFORT_BUDGET };   /* how a model's thinking is set */
enum { YC_META_HOW_NONE = 0, YC_META_HOW_ID, YC_META_HOW_CANONICAL, YC_META_HOW_SEGMENT };                 /* how a model was found */

typedef struct yc_meta_provider {
    char id[YC_META_ID_MAX + 1];
    char name[YC_META_NAME_MAX + 1];
    char api[YC_META_URL_MAX + 1];
    int first, n;   /* its models: models[first .. first + n) */
    int nall;       /* the models the file had for it (more than kept) */
} yc_meta_provider;

typedef struct yc_meta_model {
    char id[YC_META_ID_MAX + 1];
    char name[YC_META_NAME_MAX + 1];
    char canonical[YC_META_ID_MAX + 1];   /* canonical_model_id, "" none */
    int provider;                         /* into providers */
    unsigned char reasoning;              /* models.dev's reasoning flag */
    unsigned char kind;                   /* YC_META_EFFORT_* */
    unsigned char nefforts;
    char efforts[YC_META_EFFORTS_MAX][16];
    int budget_min, budget_max;           /* a budget_tokens option: 0 none */
    int context, input, output;           /* limit: 0 not told (or not believed) */
    bool deprecated;                      /* status: "deprecated" */
} yc_meta_model;

typedef struct yc_meta {
    yc_meta_provider *providers;
    yc_meta_model *models;
    int nproviders, nmodels;
    int dropped_providers, dropped_models;   /* what the bounds left out */
    size_t bytes;                            /* of the text parsed */
    int64_t fetched_at;                      /* when it was fetched, 0 not known */
    int refs;                                /* yc_meta_ref's count; the loop's own */
} yc_meta;

typedef struct yc_meta_stats {
    int providers, models, dropped_providers, dropped_models;
    size_t bytes;
    int64_t fetched_at;
    int loads, fetches, failures;   /* cache reads, fetches asked for, fetches that gave nothing */
} yc_meta_stats;

/* ---- pure (modelmeta.c) ---- */
yc_meta *yc_meta_parse(const char *json, size_t len);   /* its answer into a table, NULL when it is not one */
void yc_meta_free(yc_meta *m);
const yc_meta_provider *yc_meta_provider_of(const yc_meta *m, const char *url, const char *preset);   /* NULL: two fit or none */
const yc_meta_model *yc_meta_model_of(const yc_meta *m, const yc_meta_provider *p, const char *id, int *how);   /* 0 none, 1 id, 2 canonical, 3 last segment */
int yc_meta_levels(const yc_meta *m, const yc_meta_provider *p, const char *model_id, const char **out, int max);   /* its levels, 0 none */
int yc_meta_kind(const yc_meta *m, const yc_meta_provider *p, const char *model_id, int *budget_min, int *budget_max);   /* YC_META_EFFORT_*, 0 unknown */
int yc_meta_context(const yc_meta *m, const yc_meta_provider *p, const char *model_id);   /* its context window, 0 not told */
char *yc_meta_codex_catalog(const yc_meta *m, const yc_meta_provider *p, char *const *ids, int nids);   /* model_catalog_json's text, NULL none known */
yc_meta *yc_meta_load(const char *dir, int64_t *when);   /* the cached table in dir, *when fetched (0 not known) */
bool yc_meta_store(const char *dir, const char *json, size_t len, int64_t when);   /* the fetched text and when, into dir's cache */

#endif
