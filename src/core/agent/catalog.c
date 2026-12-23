/* The agents' catalog and the person's picks (research/ycode-agent选择与能力探测.html 4).
 *
 * The catalog: what each agent offers, its models as its CLI lists them (Claude's initialize models[], each with its
 * thinking levels; Codex's model/list data, each with its efforts and speeds), and the level Claude uses when none
 * is chosen. Learned from every session that starts and from probes that start no turn (drv_claude.c, drv_codex.c:
 * yc_*_probe), at the core's start for an agent with none or an old one; kept across runs.
 *
 * The picks: what the person chose last, kept across runs: the agent of a new thread; each agent's model and mode
 * (and any other option of its own); each model's level and speed. Only the person's own choices count (a role's,
 * a bot's, an automation's do not), and only once the agent took them (yc_prefs_confirm: the value its session
 * reports, not the one asked for).
 *
 * From both, RK_AGENTOPTS works out the options a draft, an old thread with no session, or a switch not made yet
 * shows: the driver's own builder (ya_claude_options, ya_codex_options) with the choices in effect, so they look as a
 * session's would and a model's levels follow the model. ACP agents have no catalog: their last session's report. */
#include "core/core_internal.h"
#include "rpc/acp.h"
#include "core/group/group.h"
#include "core/store.h"
#include "core/res.h"
#include <time.h>

#define CAT_AGENTS 32                /* agents with a catalog; past it, the oldest goes */
#define CAT_MAX (256 * 1024)         /* one agent's models as JSON: a longer list is not kept */
#define CAT_STALE (24 * 3600)        /* seconds: a catalog older than this is probed again at the start */
#define PROBE_SECONDS 40             /* a probe past this is ended (its own requests have shorter deadlines) */
#define PREFS_MAX (64 * 1024)        /* the picks as JSON: a change that would go past it is not kept */
#define PREFS_MODELS 48              /* models with picks of their own, an agent; past it, the first goes */
#define PENDING_MAX 16               /* a thread's picks waiting for its agent to take them; more are dropped */

typedef struct { char *agent, *models, *effort, *cli, *model; int64_t at; } cat_entry;   /* model, effort: its own defaults */
static cat_entry CAT[CAT_AGENTS];
static int ncat;
static bool cat_dirty, prefs_dirty;
static char *PREFS;   /* {"agent": id, "agents": {id: {"model": v, "mode": v, ..., "by_model": {model: {id: v}}}}} */
long yc_catalog_probes, yc_catalog_probe_fails;   /* counted for the metrics and the self tests */

/* ---- the catalog ---- */

static cat_entry *cat_find(const char *agent) {
    for (int i = 0; agent && i < ncat; i++) if (!strcmp(CAT[i].agent, agent)) return &CAT[i];
    return NULL;
}

static cat_entry *cat_take(const char *agent) {
    cat_entry *c = cat_find(agent);
    if (c) return c;
    if (ncat == CAT_AGENTS) {   /* the oldest goes */
        int old = 0;
        for (int i = 1; i < ncat; i++) if (CAT[i].at < CAT[old].at) old = i;
        free(CAT[old].agent); free(CAT[old].models); free(CAT[old].effort); free(CAT[old].cli); free(CAT[old].model);
        CAT[old] = CAT[--ncat];
    }
    c = &CAT[ncat++];
    memset(c, 0, sizeof *c);
    c->agent = yb_strdup(agent);
    return c;
}

static bool same(const char *a, const char *b) { return (!a && !b) || (a && b && !strcmp(a, b)); }

void yc_catalog_put(const char *agent, const char *models_json, const char *effort, const char *cli) {
    if (!agent || !*agent) return;
    if (models_json) {   /* an array, not too long */
        size_t n = strlen(models_json);
        yyjson_doc *d = n <= CAT_MAX ? yyjson_read(models_json, n, 0) : NULL;
        bool ok = d && yyjson_is_arr(yyjson_doc_get_root(d)) && yyjson_arr_size(yyjson_doc_get_root(d)) > 0;
        yyjson_doc_free(d);
        if (!ok) models_json = NULL;
    }
    if (!models_json && !effort && !cli) return;
    cat_entry *c = cat_take(agent);
    bool changed = false;
    if (models_json) {
        if (!same(c->models, models_json)) { yb_replace(&c->models, models_json); changed = true; }
        c->at = (int64_t)time(NULL);   /* fresh, changed or not */
        cat_dirty = true;
    }
    if (effort && !same(c->effort, effort)) { yb_replace(&c->effort, effort); changed = true; }
    if (cli && !same(c->cli, cli)) { yb_replace(&c->cli, cli); changed = true; }
    if (changed) { cat_dirty = true; yc_res_invalidate_kind(RK_AGENTOPTS); }
}

void yc_catalog_defaults(const char *agent, const char *model, const char *effort) {
    if (!agent || !*agent) return;
    cat_entry *c = cat_take(agent);
    if (same(c->model, model) && same(c->effort, effort)) return;
    yb_replace(&c->model, model);
    yb_replace(&c->effort, effort);
    cat_dirty = true;
    yc_res_invalidate_kind(RK_AGENTOPTS);
}

bool yc_catalog_has(const char *agent) { const cat_entry *c = cat_find(agent); return c && c->models; }

/* ---- the picks ---- */

static yyjson_mut_doc *prefs_doc(void) {
    yyjson_doc *d = PREFS ? yyjson_read(PREFS, strlen(PREFS), 0) : NULL;
    yyjson_mut_doc *m = d ? yyjson_doc_mut_copy(d, NULL) : yyjson_mut_doc_new(NULL);
    yyjson_doc_free(d);
    if (!yyjson_mut_is_obj(yyjson_mut_doc_get_root(m))) yyjson_mut_doc_set_root(m, yyjson_mut_obj(m));
    return m;
}

static void prefs_keep(yyjson_mut_doc *m) {
    char *json = yyjson_mut_write(m, 0, NULL);
    yyjson_mut_doc_free(m);
    if (!json || strlen(json) > PREFS_MAX || same(json, PREFS)) { free(json); return; }
    free(PREFS);
    PREFS = json;
    prefs_dirty = true;
    yc_res_invalidate_kind(RK_AGENTOPTS);
}

/* o's object under key, made when it has none */
static yyjson_mut_val *obj_at(yyjson_mut_doc *m, yyjson_mut_val *o, const char *key) {
    yyjson_mut_val *v = yyjson_mut_obj_get(o, key);
    if (yyjson_mut_is_obj(v)) return v;
    yyjson_mut_obj_remove_key(o, key);
    v = yyjson_mut_obj(m);
    yyjson_mut_obj_add(o, yyjson_mut_strcpy(m, key), v);
    return v;
}

static void put_str(yyjson_mut_doc *m, yyjson_mut_val *o, const char *key, const char *value) {
    yyjson_mut_obj_remove_key(o, key);
    yyjson_mut_obj_add(o, yyjson_mut_strcpy(m, key), yyjson_mut_strcpy(m, value));
}

void yc_prefs_set_agent(const char *agent) {
    if (!agent || !*agent || !yc_agent_find(agent)) return;
    yyjson_mut_doc *m = prefs_doc();
    put_str(m, yyjson_mut_doc_get_root(m), "agent", agent);
    prefs_keep(m);
}

/* the level and the speed are a model's own (one model's levels are not another's); the rest the agent's */
static bool per_model(const char *category) { return category && (!strcmp(category, "thought_level") || !strcmp(category, "_speed")); }

static void prefs_commit(const char *agent, const char *model, const char *id, const char *category, const char *value) {
    if (!agent || !id || !value || !strcmp(id, "by_model")) return;
    yyjson_mut_doc *m = prefs_doc();
    yyjson_mut_val *a = obj_at(m, obj_at(m, yyjson_mut_doc_get_root(m), "agents"), agent);
    if (per_model(category)) {
        if (!model || !*model) { yyjson_mut_doc_free(m); return; }
        yyjson_mut_val *bm = obj_at(m, a, "by_model");
        if (!yyjson_mut_obj_get(bm, model) && yyjson_mut_obj_size(bm) >= PREFS_MODELS) {   /* the first goes */
            yyjson_mut_obj_iter it = yyjson_mut_obj_iter_with(bm);
            yyjson_mut_val *k = yyjson_mut_obj_iter_next(&it);
            char *first = k ? yb_strdup(yyjson_mut_get_str(k)) : NULL;
            if (first) yyjson_mut_obj_remove_key(bm, first);
            free(first);
        }
        put_str(m, obj_at(m, bm, model), id, value);
    } else put_str(m, a, id, value);
    prefs_keep(m);
}

/* the person's pick for agent's option id (model's, for a level or a speed); NULL none. Borrowed from d */
static const char *prefs_get(yyjson_doc *d, const char *agent, const char *model, const char *id, const char *category) {
    yyjson_val *a = yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(d), "agents"), agent);
    if (per_model(category)) return model ? ya_jstr(yyjson_obj_get(yyjson_obj_get(a, "by_model"), model), id) : NULL;
    return ya_jstr(a, id);
}

char *yc_prefs_agent(void) {
    yyjson_doc *d = PREFS ? yyjson_read(PREFS, strlen(PREFS), 0) : NULL;
    const char *a = ya_jstr(yyjson_doc_get_root(d), "agent");
    char *r = a && yc_agent_find(a) ? yb_strdup(a) : NULL;
    yyjson_doc_free(d);
    return r;
}

/* a thread the person's picks count for: not a sub-agent's, a role's, a bot's, a project group's (its mode is ycode's), a driven one's */
static bool person_thread(const yc_thread *t) {
    return t && !t->parent && !t->role && !t->driven && !yc_bot_of_project(t->project) && !yc_group_is(t->project);
}

void yc_prefs_pending(yc_thread *t, const char *id, const char *value) {
    if (!person_thread(t) || !id || !value || !strcmp(id, "role") || !strcmp(id, "named") || !strcmp(id, "bot_home") || !strcmp(id, "bot_agent")) return;
    yyjson_doc *d = t->pref_pending ? yyjson_read(t->pref_pending, strlen(t->pref_pending), 0) : NULL;
    yyjson_mut_doc *m = d ? yyjson_doc_mut_copy(d, NULL) : yyjson_mut_doc_new(NULL);
    yyjson_doc_free(d);
    yyjson_mut_val *root = yyjson_mut_doc_get_root(m);
    if (!yyjson_mut_is_obj(root)) { root = yyjson_mut_obj(m); yyjson_mut_doc_set_root(m, root); }
    yyjson_mut_obj_remove_key(root, id);
    if (yyjson_mut_obj_size(root) < PENDING_MAX) put_str(m, root, id, value);
    free(t->pref_pending);
    t->pref_pending = yyjson_mut_write(m, 0, NULL);
    yyjson_mut_doc_free(m);
}

void yc_prefs_new_thread(yc_thread *t, const char *choices) {
    if (!person_thread(t)) return;
    yc_prefs_set_agent(t->agent);
    yyjson_doc *d = choices && *choices == '{' ? yyjson_read(choices, strlen(choices), 0) : NULL;
    size_t i, n;
    yyjson_val *k, *v;
    yyjson_val *root = yyjson_doc_get_root(d);
    if (yyjson_is_obj(root)) yyjson_obj_foreach(root, i, n, k, v) if (yyjson_is_str(v)) yc_prefs_pending(t, yyjson_get_str(k), yyjson_get_str(v));
    yyjson_doc_free(d);
}

void yc_prefs_confirm(yc_thread *t, const char *config_json) {
    if (!t->pref_pending || !config_json || !t->agent) return;
    yyjson_doc *pd = yyjson_read(t->pref_pending, strlen(t->pref_pending), 0);
    yyjson_doc *cd = yyjson_read(config_json, strlen(config_json), 0);
    yyjson_val *pend = yyjson_doc_get_root(pd), *opt;
    const char *model = NULL;
    size_t i, n;
    yyjson_arr_foreach(yyjson_doc_get_root(cd), i, n, opt) {
        const char *cat = ya_jstr(opt, "category");
        if (cat && !strcmp(cat, "model")) model = ya_jstr(opt, "currentValue");
    }
    yyjson_mut_doc *left = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *lo = yyjson_mut_obj(left);
    yyjson_mut_doc_set_root(left, lo);
    size_t j, m;
    yyjson_val *k, *v;
    if (yyjson_is_obj(pend)) yyjson_obj_foreach(pend, j, m, k, v) {
        const char *id = yyjson_get_str(k), *want = yyjson_get_str(v);
        bool taken = false, offered = false;
        yyjson_arr_foreach(yyjson_doc_get_root(cd), i, n, opt) {
            if (!id || !ya_jstr(opt, "id") || strcmp(ya_jstr(opt, "id"), id)) continue;
            offered = true;
            const char *now = ya_jstr(opt, "currentValue");
            if (want && now && !strcmp(want, now)) { prefs_commit(t->agent, model, id, ya_jstr(opt, "category"), want); taken = true; }
        }
        if (!taken && !offered && want) put_str(left, lo, id, want);   /* not reported yet (a later report may have it) */
    }
    free(t->pref_pending);
    t->pref_pending = yyjson_mut_obj_size(lo) ? yyjson_mut_write(left, 0, NULL) : NULL;   /* (one refused: forgotten) */
    yyjson_mut_doc_free(left);
    yyjson_doc_free(pd);
    yyjson_doc_free(cd);
}

/* ---- the options a draft shows ---- */

/* is value one of opt's choices */
static bool offered(yyjson_mut_val *opt, const char *value) {
    size_t i, n;
    yyjson_mut_val *o;
    yyjson_mut_arr_foreach(yyjson_mut_obj_get(opt, "options"), i, n, o) {
        const char *v = yyjson_mut_get_str(yyjson_mut_obj_get(o, "value"));
        if (value && v && !strcmp(v, value)) return true;
    }
    return false;
}

/* the catalog's entry for model (Claude: by its value or what it resolves to; Codex: by id or model) */
static yyjson_val *model_entry(yyjson_val *models, const char *model) {
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(models, i, n, x) {
        const char *keys[] = { "value", "resolvedModel", "id", "model" };
        for (int k = 0; k < 4; k++) if (model && ya_jstr(x, keys[k]) && !strcmp(ya_jstr(x, keys[k]), model)) return x;
    }
    return NULL;
}

/* model's thinking levels include level (Claude's supportedEffortLevels, Codex's supportedReasoningEfforts) */
static bool level_of(yyjson_val *entry, const char *level) {
    size_t i, n;
    yyjson_val *x;
    if (!level) return false;
    yyjson_arr_foreach(yyjson_obj_get(entry, "supportedEffortLevels"), i, n, x) if (yyjson_is_str(x) && !strcmp(yyjson_get_str(x), level)) return true;
    yyjson_arr_foreach(yyjson_obj_get(entry, "supportedReasoningEfforts"), i, n, x) if (ya_jstr(x, "reasoningEffort") && !strcmp(ya_jstr(x, "reasoningEffort"), level)) return true;
    return false;
}

/* the choices in effect for a thread's agent (its want_config, or the next agent's for a switch not made yet); NULL
 * for a draft. malloc'd JSON object, NULL none */
static char *thread_wants(const yc_thread *t, const char *agent) {
    if (!t || !agent) return NULL;
    if (t->agent_next && !strcmp(agent, t->agent_next)) {
        yyjson_doc *d = t->agent_next_config ? yyjson_read(t->agent_next_config, strlen(t->agent_next_config), 0) : NULL;
        yyjson_mut_doc *m = d ? yyjson_doc_mut_copy(d, NULL) : yyjson_mut_doc_new(NULL);
        yyjson_doc_free(d);
        if (!yyjson_mut_is_obj(yyjson_mut_doc_get_root(m))) yyjson_mut_doc_set_root(m, yyjson_mut_obj(m));
        if (t->agent_next_model && *t->agent_next_model && !yyjson_mut_obj_get(yyjson_mut_doc_get_root(m), "model"))
            put_str(m, yyjson_mut_doc_get_root(m), "model", t->agent_next_model);
        char *json = yyjson_mut_write(m, 0, NULL);
        yyjson_mut_doc_free(m);
        return json;
    }
    if (t->agent && !strcmp(agent, t->agent) && t->want_config) return yb_strdup(t->want_config);
    return NULL;
}

/* each option's current value: the thread's choice, else the person's pick, when the option offers it; the model's
 * level and speed by the model now current (model_fixed: the model asked for stays) */
static char *apply_choices(const char *json, const char *agent, yyjson_val *wants, yyjson_doc *prefs, bool model_fixed) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    if (!d) return NULL;
    yyjson_mut_doc *m = yyjson_doc_mut_copy(d, NULL);
    yyjson_doc_free(d);
    yyjson_mut_val *arr = yyjson_mut_doc_get_root(m), *opt;
    const char *model = NULL;
    size_t i, n;
    for (int pass = 0; pass < 2; pass++) {   /* the model first: the level and speed are its */
        yyjson_mut_arr_foreach(arr, i, n, opt) {
            const char *id = yyjson_mut_get_str(yyjson_mut_obj_get(opt, "id")), *cat = yyjson_mut_get_str(yyjson_mut_obj_get(opt, "category"));
            bool is_model = cat && !strcmp(cat, "model");
            if (!id || (pass == 0) != is_model) continue;
            const char *v = NULL;
            if (!(is_model && model_fixed)) {
                const char *w = ya_jstr(wants, id), *p = prefs_get(prefs, agent, model, id, cat);
                v = w && offered(opt, w) ? w : p && offered(opt, p) ? p : NULL;
            }
            if (v) {
                yyjson_mut_obj_remove_key(opt, "currentValue");
                yyjson_mut_obj_add_strcpy(m, opt, "currentValue", v);
            }
            if (is_model) model = yyjson_mut_get_str(yyjson_mut_obj_get(opt, "currentValue"));
        }
    }
    yyjson_mut_arr_foreach(arr, i, n, opt) {   /* a mode that asks for nothing is said to be so (BT3: the window does not know the agents' names for it) */
        const char *cat = yyjson_mut_get_str(yyjson_mut_obj_get(opt, "category"));
        if (!cat || strcmp(cat, "mode")) continue;
        size_t j, k;
        yyjson_mut_val *c, *list = yyjson_mut_obj_get(opt, "options");
        if (yyjson_mut_is_arr(list)) yyjson_mut_arr_foreach(list, j, k, c)
            if (yyjson_mut_is_obj(c) && yc_mode_full(yyjson_mut_get_str(yyjson_mut_obj_get(c, "value")))) { yyjson_mut_obj_remove_key(c, "full"); yyjson_mut_obj_add_bool(m, c, "full", true); }
    }
    char *out = yyjson_mut_write(m, 0, NULL);
    yyjson_mut_doc_free(m);
    return out;
}

/* a bot's draft (BT3), or a project group's (bot YC_DRAFT_GROUP): the mode its conversations start in, as a thread's choice would be */
static char *bot_wants(int64_t bot, const char *agent) {
    bool answer = false;
    char *mode = bot == YC_DRAFT_GROUP ? yc_mode_widest(agent, &answer) : bot ? yc_bot_start_mode(bot, agent, &answer) : NULL;
    if (!mode) return NULL;
    yyjson_mut_doc *m = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(m);
    yyjson_mut_doc_set_root(m, o);
    yyjson_mut_obj_add_str(m, o, "mode", mode);
    char *json = yyjson_mut_write(m, 0, NULL);
    yyjson_mut_doc_free(m);
    free(mode);
    return json;
}

char *yc_catalog_options(const char *agent, const char *model_asked, const yc_thread *t, int64_t bot) {
    const yc_agent *a = yc_agent_find(agent);
    if (!a) return NULL;
    char *wj = t ? thread_wants(t, agent) : bot_wants(bot, agent);
    yyjson_doc *wd = wj ? yyjson_read(wj, strlen(wj), 0) : NULL;
    yyjson_val *wants = yyjson_doc_get_root(wd);
    yyjson_doc *pd = PREFS ? yyjson_read(PREFS, strlen(PREFS), 0) : NULL;
    const cat_entry *c = cat_find(agent);
    bool own = a->driver == &YA_DRIVER_CLAUDE || a->driver == &YA_DRIVER_CODEX;
    char *json = NULL;
    if (own && c && c->models) {   /* the driver's builder, as a session would report them */
        yyjson_doc *md = yyjson_read(c->models, strlen(c->models), 0);
        yyjson_val *models = yyjson_doc_get_root(md);
        const char *model = model_asked && *model_asked ? model_asked : ya_jstr(wants, "model");
        if (!model) {   /* the person's pick, while the agent still has it; else the agent's own default (Codex's config) */
            const char *p = prefs_get(pd, agent, NULL, "model", "model");
            if (p && model_entry(models, p)) model = p;
            else if (c->model && model_entry(models, c->model)) model = c->model;
        }
        yyjson_val *entry = model_entry(models, model ? model : "default");
        if (!entry && !model) {   /* Codex: its default model */
            size_t i, n;
            yyjson_val *x;
            yyjson_arr_foreach(models, i, n, x) if (yyjson_get_bool(yyjson_obj_get(x, "isDefault"))) entry = x;
        }
        /* the level: the thread's, the person's for this model, else what the agent itself would use, one the model has:
         * Claude's get_settings (its CLI's "medium" when not told), Codex's model's own default (the builder's, NULL) */
        const char *effort = NULL;
        const char *model_key = model ? model : entry ? (ya_jstr(entry, "value") ? ya_jstr(entry, "value") : ya_jstr(entry, "id")) : NULL;
        bool claude = a->driver == &YA_DRIVER_CLAUDE;
        bool own_model = c->model && model_key && !strcmp(c->model, model_key);   /* Codex's configured level is its configured model's */
        const char *cands[] = { ya_jstr(wants, "thought_level"), prefs_get(pd, agent, model_key, "thought_level", "thought_level"),
                                claude || own_model ? c->effort : NULL, claude ? "medium" : NULL };
        for (int k = 0; k < 4 && !effort; k++) if (level_of(entry, cands[k])) effort = cands[k];
        if (a->driver == &YA_DRIVER_CLAUDE) json = ya_claude_options(c->models, NULL, model, effort, a->url && *a->url);
        else json = ya_codex_options(c->models, NULL, model, effort, NULL);
        yyjson_doc_free(md);
        char *mine = json ? yc_agent_config_models(a, json) : NULL;   /* a profile's models in the agent's place */
        if (mine) { free(json); json = mine; }
    } else {   /* an ACP agent, or none known yet: its last report, else a profile's own models */
        const char *last = yc_agent_opts_of(agent);
        json = last ? yb_strdup(last) : yc_agent_models_option(a, NULL);
    }
    char *out = json ? apply_choices(json, agent, wants, pd, model_asked && *model_asked) : NULL;
    free(json);
    yyjson_doc_free(pd);
    yyjson_doc_free(wd);
    free(wj);
    return out;
}

/* ---- kept across runs (ui_state "agent_catalog", "agent_prefs"), written at the next flush ---- */

void yc_catalog_load(void) {
    char *saved = yc_store_get_ui("agent_catalog");
    yyjson_doc *d = saved ? yyjson_read(saved, strlen(saved), 0) : NULL;
    size_t i, n;
    yyjson_val *k, *v, *root = yyjson_doc_get_root(d);
    if (yyjson_is_obj(root)) yyjson_obj_foreach(root, i, n, k, v) {
        yyjson_val *ml = yyjson_obj_get(v, "models");
        char *models = yyjson_is_arr(ml) ? yyjson_val_write(ml, 0, NULL) : NULL;
        if (models && strlen(models) <= CAT_MAX && yyjson_get_str(k) && ncat < CAT_AGENTS) {
            cat_entry *c = cat_take(yyjson_get_str(k));
            c->models = models;
            models = NULL;
            yb_replace(&c->effort, ya_jstr(v, "effort"));
            yb_replace(&c->cli, ya_jstr(v, "cli"));
            yb_replace(&c->model, ya_jstr(v, "model"));
            c->at = yyjson_get_sint(yyjson_obj_get(v, "at"));
        }
        free(models);
    }
    yyjson_doc_free(d);
    free(saved);
    char *prefs = yc_store_get_ui("agent_prefs");
    yyjson_doc *pd = prefs && strlen(prefs) <= PREFS_MAX ? yyjson_read(prefs, strlen(prefs), 0) : NULL;
    if (pd && yyjson_is_obj(yyjson_doc_get_root(pd))) { PREFS = prefs; prefs = NULL; }
    yyjson_doc_free(pd);
    free(prefs);
}

void yc_catalog_flush(void) {
    if (cat_dirty) {
        cat_dirty = false;
        yyjson_mut_doc *m = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *root = yyjson_mut_obj(m);
        yyjson_mut_doc_set_root(m, root);
        for (int i = 0; i < ncat; i++) {
            if (!CAT[i].models) continue;
            yyjson_doc *md = yyjson_read(CAT[i].models, strlen(CAT[i].models), 0);
            if (!md) continue;
            yyjson_mut_val *e = yyjson_mut_obj(m);
            yyjson_mut_obj_add_val(m, e, "models", yyjson_val_mut_copy(m, yyjson_doc_get_root(md)));
            yyjson_doc_free(md);
            if (CAT[i].effort) yyjson_mut_obj_add_strcpy(m, e, "effort", CAT[i].effort);
            if (CAT[i].cli) yyjson_mut_obj_add_strcpy(m, e, "cli", CAT[i].cli);
            if (CAT[i].model) yyjson_mut_obj_add_strcpy(m, e, "model", CAT[i].model);
            yyjson_mut_obj_add_int(m, e, "at", CAT[i].at);
            yyjson_mut_obj_add(root, yyjson_mut_strcpy(m, CAT[i].agent), e);
        }
        char *json = yyjson_mut_write(m, 0, NULL);
        yyjson_mut_doc_free(m);
        if (json) yc_store_put_ui("agent_catalog", json);
        free(json);
    }
    if (prefs_dirty && PREFS) { prefs_dirty = false; yc_store_put_ui("agent_prefs", PREFS); }
}

/* ---- probes: one at a time, each with a deadline ---- */

static char *queue[CAT_AGENTS];
static int nqueue;
static ya_rpc *probing;
static uv_timer_t probe_timer;
static bool timer_made, timer_kills;

/* in a self test, only the agents YCODE_PROBE names ("a,b"); anywhere, YCODE_PROBE=off: none */
static bool may_probe(const yc_agent *a) {
    const char *only = getenv("YCODE_PROBE");
    if (only && !strcmp(only, "off")) return false;
    if (!only) return !getenv("YCODE_SELFTEST");   /* the tests' data dirs know the real agents too: not those */
    size_t n = strlen(a->id);
    for (const char *p = only; (p = strstr(p, a->id)); p += n)
        if ((p == only || p[-1] == ',') && (p[n] == 0 || p[n] == ',')) return true;
    return false;
}

static void kick(void);

static void on_probe_timer(uv_timer_t *h) {
    (void)h;
    if (timer_kills) { if (probing) ya_rpc_kill(probing); return; }   /* past its deadline: its exit goes on with the next */
    kick();
}

static void timer_start(bool kills, uint64_t ms) {
    if (!timer_made) { uv_timer_init(&CORE.loop, &probe_timer); uv_unref((uv_handle_t *)&probe_timer); timer_made = true; }
    timer_kills = kills;
    uv_timer_start(&probe_timer, on_probe_timer, ms, 0);
}

static void kick(void) {
    while (!probing && nqueue > 0 && !CORE.quitting) {
        char *id = queue[0];
        memmove(&queue[0], &queue[1], sizeof queue[0] * (size_t)--nqueue);
        const yc_agent *a = yc_agent_find(id);
        free(id);
        if (!a || a->disabled) continue;
        yc_catalog_probes++;
        bool ok = a->driver == &YA_DRIVER_CLAUDE ? ya_claude_probe(a) : a->driver == &YA_DRIVER_CODEX ? ya_codex_probe(a) : false;
        if (!ok) yc_catalog_probe_fails++;   /* not installed, or not started: the next */
    }
}

void yc_catalog_probe_started(struct ya_rpc *r) {
    probing = r;
    timer_start(true, PROBE_SECONDS * 1000);
}

void yc_catalog_probe_done(void) {
    probing = NULL;
    timer_start(false, 0);   /* the next, from the loop (not inside the exit callback) */
}

void yc_catalog_probe_stale(bool force) {
    int64_t now = (int64_t)time(NULL);
    for (int i = 0; yc_agent_nth(i); i++) {
        const yc_agent *a = yc_agent_nth(i);
        if (a->disabled || a->models || (a->driver != &YA_DRIVER_CLAUDE && a->driver != &YA_DRIVER_CODEX) || !may_probe(a)) continue;
        const cat_entry *c = cat_find(a->id);
        if (!force && c && c->models && now - c->at < CAT_STALE) continue;
        bool queued = false;
        for (int q = 0; q < nqueue; q++) queued |= !strcmp(queue[q], a->id);
        if (!queued && nqueue < CAT_AGENTS) queue[nqueue++] = yb_strdup(a->id);
    }
    kick();
}

void yc_catalog_shutdown(void) {
    for (int q = 0; q < nqueue; q++) free(queue[q]);
    nqueue = 0;
    if (probing) ya_rpc_kill(probing);
    if (timer_made) uv_timer_stop(&probe_timer);
}
