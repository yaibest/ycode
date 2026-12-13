/* The environments this computer knows (docs/design/remote/remote.md "环境目录"): <data>/remote/environments.json
 * (0600, at most YC_ENVS), kept by the window's own core -- the UI never touches the disk. Each: an id, its name, its
 * route ("ssh:<target>"; later "npf:<number>" and the offline direct one's key and address), the platform it is on,
 * the machine id its core said the first time (its identity: another one later is refused by the window as a changed
 * identity), when and by which route it was last reached. A remote environment's window state is kept here too
 * (ui_state "env:<id>", CMD_UI_STATE_SAVE s2), and its folder <data>/remote/<id>/ (its display cache, later its libnpf
 * data) goes with it when it is removed.
 *
 * Read once when the core starts (a small file), written on the IO lane (whole, beside and renamed). */
#include "core/core_internal.h"
#include "core/sched.h"
#include "core/store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ENVS_FILE_MAX (256u << 10)   /* the file's most bytes read; a longer one is not ours (read as none) */
#define ENV_FIELD 512                /* a field's most bytes; longer is cut (at a character) */

typedef struct {
    char id[24], name[128], route[ENV_FIELD], platform[ENV_FIELD], machine[40], last_route[16];
    int64_t last_at;
} env;

static env envs[YC_ENVS];
static int nenvs;
static bool loaded;

static char *envs_path(void) { char *d = yc_data_dir(); char *p = yc_printf("%s/remote/environments.json", d); free(d); return p; }

static void field(char *out, size_t cap, const char *v) { yc_snprintf(out, cap, "%s", v ? v : ""); }

static void load(void) {
    if (loaded) return;
    loaded = true;
    char *path = envs_path();
    size_t n = 0;
    char *text = yc_fs_read(path, ENVS_FILE_MAX, &n);
    free(path);
    yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
    free(text);
    size_t i, max;
    yyjson_val *o;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, max, o) {
        if (nenvs >= YC_ENVS || !yyjson_is_obj(o) || !yc_jstr(o, "id")) continue;
        env *e = &envs[nenvs++];
        memset(e, 0, sizeof *e);
        field(e->id, sizeof e->id, yc_jstr(o, "id"));
        field(e->name, sizeof e->name, yc_jstr(o, "name"));
        field(e->route, sizeof e->route, yc_jstr(o, "route"));
        field(e->platform, sizeof e->platform, yc_jstr(o, "platform"));
        field(e->machine, sizeof e->machine, yc_jstr(o, "machine"));
        field(e->last_route, sizeof e->last_route, yc_jstr(o, "last_route"));
        e->last_at = yyjson_get_sint(yyjson_obj_get(o, "last_at"));
    }
    yyjson_doc_free(d);
}

static char *to_json(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *a = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, a);
    for (int i = 0; i < nenvs; i++) {
        env *e = &envs[i];
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, a);
        yyjson_mut_obj_add_str(d, o, "id", e->id);
        yyjson_mut_obj_add_str(d, o, "name", e->name);
        yyjson_mut_obj_add_str(d, o, "route", e->route);
        yyjson_mut_obj_add_str(d, o, "platform", e->platform);
        yyjson_mut_obj_add_str(d, o, "machine", e->machine);
        yyjson_mut_obj_add_int(d, o, "last_at", e->last_at);
        yyjson_mut_obj_add_str(d, o, "last_route", e->last_route);
    }
    char *json = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, NULL);
    yyjson_mut_doc_free(d);
    char *out = yc_strdup(json ? json : "[]");
    free(json);
    return out;
}

/* ---- written on the IO lane ---- */
typedef struct { char *text; char *gone; } save_job;   /* gone: a removed environment's folder, to delete */

static void save_work(void *u) {
    save_job *j = u;
    char *d = yc_data_dir(), *dir = yc_printf("%s/remote", d), *path = envs_path();
    yc_fs_mkdirs(dir, YC_FS_PRIVATE, NULL);
    if (!yc_fs_write_atomic(path, j->text, strlen(j->text), YC_FS_FILE_PRIVATE, NULL)) fprintf(stderr, "ycode core: %s not written\n", path);
    if (j->gone) yc_fs_rmtree(j->gone, 8, NULL);
    free(d); free(dir); free(path);
}
static void save_after(void *u, bool ran) { (void)ran; save_job *j = u; free(j->text); free(j->gone); free(j); }

static void saved(const char *gone_id) {
    save_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->text = to_json();
    if (gone_id) { char *d = yc_data_dir(); j->gone = yc_printf("%s/remote/%s", d, gone_id); free(d); }
    yc_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = "envs" };
    yc_sched(&o, save_work, save_after, j);
    yc_envs_emit();
}

void yc_envs_emit(void) {
    load();
    uint32_t to = yc_clients_local();   /* this computer's windows only: a remote client is not told of its other environments */
    if (!to) return;
    yc_msg *m = yc_msg_new(EV_ENVS);
    m->s1 = to_json();
    m->to = to;
    yc_emit(m);
}

static env *find(const char *id) {
    for (int i = 0; id && i < nenvs; i++) if (!strcmp(envs[i].id, id)) return &envs[i];
    return NULL;
}

static void new_id(char *out, size_t cap) {
    unsigned char r[6];
    if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) memset(r, 7, sizeof r);
    yc_snprintf(out, cap, "e%02x%02x%02x%02x%02x%02x", r[0], r[1], r[2], r[3], r[4], r[5]);
}

void yc_envs_command(int op, const char *s1, const char *s2, const char *s3) {
    load();
    if (op == YC_ENV_SET && s1) {
        yyjson_doc *d = yyjson_read(s1, strlen(s1), 0);
        yyjson_val *o = yyjson_doc_get_root(d);
        const char *id = yyjson_is_obj(o) ? yc_jstr(o, "id") : NULL;
        env *e = id && *id ? find(id) : NULL;
        if (!yyjson_is_obj(o) || (id && *id && !e)) { yyjson_doc_free(d); return; }
        if (!e) {
            if (nenvs >= YC_ENVS) { yc_toast(YC_T("core-envs-full"), 2); yyjson_doc_free(d); return; }
            e = &envs[nenvs++];
            memset(e, 0, sizeof *e);
            new_id(e->id, sizeof e->id);
        }
        if (yc_jstr(o, "name")) field(e->name, sizeof e->name, yc_jstr(o, "name"));
        if (yc_jstr(o, "route")) {   /* another route may be another machine: its identity learned again */
            if (strcmp(e->route, yc_jstr(o, "route"))) e->machine[0] = 0;
            field(e->route, sizeof e->route, yc_jstr(o, "route"));
        }
        if (yc_jstr(o, "platform")) field(e->platform, sizeof e->platform, yc_jstr(o, "platform"));
        yyjson_doc_free(d);
        saved(NULL);
    } else if (op == YC_ENV_DELETE && s1) {
        env *e = find(s1);
        if (!e) return;
        char id[24];
        yc_snprintf(id, sizeof id, "%s", e->id);
        int k = (int)(e - envs);
        memmove(&envs[k], &envs[k + 1], sizeof(env) * (size_t)(nenvs - k - 1));
        nenvs--;
        char *key = yc_printf("env:%s", id);
        yc_store_put_ui(key, NULL);   /* its window's state, and (on the IO lane) its folder: its display cache */
        free(key);
        saved(id);
    } else if (op == YC_ENV_SEEN && s1) {
        env *e = find(s1);
        if (!e) return;
        if (!e->machine[0] && s2) field(e->machine, sizeof e->machine, s2);
        e->last_at = (int64_t)yc_now();
        field(e->last_route, sizeof e->last_route, s3);
        saved(NULL);
    }
}

/* CMD_UI_STATE_GET: an environment's window state, to the client that asked */
void yc_envs_ui_state(const char *id) {
    yc_msg *u = yc_msg_new(EV_UI_STATE);
    char *key = yc_printf("env:%s", id ? id : "");
    u->s1 = id && find(id) ? yc_store_get_ui(key) : NULL;
    u->s2 = yc_strdup(id ? id : "");
    free(key);
    yc_emit(u);
}
