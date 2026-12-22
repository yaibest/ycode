/* The devices that came to this core remotely (docs/design/remote/remote.md "设备表"): <data>/remote/devices.json (0600,
 * at most YC_DEVICES), RK_DEVICES, CMD_DEVICE. A device is known by its key: the libnpf session's peer key (through the
 * helper), else the name its window gave (by SSH: "device-<its machine id>"). Each: its route, when it was last seen,
 * the most it may (a grade below the one it came with: "view" for one that should only look), revoked (refused at its
 * next hello, its connections ended now). libnpf keeps its own list of paired keys; with the platform (plan 09 step 3)
 * a revoke also drops the pairing there through the helper.
 *
 * Read when the core starts (a small file), written on the IO lane. Loop thread only. */
#include "core/core_internal.h"
#include "core/lanes.h"
#include "core/res.h"
#include "proto/route.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char key[96], name[72], route[8];
    int scope;          /* YC_SCOPE_VIEW / FULL: the most it may; 0 as it comes */
    int64_t last_seen;
    bool revoked;
} device;

static device devs[YC_DEVICES];
static int ndevs;
static bool loaded;

static char *devices_path(void) { char *d = yb_data_dir(); char *p = yb_printf("%s/remote/devices.json", d); free(d); return p; }

static void load(void) {
    if (loaded) return;
    loaded = true;
    char *path = devices_path();
    size_t n = 0;
    char *text = yb_fs_read(path, 512u << 10, &n);
    free(path);
    yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
    free(text);
    size_t i, max;
    yyjson_val *o;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, max, o) {
        if (ndevs >= YC_DEVICES || !ya_jstr(o, "key")) continue;
        device *v = &devs[ndevs++];
        memset(v, 0, sizeof *v);
        yb_snprintf(v->key, sizeof v->key, "%s", ya_jstr(o, "key"));
        yb_snprintf(v->name, sizeof v->name, "%s", ya_jstr(o, "name") ? ya_jstr(o, "name") : "");
        yb_snprintf(v->route, sizeof v->route, "%s", ya_jstr(o, "route") ? ya_jstr(o, "route") : "");
        v->scope = (int)yyjson_get_int(yyjson_obj_get(o, "scope"));
        v->last_seen = yyjson_get_sint(yyjson_obj_get(o, "last_seen"));
        v->revoked = yyjson_get_bool(yyjson_obj_get(o, "revoked"));
    }
    yyjson_doc_free(d);
}

static char *to_json(bool with_connected) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *a = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, a);
    for (int i = 0; i < ndevs; i++) {
        device *v = &devs[i];
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, a);
        yyjson_mut_obj_add_str(d, o, "key", v->key);
        yyjson_mut_obj_add_str(d, o, "name", v->name);
        yyjson_mut_obj_add_str(d, o, "route", v->route);
        yyjson_mut_obj_add_int(d, o, "scope", v->scope);
        yyjson_mut_obj_add_int(d, o, "last_seen", v->last_seen);
        yyjson_mut_obj_add_bool(d, o, "revoked", v->revoked);
        if (with_connected) yyjson_mut_obj_add_bool(d, o, "connected", yc_clients_device_connected(v->key));
    }
    char *json = yyjson_mut_write(d, with_connected ? 0 : YYJSON_WRITE_PRETTY, NULL);
    yyjson_mut_doc_free(d);
    char *out = yb_strdup(json ? json : "[]");
    free(json);
    return out;
}

static void save_work(void *u) {
    char *text = u, *d = yb_data_dir(), *dir = yb_printf("%s/remote", d), *path = devices_path();
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    yb_fs_write_atomic(path, text, strlen(text), YB_FS_FILE_PRIVATE, NULL);
    free(d); free(dir); free(path);
}
static void save_after(void *u, bool ran) { (void)ran; free(u); }

static void changed(void) {
    yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP, .serial = "devices" };
    yb_sched(&o, save_work, save_after, to_json(false));
    yc_res_invalidate((yc_rkey){ RK_DEVICES, 0, 0, NULL });
}

static device *find(const char *key) {
    for (int i = 0; key && i < ndevs; i++) if (!strcmp(devs[i].key, key)) return &devs[i];
    return NULL;
}

/* a remote client said hello (clients.c): remembered; the grade it may have (YC_SCOPE_*), 0 when it is refused */
int yc_devices_seen(const char *key, const char *name, const char *route, int scope) {
    load();
    device *v = find(key);
    if (!v) {
        if (ndevs == YC_DEVICES) {   /* full: the one seen longest ago goes */
            int old = 0;
            for (int i = 1; i < ndevs; i++) if (devs[i].last_seen < devs[old].last_seen && !devs[i].revoked) old = i;
            memmove(&devs[old], &devs[old + 1], sizeof(device) * (size_t)(ndevs - old - 1));
            ndevs--;
        }
        v = &devs[ndevs++];
        memset(v, 0, sizeof *v);
        yb_snprintf(v->key, sizeof v->key, "%s", key);
    }
    if (v->revoked) return 0;
    yb_snprintf(v->name, sizeof v->name, "%s", name ? name : "");
    yb_snprintf(v->route, sizeof v->route, "%s", route ? route : "");
    v->last_seen = (int64_t)yb_now();
    changed();
    return v->scope && v->scope < scope ? v->scope : scope;
}

void yc_devices_gone(void) { if (loaded) yc_res_invalidate((yc_rkey){ RK_DEVICES, 0, 0, NULL }); }   /* (its "connected") */

typedef struct { char *dir; char key[96]; } unpair_job;
static void unpair_work(void *u) {
    unpair_job *j = u;
    char *rd = yb_printf("%s/remote/requests", j->dir), *path = yb_printf("%s/unpair%llx.req", rd, (unsigned long long)uv_hrtime());
    char *json = yb_printf("{\"op\":\"unpair\",\"key\":\"%s\"}", j->key);
    yb_fs_mkdirs(rd, YB_FS_PRIVATE, NULL);
    yb_fs_write_atomic(path, json, strlen(json), YB_FS_FILE_PRIVATE, NULL);
    free(rd); free(path); free(json);
}
static void unpair_after(void *u, bool ran) { (void)ran; unpair_job *j = u; free(j->dir); free(j); }

void yc_devices_command(int op, const char *key, int scope) {
    load();
    device *v = find(key);
    if (!v) return;
    if (op == YC_DEVICE_SCOPE) {
        v->scope = scope == YC_SCOPE_VIEW || scope == YC_SCOPE_FULL ? scope : 0;
        yc_clients_device_scope(key, v->scope);   /* (its connections now: the lower grade at once) */
    } else if (op == YC_DEVICE_REVOKE) {
        v->revoked = true;
        yc_clients_device_drop(key);
#ifdef YC_HAVE_DESK
        yc_desk_rekey();   /* (any grade may have had it: a "view" one sees the desktop too) */
#endif
        if (!strncmp(v->key, "key:", 4)) {   /* paired through libnpf: the helper removes its pairing too (its request file) */
            if (v->scope != YC_SCOPE_VIEW) yc_remote_rotate_key();   /* it may have had the direct key: changed */
            char *d = yb_data_dir();
            unpair_job *j = calloc(1, sizeof *j);
            if (!j) abort();
            j->dir = d;
            yb_snprintf(j->key, sizeof j->key, "%s", v->key);
            yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP };
            yb_sched(&o, unpair_work, unpair_after, j);
        }
    } else if (op == YC_DEVICE_FORGET) {
        int k = (int)(v - devs);
        memmove(&devs[k], &devs[k + 1], sizeof(device) * (size_t)(ndevs - k - 1));
        ndevs--;
    }
    changed();
}

char *yc_res_devices_now(yc_rkey key, size_t *n, char **err) {
    (void)key; (void)err;
    load();
    char *s = to_json(true);
    *n = strlen(s);
    return s;
}
