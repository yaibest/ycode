/* Roles (batch 8 step 1, docs/design/roles/roles.md J1): roles.json read and written. Pure: text in, records out
 * (fuzz_roles); the file itself is roles.c's. The file:
 *   { "version": 2,
 *     "roles": [ { "id", "name", "icon", "color", "agent", "model", "effort", "speed", "mode",
 *                  "background", "skill", "skills": [...], "mcp": [...], "mcp_only", "worktree", "callable" } ],
 *     "agents": { "<agent id>": { "skill": "...", "callable": true } } }     the implicit roles' (agent:<id>) words
 * A role that breaks a rule (its id, its name, too long a background) is left out and named in *problems; past
 * YC_ROLES_MAX the rest are left out too. */
#include "core/agent/roles.h"
#include "base/util.h"
#include "proto/msg.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static char *str_or(yyjson_val *o, const char *key, size_t max, bool *too_long) {
    yyjson_val *v = yyjson_obj_get(o, key);
    const char *s = yyjson_get_str(v);
    if (!s || !*s) return NULL;   /* (empty: not set, as the file is written) */
    size_t n = yyjson_get_len(v);
    if (memchr(s, 0, n)) return NULL;   /* (an embedded NUL: not a string we keep) */
    if (n > max) { if (too_long) *too_long = true; return NULL; }
    return yb_strdup(s);
}

static bool bool_or(yyjson_val *o, const char *key, bool dflt) {
    yyjson_val *v = yyjson_obj_get(o, key);
    return yyjson_is_bool(v) ? yyjson_get_bool(v) : dflt;
}

bool yc_role_id_ok(const char *id) {
    size_t n = id ? strlen(id) : 0;
    if (!n || n > YC_ROLE_ID_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

bool yc_role_name_ok(const char *name) {   /* shown, and @'s word: no line breaks, no path characters, no / or . */
    size_t n = name ? strlen(name) : 0;
    if (!n || n > YC_ROLE_NAME_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c == 0x7f || c == '/' || c == '\\' || c == '.' || c == ':' || c == '@' || c == '"') return false;
    }
    return name[0] != ' ' && name[n - 1] != ' ';
}

static int list_of(yyjson_val *o, const char *key, char **out, int max) {
    yyjson_val *a = yyjson_obj_get(o, key), *v;
    size_t i, n;
    int k = 0;
    yyjson_arr_foreach(a, i, n, v) {
        const char *s = yyjson_get_str(v);
        if (k < max && s && *s && yyjson_get_len(v) <= YC_ROLE_ID_MAX * 4 && !memchr(s, 0, yyjson_get_len(v))) out[k++] = yb_strdup(s);
    }
    return k;
}

void yc_role_free(yc_role *r) {
    free(r->name); free(r->icon); free(r->agent); free(r->model); free(r->effort); free(r->speed); free(r->mode);
    free(r->background); free(r->skill);
    for (int i = 0; i < r->nskills; i++) free(r->skills[i]);
    for (int i = 0; i < r->nmcp; i++) free(r->mcp[i]);
    memset(r, 0, sizeof *r);
}

void yc_roles_clear(yc_roles *rs) {
    for (int i = 0; i < rs->n; i++) yc_role_free(&rs->r[i]);
    for (int i = 0; i < rs->nagents; i++) { free(rs->agents[i].id); free(rs->agents[i].skill); free(rs->agents[i].model); free(rs->agents[i].effort); }
    memset(rs, 0, sizeof *rs);
}

/* one role from its object: false (and why, a message id) when it breaks a rule. as: its id, whatever the object says (a
 * bot's), NULL its own */
static bool role_of(yyjson_val *o, const char *as, yc_role *r, const char **why) {
    memset(r, 0, sizeof *r);
    const char *id = as ? as : yyjson_get_str(yyjson_obj_get(o, "id"));
    if (!as && !yc_role_id_ok(id)) { *why = "core-role-bad-id"; return false; }
    yb_snprintf(r->id, sizeof r->id, "%s", id);
    bool long_bg = false, long_skill = false;
    r->name = str_or(o, "name", YC_ROLE_NAME_MAX, NULL);
    if (!yc_role_name_ok(r->name)) { *why = "core-role-bad-name"; yc_role_free(r); return false; }
    r->icon = str_or(o, "icon", 16, NULL);
    r->color = (int)yyjson_get_int(yyjson_obj_get(o, "color"));
    if (r->color < 0 || r->color > 64) r->color = 0;
    r->agent = str_or(o, "agent", 128, NULL);
    r->model = str_or(o, "model", 200, NULL);
    r->effort = str_or(o, "effort", 64, NULL);
    r->speed = str_or(o, "speed", 64, NULL);
    r->mode = str_or(o, "mode", 64, NULL);
    r->background = str_or(o, "background", YC_ROLE_BG_MAX, &long_bg);
    r->skill = str_or(o, "skill", YC_ROLE_SKILL_MAX, &long_skill);
    if (long_bg) { *why = "core-role-background-long"; yc_role_free(r); return false; }
    if (long_skill) { *why = "core-role-skill-long"; yc_role_free(r); return false; }
    r->nskills = list_of(o, "skills", r->skills, YC_ROLE_LIST_MAX);
    r->nmcp = list_of(o, "mcp", r->mcp, YC_ROLE_LIST_MAX);
    r->mcp_only = bool_or(o, "mcp_only", false);
    r->worktree = bool_or(o, "worktree", true);
    r->callable = bool_or(o, "callable", true) && bool_or(o, "enabled", true) && bool_or(o, "sessions", true);   /* (version 1's three) */
    return true;
}

bool yc_role_parse_as(const char *json, size_t n, const char *id, yc_role *out, const char **why) {
    memset(out, 0, sizeof *out);
    *why = "core-role-bad";
    yyjson_doc *d = json && n ? yyjson_read(json, n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    bool ok = yyjson_is_obj(o) && role_of(o, id, out, why);
    yyjson_doc_free(d);
    return ok;
}

bool yc_roles_parse(const char *json, size_t n, yc_roles *out, char **problems) {
    if (problems) *problems = NULL;
    yyjson_read_flag f = YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS;
    yyjson_doc *d = n ? yyjson_read_opts((char *)json, n, f, NULL, NULL) : NULL;
    if (n && !d) return false;   /* (not JSON: the caller keeps the last good one, untouched) */
    yyjson_val *root = yyjson_doc_get_root(d);
    if (d && !yyjson_is_obj(root)) { yyjson_doc_free(d); return false; }
    yc_roles_clear(out);   /* (only now: what out held is replaced, and freed) */
    yyjson_val *ver = yyjson_obj_get(root, "version");
    out->version = yyjson_is_int(ver) && yyjson_get_int(ver) > 1 ? YC_ROLES_VERSION : 1;
    yb_buf why = { 0 };
    yyjson_val *arr = yyjson_obj_get(root, "roles"), *o;
    size_t i, len;
    yyjson_arr_foreach(arr, i, len, o) {
        if (!yyjson_is_obj(o)) continue;
        if (out->n == YC_ROLES_MAX) { yb_buf_puts(&why, YC_T("core-role-too-many")); yb_buf_puts(&why, "\n"); break; }
        const char *bad = NULL;
        yc_role r;
        if (!role_of(o, NULL, &r, &bad)) {
            const char *name = yyjson_get_str(yyjson_obj_get(o, "name"));
            char *line = yc_t(bad, name && strlen(name) < 80 ? name : "?", NULL);
            yb_buf_puts(&why, line);
            yb_buf_puts(&why, "\n");
            free(line);
            continue;
        }
        bool dup = false;
        for (int k = 0; k < out->n && !dup; k++) dup = !strcmp(out->r[k].id, r.id);
        if (dup) { yc_role_free(&r); continue; }
        out->r[out->n++] = r;
    }
    yyjson_val *ag = yyjson_obj_get(root, "agents"), *key, *val;
    yyjson_obj_iter it = yyjson_obj_iter_with(ag);
    while ((key = yyjson_obj_iter_next(&it)) && out->nagents < YC_ROLE_AGENTS_MAX) {
        val = yyjson_obj_iter_get_val(key);
        const char *id = yyjson_get_str(key);
        if (!id || !*id || yyjson_get_len(key) > 128 || !yyjson_is_obj(val)) continue;
        yc_role_words *a = &out->agents[out->nagents++];
        a->id = yb_strdup(id);
        a->skill = str_or(val, "skill", YC_ROLE_SKILL_MAX, NULL);
        a->callable = bool_or(val, "callable", true);
        a->model = str_or(val, "model", 200, NULL);
        a->effort = str_or(val, "effort", 64, NULL);
    }
    yyjson_doc_free(d);
    if (problems && why.len) *problems = yb_buf_take(&why);
    yb_buf_free(&why);
    return true;
}

static void put_str(yyjson_mut_doc *d, yyjson_mut_val *o, const char *k, const char *v) { if (v && *v) yyjson_mut_obj_add_strcpy(d, o, k, v); }

static void role_put(yyjson_mut_doc *d, yyjson_mut_val *o, const yc_role *r) {
    yyjson_mut_obj_add_strcpy(d, o, "id", r->id);
    put_str(d, o, "name", r->name);
    put_str(d, o, "icon", r->icon);
    if (r->color) yyjson_mut_obj_add_int(d, o, "color", r->color);
    put_str(d, o, "agent", r->agent);
    put_str(d, o, "model", r->model);
    put_str(d, o, "effort", r->effort);
    put_str(d, o, "speed", r->speed);
    put_str(d, o, "mode", r->mode);
    put_str(d, o, "background", r->background);
    put_str(d, o, "skill", r->skill);
    yyjson_mut_val *sk = yyjson_mut_arr(d), *mc = yyjson_mut_arr(d);
    for (int k = 0; k < r->nskills; k++) yyjson_mut_arr_add_strcpy(d, sk, r->skills[k]);
    for (int k = 0; k < r->nmcp; k++) yyjson_mut_arr_add_strcpy(d, mc, r->mcp[k]);
    yyjson_mut_obj_add_val(d, o, "skills", sk);
    yyjson_mut_obj_add_val(d, o, "mcp", mc);
    if (r->mcp_only) yyjson_mut_obj_add_bool(d, o, "mcp_only", true);
    yyjson_mut_obj_add_bool(d, o, "worktree", r->worktree);
    yyjson_mut_obj_add_bool(d, o, "callable", r->callable);
}

char *yc_role_write(const yc_role *r, size_t *n) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    role_put(d, o, r);
    char *s = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return s;
}

char *yc_roles_write(const yc_roles *rs, size_t *n) { return yc_roles_write_with(rs, NULL, 0, n); }

char *yc_roles_write_with(const yc_roles *rs, const yc_role *const *bots, int nbots, size_t *n) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d), *ag = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_int(d, root, "version", rs->version);
    yyjson_mut_obj_add_val(d, root, "roles", arr);
    for (int i = 0; i < rs->n; i++) role_put(d, yyjson_mut_arr_add_obj(d, arr), &rs->r[i]);
    if (bots) {
        yyjson_mut_val *bs = yyjson_mut_arr(d);
        yyjson_mut_obj_add_val(d, root, "bots", bs);
        for (int i = 0; i < nbots; i++) role_put(d, yyjson_mut_arr_add_obj(d, bs), bots[i]);
    }
    yyjson_mut_obj_add_val(d, root, "agents", ag);
    for (int i = 0; i < rs->nagents; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(d);
        put_str(d, o, "skill", rs->agents[i].skill);
        put_str(d, o, "model", rs->agents[i].model);
        put_str(d, o, "effort", rs->agents[i].effort);
        yyjson_mut_obj_add_bool(d, o, "callable", rs->agents[i].callable);
        yyjson_mut_obj_add(ag, yyjson_mut_strcpy(d, rs->agents[i].id), o);
    }
    char *s = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, n);
    yyjson_mut_doc_free(d);
    return s;
}
