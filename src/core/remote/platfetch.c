/* A platform by its address (docs/design/remote/platform.md "运营的第二轮": the client sets the platform's address):
 * "plat.example.com" (or a URL) is fetched as https://plat.example.com/.well-known/ycode-platform.json (http only to
 * this computer: core/net), parsed (proto/platform.c), and compared with the platforms this computer keeps (its own,
 * remote/platform.json, and its environments', remote/platforms/<id>.json): one at the same host with another root is
 * told ("changed": the address now gives another platform; the window asks before taking it). The answer goes to the
 * window that asked (EV_REMOTE_KEY i1 4: s1 the config, s3 {name, id, url, changed, old}; s2 why not) and to
 * remote/platform-fetch.json (`ycode remote platform set`). Nothing is kept here: the window or the CLI takes it. */
#include "core/core_internal.h"
#include "core/net/net.h"
#include "core/lanes.h"
#include "proto/platform.h"
#include "proto/route.h"
#include "os/fs.h"
#include <uv.h>
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { uint64_t gen, req; uint32_t client; } F;

typedef struct { char *config; size_t n; char host[256], id[17], name[128], url[256], old[17]; bool changed, ok; char why[64]; uint64_t gen; uint32_t client; } fetch_job;

/* a server URL's host and port ("wss://h:p/sig" -> "h:p") */
static void host_of(const char *url, char *out, size_t cap) {
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    yb_snprintf(out, cap, "%.*s", (int)strcspn(p, "/?#"), p);
}

static void compare_one(fetch_job *j, const char *path) {
    size_t n = 0;
    char *text = yb_fs_read(path, YC_PLATFORM_MAX, &n);
    yc_platform p;
    const char *why = NULL;
    if (text && yc_platform_parse(text, n, &p, &why)) {
        char h[256];
        host_of(p.server_url, h, sizeof h);
        if (!strcmp(h, j->host) && strcmp(p.id, j->id) && !j->changed) { j->changed = true; yb_snprintf(j->old, sizeof j->old, "%s", p.id); }
        yc_platform_free(&p);
    }
    free(text);
}

/* IO lane: the platforms kept, compared */
static void compare_work(void *u) {
    fetch_job *j = u;
    char *own = yb_printf("%s/remote/platform.json", CORE.data_dir), *dir = yb_printf("%s/remote/platforms", CORE.data_dir);
    compare_one(j, own);
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        int count = 0;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF && count++ < 256) {   /* (the environments' platforms: YC_ENVS at most) */
            size_t l = strlen(e.name);
            if (l < 6 || strcmp(e.name + l - 5, ".json")) continue;
            char *p = yb_printf("%s/%s", dir, e.name);
            compare_one(j, p);
            free(p);
        }
    }
    uv_fs_req_cleanup(&req);
    /* the CLI's copy of the answer */
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_uint(d, o, "gen", j->gen);
    if (j->ok) {
        yyjson_mut_obj_add_strcpy(d, o, "name", j->name);
        yyjson_mut_obj_add_strcpy(d, o, "id", j->id);
        yyjson_mut_obj_add_strcpy(d, o, "url", j->url);
        yyjson_mut_obj_add_bool(d, o, "changed", j->changed);
        if (j->changed) yyjson_mut_obj_add_strcpy(d, o, "old", j->old);
        yyjson_mut_obj_add_strncpy(d, o, "config", j->config, j->n);
    } else yyjson_mut_obj_add_strcpy(d, o, "why", j->why);
    size_t len = 0;
    char *json = yyjson_mut_write(d, 0, &len);
    yyjson_mut_doc_free(d);
    char *rd = yb_printf("%s/remote", CORE.data_dir), *path = yb_printf("%s/platform-fetch.json", rd);
    yb_fs_mkdirs(rd, YB_FS_PRIVATE, NULL);
    if (json) yb_fs_write_atomic(path, json, len, YB_FS_FILE_PRIVATE, NULL);
    free(json); free(rd); free(path); free(own); free(dir);
}

static void compare_after(void *u, bool ran) {
    fetch_job *j = u;
    (void)ran;
    if (j->gen == F.gen) {
        yc_msg *m = yc_msg_new(EV_REMOTE_KEY);
        m->i1 = 4;
        if (j->ok) {
            m->s1 = yb_strndup(j->config, j->n);
            yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_doc_set_root(d, o);
            yyjson_mut_obj_add_strcpy(d, o, "name", j->name);
            yyjson_mut_obj_add_strcpy(d, o, "id", j->id);
            yyjson_mut_obj_add_strcpy(d, o, "url", j->url);
            yyjson_mut_obj_add_bool(d, o, "changed", j->changed);
            if (j->changed) yyjson_mut_obj_add_strcpy(d, o, "old", j->old);
            m->s3 = yyjson_mut_write(d, 0, NULL);
            yyjson_mut_doc_free(d);
        } else m->s2 = yc_t(j->why, NULL, NULL);
        if (j->client) m->to = yc_client_bit(j->client);
        yc_emit(m);
    }
    free(j->config);
    free(j);
}

static void finish(fetch_job *j) {
    yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "platfetch" };
    yb_sched(&o, compare_work, compare_after, j);
}

static void on_done(void *u, uint64_t id, const yc_net_result *r) {
    fetch_job *j = u;
    (void)id;
    F.req = 0;
    yc_platform p;
    const char *why = NULL;
    if (r->err == YB_NET_OK && r->status == 200 && r->body && yc_platform_parse(r->body, r->nbody, &p, &why)) {
        j->ok = true;
        j->config = malloc(r->nbody + 1);
        if (!j->config) abort();
        memcpy(j->config, r->body, r->nbody);
        j->config[r->nbody] = 0;
        j->n = r->nbody;
        yb_snprintf(j->id, sizeof j->id, "%s", p.id);
        yb_snprintf(j->name, sizeof j->name, "%s", p.name);
        yb_snprintf(j->url, sizeof j->url, "%s", p.server_url);
        host_of(p.server_url, j->host, sizeof j->host);
        yc_platform_free(&p);
    } else {
        yb_snprintf(j->why, sizeof j->why, "%s", r->err != YB_NET_OK ? "core-platform-unreachable" : r->status != 200 ? "core-platform-no-config" : "core-platform-bad-config");
        if (r->err != YB_NET_OK || r->status != 200) fprintf(stderr, "ycode core: platform fetch: status %d err %d\n", r->status, r->err);
    }
    finish(j);
}

void yc_remote_platform_fetch(const char *addr) {
    if (F.req) { yc_net_cancel(F.req); F.req = 0; }
    fetch_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->gen = ++F.gen;
    j->client = F.client = yc_requester_now();
    char url[300];
    if (!addr || !yc_platform_address(addr, url, sizeof url)) {
        yb_snprintf(j->why, sizeof j->why, "%s", "core-platform-bad-address");
        finish(j);
        return;
    }
    yc_net_req q = { .url = url, .total_ms = 20000, .idle_ms = 15000, .max_body = YC_PLATFORM_MAX, .collect = true };
    yc_net_cb cb = { .on_done = on_done };
    F.req = yc_net_start(&q, &cb, j);
}
