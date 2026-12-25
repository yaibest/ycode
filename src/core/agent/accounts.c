/* Accounts and providers added from the settings window (research/ycode-多账号与多供应商设计.html 2, 3): a profile of Claude Code
 * or Codex (or another CLI isolate.h has a row for) with a config folder of its own, written into <data dir>/agents.json. The person logs in there themselves
 * (the window shows the command); ycode makes the folder and links its sessions folder to the one of the agent it is
 * added from (the CLI's default, for the CLI itself), so a thread switched between accounts goes on in the same session (t3code's Codex "shadow home", for Claude the same).
 * Removing takes the entry out of agents.json and leaves the folder (its login is the person's).
 *
 * A provider (research/ycode-多账号与多供应商设计.html 7) is an entry the window writes whole: its API's URL, its key, its
 * models picked from the list the API gave. The key is kept in agents.json as written (the usual way of such apps: the
 * file is the person's, 0600); a change that leaves the key empty keeps the one there was.
 *
 * The file work runs on the IO lane, one at a time (serial "agents.json"); the catalog is loaded again after. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/lanes.h"
#include "core/agent/isocheck.h"
#include "core/agent/isolate.h"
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
    char *global;                    /* add: Claude Code's own folder, whose instructions the account reads too (AC2); NULL not */
    char *entry;                     /* a provider's entry, its id set: added, or in place of the one with that id */
    char *err;
    char *warn;                      /* added, but its sessions folder not linked: said after */
} account_job;

static char *expand(const char *p) {   /* "~/x" from the home folder, with "/" (yb_path_fwd) */
    char *d = yb_path_expand(p);
    if (d) yb_path_fwd(d);
    return d;
}

/* on the pool: agents.json rewritten (a temporary file renamed over it), the folder made and linked */
static void account_work(void *u) {
    account_job *j = u;
    size_t len = 0;
    char *json = yb_fs_read(j->path, AGENTS_JSON_MAX, &len);
    yyjson_doc *d = json ? yyjson_read(json, len, 0) : NULL;
    if (json && !yyjson_is_arr(yyjson_doc_get_root(d))) { j->err = yb_strdup(YC_T("core-agents-json-not-list")); goto out; }
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(md);
    size_t i, n;
    yyjson_val *o, *replaced = NULL;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *id = ya_jstr(o, "id");
        if (!j->add && !j->entry && id && !strcmp(id, j->id)) continue;   /* the one removed */
        if (j->entry && id && !strcmp(id, j->id)) { replaced = o; continue; }   /* changed: put back below, its key kept if not given */
        yyjson_mut_arr_append(arr, yyjson_val_mut_copy(md, o));
    }
    if (j->entry) {
        yyjson_doc *ed = yyjson_read(j->entry, strlen(j->entry), 0);
        yyjson_mut_val *e = yyjson_val_mut_copy(md, yyjson_doc_get_root(ed));
        const char *key = ya_jstr(yyjson_doc_get_root(ed), "key");
        if ((!key || !*key) && replaced && ya_jstr(replaced, "key")) {
            yyjson_mut_obj_remove_key(e, "key");
            yyjson_mut_obj_add_strcpy(md, e, "key", ya_jstr(replaced, "key"));
        }
        /* batch 13: how its quota is asked, and its other credential: kept when the window did not send them */
        static const char *const KEEP[] = { "quota", "quota_cred", "full_arg" };
        for (size_t q = 0; q < sizeof KEEP / sizeof KEEP[0] && replaced; q++)
            if (!yyjson_mut_obj_get(e, KEEP[q]) && yyjson_obj_get(replaced, KEEP[q]))
                yyjson_mut_obj_add(e, yyjson_mut_strcpy(md, KEEP[q]), yyjson_val_mut_copy(md, yyjson_obj_get(replaced, KEEP[q])));
        /* a variable sent back as the hint the window was given (a secret's): the value it had */
        yyjson_mut_val *env = yyjson_mut_obj_get(e, "env");
        yyjson_val *old_env = replaced ? yyjson_obj_get(replaced, "env") : NULL;
        size_t ei, en;
        yyjson_mut_val *ek, *ev;
        if (yyjson_mut_is_obj(env) && yyjson_is_obj(old_env)) yyjson_mut_obj_foreach(env, ei, en, ek, ev) {
            const char *name = yyjson_mut_get_str(ek), *was = ya_jstr(old_env, name);
            char *hint = was ? yc_key_hint(was) : NULL;
            if (hint && yyjson_mut_get_str(ev) && !strcmp(hint, yyjson_mut_get_str(ev))) yyjson_mut_set_str(ev, was);   /* was lives in d, freed after the file is written */
            free(hint);
        }
        yyjson_doc_free(ed);
        if (e) yyjson_mut_arr_append(arr, e);
    }
    if (j->add) {
        int me = 0;
        if (!yb_fs_mkdirs(j->home, YB_FS_PRIVATE, &me)) {
            j->err = me == UV_ENOTDIR ? yc_t("core-account-folder-file", j->home, NULL) : yc_t("core-mkdir-failed", j->home, yb_fs_err_text(me));
            yyjson_mut_doc_free(md);
            goto out;
        }
        if (j->link_to) {   /* its sessions in the default folder: switching accounts keeps the session */
            char *mine = yb_printf("%s/%s", j->home, j->link_name);
            if (yb_fs_kind_of(mine, false) == YB_FS_NONE) {
                int r = 0;
                if (!yb_fs_mkdirs(j->link_to, YB_FS_PRIVATE, &r) || !yb_fs_link_dir(j->link_to, mine, &r))
                    j->warn = yc_t("core-account-link-failed", j->link_to, yb_fs_err_text(r));   /* added all the same */
            }
            free(mine);
        }
        int ie = 0;
        if (j->global && !yc_claude_instructions_link(j->home, j->global, &ie) && !j->warn)
            j->warn = yc_t("core-account-instructions-failed", j->home, yb_fs_err_text(ie));   /* added all the same */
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
    int we = UV_ENOMEM;   /* only its owner reads it: it holds keys */
    if (!out || !yb_fs_write_atomic(j->path, out, strlen(out), YB_FS_FILE_PRIVATE, &we)) j->err = yc_t("core-write-failed-why", j->path, yb_fs_err_text(we));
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
        if (j->warn) yc_toast(j->warn, 0);
    } else if (j->err) yc_toast(j->err, 2);
    free(j->id); free(j->name); free(j->base); free(j->home); free(j->path); free(j->link_to); free(j->link_name); free(j->global); free(j->err); free(j->warn); free(j->entry);
    free(j);
}

/* an add waiting to know whether its CLI keeps accounts apart (AC4) */
typedef struct { char *base, *name, *home; bool instructions; } add_wait;
static void add_wait_free(add_wait *h) { free(h->base); free(h->name); free(h->home); free(h); }
static void add_again(void *u) {
    add_wait *h = u;
    yc_agent_account(true, h->base, h->name, h->home, h->instructions);
    add_wait_free(h);
}

/* CMD_AGENT_ACCOUNT: add (base the CLI's agent, name, home its folder) or remove (base: the profile's id) */
void yc_agent_account(bool add, const char *base, const char *name, const char *home, bool instructions) {
    const yc_agent *b = yc_agent_find(base);
    if (!b && !add) b = yc_direct_find(base);   /* (an endpoint asked directly only: removed the same way) */
    if (!b) return;
    if (!add && !b->user) return;   /* only what agents.json has */
    const yc_isolate *w = b->iso;
    if (add && (!w || !name || !*name || !home || !*home)) return;
    if (add && w->check) {
        add_wait *h = calloc(1, sizeof *h);
        if (!h) abort();
        h->base = yb_strdup(base); h->name = yb_strdup(name); h->home = yb_strdup(home);
        h->instructions = instructions;
        if (yc_isocheck_hold(b, add_again, h)) return;
        add_wait_free(h);
        char *err = NULL;
        if (!yc_isocheck_ok(b, &err)) { yc_toast(err, 2); free(err); return; }
    }
    account_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->add = add;
    j->path = yb_printf("%s/agents.json", CORE.data_dir);
    if (add) {
        for (int n = 2; n < 1000 && !j->id; n++) {   /* <base>-2, -3...: the first free */
            char *id = yb_printf("%s-%d", b->id, n);
            if (!yc_agent_find(id)) j->id = id; else free(id);
        }
        if (!j->id) { free(j->path); free(j); return; }
        j->home = yb_path_from_user(home, NULL);
        if (!j->home) {   /* a relative one would be the core's working folder's */
            char *e = yc_t("core-account-folder-relative", home, NULL);
            yc_toast(e, 2);
            free(e); free(j->home); free(j->id); free(j->path); free(j);
            return;
        }
        j->name = yb_strdup(name);
        j->base = yb_strdup(b->base ? b->base : b->id);   /* a profile of the CLI itself, not of another profile */
        if (w->sessions) {   /* the sessions of the agent it is added from: its own folder's (a profile's), else the CLI's default */
            char *def = b->home ? yb_strdup(b->home) : expand(w->def_home);
            j->link_name = yb_strdup(w->sessions);
            j->link_to = yb_printf("%s/%s", def, j->link_name);
            free(def);
        }
        if (b->driver == &YA_DRIVER_CLAUDE && instructions) j->global = expand("~/.claude");
    } else j->id = yb_strdup(b->id);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .flags = YB_TASK_KEEP, .serial = "agents.json" }, account_work, account_after, j);
}

typedef struct { char *home, *global; int err; } instr_job;

static void instr_work(void *u) {
    instr_job *j = u;
    if (!yc_claude_instructions_link(j->home, j->global, &j->err) && !j->err) j->err = UV_EIO;
}

static void instr_after(void *u, bool ran) {
    instr_job *j = u;
    if (ran && j->err) { char *e = yc_t("core-account-instructions-failed", j->home, yb_fs_err_text(j->err)); yc_toast(e, 2); free(e); }
    yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });   /* (the row's words are the list's) */
    free(j->home); free(j->global);
    free(j);
}

/* AC2: an account added before (or without them) reads the global instructions from now on: asked for in its row */
void yc_agent_instructions(const char *id) {
    const yc_agent *a = id ? yc_agent_find(id) : NULL;
    if (!a || !a->home || a->driver != &YA_DRIVER_CLAUDE) return;
    instr_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->home = yb_strdup(a->home);
    j->global = expand("~/.claude");
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .flags = YB_TASK_KEEP, .serial = "agents.json" }, instr_work, instr_after, j);
}

/* CMD_AGENT_ACCOUNT's provider: entry {id (none: new), name, base, url, key, wire, models_url, models}, checked here: a
 * base of Claude Code's or Codex's driver, a URL, a name; a new one gets an id from its name */
void yc_agent_provider_save(const char *entry_json) {
    yyjson_doc *d = entry_json ? yyjson_read(entry_json, strlen(entry_json), 0) : NULL;
    yyjson_val *e = yyjson_doc_get_root(d);
    const char *id = ya_jstr(e, "id"), *name = ya_jstr(e, "name"), *base = ya_jstr(e, "base"), *url = ya_jstr(e, "url"), *api = ya_jstr(e, "api");
    const yc_agent *b = base ? yc_agent_find(base) : NULL;
    const yc_agent *old = id && *id ? yc_agent_find(id) : NULL;
    if (!old && id && *id) old = yc_direct_find(id);
    /* a profile of Claude Code's or Codex's, or (api-client.md AP3) an endpoint asked directly only: an "api", no base */
    bool direct = api && (!strcmp(api, "chat") || !strcmp(api, "messages")) && !base;
    bool ok = yyjson_is_obj(e) && name && *name && url && *url && (direct || (b && (b->driver == &YA_DRIVER_CLAUDE || b->driver == &YA_DRIVER_CODEX)))
              && (!id || !*id || (old && old->user));
    if (!ok) { yyjson_doc_free(d); yc_toast(YC_T("core-provider-invalid"), 2); return; }
    account_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yb_printf("%s/agents.json", CORE.data_dir);
    if (old) j->id = yb_strdup(old->id);
    else {   /* <name's letters>, then -2, -3... until free */
        char slug[48];
        size_t k = 0;
        for (const char *c = name; *c && k < sizeof slug - 1; c++)
            slug[k++] = (*c >= 'A' && *c <= 'Z') ? (char)(*c + 32) : ((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9')) ? *c : '-';
        slug[k] = 0;
        if (!k || slug[0] == '-') yb_snprintf(slug, sizeof slug, "provider");
        for (int n = 1; n < 1000 && !j->id; n++) {
            char *cand = n == 1 ? yb_strdup(slug) : yb_printf("%s-%d", slug, n);
            if (!yc_agent_find(cand) && !yc_direct_find(cand)) j->id = cand; else free(cand);
        }
    }
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_val_mut_copy(md, e);
    yyjson_mut_obj_remove_key(o, "id");
    yyjson_mut_val *out = yyjson_mut_obj(md);   /* id first, then the rest as given */
    yyjson_mut_obj_add_strcpy(md, out, "id", j->id ? j->id : "provider");
    size_t i, n;
    yyjson_mut_val *k, *v;
    yyjson_mut_obj_foreach(o, i, n, k, v) yyjson_mut_obj_add(out, yyjson_mut_val_mut_copy(md, k), yyjson_mut_val_mut_copy(md, v));   /* copies: o is being walked */
    yyjson_mut_doc_set_root(md, out);
    j->entry = yyjson_mut_write(md, 0, NULL);
    yyjson_mut_doc_free(md);
    yyjson_doc_free(d);
    if (!j->id || !j->entry) { account_after(j, false); return; }
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .flags = YB_TASK_KEEP, .serial = "agents.json" }, account_work, account_after, j);
    yc_meta_refresh();   /* a provider was added or changed: models.dev's table may be a week old */
}

/* CMD_AGENT_ACCOUNT's agent (i1 3): {id (a built-in's, a custom one's, none: new), name, command, driver, args [], env {},
 * enabled}. A built-in's is its override in agents.json (only what is not its default: switched off, arguments after its
 * own, variables; none of them: the override goes); a custom one is a name, a command (on PATH or a path) and its
 * protocol: "acp", or "claude" / "codex" for a Claude Code or Codex of its own (another path, another version) */
void yc_agent_entry_save(const char *entry_json) {
    yyjson_doc *d = entry_json ? yyjson_read(entry_json, strlen(entry_json), 0) : NULL;
    yyjson_val *e = yyjson_doc_get_root(d);
    const char *id = ya_jstr(e, "id"), *name = ya_jstr(e, "name"), *cmd = ya_jstr(e, "command");
    const yc_agent *old = id && *id ? yc_agent_find(id) : NULL;
    bool builtin = old && old->builtin, enabled = !yyjson_is_bool(yyjson_obj_get(e, "enabled")) || yyjson_get_bool(yyjson_obj_get(e, "enabled"));
    if (!yyjson_is_obj(e) || (!builtin && (!name || !*name || !cmd || !*cmd)) || (old && !builtin && !old->user)) {
        yyjson_doc_free(d); yc_toast(YC_T("core-agent-invalid"), 2); return;
    }
    account_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yb_printf("%s/agents.json", CORE.data_dir);
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *out = yyjson_mut_obj(md);
    size_t nargs = yyjson_arr_size(yyjson_obj_get(e, "args")), nenv = yyjson_obj_size(yyjson_obj_get(e, "env"));
    if (builtin) {
        j->id = yb_strdup(old->id);
        if (enabled && !nargs && !nenv) {   /* its defaults: no override */
            yyjson_mut_doc_free(md); yyjson_doc_free(d);
            yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .flags = YB_TASK_KEEP, .serial = "agents.json" }, account_work, account_after, j);
            return;
        }
        yyjson_mut_obj_add_strcpy(md, out, "id", old->id);
        if (!enabled) yyjson_mut_obj_add_bool(md, out, "enabled", false);
    } else {
        if (old) j->id = yb_strdup(old->id);
        else {   /* <name's letters>, then -2, -3... until free */
            char slug[48];
            size_t k = 0;
            for (const char *c = name; *c && k < sizeof slug - 1; c++)
                slug[k++] = (*c >= 'A' && *c <= 'Z') ? (char)(*c + 32) : ((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9')) ? *c : '-';
            slug[k] = 0;
            if (!k || slug[0] == '-') yb_snprintf(slug, sizeof slug, "agent");
            for (int n = 1; n < 1000 && !j->id; n++) {
                char *cand = n == 1 ? yb_strdup(slug) : yb_printf("%s-%d", slug, n);
                if (!yc_agent_find(cand)) j->id = cand; else free(cand);
            }
        }
        if (!j->id) { yyjson_mut_doc_free(md); yyjson_doc_free(d); account_after(j, false); return; }
        yyjson_mut_obj_add_strcpy(md, out, "id", j->id);
        yyjson_mut_obj_add_strcpy(md, out, "name", name);
        yyjson_mut_obj_add_strcpy(md, out, "command", cmd);
        const char *drv = ya_jstr(e, "driver");   /* its protocol: ACP, or Claude Code's or Codex's own */
        yyjson_mut_obj_add_str(md, out, "driver", drv && (!strcmp(drv, "claude") || !strcmp(drv, "codex")) ? drv : "acp");
        if (!enabled) yyjson_mut_obj_add_bool(md, out, "enabled", false);
    }
    if (nargs) yyjson_mut_obj_add_val(md, out, "args", yyjson_val_mut_copy(md, yyjson_obj_get(e, "args")));
    if (nenv) yyjson_mut_obj_add_val(md, out, "env", yyjson_val_mut_copy(md, yyjson_obj_get(e, "env")));
    yyjson_mut_doc_set_root(md, out);
    j->entry = yyjson_mut_write(md, 0, NULL);
    yyjson_mut_doc_free(md);
    yyjson_doc_free(d);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .flags = YB_TASK_KEEP, .serial = "agents.json" }, account_work, account_after, j);
}
