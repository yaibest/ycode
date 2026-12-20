#include "client/store.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/envroute.h"
#include "proto/platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include <yyjson.h>

#define FIELD_MAX 4096   /* a name's, a route's, a machine's most bytes read; a platform's config at most YC_PLATFORM_MAX */

static char *dir;   /* the data folder */
static ycc_env envs[YCC_ENVS];
static int nenvs;
static ycc_platform_entry plats[YCC_PLATFORMS];
static int nplats;
static char current[YCC_ENV_ID];
static const char *save(void);
static struct { bool (*put)(void *, const char *, const char *); bool (*get)(void *, const char *, char *, size_t); void *user; } SEC;

void ycc_store_secrets(bool (*put)(void *, const char *, const char *), bool (*get)(void *, const char *, char *, size_t), void *user) {
    SEC.put = put; SEC.get = get; SEC.user = user;
}

static void secret_name(char *out, size_t cap, const char *id) { yb_snprintf(out, cap, "ycode.env.%s", id); }

/* a direct route's key kept apart: "direct:h:p:<key>" -> the key put, "direct:h:p:@secret" written (out); false: as it is */
static bool route_out(const ycc_env *e, char *out, size_t cap) {
    if (!SEC.put || strncmp(e->route, "direct:", 7)) return false;
    const char *k = strrchr(e->route, ':');
    if (!k || strlen(k + 1) != 64) return false;
    char name[64];
    secret_name(name, sizeof name, e->id);
    if (!SEC.put(SEC.user, name, k + 1)) return false;   /* (not kept: still in the file, not lost) */
    yb_snprintf(out, cap, "%.*s" YCC_SECRET_MARK, (int)(k + 1 - e->route), e->route);
    return true;
}

/* a route read: its key back from where it was kept; NULL when it is not there (the environment is not usable) */
static char *route_in(const char *id, char *route) {
    size_t n = strlen(route), m = strlen(YCC_SECRET_MARK);
    if (n < m || strcmp(route + n - m, YCC_SECRET_MARK)) return route;
    char key[80] = "", name[64];
    secret_name(name, sizeof name, id);
    if (!SEC.get || !SEC.get(SEC.user, name, key, sizeof key) || strlen(key) != 64) { free(route); return NULL; }
    char *full = yb_printf("%.*s%s", (int)(n - m), route, key);
    memset(key, 0, sizeof key);
    free(route);
    return full;
}

static void env_free(ycc_env *e) { free(e->name); free(e->route); free(e->platform); free(e->machine); memset(e, 0, sizeof *e); }
static void plat_free(ycc_platform_entry *p) { free(p->name); free(p->config); memset(p, 0, sizeof *p); }

static char *field(yyjson_val *o, const char *k, size_t max) {
    yyjson_val *v = yyjson_obj_get(o, k);
    if (!yyjson_is_str(v)) return yb_strdup("");
    size_t n = yyjson_get_len(v);
    if (n > max) n = yb_utf8_cut(yyjson_get_str(v), n, max);
    return yb_strndup(yyjson_get_str(v), n);
}

static bool id_ok(const char *id) {
    size_t n = strlen(id);
    if (!n || n >= YCC_ENV_ID) return false;
    for (size_t i = 0; i < n; i++) if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return false;
    return true;
}

static void path_of(char *out, size_t cap) { yb_snprintf(out, cap, "%s/environments.json", dir); }

static void load(void) {
    char path[1024];
    path_of(path, sizeof path);
    size_t n = 0;
    char *text = yb_fs_read(path, YCC_STORE_FILE_MAX, &n);
    if (!text) return;
    yyjson_doc *d = yyjson_read(text, n, 0);
    free(text);
    yyjson_val *root = yyjson_doc_get_root(d);
    if (!yyjson_is_obj(root) || yyjson_get_int(yyjson_obj_get(root, "v")) != 1) { yyjson_doc_free(d); return; }
    size_t i, max;
    yyjson_val *o;
    yyjson_arr_foreach(yyjson_obj_get(root, "envs"), i, max, o) {
        if (nenvs == YCC_ENVS || !yyjson_is_obj(o)) break;
        const char *id = yyjson_get_str(yyjson_obj_get(o, "id"));
        if (!id || !id_ok(id) || ycc_store_find(id)) continue;
        ycc_env *e = &envs[nenvs];
        yb_snprintf(e->id, sizeof e->id, "%s", id);
        e->name = field(o, "name", FIELD_MAX);
        e->route = route_in(id, field(o, "route", FIELD_MAX));
        if (!e->route) { env_free(e); memset(e, 0, sizeof *e); continue; }   /* (its key gone from where it was kept: paired again to be used) */
        e->platform = field(o, "platform", 16);
        e->machine = field(o, "machine", 64);
        e->last_at = yyjson_get_sint(yyjson_obj_get(o, "last_at"));
        if (!*e->route) { env_free(e); continue; }
        yyjson_val *nv = yyjson_obj_get(o, "named");   /* (a catalog from before it: named unless it is the default) */
        if (nv) e->named = yyjson_get_bool(nv);
        else {
            char host[256];
            int port;
            uint8_t psk[32];
            bool direct = yc_route_direct(e->route, host, sizeof host, &port, psk);
            memset(psk, 0, sizeof psk);
            e->named = strcmp(e->name, e->route) && !(direct && !strcmp(e->name, host));
        }
        nenvs++;
    }
    yyjson_arr_foreach(yyjson_obj_get(root, "platforms"), i, max, o) {
        if (nplats == YCC_PLATFORMS || !yyjson_is_obj(o)) break;
        char *config = field(o, "config", YC_PLATFORM_MAX);
        yc_platform pl;
        const char *why = NULL;
        if (!yc_platform_parse(config, strlen(config), &pl, &why)) { free(config); continue; }
        if (ycc_store_platform(pl.id)) { free(config); yc_platform_free(&pl); continue; }
        ycc_platform_entry *p = &plats[nplats++];
        memcpy(p->id, pl.id, sizeof p->id);
        p->name = yb_strdup(pl.name);
        p->config = config;
        yc_platform_free(&pl);
    }
    const char *cur = yyjson_get_str(yyjson_obj_get(root, "current"));
    if (cur && ycc_store_find(cur)) yb_snprintf(current, sizeof current, "%s", cur);
    yyjson_doc_free(d);
}

static const char *save(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_int(d, root, "v", 1);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (int i = 0; i < nenvs; i++) {
        const ycc_env *e = &envs[i];
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_str(d, o, "id", e->id);
        yyjson_mut_obj_add_str(d, o, "name", e->name);
        char kept[600];
        if (route_out(e, kept, sizeof kept)) yyjson_mut_obj_add_strcpy(d, o, "route", kept);
        else yyjson_mut_obj_add_str(d, o, "route", e->route);
        yyjson_mut_obj_add_str(d, o, "platform", e->platform);
        yyjson_mut_obj_add_str(d, o, "machine", e->machine);
        yyjson_mut_obj_add_int(d, o, "last_at", e->last_at);
        yyjson_mut_obj_add_bool(d, o, "named", e->named);
    }
    yyjson_mut_obj_add_val(d, root, "envs", arr);
    arr = yyjson_mut_arr(d);
    for (int i = 0; i < nplats; i++) {
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_str(d, o, "id", plats[i].id);
        yyjson_mut_obj_add_str(d, o, "name", plats[i].name);
        yyjson_mut_obj_add_str(d, o, "config", plats[i].config);
    }
    yyjson_mut_obj_add_val(d, root, "platforms", arr);
    yyjson_mut_obj_add_str(d, root, "current", current);
    size_t n = 0;
    char *json = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, &n);
    yyjson_mut_doc_free(d);
    if (!json) abort();
    char path[1024];
    path_of(path, sizeof path);
    int err = 0;
    bool ok = yb_fs_write_atomic(path, json, n, YB_FS_FILE_PRIVATE, &err);
    free(json);
    return ok ? NULL : "ycc-store-unwritable";
}

bool ycc_store_open(const char *data) {
    ycc_store_close();
    dir = yb_strdup(data);
    if (!yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL)) return false;
    load();
    /* keys written into the file before (or while the Keychain said no) moved out now, not at some later change */
    for (int i = 0; SEC.put && i < nenvs; i++) {
        const char *k = strrchr(envs[i].route, ':');
        if (!strncmp(envs[i].route, "direct:", 7) && k && strlen(k + 1) == 64) { save(); break; }
    }
    return true;
}

void ycc_store_close(void) {
    for (int i = 0; i < nenvs; i++) env_free(&envs[i]);
    for (int i = 0; i < nplats; i++) plat_free(&plats[i]);
    nenvs = nplats = 0;
    current[0] = 0;
    free(dir);
    dir = NULL;
}

int ycc_store_count(void) { return nenvs; }
const ycc_env *ycc_store_at(int i) { return i >= 0 && i < nenvs ? &envs[i] : NULL; }
const ycc_env *ycc_store_find(const char *id) {
    for (int i = 0; id && i < nenvs; i++) if (!strcmp(envs[i].id, id)) return &envs[i];
    return NULL;
}
int ycc_store_platform_count(void) { return nplats; }
const ycc_platform_entry *ycc_store_platform_at(int i) { return i >= 0 && i < nplats ? &plats[i] : NULL; }
const ycc_platform_entry *ycc_store_platform(const char *id) {
    for (int i = 0; id && i < nplats; i++) if (!strcmp(plats[i].id, id)) return &plats[i];
    return NULL;
}
const char *ycc_store_current(void) { return current; }

void ycc_store_npf_dir(const char *id, char *out, size_t cap) { yb_snprintf(out, cap, "%s/env/%s/npf", dir ? dir : ".", id); }

static void new_id(char out[YCC_ENV_ID]) {
    for (;;) {
        unsigned char r[8];
        if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) for (int i = 0; i < 8; i++) r[i] = (unsigned char)(rand() & 0xff);
        for (int i = 0; i < 8; i++) yb_snprintf(out + 2 * i, 3, "%02x", r[i]);
        if (!ycc_store_find(out)) return;
    }
}

const char *ycc_store_add(const char *name, const char *route, const char *platform, char id_out[YCC_ENV_ID]) {
    char host[256], pid[17];
    int port;
    uint8_t psk[32];
    unsigned long long number;
    bool direct = yc_route_direct(route, host, sizeof host, &port, psk);
    memset(psk, 0, sizeof psk);
    bool npf = !direct && yc_route_npf(route, pid, &number);
    if (!direct && !npf) return "ycc-env-route-bad";
    if (npf && !ycc_store_platform(pid)) return "ycc-env-platform-unknown";
    for (int i = 0; i < nenvs; i++)   /* the same route again: that one (renamed when a name is given) */
        if (!strcmp(envs[i].route, route)) {
            if (name && *name) { yb_replace(&envs[i].name, name); envs[i].named = true; }
            yb_snprintf(id_out, YCC_ENV_ID, "%s", envs[i].id);
            return save();
        }
    if (nenvs == YCC_ENVS) return "ycc-env-too-many";
    char fresh[YCC_ENV_ID];
    new_id(fresh);   /* (before it is in the list: the list is what it must not be in) */
    ycc_env *e = &envs[nenvs++];
    memset(e, 0, sizeof *e);
    memcpy(e->id, fresh, sizeof e->id);
    e->name = yb_strdup(name && *name ? name : direct ? host : route);
    e->named = name && *name;
    e->route = yb_strdup(route);
    e->platform = yb_strdup(npf ? pid : platform ? platform : "");
    e->machine = yb_strdup("");
    yb_snprintf(id_out, YCC_ENV_ID, "%s", e->id);
    return save();
}

const char *ycc_store_add_platform(const char *config, char id_out[17]) { return ycc_store_add_platform_as(config, NULL, id_out); }

const char *ycc_store_add_platform_as(const char *config, const char *want, char id_out[17]) {
    yc_platform pl;
    const char *why = NULL;
    if (!config || !yc_platform_parse(config, strlen(config), &pl, &why)) return "ycc-platform-bad";
    if (want && strcmp(pl.id, want)) { yc_platform_free(&pl); return "ycc-pair-platform-mismatch"; }
    ycc_platform_entry *p = (ycc_platform_entry *)ycc_store_platform(pl.id);
    if (!p) {
        if (nplats == YCC_PLATFORMS) { yc_platform_free(&pl); return "ycc-platform-too-many"; }
        p = &plats[nplats++];
        memset(p, 0, sizeof *p);
        memcpy(p->id, pl.id, sizeof p->id);
    }
    yb_replace(&p->name, pl.name);
    yb_replace(&p->config, config);
    memcpy(id_out, pl.id, 17);
    yc_platform_free(&pl);
    return save();
}

const char *ycc_store_remove(const char *id) {
    for (int i = 0; i < nenvs; i++) {
        if (strcmp(envs[i].id, id)) continue;
        char folder[1024];
        yb_snprintf(folder, sizeof folder, "%s/env/%s", dir, envs[i].id);
        yb_fs_rmtree(folder, 8, NULL);
        if (SEC.put) { char name[64]; secret_name(name, sizeof name, envs[i].id); SEC.put(SEC.user, name, NULL); }
        if (!strcmp(current, envs[i].id)) current[0] = 0;
        env_free(&envs[i]);
        memmove(&envs[i], &envs[i + 1], (size_t)(nenvs - i - 1) * sizeof envs[0]);
        nenvs--;
        memset(&envs[nenvs], 0, sizeof envs[0]);
        return save();
    }
    return "ycc-env-unknown";
}

const char *ycc_store_rename(const char *id, const char *name) {
    ycc_env *e = (ycc_env *)ycc_store_find(id);
    if (!e) return "ycc-env-unknown";
    if (!name || !*name) return "ycc-env-name-empty";
    char cut[512];
    yb_snprintf(cut, sizeof cut, "%s", name);
    yb_replace(&e->name, cut);
    e->named = true;
    return save();
}

const char *ycc_store_forget_platform(const char *id) {
    for (int i = 0; i < nenvs; i++) if (!strcmp(envs[i].platform, id)) return "ycc-platform-in-use";
    for (int i = 0; i < nplats; i++) {
        if (strcmp(plats[i].id, id)) continue;
        plat_free(&plats[i]);
        memmove(&plats[i], &plats[i + 1], (size_t)(nplats - i - 1) * sizeof plats[0]);
        nplats--;
        memset(&plats[nplats], 0, sizeof plats[0]);
        return save();
    }
    return "ycc-platform-unknown";
}

void ycc_store_set_current(const char *id) {
    yb_snprintf(current, sizeof current, "%s", id && ycc_store_find(id) ? id : "");
    save();
}

bool ycc_store_seen(const char *id, const char *machine, const char *name, int64_t now) {
    ycc_env *e = (ycc_env *)ycc_store_find(id);
    if (!e || !machine || !*machine) return true;
    if (*e->machine && strcmp(e->machine, machine)) return false;
    if (!*e->machine) yb_replace(&e->machine, machine);
    if (!e->named && name && *name) {
        char cut[512];
        yb_snprintf(cut, sizeof cut, "%s", name);   /* (a name at most this long, cut on a character) */
        if (strcmp(cut, e->name)) yb_replace(&e->name, cut);
    }
    e->last_at = now;
    save();
    return true;
}
