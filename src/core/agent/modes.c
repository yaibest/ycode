/* The agents' own permission modes compared: each names its own, so a table says how wide each is. Asked when a thread starts
 * another (G45: never wider than its own), when a bot's thread starts (BT3: full access, or a tier lower where others speak)
 * and by a role's ceiling (J1). An agent's modes are the ones its sessions reported; Claude Code's and Codex's are known
 * before any session. Loop only. */
#include "core/core_internal.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

/* strictest first (0 plans only, 1 asks for every change, 2 edits without asking, 3 runs anything); full: asks for nothing.
 * -1: a name not known (never chosen for a thread started by another) */
static const struct { const char *name; int rank; bool full; } MODES[] = {
    { "plan", 0, false }, { "read-only", 0, false },
    { "default", 1, false }, { "untrusted", 1, false }, { "ask", 1, false },
    { "acceptEdits", 2, false }, { "accept-edits", 2, false }, { "on-request", 2, false }, { "workspace-write", 2, false }, { "auto-edit", 2, false }, { "agent", 2, false },
    { "auto", 3, false }, { "dontAsk", 3, false },
    { "never", 3, true }, { "danger-full-access", 3, true }, { "bypassPermissions", 3, true }, { "full-auto", 3, true }, { "yolo", 3, true },
    { YC_FULL_ARG_MODE, 3, true },
};
#define NMODES (sizeof MODES / sizeof MODES[0])

int yc_mode_rank(const char *v) {
    for (size_t i = 0; v && i < NMODES; i++) if (!strcmp(MODES[i].name, v)) return MODES[i].rank;
    return -1;
}

bool yc_mode_full(const char *v) {
    for (size_t i = 0; v && i < NMODES; i++) if (!strcmp(MODES[i].name, v)) return MODES[i].full;
    return false;
}

/* a JSON object's text with key set to a string (json NULL: a new object) */
char *yc_json_with(const char *json, const char *key, const char *value) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_is_obj(yyjson_doc_get_root(d)) ? yyjson_val_mut_copy(md, yyjson_doc_get_root(d)) : yyjson_mut_obj(md);
    yyjson_mut_doc_set_root(md, o);
    yyjson_mut_obj_remove_key(o, key);
    yyjson_mut_obj_add_strcpy(md, o, key, value);
    char *s = yyjson_mut_write(md, 0, NULL);
    yyjson_mut_doc_free(md);
    yyjson_doc_free(d);
    return s;
}

char *yc_config_current(const char *json, const char *category) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    size_t i, n;
    yyjson_val *o;
    char *got = NULL;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *c = ya_jstr(o, "category"), *id = ya_jstr(o, "id"), *v = ya_jstr(o, "currentValue");
        if (!v || !((c && !strcmp(c, category)) || (id && !strcmp(id, category)))) continue;
        got = yb_strdup(v);
        break;
    }
    yyjson_doc_free(d);
    return got;
}

char *yc_thread_mode(const yc_thread *t) {
    char *v = yc_want_get(t, "mode");   /* (chosen and not in effect yet: what it will be) */
    return v ? v : yc_config_current(t->config_json, "mode");
}

int yc_thread_mode_rank(const yc_thread *t) {
    char *m = yc_thread_mode(t);
    int r = yc_mode_rank(m);
    free(m);
    return r;
}

/* is v a better answer than best: wider; as wide, one that asks for nothing when that is wanted */
static bool better(const char *v, int rank, bool full, const char *best) {
    int r = yc_mode_rank(v);
    if (r < 0 || r > rank || (yc_mode_full(v) && !full) || !strcmp(v, "dontAsk")) return false;   /* (dontAsk refuses what it would ask) */
    int b = yc_mode_rank(best);
    return r > b || (r == b && yc_mode_full(v) && !yc_mode_full(best));
}

char *yc_mode_widest(const char *agent, bool *answer) {
    char *out = yc_mode_within(agent, YC_MODE_FULL, true);
    const yc_agent *a = yc_agent_find(agent);
    *answer = !yc_mode_full(out) && a && a->driver == &YA_DRIVER_ACP;   /* (pi has no modes and never asks) */
    return out;
}

char *yc_mode_within(const char *agent, int rank, bool full) {
    const yc_agent *a = yc_agent_find(agent);
    if (!a) return NULL;
    const char *best = NULL, *opts = yc_agent_opts_of(agent);
    yyjson_doc *d = opts ? yyjson_read(opts, strlen(opts), 0) : NULL;
    size_t i, n, j, k;
    yyjson_val *o, *c;
    if (rank >= YC_MODE_FULL && full && yc_agent_full_arg(a)) best = YC_FULL_ARG_MODE;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *cat = ya_jstr(o, "category");
        if (best || !cat || strcmp(cat, "mode")) continue;
        yyjson_arr_foreach(yyjson_obj_get(o, "options"), j, k, c) if (ya_jstr(c, "value") && better(ya_jstr(c, "value"), rank, full, best)) best = ya_jstr(c, "value");
    }
    if (!best) {   /* no session of it yet: the two whose modes are the same everywhere */
        static const char *const CLAUDE[] = { "plan", "default", "acceptEdits", "bypassPermissions", NULL };
        static const char *const CODEX[] = { "read-only", "workspace-write", "danger-full-access", NULL };
        const char *const *own = a->driver == &YA_DRIVER_CLAUDE ? CLAUDE : a->driver == &YA_DRIVER_CODEX ? CODEX : NULL;
        for (; own && *own; own++) if (better(*own, rank, full, best)) best = *own;
    }
    char *out = yb_strdup(best);
    yyjson_doc_free(d);
    return out;
}
