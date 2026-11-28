/* Accounts added from the settings window (research/ycode-多账号与多供应商设计.html 2, 3): a profile of Claude Code
 * or Codex with a config folder of its own, written into <data dir>/agents.json. The person logs in there themselves
 * (the window shows the command); ycode makes the folder and links its sessions folder to the one of the agent it is
 * added from (the CLI's default, for the CLI itself), so a thread switched between accounts goes on in the same session (t3code's Codex "shadow home", for Claude the same).
 * Removing takes the entry out of agents.json and leaves the folder (its login is the person's).
 *
 * The file work runs on the IO lane, one at a time (serial "agents.json"); the catalog is loaded again after. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/sched.h"
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AGENTS_JSON_MAX (1u << 20)   /* agents.json read at most; a longer one is not rewritten (an error said) */

typedef struct {
    bool add;
    char *id, *name, *base, *home;   /* home ~ expanded */
    char *path;                      /* agents.json */
    char *link_to;                   /* add: the CLI's default sessions folder the new one links to, NULL none */
    char *link_name;                 /* "projects" / "sessions" */
    char *err;
} account_job;

static char *expand(const char *p) {
    if (!p || p[0] != '~') return yc_strdup(p);
    char home[1024];
    size_t n = sizeof home;
    if (uv_os_homedir(home, &n) != 0) return yc_strdup(p);
    return yc_printf("%s%s", home, p + 1);
}

static bool mkdirs(const char *path) {
    char *p = yc_strdup(path);
    bool ok = true;
    for (char *s = p + 1; ; s++) {
        if (*s == '/' || *s == '\\' || !*s) {
            char c = *s;
            *s = 0;
            uv_fs_t req;
            int r = uv_fs_mkdir(NULL, &req, p, 0700, NULL);
            uv_fs_req_cleanup(&req);
            if (r != 0 && r != UV_EEXIST) ok = false;
            *s = c;
            if (!c) break;
        }
    }
    free(p);
    return ok;
}

/* on the pool: agents.json rewritten (a temporary file renamed over it), the folder made and linked */
static void account_work(void *u) {
    account_job *j = u;
    size_t len = 0;
    char *json = yc_read_file(j->path, AGENTS_JSON_MAX, &len);
    yyjson_doc *d = json ? yyjson_read(json, len, 0) : NULL;
    if (json && !yyjson_is_arr(yyjson_doc_get_root(d))) { j->err = yc_strdup("agents.json is not a list: fix it by hand first."); goto out; }
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(md);
    size_t i, n;
    yyjson_val *o;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *id = yc_jstr(o, "id");
        if (!j->add && id && !strcmp(id, j->id)) continue;   /* the one removed */
        yyjson_mut_arr_append(arr, yyjson_val_mut_copy(md, o));
    }
    if (j->add) {
        if (!mkdirs(j->home)) { j->err = yc_printf("Could not make the folder %s.", j->home); yyjson_mut_doc_free(md); goto out; }
        if (j->link_to) {   /* its sessions in the default folder: switching accounts keeps the session */
            char *mine = yc_printf("%s/%s", j->home, j->link_name);
            uv_fs_t req;
            bool there = uv_fs_lstat(NULL, &req, mine, NULL) == 0;
            uv_fs_req_cleanup(&req);
            if (!there) {
                mkdirs(j->link_to);
                uv_fs_symlink(NULL, &req, j->link_to, mine, UV_FS_SYMLINK_DIR | UV_FS_SYMLINK_JUNCTION, NULL);
                uv_fs_req_cleanup(&req);
            }
            free(mine);
        }
        yyjson_mut_val *e = yyjson_mut_obj(md);
        yyjson_mut_obj_add_strcpy(md, e, "id", j->id);
        yyjson_mut_obj_add_strcpy(md, e, "name", j->name);
        yyjson_mut_obj_add_strcpy(md, e, "base", j->base);
        yyjson_mut_obj_add_strcpy(md, e, "home", j->home);
        yyjson_mut_arr_append(arr, e);
    }
    yyjson_mut_doc_set_root(md, arr);
    char *out = yyjson_mut_write(md, YYJSON_WRITE_PRETTY, NULL);
    yyjson_mut_doc_free(md);
    char *tmp = yc_printf("%s.tmp", j->path);
    FILE *f = fopen(tmp, "wb");
    bool ok = f && out;
    if (f) {
        size_t on = out ? strlen(out) : 0;
        ok = ok && fwrite(out, 1, on, f) == on;
        ok = fclose(f) == 0 && ok;
    }
    uv_fs_t req;
    if (ok && uv_fs_rename(NULL, &req, tmp, j->path, NULL) == 0) uv_fs_req_cleanup(&req);
    else { remove(tmp); j->err = yc_printf("Could not write %s.", j->path); }
    free(tmp);
    free(out);
out:
    yyjson_doc_free(d);
    free(json);
}

static void account_after(void *u, bool ran) {
    account_job *j = u;
    if (ran && !j->err) {
        yc_agents_load();
        yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });
    } else if (j->err) yc_toast(j->err, 2);
    free(j->id); free(j->name); free(j->base); free(j->home); free(j->path); free(j->link_to); free(j->link_name); free(j->err);
    free(j);
}

/* CMD_AGENT_ACCOUNT: add (base the CLI's agent, name, home its folder) or remove (base: the profile's id) */
void yc_agent_account(bool add, const char *base, const char *name, const char *home) {
    const yc_agent *b = yc_agent_find(base);
    if (!b) return;
    if (!add && !b->user) return;   /* only what agents.json has */
    bool claude = b->driver == &YC_DRIVER_CLAUDE, codex = b->driver == &YC_DRIVER_CODEX;
    if (add && ((!claude && !codex) || !name || !*name || !home || !*home)) return;
    account_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->add = add;
    j->path = yc_printf("%s/agents.json", CORE.data_dir);
    if (add) {
        for (int n = 2; n < 1000 && !j->id; n++) {   /* <base>-2, -3...: the first free */
            char *id = yc_printf("%s-%d", b->id, n);
            if (!yc_agent_find(id)) j->id = id; else free(id);
        }
        if (!j->id) { free(j->path); free(j); return; }
        j->name = yc_strdup(name);
        j->base = yc_strdup(b->base ? b->base : b->id);   /* a profile of the CLI itself, not of another profile */
        j->home = expand(home);
        j->link_name = yc_strdup(claude ? "projects" : "sessions");
        /* the sessions of the agent it is added from: its own folder's (a profile's), else the CLI's default */
        char *def = b->home ? yc_strdup(b->home) : expand(claude ? "~/.claude" : "~/.codex");
        j->link_to = yc_printf("%s/%s", def, j->link_name);
        free(def);
    } else j->id = yc_strdup(b->id);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .flags = YC_TASK_KEEP, .serial = "agents.json" }, account_work, account_after, j);
}
