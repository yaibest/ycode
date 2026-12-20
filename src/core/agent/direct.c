/* "Test direct" (api-client.md AP2): an endpoint asked once, directly (core/llm), the smallest request there is
 * (max_tokens 1, its first model); what it found kept per profile in <data dir>/direct.json ({id: {"ok": bool,
 * "why": "…", "at": seconds}}), read at start and written after each test (IO lane, a temporary file renamed). RK_AGENTS
 * carries it: a profile refused is greyed out where text tasks are chosen, its server's words beside it.
 * Only whether it worked and the server's first 200 bytes are kept, never a request or an answer. */
#include "core/core_internal.h"
#include "core/llm/llm.h"
#include "core/res.h"
#include "core/lanes.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define DIRECT_MAX 64            /* profiles remembered; past it, the oldest test is forgotten */
#define DIRECT_WHY_MAX 200       /* bytes of the server's words kept */

typedef struct { char id[96]; int state; char why[DIRECT_WHY_MAX + 1]; double at; uint64_t job; } dstate;

static dstate D[DIRECT_MAX];
static int nd;

static dstate *find(const char *id, bool make) {
    for (int i = 0; i < nd; i++) if (!strcmp(D[i].id, id)) return &D[i];
    if (!make || strlen(id) >= sizeof D[0].id) return NULL;
    if (nd == DIRECT_MAX) {   /* the oldest goes */
        int old = 0;
        for (int i = 1; i < nd; i++) if (D[i].at < D[old].at) old = i;
        D[old] = D[--nd];
    }
    dstate *s = &D[nd++];
    memset(s, 0, sizeof *s);
    yb_snprintf(s->id, sizeof s->id, "%s", id);
    return s;
}

int yc_direct_state(const char *id, const char **why) {
    dstate *s = id ? find(id, false) : NULL;
    if (why) *why = s && s->why[0] ? s->why : NULL;
    return s ? s->state : YC_DIRECT_UNTESTED;
}

/* ---- the file ---- */

typedef struct { char *path, *json; size_t n; } fjob;

static void load_work(void *u) {
    fjob *j = u;
    j->json = yb_fs_read(j->path, 1 << 20, &j->n);
}

static void load_after(void *u, bool ran) {
    fjob *j = u;
    yyjson_doc *d = ran && j->json ? yyjson_read(j->json, j->n, 0) : NULL;
    size_t i, m;
    yyjson_val *k, *v, *root = yyjson_doc_get_root(d);
    if (yyjson_is_obj(root)) yyjson_obj_foreach(root, i, m, k, v) {   /* (no file yet: nothing) */
        const char *id = yyjson_get_str(k);
        dstate *s = id && yyjson_is_obj(v) ? find(id, true) : NULL;
        if (!s || s->state == YC_DIRECT_TESTING) continue;
        s->state = yyjson_get_bool(yyjson_obj_get(v, "ok")) ? YC_DIRECT_OK : YC_DIRECT_REFUSED;
        const char *why = yc_jstr(v, "why");
        yb_snprintf(s->why, sizeof s->why, "%s", why ? why : "");
        yyjson_val *at = yyjson_obj_get(v, "at");
        s->at = yyjson_is_num(at) ? yyjson_get_num(at) : 0;
    }
    yyjson_doc_free(d);
    free(j->json); free(j->path); free(j);
    if (nd) yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });
}

void yc_direct_load(void) {
    if (!CORE.data_dir) return;
    fjob *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yb_printf("%s/direct.json", CORE.data_dir);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .serial = "direct.json" }, load_work, load_after, j);
}

static void save_work(void *u) {
    fjob *j = u;
    yb_fs_write_atomic(j->path, j->json, j->n, YB_FS_FILE_SHARED, NULL);
}

static void save_after(void *u, bool ran) { (void)ran; fjob *j = u; free(j->json); free(j->path); free(j); }

static void save(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    for (int i = 0; i < nd; i++) {
        if (D[i].state != YC_DIRECT_OK && D[i].state != YC_DIRECT_REFUSED) continue;
        yyjson_mut_val *e = yyjson_mut_obj(d);
        yyjson_mut_obj_add_bool(d, e, "ok", D[i].state == YC_DIRECT_OK);
        if (D[i].why[0]) yyjson_mut_obj_add_strcpy(d, e, "why", D[i].why);
        yyjson_mut_obj_add_real(d, e, "at", D[i].at);
        yyjson_mut_obj_add(o, yyjson_mut_strcpy(d, D[i].id), e);
    }
    yyjson_mut_doc_set_root(d, o);
    fjob *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->json = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, &j->n);
    yyjson_mut_doc_free(d);
    j->path = yb_printf("%s/direct.json", CORE.data_dir);
    if (!j->json) { save_after(j, false); return; }
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .flags = YB_TASK_KEEP, .serial = "direct.json" }, save_work, save_after, j);
}

/* ---- the test ---- */

typedef struct { char id[96]; uint64_t job; bool said; } tjob;

static void ended(tjob *t, int state, const char *why) {
    dstate *s = find(t->id, true);
    if (s && s->job == t->job) {
        s->state = state;
        s->job = 0;
        s->at = yb_now();
        size_t n = why ? strlen(why) : 0;
        if (why && why[0] == '\x01') { yb_snprintf(s->why, sizeof s->why, "%s", why); }   /* (a message id: whole) */
        else yb_snprintf(s->why, sizeof s->why, "%.*s", (int)yb_utf8_cut(why ? why : "", n, DIRECT_WHY_MAX), why ? why : "");
        save();
        yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });
    }
}

static void on_ev(void *u, const yc_llm_event *e) {
    tjob *t = u;
    if (e->kind == YC_LLM_DONE) { ended(t, YC_DIRECT_OK, NULL); free(t); }
    else if (e->kind == YC_LLM_ERROR) {
        char *why = e->n ? yb_strndup(e->text, e->n) : NULL;
        ended(t, YC_DIRECT_REFUSED, why ? why : YC_T("core-direct-failed"));
        free(why);
        free(t);
    }
}

/* its first model: a profile's own list ([{value, name}]), else none */
static char *first_model(const yc_agent *a) {
    if (!a->models) return NULL;
    yyjson_doc *d = yyjson_read(a->models, strlen(a->models), 0);
    const char *v = yc_jstr(yyjson_arr_get_first(yyjson_doc_get_root(d)), "value");
    char *out = v && *v ? yb_strdup(v) : NULL;
    yyjson_doc_free(d);
    return out;
}

void yc_direct_test(const char *id) {
    const yc_agent *a = yc_direct_resolve(id);
    dstate *s = id ? find(!strncmp(id, "api:", 4) ? id + 4 : id, true) : NULL;
    if (!s) return;
    if (!a) {
        s->state = YC_DIRECT_REFUSED;
        yb_snprintf(s->why, sizeof s->why, "%s", YC_T("core-direct-cannot"));
        yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });
        return;
    }
    char *model = first_model(a), *missing = NULL;
    char *url = yc_agent_expand(a->url, &missing), *key = a->key && *a->key ? yc_agent_expand(a->key, &missing) : NULL;
    if (!model || !url || (a->key && *a->key && !key)) {
        s->state = YC_DIRECT_REFUSED;
        yb_snprintf(s->why, sizeof s->why, "%s", !model ? YC_T("core-direct-no-model") : YC_T("core-direct-no-key"));
        free(model); free(url); free(key); free(missing);
        yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });
        return;
    }
    tjob *t = calloc(1, sizeof *t);
    if (!t) abort();
    yb_snprintf(t->id, sizeof t->id, "%s", s->id);
    yc_llm_msg m[] = { { "user", "ping" } };
    yc_llm_req r = { .api = yc_direct_api(a), .base_url = url, .key = key, .model = model, .msgs = m, .nmsgs = 1, .max_tokens = 1,
                     .think = YC_LLM_THINK_OFF, .temperature = -1, .total_ms = 30000, .idle_ms = 30000, .max_text = 4096, .allow_lan = a->allow_lan };
    s->state = YC_DIRECT_TESTING;
    s->why[0] = 0;
    s->job = t->job = yc_llm_start(&r, on_ev, t);
    if (key) memset(key, 0, strlen(key));
    free(model); free(url); free(key); free(missing);
    yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });
}
