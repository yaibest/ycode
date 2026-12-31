/* The core thread: a libuv loop that takes CMD_* messages from the UI, owns
 * every project, thread and agent, and answers with EV_* messages.
 * See core_internal.h for how the core's files divide the work. */
#include "base/util.h"
#include "proto/evhead.h"
#include "proto/link.h"
#include "core/remote/service.h"
#include "core/core_internal.h"
#include "core/agent/errand.h"
#include "core/bot/look.h"
#include "core/bot/watch.h"
#include "core/bot/hook.h"
#include "core/agent/intro.h"
#include "core/agent/tasks.h"
#include "core/shrun.h"
#include "core/agent/isocheck.h"
#include "core/group/group.h"
#include "core/lead/leads.h"
#include "rpc/acp.h"   /* (YAgent: ya_rpc_backlog) */
#include "os/net.h"
#include "os/ws.h"
#ifndef _WIN32
#include <sys/stat.h>
#endif
#include "os/trash.h"   /* yb_reveal */
#include <signal.h>
#include "os/daemon.h"
#include "core/mcp/mcp.h"
#include "core/agent/roles.h"
#include "proto/route.h"
#include "os/env.h"
#include "core/git/turnfolders.h"
#include "core/git/gitops.h"
#include "core/git/wttrees.h"
#include "core/res.h"
#include "core/usage/usage.h"
#include "core/lanes.h"
#include "core/store.h"
#include "proto/wire.h"
#include "os/proc.h"
#include "os/fs.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

yc_queue *yc_core_out;
void (*yc_core_wake)(void);

static struct {
    uv_thread_t thread;
    uv_async_t async;
    uv_timer_t flush;
    yc_queue *in;
    uv_mutex_t lock;   /* guards closed: a command sent from another thread after the loop let go of async is dropped */
    bool closed;
} L;

/* ---- projects and threads ---- */

/* a folder's path without trailing slashes ("/a/b/" is "/a/b"; "/" stays), malloc'd: a project's
 * name is its last part, and a slash after it made the name "b/" */
static char *folder_path(const char *path) {
    char *p = yb_path_fwd_dup(path);   /* Windows' "C:\\a\\b" (the folder dialog's) as "C:/a/b": ycode's own form */
    size_t n = strlen(p);
    size_t keep = n >= 3 && p[1] == ':' && p[2] == '/' ? 3 : 1;   /* a drive's top stays "C:/" ("C:" is that drive's current folder) */
    while (n > keep && (p[n - 1] == '/' || p[n - 1] == '\\')) p[--n] = 0;
    return p;
}

/* os/fs.h: the temporary files of writes the last run died in the middle of, in the data folder and the folders ycode
 * writes its own files to (not the projects': who saves there sweeps there) */
static void temps_work(void *u) {
    static const char *const SUB[] = { "", "/run", "/mcp", "/backups", "/attachments", "/roles", "/themes", "/syntaxes", "/update" };
    const char *dd = u;
    int n = 0;
    for (size_t i = 0; dd && i < sizeof SUB / sizeof SUB[0]; i++) {
        char *d = yb_printf("%s%s", dd, SUB[i]);
        n += yb_fs_sweep_temps(d);
        free(d);
    }
    if (n) fprintf(stderr, "ycode: %d temporary files of an earlier run removed\n", n);
}

static void temps_done(void *u, bool ran) { (void)ran; free(u); }

/* F9: a conversation as Markdown, written on the pool (a temporary file renamed over it) */
typedef struct { char *path, *text, *err; } export_job;

static void export_work(void *u) {
    export_job *j = u;
    if (!yb_fs_write_atomic(j->path, j->text, strlen(j->text), YB_FS_FILE_SHARED, NULL)) j->err = yc_t("core-write-failed", j->path, NULL);
}

static void export_after(void *u, bool ran) {
    export_job *j = u;
    if (ran && !j->err) { char *ok = yc_t("core-exported", j->path, NULL); yc_toast(ok, 1); free(ok); }
    else if (ran) yc_toast(j->err, 2);
    free(j->path); free(j->text); free(j->err);
    free(j);
}

static void export_thread(yc_thread *t, const char *path) {
    if (!yb_path_absolute(path)) return;   /* an absolute path (the save dialog's) */
    export_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yb_strdup(path);
    j->text = yc_thread_markdown(t->title, t->agent, t->items, t->nitems);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, export_work, export_after, j);
}

/* a folder made a project, named (NULL: by its folder); NULL when it is one already */
static void load_project(void *u, const yc_project_row *r);
static void load_thread(void *u, const yc_thread_row *r);
static void emit_thread_all(yc_thread *t);

/* 12-10: the set-aside project on that folder (removed from the list, its threads kept) shown again with its threads */
static yc_project *take_back_project(const char *path, const char *name) {
    int64_t id = yc_store_take_back_project(path);
    if (!id) return NULL;
    if (name) yc_store_rename_project(id, name);
    yc_store_load_project(id, &(yc_store_load_cb){ load_project, load_thread }, NULL);
    yc_trees_load(id);
    yc_intros_load(id);
    yc_leads_load(id);
    yc_project *p = yc_project_get(id);
    if (!p) return NULL;
    yc_emit_project(p);
    yc_lead_tell_again(id);
    for (yc_thread *t = CORE.threads; t; t = t->next) if (t->project == id && !t->parent) emit_thread_all(t);
    return p;
}

/* a folder given for a project: absolute, "~" expanded (yb_path_from_user); NULL told */
static char *project_folder(const char *raw) {
    char *full = yb_path_from_user(raw, NULL);
    if (!full) { char *e = yc_t("core-path-not-full", raw, NULL); yc_toast(e, 2); free(e); return NULL; }
    char *path = folder_path(full);
    free(full);
    return path;
}

yc_project *yc_add_project_named(const char *raw, const char *name) {
    if (!raw || !*raw) return NULL;
    char *path = project_folder(raw);
    if (!path) return NULL;
    for (yc_project *p = CORE.projects; p; p = p->next)
        if (!strcmp(p->path, path)) { yc_toast(YC_T("core-already-project"), 0); free(path); return NULL; }
    yc_project *back = take_back_project(path, name);
    if (back) { free(path); return back; }
    yc_project *p = calloc(1, sizeof *p);
    if (!p) abort();
    p->name = yb_strdup(name ? name : yb_basename(path));
    p->path = path;
    p->id = yc_store_add_project(p->name, p->path);
    if (p->id <= 0) { yc_toast(YC_T("core-project-still-going"), 0); free(p->name); free(p->path); free(p); return NULL; }   /* (not added: no project, not another's) */
    for (yc_project *o = CORE.projects; o; o = o->next) if (o->sort_order >= p->sort_order) p->sort_order = o->sort_order + 1;   /* last (the row's too) */
    p->next = CORE.projects;
    CORE.projects = p;
    yc_emit_project(p);
    return p;
}

void yc_project_rename(int64_t id, const char *name) {   /* J7: a bot's home, named after it */
    yc_project *p = yc_project_get(id);
    if (!p || !name || !*name || (p->name && !strcmp(p->name, name))) return;
    yb_replace(&p->name, name);
    yc_store_rename_project(id, name);
    yc_emit_project(p);
}

void yc_project_move(int64_t id, const char *raw) {
    yc_project *p = yc_project_get(id);
    if (!p || !raw || !*raw) return;
    char *path = project_folder(raw);
    if (!path) return;
    if ((!p->path || strcmp(p->path, path)) && yc_store_move_project(id, path)) {   /* (a project on that folder already: left as it was) */
        yb_replace(&p->path, path);
        yc_emit_project(p);
    }
    free(path);
}

/* a tile's name (CMD_PROJECT_ICON "=text"): 1..YC_TILE_LABEL characters of UTF-8, no control characters */
static bool tile_label_ok(const char *s) {
    size_t len = strlen(s);
    if (!len || len > 4 * YC_TILE_LABEL || yb_utf8_trim(s, len) != len) return false;
    int chars = 0;
    for (const unsigned char *c = (const unsigned char *)s; *c; c++) {
        if (*c < 0x20 || *c == 0x7f) return false;
        if ((*c & 0xc0) != 0x80) chars++;
    }
    return chars <= YC_TILE_LABEL;
}

static void cmd_add_project(const char *raw, int64_t space) {   /* space: batch 23, 0 none chosen (one taken back stays in its own) */
    yc_project *p = yc_add_project_named(raw, NULL);
    if (p && space && yc_space_known(space) && yc_project_into_space(p, space)) yc_emit_project(p);
}

static void unlink_thread(yc_thread *t) {
    for (yc_thread **pp = &CORE.threads; *pp; pp = &(*pp)->next)
        if (*pp == t) { *pp = t->next; return; }
}

static void delete_thread(yc_thread *t) {
    yc_errands_drop_of(t);
    if (t->errand) yc_errand_stop(t);   /* (told as any other's end, before it is told gone) */
    for (yc_thread *x = CORE.threads, *nx; x; x = nx) {   /* its sub-agents' conversations go with it */
        nx = x->next;
        if (x->parent == t->id) { delete_thread(x); nx = CORE.threads; }
    }
    yc_wt_forget(t);   /* one being made: cancelled, rolled back */
    yc_translate_thread_gone(t->id);   /* its translations running: stopped */
    yc_srv_thread_gone(t->id);
    yc_tasks_thread_gone(t->id);
    unlink_thread(t);
    yc_lead_thread_gone(t);   /* plan 30: the item it did, the list it kept */
    yc_turns_gone(t->id);
    yc_msg *g = yc_msg_new(EV_THREAD_GONE);
    g->thread = t->id;
    g->project = t->project;   /* (its project's summary counted again) */
    yc_emit(g);
    yc_project_dirty(t->home);
    yc_thread_free(t);
    yc_queue_room();   /* (was it at work: its place is free) */
}

/* the data folder's own id (B1): in its file "install-id", made once */
const char *yc_install_id(void) {
    static char id[9];
    if (id[0]) return id;
    char *path = yb_printf("%s/install-id", CORE.data_dir);
    size_t n = 0;
    char *have = yb_fs_read(path, 64, &n);
    if (have && n >= 8) { memcpy(id, have, 8); id[8] = 0; }
    free(have);
    bool ok = strlen(id) == 8;
    for (int i = 0; ok && i < 8; i++) ok = (id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f');
    if (!ok) {
        unsigned char r[4];
        if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) { uint64_t x = (uint64_t)(yb_now() * 1e6); memcpy(r, &x, 4); }
        yb_snprintf(id, sizeof id, "%02x%02x%02x%02x", r[0], r[1], r[2], r[3]);
        yb_fs_write_atomic(path, id, strlen(id), YB_FS_FILE_PRIVATE, NULL);
    }
    free(path);
    return id;
}

char *yc_checkpoint_prefix(const yc_thread *t) {
    return t->refs_ns ? yb_printf("refs/ycode/%s/checkpoints/%lld", t->refs_ns, (long long)t->id)
                      : yb_printf("refs/ycode/checkpoints/%lld", (long long)t->id);
}

char *yc_checkpoint_ref(const yc_thread *t, int turn) {
    char *p = yc_checkpoint_prefix(t);
    char *r = yb_printf("%s/%d", p, turn);
    free(p);
    return r;
}

/* B9: a parent keeps its newest YC_SUB_KEEP sub-agent conversations; older ones (not running) go with their items */
void yc_prune_children(int64_t parent) {
    for (;;) {
        int n = 0;
        yc_thread *oldest = NULL;
        for (yc_thread *x = CORE.threads; x; x = x->next)
            if (x->parent == parent) { n++; if (x->status != TH_RUNNING && !yc_errand_out(x) && (!oldest || x->id < oldest->id)) oldest = x; }
        if (n <= YC_SUB_KEEP || !oldest) return;
        yc_thread_delete(oldest);
    }
}

void yc_thread_delete(yc_thread *t) {
    yc_project *p = yc_project_get(t->project);
    yc_turns_drop(t);
    if (p) yc_job_drop_refs(t, p->path);   /* B1: its checkpoints go with it (the refs are the repository's, worktrees share them) */
    yc_store_delete_thread(t->id);
    yc_purge_kick();   /* C7: its rows a step at a time */
    delete_thread(t);
    yc_term_reclaim();
}

/* keep (12-10, the person removing it from the list): its threads' rows kept, set aside with it until its folder is added
 * again; else (a bot's folder, the bot deleted) deleted with it */
void yc_remove_project(int64_t id, bool keep) {
    yc_leads_project_gone(id);   /* (before its conversations: its items did not lose them) */
    for (yc_thread *x = CORE.threads, *nx; x; x = nx) {
        nx = x->next;
        if (x->project == id) { delete_thread(x); nx = CORE.threads; }   /* (out of memory only) from the start: its sub-agents went with it, nx may be one */
    }
    for (yc_project **pp = &CORE.projects; *pp; pp = &(*pp)->next)
        if ((*pp)->id == id) {
            yc_project *p = *pp;
            *pp = p->next;
            yc_projsum_forget(p);
            free(p->name); free(p->path); free(p->icon); free(p);
            break;
        }
    yc_intro_project_gone(id);
    if (keep) yc_store_set_aside_project(id);
    else { yc_store_delete_project(id); yc_purge_kick(); }
    yc_msg *g = yc_msg_new(EV_PROJECT_GONE);
    g->project = id;
    yc_emit(g);
    yc_srv_project_gone(id);   /* (kept aside: chosen again when it comes back) */
    yc_term_reclaim();   /* its folder's shells, its worktrees' */
}

/* CMD_PROJECT_MOVE (batch 14 D1): `id` before `before` (0: last); every project numbered again from 1, the ones whose
 * place changed told (EV_PROJECT i3) */
static int by_order(const void *a, const void *b) {
    const yc_project *x = *(yc_project *const *)a, *y = *(yc_project *const *)b;
    return x->sort_order != y->sort_order ? (x->sort_order < y->sort_order ? -1 : 1) : (x->id < y->id ? -1 : x->id > y->id);
}

/* RK_PROJECT_ICON's extra, on the loop: "folder \t choice" (choice "" none made: found in the folder) */
char *yc_project_icon_extra(int64_t id) {
    yc_project *p = yc_project_get(id);
    return p ? yb_printf("%s\t%s", p->path ? p->path : "", p->icon ? p->icon : "") : NULL;
}

void yc_project_place(int64_t id, int64_t before) {
    int n = 0;
    for (yc_project *p = CORE.projects; p; p = p->next) n++;
    yc_project *moved = yc_project_get(id);
    if (!moved || n < 2 || before == id) return;
    yc_project **list = malloc((size_t)n * sizeof *list);
    int64_t *ids = malloc((size_t)n * sizeof *ids);
    if (!list || !ids) abort();
    int k = 0;
    for (yc_project *p = CORE.projects; p; p = p->next) list[k++] = p;
    yb_qsort(list, (size_t)n, sizeof *list, by_order);
    int from = 0;
    while (list[from] != moved) from++;
    memmove(&list[from], &list[from + 1], (size_t)(n - 1 - from) * sizeof *list);
    int to = n - 1;   /* (before none, or not found: last) */
    for (int i = 0; i < n - 1; i++) if (list[i]->id == before) { to = i; break; }
    memmove(&list[to + 1], &list[to], (size_t)(n - 1 - to) * sizeof *list);
    list[to] = moved;
    for (int i = 0; i < n; i++) ids[i] = list[i]->id;
    yc_store_project_order(ids, n);
    for (int i = 0; i < n; i++)
        if (list[i]->sort_order != i + 1) { list[i]->sort_order = i + 1; yc_emit_project(list[i]); }
    free(list);
    free(ids);
}

static const char *default_agent(void) {
    static char last[64];   /* the person's last new thread's (catalog.c), while it can start */
    char *pick = yc_prefs_agent();
    const yc_agent *pa = pick ? yc_agent_find(pick) : NULL;
    char **pargv = pa && !pa->disabled ? yc_agent_argv(pa, NULL) : NULL;
    if (pargv) { yc_argv_free(pargv); yb_snprintf(last, sizeof last, "%s", pick); free(pick); return last; }
    free(pick);
    static const char *prefer[] = { "claude-code", "codex-cli", "omp", NULL };
    for (int i = 0; prefer[i]; i++) {
        const yc_agent *a = yc_agent_find(prefer[i]);
        char **argv = a && !a->disabled ? yc_agent_argv(a, NULL) : NULL;
        if (argv) { yc_argv_free(argv); return prefer[i]; }
    }
    return "omp";
}

static void cmd_prompt(yc_thread *t, const char *text, const char *files_json);

/* ---- the queue: messages for after the running turn (msg.h CMD_QUEUE) ---- */

static uv_timer_t queue_timer;   /* a turn ended: the next message goes on the next loop pass (not inside the driver's callback) */
static uv_timer_t throttle_timer;   /* J58: the reports held after a turn ended (wake_at), started when their time comes */
static struct { unsigned throttled, asks, answered, cap_waits; } chain_n;   /* J57, J58, G46: counts for RK_STATS (tests) */

static void queue_emit(yc_thread *t) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d), *kept = yyjson_mut_arr(d);
    for (int i = 0; i < t->nqueue; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(d), *k = yyjson_mut_obj(d);
        yyjson_mut_obj_add_int(d, o, "id", t->queue[i].id);
        yyjson_mut_obj_add_strcpy(d, o, "text", t->queue[i].text);
        yyjson_mut_obj_add_strcpy(d, k, "text", t->queue[i].text);
        if (t->queue[i].files) { yyjson_mut_obj_add_strcpy(d, o, "files", t->queue[i].files); yyjson_mut_obj_add_strcpy(d, k, "files", t->queue[i].files); }
        if (t->queue[i].cards) { yyjson_mut_obj_add_strcpy(d, k, "cards", t->queue[i].cards); yyjson_mut_obj_add_strcpy(d, o, "cards", t->queue[i].cards); }   /* J60: kept with it, and drawn (plan 25) */
        if (t->queue[i].reports) yyjson_mut_obj_add_int(d, k, "reports", t->queue[i].reports);
        yyjson_mut_obj_add_int(d, k, "from", t->queue[i].from);
        yyjson_mut_arr_append(arr, o);
        yyjson_mut_arr_append(kept, k);
    }
    yyjson_mut_doc_set_root(d, kept);
    char *saved = t->nqueue ? yyjson_mut_write(d, 0, NULL) : NULL;
    if (t->id > 0) yc_store_set_queue(t->id, saved);   /* a small write: it survives a quit */
    free(saved);
    yyjson_mut_doc_set_root(d, arr);
    yc_msg *m = yc_msg_new(EV_QUEUE);
    m->thread = t->id;
    m->s1 = yyjson_mut_write(d, 0, NULL);
    m->i1 = t->queue_held;
    yc_emit(m);
    yyjson_mut_doc_free(d);
    yc_chain_save(t);
}

/* its row's queue, as queue_emit writes it. A message without "from" was kept before 2026-12-28: one with cards came from another thread, and
 * whom it was from is not known of the others (the person, as they were taken after a restart until then) */
void yc_queue_read(yc_thread *t, const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    size_t i, n;
    yyjson_val *q;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, q) {
        if (t->nqueue == YC_QUEUE || !ya_jstr(q, "text")) continue;
        yyjson_val *from = yyjson_obj_get(q, "from");
        const int64_t whose = yyjson_is_int(from) ? yyjson_get_sint(from) : ya_jstr(q, "cards") ? YC_FROM_AGENT : YC_FROM_OWNER;
        t->queue[t->nqueue].id = ++t->queue_ids;
        t->queue[t->nqueue].text = yb_strdup(ya_jstr(q, "text"));
        t->queue[t->nqueue].files = yb_strdup(ya_jstr(q, "files"));
        t->queue[t->nqueue].cards = yb_strdup(ya_jstr(q, "cards"));   /* J60 */
        t->queue[t->nqueue].reports = (int)yyjson_get_int(yyjson_obj_get(q, "reports"));
        t->queue[t->nqueue].from = whose >= YC_FROM_OWNER && whose <= YC_FROM_OWNER_CHAT ? (int)whose : YC_FROM_AGENT;   /* (none of them: not the person's word) */
        t->nqueue++;
    }
    yyjson_doc_free(d);
}

/* J56: what the dispatch chain keeps of a thread in memory, into its row when it changed (a small write) */
void yc_chain_save(yc_thread *t) {
    if (t->id <= 0) return;
    int packed = (t->queue_held ? 1 : 0) | (t->report_quiet ? 2 : 0) | (t->cap_wait ? 4 : 0) | (t->driven_turns & 0xffff) << 3;
    if (packed == t->chain_saved) return;
    t->chain_saved = packed;
    yc_store_set_chain(t->id, t->queue_held, t->report_quiet, t->driven_turns, t->cap_wait);
}

static int msg_from;            /* YC_FROM_*: who the message cmd_message or cmd_prompt takes now is from (the person's by default) */
static int msg_report;          /* ... it is so many reports of ycode's, 0 none (G41): one more kept in its queue may go with it */
static const char *msg_cards;   /* J60: its cards (a JSON array) when it comes from another thread, NULL the person's own */
static bool continuing;         /* J50: the message cmd_prompt takes now is "continue" itself (no notice put before it) */
static bool limit_reset;        /* ... is ycode's, for a turn that hit a usage limit */
const char *yc_answer_reason;   /* J52: why ycode answered a request itself (core_internal.h) */
/* J50: what an agent cut off when the app went is told, with "continue" or before the next message (agent-facing: English) */
#define YC_CONTINUE_NOTICE "[From ycode: the app was restarted while you were working. Tools that were running were cut off, and " \
                           "approvals asked then have expired; ask again if you still need them.]"
#define YC_CONTINUE_TEXT "Continue where you left off. The app was restarted: tools that were running were cut off, and approvals " \
                         "asked then have expired; ask again if you still need them."
static bool queue_add(yc_thread *t, const char *text, const char *files, bool front) {
    if (t->nqueue == YC_QUEUE) { yc_toast(YC_T("core-queue-full"), 0); return false; }
    int k = front ? 0 : t->nqueue;
    if (front) memmove(&t->queue[1], &t->queue[0], sizeof t->queue[0] * (size_t)t->nqueue);
    t->queue[k].id = ++t->queue_ids;
    t->queue[k].text = yb_strdup(text);
    t->queue[k].files = files && *files && strcmp(files, "[]") ? yb_strdup(files) : NULL;
    t->queue[k].reports = msg_report;
    t->queue[k].from = msg_from;
    t->queue[k].cards = msg_cards ? yb_strdup(msg_cards) : NULL;
    t->nqueue++;
    queue_emit(t);
    return true;
}

static int queue_find(yc_thread *t, int id) {
    for (int i = 0; i < t->nqueue; i++) if (t->queue[i].id == id) return i;
    return -1;
}

static void queue_drop(yc_thread *t, int i) {
    free(t->queue[i].text);
    free(t->queue[i].files);
    free(t->queue[i].cards);
    memmove(&t->queue[i], &t->queue[i + 1], sizeof t->queue[0] * (size_t)(t->nqueue - i - 1));
    t->nqueue--;
}

static bool turn_runs(const yc_thread *t) { return t->status == TH_RUNNING || t->status == TH_STARTING; }
static void limit_done(yc_thread *t);

/* the first queued message, as a prompt of its own */
static int prompt_is_report;    /* G41: the message cmd_prompt sends now is reports, so many (its item says so: title "report"); 0 none */

static void queue_start(yc_thread *t) {
    if (!t->nqueue || turn_runs(t)) return;
    if (!t->loaded) { t->queue_due = true; yc_thread_load(t); return; }   /* (yc_queue_kick goes on, or yc_load_failed holds it) */
    if (yc_sendtr_blocked(t)) { if (!t->queue_held) { t->queue_held = true; queue_emit(t); } return; }   /* TS4: one not sent yet goes first */
    if (t->queue[0].reports > 0 && !yc_autos_wake_ok(t)) return;   /* J51: its run at a cap: not woken (held, the note says) */
    char *text = t->queue[0].text, *files = t->queue[0].files, *cards = t->queue[0].cards;
    const int report = t->queue[0].reports;
    int from = t->queue[0].from;
    t->queue[0].text = t->queue[0].files = t->queue[0].cards = NULL;
    queue_drop(t, 0);
    queue_emit(t);
    prompt_is_report = report;
    msg_from = report ? YC_FROM_AGENT : from;
    msg_cards = cards;
    cmd_prompt(t, text, files);
    prompt_is_report = 0;
    msg_from = YC_FROM_OWNER;
    msg_cards = NULL;
    free(text);
    free(files);
    free(cards);
}

/* G41: the reports of the threads it started, for the thread that started them. One not sent yet takes the next ones
 * (REPORT_MERGE of them, REPORT_BYTES at most: the same merge as the bot's messages that come together); started at
 * once when the thread is idle and its queue is not held (a person's stop holds it: the reports wait for their next
 * message). A full queue drops the report (said in a toast) */
#define REPORT_MERGE 8
#define REPORT_BYTES (32u << 10)
static void on_queue(uv_timer_t *h);

/* J58: how long reports wait after the thread's turn ended (YCODE_REPORT_THROTTLE_SECS in tests) */
static double report_throttle(void) {
    const char *e = getenv("YCODE_REPORT_THROTTLE_SECS");
    return e && *e ? atof(e) : YC_REPORT_THROTTLE;
}

/* J58: the held reports whose time came, started; the timer set again for the next */
static void on_throttle(uv_timer_t *h) {
    (void)h;
    double now = yb_now(), next = 0;
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (!t->wake_at) continue;
        if (t->wake_at <= now + 0.01) { t->wake_at = 0; if (!t->queue_held) queue_start(t); }
        else if (!next || t->wake_at < next) next = t->wake_at;
    }
    if (next) uv_timer_start(&throttle_timer, on_throttle, (uint64_t)((next - now) * 1000) + 1, 0);
}

static void queue_report(yc_thread *t, const char *text, const char *card, bool urgent);
static void queue_card(yc_thread *t, const char *text, const yc_card *card, bool urgent) {
    char *c = card ? yc_card_json(card, 0) : NULL;
    queue_report(t, text, c, urgent);
    free(c);
}
void yc_queue_report(yc_thread *t, const char *text, const yc_card *card) { queue_card(t, text, card, false); }
void yc_queue_report_json(yc_thread *t, const char *text, const char *card) { queue_report(t, text, card, false); }
void yc_queue_ask(yc_thread *t, const char *text, const yc_card *card) { chain_n.asks++; queue_card(t, text, card, true); }
void yc_queue_now(yc_thread *t, const char *text, const yc_card *card) { queue_card(t, text, card, true); }

/* J60: a card's JSON with base added to its body's place (merged after another message's text); and where its own text is there, by which it is taken out
 * again (yc_queue_unreport) */
static char *card_rebase(const char *json, size_t base, size_t len) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    yyjson_mut_doc *m = d ? yyjson_doc_mut_copy(d, NULL) : NULL;
    yyjson_doc_free(d);
    yyjson_mut_val *o = m ? yyjson_mut_doc_get_root(m) : NULL;
    if (!yyjson_mut_is_obj(o)) { yyjson_mut_doc_free(m); return yb_strdup(json); }
    yyjson_mut_val *at = yyjson_mut_obj_get(o, "body_at");
    if (at) yyjson_mut_set_uint(at, yyjson_mut_get_uint(at) + base);
    yyjson_mut_obj_add_uint(m, o, "from_at", base);
    yyjson_mut_obj_add_uint(m, o, "from_len", len);
    char *r = yyjson_mut_write(m, 0, NULL);
    yyjson_mut_doc_free(m);
    return r ? r : yb_strdup(json);
}

/* the cards of that kind whose key is id, and their words, out of what waits */
static void take_out(yc_thread *t, const char *of_kind, const char *key, int64_t id) {
    bool any = false;
    for (int i = 0; i < t->nqueue; i++) {
        if (t->queue[i].reports <= 0 || !t->queue[i].cards) continue;
        yyjson_doc *d = yyjson_read(t->queue[i].cards, strlen(t->queue[i].cards), 0);
        yyjson_mut_doc *m = d ? yyjson_doc_mut_copy(d, NULL) : NULL;
        yyjson_doc_free(d);
        yyjson_mut_val *arr = m ? yyjson_mut_doc_get_root(m) : NULL, *c, *o;
        for (size_t k = 0; k < yyjson_mut_arr_size(arr);) {
            c = yyjson_mut_arr_get(arr, k);
            const char *kind = yyjson_mut_get_str(yyjson_mut_obj_get(c, "kind"));
            size_t at = (size_t)yyjson_mut_get_uint(yyjson_mut_obj_get(c, "from_at")), len = (size_t)yyjson_mut_get_uint(yyjson_mut_obj_get(c, "from_len")), all = strlen(t->queue[i].text);
            if (!kind || strcmp(kind, of_kind) || yyjson_mut_get_sint(yyjson_mut_obj_get(c, key)) != id || !len || at > all || len > all - at) { k++; continue; }
            const size_t gap = at + len < all ? 2 : 0, before = !gap && at >= 2 ? 2 : 0;   /* the empty line between two goes with it: after it, or before the last one */
            memmove(t->queue[i].text + at - before, t->queue[i].text + at + len + gap, all - at - len - gap + 1);
            yyjson_mut_arr_remove(arr, k);
            size_t x, n;
            yyjson_mut_arr_foreach(arr, x, n, o) {
                static const char *const places[] = { "body_at", "from_at" };
                for (int p = 0; p < 2; p++) {
                    yyjson_mut_val *v = yyjson_mut_obj_get(o, places[p]);
                    if (v && yyjson_mut_get_uint(v) > at) yyjson_mut_set_uint(v, yyjson_mut_get_uint(v) - len - gap);
                }
            }
            t->queue[i].reports--;
            any = true;
        }
        if (arr && any) { free(t->queue[i].cards); t->queue[i].cards = yyjson_mut_write(m, 0, NULL); }
        yyjson_mut_doc_free(m);
        if (!t->queue[i].reports) queue_drop(t, i--);
    }
    if (any) queue_emit(t);
}
void yc_queue_unreport(yc_thread *t, int64_t work) { take_out(t, YC_CARD_REPORT, "work", work); }
void yc_queue_untask(yc_thread *t, int64_t task) { take_out(t, YC_CARD_ENDED, "task", task); }

void yc_chain_stats(unsigned *throttled, unsigned *asks, unsigned *answered, unsigned *cap_waits) {
    *throttled = chain_n.throttled; *asks = chain_n.asks; *answered = chain_n.answered; *cap_waits = chain_n.cap_waits;
}
void yc_chain_answered(void) { chain_n.answered++; }

/* urgent: woken at once (J57's ask); else a report that comes within report_throttle() of the thread's turn's end waits
 * till then (J58: the ones that come together wake it once). A turn of its own going: merged as before */
static void queue_report(yc_thread *t, const char *text, const char *card, bool urgent) {   /* card: its JSON (body_at in text), NULL none */
    int at = -1;
    for (int i = t->nqueue - 1; i >= 0 && at < 0; i--)
        if (t->queue[i].reports > 0 && t->queue[i].reports < REPORT_MERGE && strlen(t->queue[i].text) + strlen(text) + 2 <= REPORT_BYTES) at = i;
    if (at >= 0) {
        size_t base = strlen(t->queue[at].text) + 2;   /* J60: its body's place in the merged text */
        char *m = yb_printf("%s\n\n%s", t->queue[at].text, text);
        free(t->queue[at].text);
        t->queue[at].text = m;
        t->queue[at].reports++;
        char *c = card ? card_rebase(card, base, strlen(text)) : NULL;
        if (c) {   /* appended to its cards: "[a,b]" + c -> "[a,b,c]" */
            const char *old = t->queue[at].cards;
            char *both = old && strlen(old) >= 2 ? yb_printf("%.*s%s%s]", (int)(strlen(old) - 1), old, strlen(old) > 2 ? "," : "", c) : yb_printf("[%s]", c);
            free(t->queue[at].cards);
            t->queue[at].cards = both;
            free(c);
        }
        queue_emit(t);
    } else {
        char *c = card ? card_rebase(card, 0, strlen(text)) : NULL, *arr = c ? yb_printf("[%s]", c) : NULL;
        const int from = msg_from;   /* (whoever has the core say it now) */
        const char *const cards = msg_cards;
        msg_from = YC_FROM_AGENT;
        msg_report = 1;
        msg_cards = arr;
        bool added = queue_add(t, text, NULL, false);
        msg_from = from;
        msg_report = 0;
        msg_cards = cards;
        free(arr);
        free(c);
        if (!added) return;
    }
    if (turn_runs(t) || t->queue_held) return;
    double now = yb_now(), until = t->ended_at > 0 ? t->ended_at + report_throttle() : 0;
    if (!urgent && until > now) {   /* J58: held till then (counted once a wait) */
        if (!t->wake_at) chain_n.throttled++;
        t->wake_at = until;
        if (!uv_is_active((uv_handle_t *)&throttle_timer) || uv_timer_get_due_in(&throttle_timer) > (uint64_t)((until - now) * 1000) + 1)
            uv_timer_start(&throttle_timer, on_throttle, (uint64_t)((until - now) * 1000) + 1, 0);
        return;
    }
    t->wake_at = 0;
    t->queue_due = true;
    uv_timer_start(&queue_timer, on_queue, 0, 0);
}

/* J60: a card's JSON object: who it comes from (its thread, role, agent, the model and thinking in effect there), how a report's
 * turn ended and how long it took, its context, worktree and files, and where its body is in the text */
static void card_now(yyjson_mut_doc *d, yyjson_mut_val *o, const yc_thread *f, const char *id, const char *key) {
    yyjson_doc *cd = f->config_now ? yyjson_read(f->config_now, strlen(f->config_now), 0) : NULL;
    const char *v = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(cd), id));
    if (v) yyjson_mut_obj_add_strcpy(d, o, key, v);
    yyjson_doc_free(cd);
}

/* J54: a token count for an agent to read: 980, 9.8K, 1.2M */
static void tokens_en(char *out, size_t cap, long long n) {
    if (n < 1000) yb_snprintf(out, cap, "%lld", n);
    else if (n < 1000000) yb_snprintf(out, cap, "%.1fK", n / 1000.0);
    else yb_snprintf(out, cap, "%.1fM", n / 1000000.0);
}

/* J54: a thread's facts for the agent that drives it, a line (English): its model and thinking, its context, what it spent in
 * all, how long its last turn took; NULL nothing known */
char *yc_thread_facts(const yc_thread *t) {
    yb_buf b = { 0 };
    yyjson_doc *cd = t->config_now ? yyjson_read(t->config_now, strlen(t->config_now), 0) : NULL;
    const char *model = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(cd), "model"));
    const char *effort = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(cd), "thought_level"));
    char x[160], a[24], s[24];
    if (model) { yb_snprintf(x, sizeof x, "model %s", model); yb_buf_puts(&b, x); }
    if (effort) { yb_snprintf(x, sizeof x, "%seffort %s", b.len ? ", " : "", effort); yb_buf_puts(&b, x); }
    yyjson_doc_free(cd);
    int used = 0, size = 0;
    if (t->usage && sscanf(t->usage, "%d %d", &used, &size) == 2 && used > 0 && size > 0) {
        tokens_en(a, sizeof a, used); tokens_en(s, sizeof s, size);
        yb_snprintf(x, sizeof x, "%scontext %s of %s (%d%%)", b.len ? ", " : "", a, s, (int)((long long)used * 100 / size));
        yb_buf_puts(&b, x);
    }
    if (yc_spent_tokens(&t->spent) > 0) {
        tokens_en(a, sizeof a, yc_spent_tokens(&t->spent));
        char usd[32] = "";
        if (t->spent.usd >= 0) yb_snprintf(usd, sizeof usd, " (%.2f USD)", t->spent.usd);
        yb_snprintf(x, sizeof x, "%sthis thread spent %s tokens%s", b.len ? ", " : "", a, usd);
        yb_buf_puts(&b, x);
    }
    if (t->last_turn_secs > 0) {
        yb_snprintf(x, sizeof x, "%sthe turn took %dm %ds", b.len ? ", " : "", t->last_turn_secs / 60, t->last_turn_secs % 60);
        yb_buf_puts(&b, x);
    }
    if (!b.len) { yb_buf_free(&b); return NULL; }
    char *r = yb_buf_take(&b);
    yb_buf_free(&b);
    return r;
}

char *yc_card_json(const yc_card *c, size_t base) {
    const yc_thread *f = c->from;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "kind", c->kind);
    if (f) {
        yyjson_mut_obj_add_int(d, o, "thread", f->id);
        if (f->title) yyjson_mut_obj_add_strcpy(d, o, "title", f->title);
        if (f->role) yyjson_mut_obj_add_strcpy(d, o, "role", f->role);
        if (f->agent) yyjson_mut_obj_add_strcpy(d, o, "agent", f->agent);
        card_now(d, o, f, "model", "model");
        card_now(d, o, f, "thought_level", "effort");
        int used = 0, size = 0;
        if (f->usage && sscanf(f->usage, "%d %d", &used, &size) == 2 && used > 0) {
            yyjson_mut_obj_add_int(d, o, "used", used);
            yyjson_mut_obj_add_int(d, o, "size", size);
        }
    }
    else if (c->name) yyjson_mut_obj_add_strcpy(d, o, "title", c->name);
    if (c->work) yyjson_mut_obj_add_sint(d, o, "work", c->work);
    if (c->task) yyjson_mut_obj_add_sint(d, o, "task", c->task);
    if (c->command) {
        const size_t n = strlen(c->command);
        yyjson_mut_obj_add_strncpy(d, o, "cmd", c->command, yb_utf8_cut(c->command, n, 240));
        yyjson_mut_obj_add_int(d, o, "since", c->since);
        if (c->secs > 0) yyjson_mut_obj_add_int(d, o, "secs", c->secs);
    }
    if (c->end >= 0) {
        const char *end = c->waiting ? "waiting" : c->late ? "late" : c->end == YC_END_STOPPED ? "stopped" : c->end == YC_END_ERROR ? "error" : "done";
        yyjson_mut_obj_add_str(d, o, "end", end);
        if (f && f->last_turn_secs > 0) yyjson_mut_obj_add_int(d, o, "secs", f->last_turn_secs);
        if (f && f->worktree) {   /* (its branch only when it has a worktree of its own: else the folder's, not news) */
            yyjson_mut_obj_add_strcpy(d, o, "worktree", f->worktree);
            if (f->branch) yyjson_mut_obj_add_strcpy(d, o, "branch", f->branch);
        }
    }
    if (c->files >= 0) yyjson_mut_obj_add_int(d, o, "files", c->files);
    if (f && c->end >= 0) {   /* J54: what its turn spent, and the thread in all (tokens; money when the agent said it) */
        if (yc_spent_tokens(&f->turn_spent) > 0) yyjson_mut_obj_add_int(d, o, "turn_tokens", yc_spent_tokens(&f->turn_spent));
        if (f->turn_spent.usd >= 0) yyjson_mut_obj_add_real(d, o, "turn_usd", f->turn_spent.usd);
        if (yc_spent_tokens(&f->spent) > 0) yyjson_mut_obj_add_int(d, o, "spent_tokens", yc_spent_tokens(&f->spent));
        if (f->spent.usd >= 0) yyjson_mut_obj_add_real(d, o, "spent_usd", f->spent.usd);
    }
    yyjson_mut_obj_add_int(d, o, "ended", (int64_t)time(NULL));   /* R7: the core's time */
    yyjson_mut_obj_add_uint(d, o, "body_at", (uint64_t)(c->body_at + base));
    yyjson_mut_obj_add_uint(d, o, "body_len", (uint64_t)c->body_len);
    if (c->cut) yyjson_mut_obj_add_uint(d, o, "cut", (uint64_t)c->cut);
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return s;
}

static void places_give(void);
static void on_queue(uv_timer_t *h) {
    (void)h;
    for (yc_thread *t = CORE.threads; t; t = t->next)
        if (t->queue_due) { t->queue_due = false; if (!t->queue_held) queue_start(t); }
    places_give();
}

void yc_queue_kick(yc_thread *t) { if (t->queue_due) uv_timer_start(&queue_timer, on_queue, 0, 0); }

void yc_queues_init(uv_loop_t *loop) {
    uv_timer_init(loop, &queue_timer);
    uv_timer_init(loop, &throttle_timer);
}
void yc_queues_close(void) {
    uv_close((uv_handle_t *)&queue_timer, NULL);
    uv_close((uv_handle_t *)&throttle_timer, NULL);
}

/* SC8: its items could not be read. A message sent meanwhile waits in the queue, held (shown, "go on" reads them again):
 * its words are not lost. The other commands have nothing to work on: dropped, the toast said why */
void yc_load_failed(yc_thread *t) {
    yc_msg *list = t->deferred;
    t->deferred = t->deferred_tail = NULL;
    for (yc_msg *m = list, *n; m; m = n) {
        n = m->next;
        if (m->kind == CMD_PROMPT && m->s1 && *m->s1 && !CORE.quitting) queue_add(t, m->s1, m->s2, false);
        if (m->kind == CMD_WORK && !CORE.quitting) {   /* plan 30: handed over: the window waits for the answer */
            const uint32_t was = yc_requester;
            yc_requester = m->from;
            yc_lead_answer(m->seq, m->project, 0, YC_LEADNO_NOW, NULL, 0);
            yc_requester = was;
        }
        yc_msg_free(m);
    }
    t->queue_due = false;
    if (t->nqueue && !t->queue_held) { t->queue_held = true; queue_emit(t); }
    if (t->cap_wait) yc_queue_room();   /* (the place it was read for is another's) */
}

/* G46: agents working at once; a thread an agent started waits (its message first in its queue) while
 * agents.startedAtOnce of them work. In a conversation nobody else started the person never waits */
#define STARTED_AT_ONCE 6
static int agents_working(void) {
    int n = 0;
    for (yc_thread *t = CORE.threads; t; t = t->next) n += turn_runs(t) && !t->asking && !t->errand;   /* (errands have their own number, errand.h) J57: one waiting on its driver yields its place */
    return n;
}
int yc_agents_working(void) { return agents_working(); }
int yc_agents_most(void) { return yc_setting_int("agents.startedAtOnce", STARTED_AT_ONCE); }
int yc_agents_started(void) {
    int n = 0;
    for (yc_thread *t = CORE.threads; t; t = t->next) n += turn_runs(t) && !t->asking && !t->errand && t->origin > 0;
    return n;
}

/* An item of a list: how many are done at once the person says there, so what they do themselves, and its main conversation, are not counted against it (plan 30) */
static bool is_item(const yc_thread *t) { return yc_lead_work_of(t, NULL) != NULL; }
static int places_taken(bool item) { return item ? yc_agents_started() : agents_working(); }
bool yc_agents_room(const yc_thread *t) {
    const int most = yc_agents_most();
    return most <= 0 || places_taken(is_item(t)) < most;
}

/* Those that wait for a place, in the order they began to: each has a number, higher than those before it, and keeps it until its turn begins or it waits no more */
static int cap_last;   /* the highest one given */
static bool waits_for_place(const yc_thread *t) { return t->cap_wait && !turn_runs(t) && !t->queue_held && t->nqueue; }
static bool waits_longer(const yc_thread *a, const yc_thread *b) { return a->cap_wait != b->cap_wait ? a->cap_wait < b->cap_wait : a->id < b->id; }
static void waits_no_more(yc_thread *t) { t->cap_wait = 0; yc_chain_save(t); yc_lead_changed(t); }

/* there is none for it: as many are at work as may be, those counted that have waited longer than it (it does not wait yet: all of them). For an item: of the items */
static bool no_place(const yc_thread *t) {
    const int most = yc_agents_most();
    if (most <= 0) return false;
    const bool item = is_item(t);
    int n = places_taken(item);
    for (const yc_thread *o = CORE.threads; o; o = o->next) n += o != t && waits_for_place(o) && (!t->cap_wait || waits_longer(o, t)) && (!item || is_item(o));
    return n >= most;
}

/* the places that are free, to those that have waited longest. One whose items are read first has its place meanwhile (queue_start) */
static void places_give(void) {
    for (yc_thread *next;;) {
        next = NULL;
        for (yc_thread *t = CORE.threads; t; t = t->next) {
            if (t->cap_wait && !turn_runs(t) && !waits_for_place(t)) waits_no_more(t);   /* stopped meanwhile, or what waited was taken out */
            else if (waits_for_place(t) && !t->queue_due && (!next || waits_longer(t, next)) && !no_place(t)) next = t;
        }
        if (!next) return;
        queue_start(next);
        if (waits_for_place(next) && !next->queue_due && !no_place(next)) waits_no_more(next);   /* (it did not begin: it is not a place that it waits for) */
    }
}
void yc_queue_room(void) {   /* G46: a place freed (J57: an agent asking its driver): a thread waiting for room may go */
    for (yc_thread *o = CORE.threads; o; o = o->next)
        if (o->cap_wait) { uv_timer_start(&queue_timer, on_queue, 0, 0); break; }
}

void yc_queue_turn_ended(yc_thread *t, bool ok) {
    yc_queue_room();   /* one ended: a thread waiting for room may go */
    if (!t->nqueue) return;
    if (!ok) { t->queue_held = true; queue_emit(t); return; }   /* stopped or failed: the person says when to go on */
    t->queue_due = true;
    uv_timer_start(&queue_timer, on_queue, 0, 0);
}

static void files_of(const char *json, yc_files *f) { yc_files_parse(json, f); }

static void files_free(yc_files *f) { ya_files_clear(f); }

static bool steer_agent(yc_thread *t, const char *text, const yc_files *f) {
    char *full = yc_group_mentions(t, text);   /* plan 26: a member's file by its folder */
    const char *part = yc_lead_reminder(t);    /* plan 30 */
    if (part) { char *with = yb_printf("%s%s", part, full ? full : text); free(full); full = with; }
    bool ok = t->driver->steer(t, full ? full : text, f);
    free(full);
    return ok;
}

static bool went_as(yc_thread *t, const char *said, const char *text) {   /* what was said, as steer_agent sent it (without the reminder) */
    char *full = yc_group_mentions(t, said);
    const bool is = !strcmp(full ? full : said, text);
    free(full);
    return is;
}

/* the person's own words, or an automation of theirs: from here it may start as many threads as one may (mcp.c MCP_STARTS) */
static void spoken_to(yc_thread *t, int from) { if ((yc_from_owner(from) && !msg_cards) || from == YC_FROM_AUTO) t->starts = 0; }

static void spoken_into(yc_thread *t, const char *text) {   /* ... into its running turn */
    spoken_to(t, msg_from);
    if (yc_from_owner(msg_from) && !msg_cards) yc_lead_turn_began(t, true, text);   /* plan 30 */
}

/* its row: with the files sent with it, or the cards of another thread's (J60), as a message of its own has them */
static yc_item *steer_row(yc_thread *t, const char *text, const char *files_json) {
    yc_item *s = yc_item_new(t, IT_STEER);
    yb_buf_puts(&s->text, text);
    if (files_json && strcmp(files_json, "[]")) s->input = yb_strdup(files_json);
    else if (msg_cards) s->input = yb_strdup(msg_cards);
    if (msg_report) s->resolved = YC_STEER_REPORT;   /* (nobody spoke: the window tells the two apart by it, the row unread) */
    if (msg_from != YC_FROM_OWNER || s->seq == t->steer_seq) { t->steer_seq = s->seq; t->steer_from = msg_from; }   /* (a number comes again after a rollback) */
    yc_item_emit(t, s);
    yc_item_save(t, s);
    return s;
}

/* into the running turn: no turn of its own; false when the agent cannot take it now */
static bool steer(yc_thread *t, const char *text, const char *files_json) {
    if (!t->drv || !t->driver->steer || text[0] == '/') return false;   /* a command would replace the agent's task */
    char lang[24];
    if (msg_from == YC_FROM_OWNER && !msg_cards && yc_sendtr_wanted(t, text, lang, sizeof lang)) {   /* TS2: translated first */
        yc_item *s = steer_row(t, text, files_json);
        spoken_into(t, text);
        yc_sendtr_start(t, s->seq, lang);   /* then yc_steer_item */
        return true;
    }
    yc_files f;
    files_of(files_json, &f);
    bool ok = steer_agent(t, text, &f);
    files_free(&f);
    if (!ok) return false;
    spoken_into(t, text);
    steer_row(t, text, files_json);
    return true;
}

/* (omp, the only one over ACP that takes one, ends the command that runs for it: right for the person's word, not for news. Seen 12-30, 19.4.8) */
bool yc_takes_reports(const yc_thread *t) { return t->driver && t->driver->steer && t->driver != &YA_DRIVER_ACP; }

bool yc_report_into(yc_thread *t, const char *text, const yc_card *card) {
    if (!turn_runs(t) || t->cancel_at || !yc_takes_reports(t)) return false;
    char *one = yc_card_json(card, 0), *placed = card_rebase(one, 0, strlen(text)), *arr = yb_printf("[%s]", placed);   /* (as one in the queue: refused, it goes there) */
    const int from = msg_from;
    const char *const cards = msg_cards;
    msg_from = YC_FROM_AGENT;
    msg_report = 1;
    msg_cards = arr;
    const bool taken = steer(t, text, NULL);
    msg_from = from;
    msg_report = 0;
    msg_cards = cards;
    free(arr);
    free(placed);
    free(one);
    return taken;
}

void yc_ev_steer_failed(yc_thread *t, const char *text) {
    char *as_written = NULL;   /* TS2: one translated first went as its translation: queued as the person wrote it (plan 26: one that names a member's file too) */
    char *with = NULL;         /* its files; or its cards: then it is another thread's, in the queue too */
    bool cards = false, report = false;
    int whose = YC_FROM_OWNER;
    text = yc_lead_unreminded(text);
    for (int i = t->nitems - 1; i >= 0; i--) {   /* its row says where it went */
        yc_item *s = &t->items[i];
        if (s->kind != IT_STEER || s->status != 0 || !s->text.p) continue;
        char *sent = NULL;
        bool mine = went_as(t, s->text.p, text) ||
                    (s->detail && yc_send_state(s->detail, strlen(s->detail), &sent) == YC_SEND_DONE && sent && went_as(t, sent, text));
        free(sent);
        if (!mine) continue;
        if (strcmp(s->text.p, text)) as_written = yb_strndup(s->text.p, s->text.len);
        with = yb_strdup(s->input);
        cards = yc_item_carded(s);
        report = s->resolved == YC_STEER_REPORT;
        whose = s->seq == t->steer_seq ? t->steer_from : cards ? YC_FROM_AGENT : YC_FROM_OWNER;
        s->status = TS_SKIPPED;
        yc_item_emit(t, s);
        break;
    }
    const int from = msg_from;
    const char *const cards_now = msg_cards;
    msg_from = whose;
    msg_cards = cards ? with : NULL;
    msg_report = report;
    queue_add(t, as_written ? as_written : text, cards ? NULL : with, true);
    msg_report = 0;
    msg_from = from;
    msg_cards = cards_now;
    free(as_written);
    free(with);
    if (!turn_runs(t)) { t->queue_due = true; uv_timer_start(&queue_timer, on_queue, 0, 0); }
}

bool yc_steer_item(yc_thread *t, int seq, const char *text) {
    yc_item *s = yc_item_get(t, seq);
    if (!s) return false;
    bool ok = false;
    if (turn_runs(t) && t->drv && t->driver->steer) {
        yc_files f;
        files_of(s->input, &f);
        ok = steer_agent(t, text, &f);
        files_free(&f);
    }
    if (ok) return true;
    s = yc_item_get(t, seq);   /* (not taken: its row says so, and it waits first in the queue, as written) */
    if (!s) return false;
    s->status = TS_SKIPPED;
    yc_item_emit(t, s);
    yc_item_save(t, s);
    char *as_written = yb_strndup(s->text.p ? s->text.p : "", s->text.len), *files = yb_strdup(s->input);
    queue_add(t, as_written, files, true);
    free(as_written);
    free(files);
    if (!turn_runs(t)) { t->queue_due = true; uv_timer_start(&queue_timer, on_queue, 0, 0); }
    return false;
}

static void cmd_queue(yc_thread *t, int op, int id, const char *text) {
    int i = queue_find(t, id);
    switch (op) {
    case YC_QUEUE_REMOVE: if (i >= 0) { queue_drop(t, i); queue_emit(t); } break;
    case YC_QUEUE_EDIT: if (i >= 0 && text && *text) { yb_replace(&t->queue[i].text, text); queue_emit(t); } break;
    case YC_QUEUE_SEND_NOW: {   /* into the running turn when the agent takes it, else first; started at once when idle. Whoever it is from: that it goes now is all the person says */
        if (i < 0) break;
        msg_from = t->queue[i].reports > 0 ? YC_FROM_AGENT : t->queue[i].from;
        msg_cards = t->queue[i].cards;
        const bool taken = turn_runs(t) && steer(t, t->queue[i].text, t->queue[i].files);
        msg_from = YC_FROM_OWNER;
        msg_cards = NULL;
        if (taken) { queue_drop(t, i); queue_emit(t); break; }
        unsigned char one[sizeof t->queue[0]];
        memcpy(one, &t->queue[i], sizeof one);
        memmove(&t->queue[1], &t->queue[0], sizeof one * (size_t)i);
        memcpy(&t->queue[0], one, sizeof one);
        t->queue_held = false;
        yc_lead_resumed(t);
        if (!turn_runs(t)) queue_start(t);
        else queue_emit(t);
        break;
    }
    case YC_QUEUE_RESUME:
        t->queue_held = false;
        queue_emit(t);
        yc_lead_resumed(t);
        if (!turn_runs(t)) queue_start(t);
        break;
    }
}

/* CMD_PROMPT: while a turn runs, steered into it (asked, and the agent can) or queued; else a turn of its own */
/* ---- J15–J18: the threads a thread sends out and drives ---- */
#define DRIVEN_TURNS_MAX 10   /* turns it may send one without the person speaking in it meanwhile; past it refused */

static void cmd_message(yc_thread *t, const char *text, const char *files_json, bool want_steer);
static void cmd_cancel(yc_thread *t);

/* J10: the roles the person named in this message (ids, a line each; at most YC_MENTIONS_MAX), and what the agent is
 * told of them with it */
static void named_set(yc_thread *t, const char *lines) {
    t->nnamed = 0;
    t->named_used = 0;
    t->named_started = 0;
    free(t->named_note);
    t->named_note = NULL;
    for (const char *p = lines; p && *p && t->nnamed < YC_MENTIONS_MAX;) {
        size_t n = strcspn(p, "\n");
        if (n && n < sizeof t->named[0]) {
            char id[40];
            yb_snprintf(id, sizeof id, "%.*s", (int)n, p);
            if (yc_role_name(id) || yc_agent_find(id)) yb_snprintf(t->named[t->nnamed++], sizeof t->named[0], "%s", id);
        }
        p += n;
        if (*p) p++;
    }
    if (t->nnamed) {
        const char *ids[YC_MENTIONS_MAX];
        for (int i = 0; i < t->nnamed; i++) ids[i] = t->named[i];
        t->named_note = yc_role_named_note(ids, t->nnamed, yc_lead_keeps(t));
    }
}

void yc_thread_named_started(yc_thread *t, const char *who) {
    for (int i = 0; t && who && i < t->nnamed; i++) if (!strcmp(t->named[i], who)) t->named_started |= 1u << i;
}

static const char *named_name(const char *id) {   /* a role's or an agent's name */
    const char *r = yc_role_name(id);
    const yc_agent *a = r ? NULL : yc_agent_find(id);
    return r ? r : a && a->name ? a->name : id;
}

/* J12: a named role's thread started by ycode itself with the person's words (nobody drives it: the person's own,
 * shown as from t; not reported) */
static void direct_dispatch(yc_thread *t, const char *who, const char *text) {
    bool role = yc_role_exists(who);
    const char *agent = role ? yc_role_agent(who) ? yc_role_agent(who) : t->agent : who;   /* (one with no agent of its own: the asker's) */
    if (!yc_agent_find(agent) || !text || !*text) return;
    char *choices = role ? yb_printf("{\"role\":\"%s\"}", who) : NULL;
    yc_thread *c = yc_new_thread(t->project, agent, role ? yc_role_worktree(who) : true, text, t->id, choices, NULL);
    free(choices);
    if (!c) return;
    c->report_quiet = true;
    yc_chain_save(c);
    yc_emit_thread(c);   /* (its origin, set after it was first sent) */
    char *note = yc_t("core-named-sent-direct", named_name(who), NULL);
    yc_add_note(t, IT_INFO, note);
    free(note);
}

/* J12: what the main agent cannot do (dispatch): ycode's tools off, it is itself sent out, an ACP agent without MCP, pi (no way to
 * give it a server but its own config) */
static bool can_dispatch(const yc_thread *t) {
    return yc_setting_bool("agents.ycodeTools", true) && !t->driven && !t->origin && ya_acp_takes_mcp(t) && t->driver != &YA_DRIVER_PI && !yc_lead_work_of(t, NULL);   /* (an item's, in a list nobody keeps) */
}
bool yc_thread_can_dispatch(const yc_thread *t) { return can_dispatch(t); }

void yc_named_turn_ended(yc_thread *t) {
    for (int i = 0; i < t->nnamed; i++) {
        if (t->named_started & (1u << i)) continue;
        yc_item *n = yc_item_new(t, IT_INFO);   /* "not sent to X", its link sends it (CMD_DIRECT) */
        char *text = yc_t("core-named-not-sent", named_name(t->named[i]), NULL);
        yb_buf_puts(&n->text, text);
        free(text);
        n->title = yb_printf("direct:%s", t->named[i]);
        n->output = yb_strdup(t->named_text ? t->named_text : "");
        yc_item_emit(t, n);
        yc_item_save(t, n);
    }
    t->nnamed = 0;   /* (said once: the next message names its own) */
}

bool yc_thread_named(const yc_thread *t, const char *who) {
    for (int i = 0; t && who && i < t->nnamed; i++) if (!strcmp(t->named[i], who)) return true;
    return false;
}

/* the person spoke in t: the threads it drives may be sent more again (J17) */
static void person_spoke(yc_thread *t) {
    for (yc_thread *x = CORE.threads; x; x = x->next) if (x->driven == t->id && x->driven_turns) { x->driven_turns = 0; yc_chain_save(x); }
}

/* J16: false when it may not be sent more (the cap: the driver told, the thread is not touched) */
void yc_driven_send(yc_thread *t, const char *text, bool want_steer) {
    t->driven_turns++;
    yc_chain_save(t);
    yc_card c = { .kind = YC_CARD_MORE, .from = yc_thread_get(t->driven), .end = -1, .files = -1, .body_len = strlen(text) };
    char *one = yc_card_json(&c, 0), *arr = yb_printf("[%s]", one);   /* J60: from the thread that drives it */
    msg_from = YC_FROM_AGENT;
    msg_cards = arr;
    cmd_message(t, text, NULL, want_steer);
    msg_from = YC_FROM_OWNER;
    msg_cards = NULL;
    free(arr);
    free(one);
}

void yc_driven_stop(yc_thread *t) { cmd_cancel(t); }

bool yc_driven_may_send(const yc_thread *t) { return t->driven_turns < DRIVEN_TURNS_MAX; }

/* J18: the person takes it: its own again, its driver told once (its last report) and not reported to after */
/* J53: the person's words to a thread another drives, kept for its driver (passed on with its next report, mcp.c) */
static void said_add(yc_thread *t, const char *text) {
    if (!text || !*text) return;
    size_t had = t->said ? strlen(t->said) : 0;
    if (had >= YC_SAID_MAX) return;
    size_t room = YC_SAID_MAX - had - (had ? 2 : 0), n = strlen(text);
    size_t take = yb_utf8_cut(text, n, room > 8 ? room - 8 : 0);
    char *both = yb_printf("%s%s%.*s%s", had ? t->said : "", had ? "\n\n" : "", (int)take, text, take < n ? " [\xe2\x80\xa6]" : "");
    free(t->said);
    t->said = both;
}

static void take_over(yc_thread *t) {
    if (!t->driven) return;
    const bool item = yc_lead_taken(t);   /* plan 30: its main conversation knows it from the list */
    yc_thread *was = yc_thread_get(t->driven);
    t->driven = 0;
    t->driven_turns = 0;
    t->report_quiet = true;
    t->taken = t->turn > 0 ? t->turn : 1;   /* J53: from here it is the person's; "give it back" tells its driver what happened */
    free(t->said);
    t->said = NULL;
    yc_store_set_taken(t->id, t->taken);
    yc_chain_save(t);
    yc_store_set_driven(t->id, 0);
    if (was && !item) {
        char *text = yb_printf("The person took over thread %lld (\"%s\"): it does not report to you any more, and send_to_thread "
                               "will not reach it.", (long long)t->id, t->title ? t->title : "");
        yc_card c = { .kind = YC_CARD_TAKEN, .from = t, .end = -1, .files = -1, .body_len = strlen(text) };
        yc_queue_now(was, text, &c);   /* (the person's doing: not held, J58) */
        free(text);
    }
    if (was) yc_emit_summary(was);
    yc_emit_thread(t);
    if (item) yc_emit_summary(t);   /* (its turn's end is theirs to hear of from now on) */
}

static void driven_by(yc_thread *t, int64_t by) {   /* from now on, whoever had it before; written (0: nobody) */
    t->driven = by;
    t->taken = t->driven_turns = 0;
    yc_store_set_taken(t->id, 0);
    yc_store_set_driven(t->id, by);
    yc_chain_save(t);
}

/* J53: "give it back": driven again by the thread that started it, which is told what happened while it was the person's
 * (their messages, its turns, its last reply). Its items are in (the core's deferral) */
static bool item_back(yc_thread *t) {   /* plan 30: an item's: what they said to it goes to the main conversation with the item, once it has been looked at (lead/push.c) */
    yc_lead *l = NULL;
    if (!t->taken || !yc_lead_work_of(t, &l)) return false;
    for (int i = 0, users = 0; i < t->nitems; i++) {
        const yc_item *it = &t->items[i];
        if (it->kind != IT_USER || ++users < t->taken || (it->title && !strcmp(it->title, "report"))) continue;
        char *s = yb_strndup(it->text.p, it->text.len);
        said_add(t, s);
        free(s);
    }
    driven_by(t, l->thread);
    yc_lead_given(t);
    yc_emit_thread(t);
    yc_emit_summary(t);   /* (and the main conversation's) */
    return true;
}

static void hand_back(yc_thread *t) {
    if (item_back(t)) return;
    yc_thread *d = t->taken && t->origin > 0 ? yc_thread_get(t->origin) : NULL;
    if (!d) return;
    int said = 0, users = 0;
    const yc_item *last = NULL;
    for (int i = 0; i < t->nitems; i++) {
        const yc_item *it = &t->items[i];
        if (it->kind == IT_USER && ++users >= t->taken) said++;
        if (it->kind == IT_TEXT && users >= t->taken) last = it;
    }
    int turns = t->turn - t->taken + 1;
    size_t n = last ? yb_utf8_cut(last->text.p, last->text.len, YC_SAID_MAX) : 0;
    char *head = yb_printf("[A report from ycode: the person gave thread %lld (\"%s\") back to you. It is not a message of the person.] "
                           "While it was theirs the person sent it %d message%s and it worked %d turn%s.%s", (long long)t->id,
                           t->title ? t->title : "", said, said == 1 ? "" : "s", turns < 0 ? 0 : turns, turns == 1 ? "" : "s",
                           last ? " Its last reply:\n\n" : "");
    char *text = yb_printf("%s%.*s", head, (int)n, last ? last->text.p : "");
    yc_card c = { .kind = YC_CARD_BACK, .from = t, .end = -1, .files = -1, .body_at = strlen(head), .body_len = n };
    t->driven = d->id;
    t->taken = 0;
    t->driven_turns = 0;
    t->report_quiet = false;
    yc_store_set_taken(t->id, 0);
    yc_store_set_driven(t->id, d->id);
    yc_chain_save(t);
    yc_queue_now(d, text, &c);   /* (the person's doing: not held, J58) */
    free(head);
    free(text);
    yc_emit_thread(t);
    yc_emit_summary(d);
}

/* No turn runs, and what is in its queue goes by itself: it waits for a place (G46), or starts on the next loop pass or once its items are
 * read. What comes now was sent after it. (A held queue is the person's to go on with, and reports let them go first) */
static bool queue_goes_first(const yc_thread *t) { return t->nqueue && !t->queue_held && !t->queue[0].reports && (t->cap_wait || t->queue_due); }

static void cmd_message(yc_thread *t, const char *text, const char *files_json, bool want_steer) {
    if (!text || !*text) return;
    if (turn_runs(t)) {
        if (want_steer && steer(t, text, files_json)) return;
        queue_add(t, text, files_json, false);
        return;
    }
    if (queue_goes_first(t)) { queue_add(t, text, files_json, false); return; }
    t->queue_held = false;   /* a message of the person's own: what waits goes on after it */
    if (t->limit_until) limit_done(t);   /* and the turn that hit its limit does not go on by itself */
    if (t->nqueue) queue_emit(t);
    cmd_prompt(t, text, files_json);
}

/* the error item's word on going on: called off or done */
static void limit_done(yc_thread *t) {
    yc_item *e = t->limit_item ? yc_item_get(t, abs(t->limit_item)) : NULL;
    t->limit_until = 0;
    t->limit_item = 0;
    yc_save_resume(t);
    if (!e) return;
    yb_replace(&e->input, "{\"continue_at\":0}");
    yc_item_emit(t, e);
    yc_item_save(t, e);
}

/* Its limit has reset (and a margin): it goes on as a retry would, unless something was sent since. A turn
 * with output gets "continue", one with none its message again (cindy's usage-limit-auto-continue). */
static void check_limits(void) {
    static int64_t margin = -1;
    if (margin < 0) { const char *m = getenv("YCODE_LIMIT_MARGIN"); margin = m ? atoll(m) : YC_LIMIT_MARGIN; }
    int64_t now = (int64_t)time(NULL);
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (!t->limit_until || now < t->limit_until + (yc_limit_net(t) ? 0 : margin) || turn_runs(t)) continue;
        if (!t->loaded) {   /* nobody looked at it since the app started: the next time round, its items here; unreadable (the toast said so), it does not go on */
            if (t->load_failed) limit_done(t); else yc_thread_load(t);
            continue;
        }
        const yc_item *e = yc_item_get(t, abs(t->limit_item));
        int last_user = -1;
        bool output = false;
        for (int i = 0; i < t->nitems; i++) if (t->items[i].kind == IT_USER) last_user = i;
        for (int i = last_user + 1; i < t->nitems; i++) output |= t->items[i].kind == IT_TEXT || t->items[i].kind == IT_TOOL;
        bool latest = e && t->nitems && t->items[t->nitems - 1].seq <= e->seq + 1;   /* nothing after the error but a note */
        char *again = !output && last_user >= 0 ? yb_strdup(t->items[last_user].text.p) : NULL;
        const yc_item *u = again ? &t->items[last_user] : NULL;
        const bool carded = u && yc_item_carded(u);   /* (another conversation's, or ycode's: said again as that, not as the person's) */
        char *files = u ? yb_strdup(u->input) : NULL;
        prompt_is_report = u && u->title && !strcmp(u->title, "report");
        msg_cards = carded ? files : NULL;
        limit_done(t);
        msg_from = t->turn_from;   /* (going on: the turn's own) */
        limit_reset = true;
        if (latest) cmd_message(t, again ? again : "Continue where you left off.", carded ? NULL : files, false);
        prompt_is_report = 0;
        msg_cards = NULL;
        limit_reset = false;
        msg_from = YC_FROM_OWNER;
        free(again);
        free(files);
    }
}

static void marks_emit(yc_thread *t) {
    yc_msg *m = yc_msg_new(EV_MARKS);
    m->thread = t->id;
    m->i1 = t->pinned;
    m->i2 = t->archived;
    m->ver = (uint64_t)(t->snooze_until > 0 ? t->snooze_until : 0);
    yc_emit(m);
}

/* plan 30: the person handed it over (lead/handover.c): the main conversation has it done from now on. It is among that one's conversations,
 * whatever marks it had; that they stopped its last turn once does not hold it any more */
void yc_thread_handed(yc_thread *t, int64_t keeper, int64_t item) {
    free(t->said);
    t->said = NULL;
    if (t->archived || t->snooze_until) {
        t->archived = false;
        t->snooze_until = 0;
        yc_store_set_marks(t->id, t->pinned, false, 0);
        marks_emit(t);
    }
    if (!turn_runs(t) && t->last_end == YC_END_STOPPED) t->last_end = YC_END_DONE;
    t->report_quiet = true;   /* its turns' ends are the item's to tell of */
    yc_store_set_work(t->id, t->work = item);
    driven_by(t, keeper);
    yc_emit_thread(t);
    yc_emit_summary(t);   /* (and the main conversation's) */
}

/* ... and what they handed over is done, or was put away: it is theirs again, in their list. What it came to was looked at as the item, so
 * nothing of it waits to be looked at there (one they had taken over: that they see to themselves) */
void yc_thread_theirs(yc_thread *t) {
    yc_thread *was = t->driven > 0 ? yc_thread_get(t->driven) : NULL;
    const int seen = turn_runs(t) ? t->turn - 1 : t->turn;   /* (one still at work: how that ends is theirs to see) */
    if (t->driven > 0 && t->seen_turn < seen) yc_store_thread_seen(t->id, t->seen_turn = seen);
    driven_by(t, 0);
    yc_project_dirty(t->project);
    yc_emit_thread(t);
    yc_emit_summary(t);
    if (was) yc_emit_summary(was);
}

void yc_limit_off(yc_thread *t) { if (t->limit_until) limit_done(t); }
bool yc_limit_net(const yc_thread *t) { return t->limit_until && t->limit_item < 0; }

static void cmd_mark(yc_thread *t, int what, int64_t value) {
    if (t->parent && what != YC_MARK_ARCHIVE) return;   /* a sub-agent's conversation is not in the list; archived, it is off its
                                                         * parent's list of children (chat.c's sub_list) */
    if (what == YC_MARK_PIN) t->pinned = value != 0;
    else if (what == YC_MARK_ARCHIVE) { t->archived = value != 0; if (t->archived) t->pinned = false; }
    else if (what == YC_MARK_SNOOZE) t->snooze_until = value > (int64_t)time(NULL) ? value : 0;
    else if (what == YC_MARK_UNREAD) {   /* the last turn's end taken as not looked at (the person's "to review"), or as looked at */
        int seen = value ? t->turn - 1 : t->turn;
        if (t->turn < 1 || (t->turn > t->seen_turn) == (value != 0)) return;   /* (no turn yet; so already) */
        t->seen_turn = seen;
        yc_store_thread_seen(t->id, seen);
        yc_project_dirty(t->project);
        yc_emit_summary(t);
        return;
    }
    else return;
    yc_store_set_marks(t->id, t->pinned, t->archived, t->snooze_until);
    marks_emit(t);
}

/* An idle agent that can resume its session, nothing of it waiting: ended (msg.h YC_HIBERNATE_SECONDS) */
static void check_hibernation(void) {
    static double after;
    if (!after) { const char *s = getenv("YCODE_HIBERNATE_SECONDS"); after = s && atof(s) > 0 ? atof(s) : YC_HIBERNATE_SECONDS; }
    double now = yb_now();
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (!t->drv || t->status != TH_IDLE || !t->idle_since || now - t->idle_since < after || !t->session) continue;
        if (t->driver != &YA_DRIVER_CLAUDE && t->driver != &YA_DRIVER_CODEX && t->driver != &YA_DRIVER_PI) continue;   /* an ACP agent may not resume */
        bool busy = t->pending || t->bg || t->nqueue || t->limit_until || t->revert_turn >= 0;
        for (int k = 0; k < t->nsubs && !busy; k++) busy = !t->subs[k].ended_ms;
        if (busy) continue;
        yc_config_keep(t);   /* G7: it starts again as it was (mode, model, thinking) */
        t->driver->shutdown(t);   /* the next message starts it again on t->session */
        t->idle_since = 0;
    }
}

/* a snooze past its time: back in the list */
static void check_snoozes(void) {
    int64_t now = (int64_t)time(NULL);
    for (yc_thread *t = CORE.threads; t; t = t->next)
        if (t->snooze_until && now >= t->snooze_until) { t->snooze_until = 0; yc_store_set_marks(t->id, t->pinned, t->archived, 0); marks_emit(t); }
}

static void cmd_force_stop(yc_thread *t) {
    if (!turn_runs(t)) return;
    if (t->drv) { yc_config_keep(t); t->driver->shutdown(t); }   /* the process group; the next message starts it again on the same session */
    yc_bg_gone(t);   /* its background tasks went with it: said */
    yc_rollback_lost(t, true);
    yc_ev_turn_ended(t, "cancelled", NULL);
}

void yc_thread_force_stop(yc_thread *t) { cmd_force_stop(t); }

/* a stop that did not take: past YC_STOP_GRACE the thread is unresponsive (EV_STATUS i2), it can be stopped by force */
static void check_stops(void) {
    static double grace;
    if (!grace) { const char *g = getenv("YCODE_STOP_GRACE"); grace = g && atof(g) > 0 ? atof(g) : YC_STOP_GRACE; }
    double now = yb_now();
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (!t->cancel_at || t->unresponsive) continue;
        if (!turn_runs(t)) { t->cancel_at = 0; continue; }
        if (now - t->cancel_at < grace) continue;
        t->unresponsive = true;
        yc_msg *m = yc_msg_new(EV_STATUS);
        m->thread = t->id;
        m->i1 = t->status;
        m->i2 = 1;
        yc_emit(m);
    }
}

static void set_auto(yc_thread *t, bool on);   /* batch 15 AA: below, with yc_permission_auto */
static void take_auto(yc_thread *t);
static bool auto_allowed(const yc_thread *t);

/* ---- batch 21 BT3: what a bot's conversations may do. Its owner's (at the window, their private chat, its automations'):
 * the bot's own mode, full access unless its settings say another. One others speak in (a group, a member's private chat):
 * a tier lower, looked at again at each message that comes ---- */
enum { MADE_OWNER = 0, MADE_LOW, MADE_BY_AGENT };   /* how the thread cmd_new_thread makes now is made: BY_AGENT its mode is its starter's (G45) */
static int made_how;

static void mode_put(yc_thread *t, const char *mode) {   /* in effect now, or from its session's start */
    char *was = yc_thread_mode(t);
    if (mode && (!was || strcmp(was, mode))) {
        if (t->drv) t->driver->set_config(t, "mode", mode);
        else yc_want_put(t, "mode", mode);
    }
    free(was);
}

/* BT10: a role's mode is the one it starts in too, when a person starts it or gives it a thread (an agent that sends it work
 * gives it its own, under the role's: child_choices) */
static void role_mode_start(yc_thread *t) {
    const yc_role *r = t->role ? yc_role_find(t->role) : NULL;
    char *mode = r && t->agent ? yc_role_mode_on(t->role, t->agent) : NULL;
    if (mode) mode_put(t, mode);
    free(mode);
}

/* its bot's mode, or its project group's, unless the person chose another for it (chosen, NULL: they did not; a draft sends the one it shows) */
static void bot_mode_start(yc_thread *t, const char *chosen) {
    int64_t bot = yc_bot_of_project(t->project);
    const char *bot_role = bot ? yc_bot_role(t->project) : NULL;
    bool group = !bot && yc_group_is(t->project) && !(t->role && yc_role_find(t->role) && yc_role_find(t->role)->mode);   /* plan 26: full access too (a role of its own mode: that) */
    if ((!bot && !group) || (bot && t->role && bot_role && strcmp(t->role, bot_role))) return;   /* (another role working there: its own) */
    bool answer = false;
    char *mode = group ? yc_mode_widest(t->agent, &answer) : yc_bot_start_mode(bot, t->agent, &answer);
    if (chosen && (!mode || strcmp(mode, chosen))) { free(mode); return; }
    const yc_role *r = t->role ? yc_role_find(t->role) : NULL;
    if (mode && r && !yc_role_mode_allowed(t, "mode", mode)) {   /* under its role's ceiling */
        free(mode);
        mode = yc_mode_within(t->agent, yc_mode_rank(r->mode), yc_mode_full(r->mode));
        answer = false;
    }
    mode_put(t, mode);
    if (answer && !t->auto_approve && auto_allowed(t)) set_auto(t, true);
    free(mode);
}

void yc_thread_low(yc_thread *t, bool low) {
    bool turned = t->bot_low != low;
    if (turned) { t->bot_low = low; if (t->id > 0) yc_store_set_bot_low(t->id, low); }
    if (!low) { if (turned) bot_mode_start(t, NULL); return; }
    if (t->auto_approve) set_auto(t, false);
    char *now = yc_thread_mode(t), *most = NULL;
    int rank = yc_mode_rank(now);
    if (turned || rank < 0 || rank > YC_MODE_LOW) {
        most = yc_mode_within(t->agent, YC_MODE_LOW, false);
        if (most && !yc_role_mode_allowed(t, "mode", most)) {
            free(most);
            most = yc_mode_within(t->agent, yc_mode_rank(yc_role_find(t->role)->mode), false);
        }
        mode_put(t, most);
    }
    free(most);
    free(now);
}

/* its agent is another now: its bot's mode there */
static void bot_mode_again(yc_thread *t) {
    if (t->bot_low) { t->bot_low = false; yc_thread_low(t, true); }
    else if (!t->origin) bot_mode_start(t, NULL);
}

void yc_bot_mode_changed(int64_t project) {
    yc_thread *t = yc_bot_home_thread(yc_bot_of_project(project));
    if (t && !t->bot_low) {
        bool answer = false;
        char *mode = yc_bot_start_mode(yc_bot_of_project(project), t->agent, &answer);
        if (!answer && t->auto_approve) set_auto(t, false);
        free(mode);
        bot_mode_start(t, NULL);
    }
    yc_res_invalidate_kind(RK_AGENTOPTS);
}

/* A thread, made when its first message is sent (a draft until then is the UI's): it is made, then the
 * message goes as a prompt would. With no message (the self tests), only made. */
/* name_from: the message its worktree's branch is named from (NULL: prompt) */
static yc_thread *cmd_new_thread(int64_t project_id, const char *agent, bool worktree, const char *prompt, const char *files_json, const char *choices,
                                 const char *wt_opts, const char *name_from) {
    yc_project *p = yc_project_get(project_id);
    if (!p) { made_how = MADE_OWNER; return NULL; }
    const char *bot_agent = yc_bot_agent(p->id);   /* a bot's folder: its threads run its agent, in its folder */
    if (bot_agent && yc_agent_find(bot_agent)) { agent = bot_agent; worktree = false; wt_opts = NULL; }
    if (p->group) { worktree = false; wt_opts = NULL; }   /* plan 26: its code is in its members */
    const char *bot_role = yc_bot_role(p->id);   /* as the bot (its persona the system prompt) */
    /* batch 8: the draft's executor a role ("role": its id in the choices): its agent, its starting choices under the
     * draft's own */
    char *role = NULL, *named_first = NULL, *own_agent = NULL;
    if (choices && *choices == '{') {
        yyjson_doc *cd = yyjson_read(choices, strlen(choices), 0);
        const char *r = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(cd), "role"));
        if (yc_role_exists(r) && (!yc_role_agent(r) || yc_agent_find(yc_role_agent(r)))) { role = yb_strdup(r); if (yc_role_agent(r)) agent = yc_role_agent(r); }
        named_first = yb_strdup(yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(cd), "named")));   /* J10: its first message's */
        const char *own = bot_role && (!role || !strcmp(role, bot_role)) ? yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(cd), "bot_agent")) : NULL;
        if (own && yc_agent_find(own)) { own_agent = yb_strdup(own); agent = own_agent; }   /* P5b: the bot on another agent */
        yyjson_doc_free(cd);
    }
    const char *aid = agent && yc_agent_find(agent) ? agent : default_agent();
    int64_t id = yc_store_add_thread(p->id, YC_T("core-new-thread"), aid);
    yc_thread *t = yc_thread_alloc(id, p->id);
    t->updated = (int64_t)time(NULL);
    t->title = yb_strdup(YC_T("core-new-thread"));
    t->agent = yb_strdup(aid);
    t->driver = yc_agent_find(aid)->driver;
    if (choices && *choices == '{' && strlen(choices) < 4096) t->want_config = role || own_agent || (bot_role && strstr(choices, "\"mode\""))   /* (a bot's mode asked for: under its ceiling) */
                                                                      ? yc_role_want_on(role ? role : bot_role, aid, choices) : yb_strdup(choices);   /* the draft's choices */
    if (!role && bot_role) role = yb_strdup(bot_role);
    if (role) { t->role = role; yc_store_set_role(t->id, role); }
    take_auto(t);   /* batch 15 AA3: the draft's switch (after the role: its ceiling) */
    int how = made_how;
    made_how = MADE_OWNER;
    char *chosen = yc_want_get(t, "mode");
    if (how == MADE_OWNER && !chosen && role) role_mode_start(t);   /* BT10 */
    if (how == MADE_LOW) yc_thread_low(t, true);   /* BT3 */
    else if (how == MADE_OWNER) bot_mode_start(t, chosen);
    free(chosen);
    bool bot_home = false;   /* the bot page's draft: its main conversation when it has none */
    bool keeps = false;      /* plan 30: opened to keep its project's list of work */
    if (choices && *choices == '{') {
        yyjson_doc *cd = yyjson_read(choices, strlen(choices), 0);
        bot_home = yyjson_is_true(yyjson_obj_get(yyjson_doc_get_root(cd), "bot_home"));
        keeps = yyjson_is_true(yyjson_obj_get(yyjson_doc_get_root(cd), "keeps"));
        yyjson_doc_free(cd);
    }
    if (named_first) { named_set(t, named_first); free(named_first); if (t->nnamed) yb_replace(&t->named_text, prompt); }
    free(own_agent);   /* (aid pointed into it: not used past here) */
    t->refs_ns = yb_strdup(yc_install_id());
    yc_store_set_refs_ns(t->id, t->refs_ns);
    char *existing = NULL;   /* step 4: a worktree there already (the draft picked it): the thread runs in it, ycode makes nothing */
    if (!worktree && wt_opts) {
        yyjson_doc *od = yyjson_read(wt_opts, strlen(wt_opts), 0);
        const char *e = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(od), "existing"));
        if (yb_path_absolute(e)) existing = yb_strdup(e);   /* an absolute path (git's list) */
        yyjson_doc_free(od);
    }
    if (existing) t->worktree = existing;   /* (saved with the thread below) */
    if (worktree) yc_wt_create(t, wt_opts, name_from ? name_from : prompt);   /* on the pool: the thread shows at once, its first message waits for it */
    yc_save_thread(t);
    t->next = CORE.threads;
    CORE.threads = t;
    yc_emit_thread(t);
    if (t->wt_state) yc_emit_worktree(t);
    else yc_thread_branch_later(t);
    yc_emit_checkpoints(t);
    if (bot_home) yc_bot_home_claim(t);   /* (before its message: a queue carried over goes after it) */
    if (keeps) yc_lead_keep(t);           /* (before its message: its agent begins knowing its part) */
    if (prompt && *prompt) cmd_prompt(t, prompt, files_json);
    return t;
}

void yc_bot_send_files(yc_thread *t, const char *text, const char *files, int from) {   /* an automation's message into a bot's main conversation */
    msg_from = from;
    cmd_message(t, text, files, false);
    msg_from = YC_FROM_OWNER;
}
void yc_bot_send(yc_thread *t, const char *text, int from) { yc_bot_send_files(t, text, NULL, from); }

void yc_thread_take_queue(yc_thread *to, yc_thread *from) {
    for (int i = 0; i < from->nqueue && to->nqueue < YC_QUEUE; i++) {
        to->queue[to->nqueue] = from->queue[i];
        to->queue[to->nqueue].id = ++to->queue_ids;
        to->nqueue++;
        from->queue[i].text = from->queue[i].files = NULL;
    }
    for (int i = 0; i < from->nqueue; i++) { free(from->queue[i].text); free(from->queue[i].files); }   /* (past YC_QUEUE: dropped) */
    from->nqueue = 0;
    queue_emit(from);
    queue_emit(to);
    if (!turn_runs(to) && to->nqueue && !to->queue_held) { to->queue_due = true; uv_timer_start(&queue_timer, on_queue, 0, 0); }
}

/* an automation's run (bot/auto.c): a thread in the bot's folder, titled after it, its prompt sent */
static yc_thread *bot_thread(int64_t project, const char *title, const char *prompt, const char *files, int from, const char *choices, bool low) {
    made_how = low ? MADE_LOW : MADE_OWNER;
    yc_thread *t = cmd_new_thread(project, NULL, false, NULL, NULL, choices, NULL, NULL);
    if (!t) return NULL;
    if (title && *title) yc_ev_title(t, title);
    msg_from = from;
    cmd_message(t, prompt, files, false);
    msg_from = YC_FROM_OWNER;
    return t;
}

yc_thread *yc_bot_new_thread(int64_t project, const char *title, const char *prompt, const char *choices, bool low) { return bot_thread(project, title, prompt, NULL, YC_FROM_AUTO, choices, low); }
yc_thread *yc_bot_new_thread_as(int64_t project, const char *title, const char *prompt, const char *files, int from, bool low) { return bot_thread(project, title, prompt, files, from, NULL, low); }

/* a thread made by the core itself (an agent's start_thread, mcp.c): origin the thread that asked (G40), choices its
 * options from the first turn (G45: its permission mode, capped by the asker's) */
static void cmd_prompt(yc_thread *t, const char *text, const char *files_json);

yc_thread *yc_new_thread(int64_t project, const char *agent, bool worktree, const char *prompt, int64_t origin, const char *choices,
                         const char *wt_opts) {
    yc_project *p = yc_project_get(project);
    if (!p) return NULL;
    /* made first without the message, so its origin is set before anything can ask for it (the branch's name from it) */
    yc_thread *by = origin > 0 ? yc_thread_get(origin) : NULL;
    made_how = by && by->bot_low ? MADE_LOW : MADE_BY_AGENT;   /* BT3: what it starts is as low as it is */
    char *opts = worktree ? yc_json_with(wt_opts, "by", "agent") : NULL;   /* its setup: one the person agreed to before (worktree.c) */
    yc_thread *t = cmd_new_thread(project, agent, worktree, NULL, NULL, choices, opts ? opts : wt_opts, prompt);
    free(opts);
    if (!t) return NULL;
    t->origin = origin;
    yc_store_set_origin(t->id, origin);
    yc_thread *o = origin > 0 ? yc_thread_get(origin) : NULL;   /* sent out from a bot's home: on its page */
    int64_t tb = yc_bot_of_project(t->project);   /* (BT10: another's bot named with @, itself held to asking: it still asks) */
    bool held = tb && o && yc_bot_of_project(o->project) != tb && !yc_bot_full_access(tb);
    if (o && o->auto_approve && !t->auto_approve && !held) set_auto(t, true);   /* AA6: what it starts is answered for as it is */
    if (o && yc_bot_of_project(o->project)) yc_bot_home_changed(yc_bot_of_project(o->project));
    msg_from = YC_FROM_AGENT;   /* (an agent's start_thread: not the person's words) */
    char *arr = NULL;
    if (o && prompt) {   /* J60: the task's card, from the thread that started it */
        yc_card c = { .kind = YC_CARD_TASK, .from = o, .end = -1, .files = -1, .body_len = strlen(prompt) };
        char *one = yc_card_json(&c, 0);
        arr = yb_printf("[%s]", one);
        free(one);
    }
    msg_cards = arr;
    if (prompt && *prompt) cmd_prompt(t, prompt, NULL);
    msg_from = YC_FROM_OWNER;
    msg_cards = NULL;
    free(arr);
    return t;
}

/* plan 30: the one that does an item of a list: with the choices given, as the person's own would have them (nothing of the main
 * conversation's), sent out by that one when there is one. Nothing is said to it yet */
yc_thread *yc_work_thread(int64_t project, const char *agent, const char *choices, bool worktree, const char *wt_opts, const char *title, yc_thread *keeper, int64_t item) {
    char *opts = worktree ? yc_json_with(wt_opts, "by", "agent") : NULL;   /* (its setup: one the person agreed to before) */
    yc_thread *t = cmd_new_thread(project, agent, worktree, NULL, NULL, choices, opts ? opts : wt_opts, title);
    free(opts);
    if (!t) return NULL;
    if (title && *title) yc_ev_title(t, title);
    t->report_quiet = true;   /* its turns' ends are the item's to tell of */
    yc_store_set_work(t->id, t->work = item);
    if (keeper) {
        t->origin = t->driven = keeper->id;
        yc_store_set_origin(t->id, t->origin);
        yc_store_set_driven(t->id, t->driven);
    }
    yc_chain_save(t);
    yc_emit_thread(t);
    if (keeper) yc_emit_summary(keeper);
    return t;
}

/* plan 30: to the one that does an item: what it is to do, what is wrong, what is other than it was told (card: YC_CARD_*, from the main
 * conversation); or the person's own words, written in the list (card NULL). At once, into its turn, or in its queue */
void yc_work_say(yc_thread *t, const char *text, const char *card) {
    if (t->wt_wait && t->wt_state == YC_WT_SETUP_FAILED) yc_wt_command(t, YC_WT_SETUP_SKIP);   /* (what waited for its setup goes first) */
    char *arr = NULL;
    if (card) {
        const yc_card c = { .kind = card, .from = t->driven > 0 ? yc_thread_get(t->driven) : NULL, .end = -1, .files = -1, .body_len = strlen(text) };
        char *one = yc_card_json(&c, 0);
        arr = yb_printf("[%s]", one);
        free(one);
    }
    msg_from = card ? YC_FROM_AGENT : YC_FROM_OWNER;
    msg_cards = arr;
    bool told = true;   /* (what the list had it told before is not in its queue still: it was stopped as that waited for a place, and is to have it first) */
    for (int i = 0; i < t->nqueue; i++) told &= !(t->queue_held && t->queue[i].cards && !t->queue[i].reports);
    if (turn_runs(t) || (t->loaded && told)) cmd_message(t, text, NULL, true);
    else {   /* (its items are read first) */
        if (t->loaded && t->limit_until) limit_done(t);
        t->queue_held = false;
        if (queue_add(t, text, NULL, false)) queue_start(t);
    }
    msg_from = YC_FROM_OWNER;
    msg_cards = NULL;
    free(arr);
}

/* A thread that has talked to its agent switched to another (research/ycode-多账号与多供应商设计.html 4): the old agent
 * ends, its session parked by its continuation (where its CLI keeps sessions). The new one:
 *   - the same continuation (another account or provider of the same CLI, the same sessions): the session goes on,
 *     nothing handed over, rewinding as before;
 *   - one it left before: that parked session goes on, and the next message carries what happened since;
 *   - else: a session of its own, the next message carrying the conversation so far (handoff.c).
 * The turns before a handoff cannot be rewound (no one session has them). */
#define PARKED_MAX 8   /* continuations a thread keeps a session of; past it the oldest goes */

/* parked[key] = {agent, session, seq}, or taken out (session NULL): the JSON object kept in t->parked */
static void park(yc_thread *t, const char *key, const char *agent, const char *session, int seq) {
    yyjson_doc *d = t->parked ? yyjson_read(t->parked, strlen(t->parked), 0) : NULL;
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(md);
    size_t i, n, kept = 0, total = yyjson_obj_size(yyjson_doc_get_root(d));
    yyjson_val *k, *v;
    if (yyjson_is_obj(yyjson_doc_get_root(d))) yyjson_obj_foreach(yyjson_doc_get_root(d), i, n, k, v) {
        if (!strcmp(yyjson_get_str(k), key)) continue;
        if (session && total - kept >= PARKED_MAX) { total--; continue; }   /* the oldest go: room for the new one */
        yyjson_mut_obj_add(o, yyjson_val_mut_copy(md, k), yyjson_val_mut_copy(md, v));
        kept++;
    }
    if (session) {
        yyjson_mut_val *e = yyjson_mut_obj(md);
        yyjson_mut_obj_add_strcpy(md, e, "agent", agent);
        yyjson_mut_obj_add_strcpy(md, e, "session", session);
        yyjson_mut_obj_add_int(md, e, "seq", seq);
        yyjson_mut_obj_add(o, yyjson_mut_strcpy(md, key), e);
    }
    yyjson_mut_doc_set_root(md, o);
    free(t->parked);
    t->parked = yyjson_mut_obj_size(o) ? yyjson_mut_write(md, 0, NULL) : NULL;
    yyjson_mut_doc_free(md);
    yyjson_doc_free(d);
}

/* the session parked for key and the item it saw last; NULL none */
static char *parked_session(yc_thread *t, const char *key, int *seq) {
    yyjson_doc *d = t->parked ? yyjson_read(t->parked, strlen(t->parked), 0) : NULL;
    yyjson_val *e = yyjson_obj_get(yyjson_doc_get_root(d), key);
    char *s = yb_strdup(ya_jstr(e, "session"));
    *seq = (int)yyjson_get_int(yyjson_obj_get(e, "seq"));
    yyjson_doc_free(d);
    return s;
}

/* batch 8 J3: a continuation with its role ("#role"; none: as before, so sessions parked then still match): two roles
 * of one profile are two sessions, their backgrounds kept apart */
static char *role_key(const yc_agent *a, const char *role) {
    if (!a) return NULL;
    return role && *role ? yb_printf("%s#%s", yc_agent_continuation(a), role) : yb_strdup(yc_agent_continuation(a));
}

/* "role:<id>" as an agent: the role's agent, *role its id; else the agent, *role NULL */
static const yc_agent *agent_or_role(const yc_thread *t, const char *who, const char **role) {
    *role = NULL;
    if (who && !strncmp(who, "role:", 5)) {   /* (one with no agent of its own: the thread's) */
        *role = who + 5;
        const char *own = yc_role_agent(who + 5);
        return yc_role_exists(who + 5) ? yc_agent_find(own ? own : t->agent) : NULL;
    }
    return yc_agent_find(who);
}

/* P5b: a thread of a bot's home that is the bot: an agent named alone is the bot on that agent (its role kept, copied
 * into kept: t->role is replaced from it), "role:<the bot>" back to the bot's own agent */
static const yc_agent *who_in(const yc_thread *t, const char *who, const char **role, char *kept) {
    const yc_agent *a = agent_or_role(t, who, role);
    const char *bot_role = yc_bot_role(t->project);
    if (a && !*role && bot_role && t->role && !strcmp(t->role, bot_role)) {
        yb_snprintf(kept, YC_ROLE_ID_MAX + 1, "%s", bot_role);
        *role = kept;
    }
    return a;
}

static void switch_agent(yc_thread *t, const yc_agent *a, const char *role) {
    if (t->status == TH_RUNNING || t->status == TH_STARTING || t->parent) { yc_toast(YC_T("core-agent-busy"), 0); return; }
    const yc_agent *was = yc_agent_find(t->agent);
    char *from_owned = role_key(was, t->role), *to_owned = role_key(a, role);
    const char *was_role_name = yc_role_name(t->role);   /* (the role's record outlives the switch: roles.c's) */
    const char *from_key = from_owned, *to_key = to_owned;
    if (t->drv) yc_agent_stop(t);   /* (its background sub-agents go with it: their rows settled) */
    yc_tree_set_at(t, 0);   /* plan 25: a new session is in the thread's own folder till it says otherwise */
    yc_lead_unseen(t);      /* plan 30: the one that comes has not seen the list as it is */
    yc_knows_lost(t);       /* (nor is it known what one it goes back to was told) */
    int last = t->next_seq - 1;   /* the item it saw last */
    bool same = from_key && !strcmp(from_key, to_key) && t->session;
    if (!same && t->session && from_key) park(t, from_key, t->agent, t->session, last);
    const char *note_id;
    if (same) {   /* its session goes on under the new account or provider: nothing to hand over */
        yc_set_account_ok(t, true);   /* AC1: the person's own choice */
        note_id = "core-agent-switched-same";
    } else {
        int seen = 0;
        char *back = parked_session(t, to_key, &seen);
        yc_set_account_ok(t, back != NULL);   /* (parked by one account of its CLI, taken up by another perhaps) */
        free(t->session);
        t->session = back;   /* NULL: a session of its own */
        free(t->resume_at); t->resume_at = NULL;
        yc_save_resume(t);
        if (back) park(t, to_key, NULL, NULL, 0);   /* in use again: no longer parked */
        t->handoff_from = back ? seen : 0;   /* back: what happened since it left; else all of it */
        t->handoff_turn = t->turn > 0 ? t->turn : 1;
        yc_store_set_handoff(t->id, t->handoff_turn);
        note_id = back ? "core-agent-switched-back" : "core-agent-switched";
    }
    free(t->want_config); t->want_config = NULL;
    if (t->id > 0) yc_store_set_want(t->id, NULL);   /* the old agent's choices do not go to the new one */
    yc_config_now_clear(t);   /* J59: nor what it had in effect */
    yb_replace(&t->role, role && *role ? role : NULL);
    if (t->id > 0) yc_store_set_role(t->id, t->role);
    if (t->role) { char *w = yc_role_want_on(t->role, a->id, NULL); if (w && strcmp(w, "{}")) { t->want_config = w; w = NULL; } free(w); }
    free(t->config_json); t->config_json = NULL;   /* the old agent's options: the new one reports its own */
    yb_replace(&t->agent, a->id);
    t->driver = a->driver;
    if (!yc_role_is_bot(t->role)) role_mode_start(t);   /* BT10 */
    bot_mode_again(t);   /* BT3 */
    yc_store_set_parked(t->id, t->handoff_from, t->parked);
    const char *was_name = was_role_name ? was_role_name : was ? was->name : "?", *to_name = yc_role_name(t->role);
    char *note = yc_t(note_id, was_name, to_name ? to_name : a->name);   /* (a role's name when it is one) */
    yc_add_note(t, IT_INFO, note);
    free(note);
    yc_save_thread(t);
    yc_emit_thread(t);
    yc_emit_checkpoints(t);   /* nothing before a handoff can be rewound natively */
    free(from_owned);
    free(to_owned);
}

/* model: one of that agent's models picked with it (the model menu's other profiles), set when its session starts */
static void agent_next_emit(yc_thread *t) {
    yc_msg *m = yc_msg_new(EV_AGENT_NEXT);
    m->thread = t->id;
    m->s1 = yb_strdup(t->agent_next);
    m->s2 = yb_strdup(t->agent_next_model);
    yc_emit(m);
}

/* the row's "agent \t model \t choices" */
static void agent_next_save(yc_thread *t) {
    char *v = t->agent_next ? yb_printf("%s\t%s\t%s", t->agent_next, t->agent_next_model ? t->agent_next_model : "",
                                        t->agent_next_config ? t->agent_next_config : "") : NULL;
    if (t->id > 0) yc_store_set_agent_next(t->id, v);
    free(v);
}

/* G20: the agent (and model) chosen for the next message, NULL none: kept on the thread (and its row) until it is sent.
 * Another agent's choices start anew; none: the thread's own agent's options again (the window showed the next one's) */
static void agent_next_set(yc_thread *t, const char *agent, const char *model) {
    bool other = !agent || !t->agent_next || strcmp(agent, t->agent_next);
    if (other) { free(t->agent_next_config); t->agent_next_config = NULL; }
    yb_replace(&t->agent_next, agent);
    yb_replace(&t->agent_next_model, agent ? model : NULL);
    agent_next_save(t);
    agent_next_emit(t);
    yc_res_invalidate_kind(RK_AGENTOPTS);
    if (!agent && t->config_json) {   /* undone: its session's options as they are */
        yc_msg *m = yc_msg_new(EV_CONFIG);
        m->thread = t->id;
        m->s1 = yb_strdup(t->config_json);
        yc_emit(m);
    }
}

/* a choice for the next agent (while a switch is chosen): kept with the switch, given to its session's start */
static void agent_next_put(yc_thread *t, const char *id, const char *value) {
    if (!id || !value) return;
    if (!strcmp(id, "model")) yb_replace(&t->agent_next_model, value);
    yyjson_doc *d = t->agent_next_config ? yyjson_read(t->agent_next_config, strlen(t->agent_next_config), 0) : NULL;
    yyjson_mut_doc *m = d ? yyjson_doc_mut_copy(d, NULL) : yyjson_mut_doc_new(NULL);
    yyjson_doc_free(d);
    yyjson_mut_val *root = yyjson_mut_doc_get_root(m);
    if (!yyjson_mut_is_obj(root)) { root = yyjson_mut_obj(m); yyjson_mut_doc_set_root(m, root); }
    yyjson_mut_obj_remove_key(root, id);
    if (yyjson_mut_obj_size(root) < 16) yyjson_mut_obj_add_strcpy(m, root, id, value);   /* at most a few options a session */
    free(t->agent_next_config);
    t->agent_next_config = yyjson_mut_write(m, 0, NULL);
    yyjson_mut_doc_free(m);
    agent_next_save(t);
    yc_res_invalidate_kind(RK_AGENTOPTS);
}

/* the switch chosen, done now that a message goes (G20): nothing ended before it was needed */
static void agent_next_apply(yc_thread *t) {
    if (!t->agent_next) return;
    const char *role = NULL;
    char *next = yb_strdup(t->agent_next), kept[YC_ROLE_ID_MAX + 1];
    const yc_agent *a = who_in(t, next, &role, kept);
    char *model = t->agent_next_model && *t->agent_next_model ? yb_strdup(t->agent_next_model) : NULL;
    char *choices = t->agent_next_config ? yb_strdup(t->agent_next_config) : NULL;   /* (agent_next_set lets them go) */
    bool other_role = (role ? 1 : 0) != (t->role ? 1 : 0) || (role && t->role && strcmp(role, t->role));
    agent_next_set(t, NULL, NULL);
    if (a && (strcmp(t->agent, a->id) || other_role)) {
        switch_agent(t, a, role);
        if (!role) yc_prefs_set_agent(a->id);   /* the person's agent now: a new thread's too */
    }
    free(next);
    yyjson_doc *cd = choices ? yyjson_read(choices, strlen(choices), 0) : NULL;   /* what was chosen for it: its start takes them */
    size_t i, n;
    yyjson_val *k, *v;
    if (yyjson_is_obj(yyjson_doc_get_root(cd))) yyjson_obj_foreach(yyjson_doc_get_root(cd), i, n, k, v)
        if (yyjson_is_str(v) && strcmp(yyjson_get_str(k), "model")) {
            yc_want_put(t, yyjson_get_str(k), yyjson_get_str(v));
            yc_prefs_pending(t, yyjson_get_str(k), yyjson_get_str(v));   /* the person's, kept once the new agent takes it */
        }
    yyjson_doc_free(cd);
    free(choices);
    if (model) { yc_want_put(t, "model", model); yc_prefs_pending(t, "model", model); }
    free(model);
}

static void cmd_set_agent(yc_thread *t, const char *agent, const char *model) {
    const char *role = NULL;   /* batch 8: "role:<id>", the role's agent with it */
    char kept[YC_ROLE_ID_MAX + 1];
    const yc_agent *a = who_in(t, agent, &role, kept);
    if (!a) return;
    bool same_role = (role ? 1 : 0) == (t->role ? 1 : 0) && (!role || !strcmp(role, t->role));
    if (t->session || t->drv || t->turn) {   /* it has talked: the next message's (G20), its own again: none */
        if (t->parent) return;
        if (t->agent && !strcmp(t->agent, a->id) && same_role) { agent_next_set(t, NULL, NULL); if (model && *model) yc_want_put(t, "model", model); }
        else agent_next_set(t, agent, model);
        return;
    }
    if (!t->agent || strcmp(t->agent, a->id) || !same_role) {
        bool other = !t->agent || strcmp(t->agent, a->id);
        if (other) yc_config_now_clear(t);   /* J59: another agent's options */
        yb_replace(&t->agent, a->id);
        t->driver = a->driver;
        yb_replace(&t->role, role);
        if (t->id > 0) yc_store_set_role(t->id, t->role);
        if (role) { char *w = yc_role_want_on(role, a->id, t->want_config); free(t->want_config); t->want_config = w; role_mode_start(t); }
        if (other && (yc_bot_of_project(t->project) || yc_group_is(t->project))) { free(yc_want_take(t, "mode")); bot_mode_again(t); }   /* BT3: the mode was the other agent's */
        yc_save_thread(t);
        yc_emit_thread(t);
    }
    if (model && *model) yc_want_put(t, "model", model);
}

/* a bot's agent changed (its role's): the threads of its home follow it, as CMD_SET_AGENT would (which the window
 * cannot send for them): one that has not talked at once, one that has from its next message (G20). Another role's
 * thread there (J7: a role that works in other threads) keeps its own; a thread not loaded only has its choice
 * kept (its items are not read for it) */
void yc_bot_threads_follow(int64_t project, const char *role, const char *was) {
    const yc_agent *a = role ? yc_agent_find(yc_role_agent(role)) : NULL;
    if (!a) return;
    char *who = yb_printf("role:%s", role);
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (t->project != project || t->parent || (t->role && strcmp(t->role, role))) continue;
        /* P5b: one on another agent than the bot's was (switched on its own): stays; its next switch too */
        const char *on = t->agent_next && strncmp(t->agent_next, "role:", 5) ? t->agent_next : t->agent;
        if (was && on && strcmp(on, was) && strcmp(on, a->id)) continue;
        bool same = t->agent && !strcmp(t->agent, a->id) && t->role;
        if (same && !t->agent_next) continue;
        if (t->loaded) cmd_set_agent(t, who, NULL);
        else if (same) agent_next_set(t, NULL, NULL);
        else if (!t->agent_next || strcmp(t->agent_next, who)) agent_next_set(t, who, NULL);
    }
    free(who);
}

/* ---- prompts ---- */

/* gen: t->turn_gen when sent. words: where in text what was written begins, after all that goes in front of it; -1 it is ycode's own */
typedef struct { char *text; yc_files files; unsigned gen; int64_t thread; ptrdiff_t words; } pending_prompt;

static void pending_free(pending_prompt *p) {
    ya_files_clear(&p->files);
    free(p->text);
    free(p);
}

void yc_pending_free(void *p) { if (p) pending_free(p); }

static void prompt_after_checkpoint(int64_t thread, void *u);

/* C3: its pictures read and encoded on the pool (yc_image_base64: YC_IMAGE_MAX each), then its checkpoint */
static void encode_work(void *u) {
    pending_prompt *p = u;
    p->files.b64 = calloc((size_t)p->files.n + 1, sizeof(char *));
    if (!p->files.b64) abort();
    for (int i = 0; i < p->files.n; i++) {
        char *shrunk = yb_image_mime(p->files.paths[i]) ? yc_attach_shrink(p->files.paths[i]) : NULL;   /* F12: one too large, smaller */
        if (shrunk) { free(p->files.paths[i]); p->files.paths[i] = shrunk; }
        p->files.b64[i] = yc_image_base64(p->files.paths[i]);
    }
}

static void encode_after(void *u, bool ran) {
    (void)ran;   /* dropped: the pictures go as their paths */
    pending_prompt *p = u;
    yc_thread *t = yc_thread_get(p->thread);
    if (!t || p->gen != t->turn_gen) { pending_free(p); return; }   /* stopped meanwhile (G1) */
    yc_turns_before(t, prompt_after_checkpoint, p);
}

/* the message on its way: its pictures encoded (when it has any), its "before" checkpoint, then the agent */
static void turn_checkpoint(yc_thread *t, pending_prompt *p);

/* plan 25: CMD_WORKTREE about a worktree that is not a thread's own: one attached to it (ver), or one git lists that is not
 * registered (ADOPT, s1 its folder) */
static void cmd_tree(yc_thread *t, const yc_msg *m) {
    int64_t id = (int64_t)m->ver;
    if (!id) { if (m->i1 == YC_WT_ADOPT && m->s1 && yc_project_get(m->project)) yc_wtfound_adopt(m->project, m->s1); return; }
    if (m->i1 == YC_WT_ADOPT) {   /* (from the Git view: attached to a conversation or not) */
        yc_wt_row r;
        if (!yc_store_wt_get(id, &r)) return;
        if (r.state == YC_WT_READY) {
            yc_project *p = yc_project_get(r.project);
            yc_store_wt_set_managed(id, true);
            yc_tree_changed(id);
            if (p) yc_res_invalidate_root(RK_REPOS, yc_root_of(p->path));
            yc_res_invalidate((yc_rkey){ RK_STORAGE, 0, 0, NULL });
        }
        yc_wt_row_free(&r);
        return;
    }
    if (m->i1 == YC_WT_CANCEL) { yc_tree_make_cancel(id); return; }
    if (m->i1 == YC_WT_DELETE) {
        if (!yc_wt_delete_row(id, m->seq == 1)) yc_toast(YC_T("core-worktree-busy"), 0);
        return;
    }
    if (t && (m->i1 == YC_WT_APPLY || m->i1 == YC_WT_UPDATE || m->i1 == YC_WT_MERGE_ABORT)) yc_wt_tree_back(t, id, m->i1, m->seq == 1);
}

static void bot_ready(int64_t thread, void *u) {   /* a bot's AGENTS.md written again: the turn goes on (unless stopped meanwhile) */
    pending_prompt *p = u;
    yc_thread *t = yc_thread_get(thread);
    if (t && p->gen == t->turn_gen && !CORE.quitting) turn_checkpoint(t, p);
    else pending_free(p);
}

static void turn_go(yc_thread *t, pending_prompt *p) {
    p->gen = t->turn_gen;
    p->thread = t->id;
    t->prompt_waiting = true;
    yc_wtfound_look(t, true);   /* plan 25: the worktrees there are before its agent begins */
    if (yc_bot_before_turn(t, bot_ready, p)) return;
    turn_checkpoint(t, p);
}

static void turn_checkpoint(yc_thread *t, pending_prompt *p) {
    bool pictures = false;
    for (int i = 0; i < p->files.n && !pictures; i++) pictures = yb_image_mime(p->files.paths[i]) != NULL;
    if (pictures) yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, encode_work, encode_after, p);
    else yc_turns_before(t, prompt_after_checkpoint, p);
}

/* worktree.c: the thread's worktree is there (or it runs in the folder now): its waiting message goes; or it could
 * not be made: the message waits on (CMD_WORKTREE), the thread idle meanwhile */
void yc_wt_settled(yc_thread *t, bool ready) {
    pending_prompt *p = t->wt_wait;
    yc_lead_settled(t);   /* plan 30 */
    if (!ready) {
        if (turn_runs(t)) yc_set_status(t, TH_IDLE);
        yc_mcp_worktree_settled(t, false);
        return;
    }
    yc_mcp_worktree_settled(t, true);
    if (!p) return;
    t->wt_wait = NULL;
    if (!turn_runs(t)) yc_set_status(t, TH_STARTING);
    turn_go(t, p);
}

/* the "before" checkpoint is in place: now the agent may start editing, once its session's files are written */
static void prompt_to_agent(int64_t thread, void *u);
static void prompt_after_checkpoint(int64_t thread, void *u) {
    pending_prompt *p = u;
    yc_thread *t = yc_thread_get(thread);
    if (t && p->gen == t->turn_gen && !CORE.quitting && t->wt_state != YC_WT_MISSING && yc_sess_files(t, prompt_to_agent, p)) return;
    prompt_to_agent(thread, p);
}

/* ... and the files its session starts with (sessfiles.c) */
static void prompt_again(void *u) { pending_prompt *p = u; prompt_to_agent(p->thread, p); }
static void prompt_to_agent(int64_t thread, void *u) {
    pending_prompt *p = u;
    yc_thread *t = yc_thread_get(thread);
    if (t && p->gen == t->turn_gen && !t->drv && !CORE.quitting) {   /* AC4: an account to start: its CLI keeps them apart? */
        const yc_agent *a = t->agent ? yc_agent_find(t->agent) : NULL;
        p->thread = thread;
        if (a && a->home && yc_isocheck_hold(a, prompt_again, p)) return;
    }
    if (t && p->gen == t->turn_gen) {   /* else stopped meanwhile (G1): the turn has ended, the agent is not started */
        t->prompt_waiting = false;
        if (t->wt_state == YC_WT_MISSING && !t->wt_wait) {   /* its folder went (the checkpoint found it gone): waits for it */
            t->wt_wait = p;
            yc_set_status(t, TH_IDLE);
            return;
        }
        if (!t->drv) { yc_config_keep(t); t->keeps = yc_lead_keeps(t); }   /* J59: an agent to start: what was in effect (a crash saw it not go). Plan 30: as it is told its part */
        const bool command = p->text && *p->text == '/';   /* (one of the CLI's own: with something before it, it is none. The next message says what changed) */
        const char *part = command || p->words < 0 ? NULL : yc_lead_reminder(t);   /* plan 30 */
        if (part) { char *with = yb_printf("%.*s%s%s", (int)p->words, p->text, part, p->text + p->words); free(p->text); p->text = with; }
        char *full = yc_group_mentions(t, p->text);   /* plan 26: "@<member>/a file" by its folder */
        if (full) { free(p->text); p->text = full; }
        char *list = command ? NULL : yc_lead_delta(t);   /* plan 30: the list of work it keeps, when it is other than it saw */
        if (list) { char *with = yb_printf("%s%s", list, p->text ? p->text : ""); free(p->text); p->text = with; free(list); }
        char *news = command ? NULL : yc_knows_news(t);   /* what is otherwise than its session was told: its part, a bot's memory, its group ... (knows.h) */
        if (news) { char *with = yb_printf("%s%s", news, p->text ? p->text : ""); free(p->text); p->text = with; free(news); }
        char *sk = command ? NULL : yc_botskill_untaken(t);   /* of the skills it wrote: what was not taken */
        if (sk) { char *with = yb_printf("%s%s", sk, p->text ? p->text : ""); free(p->text); p->text = with; free(sk); }
        if (!CORE.quitting) t->driver->prompt(t, p->text, p->files.n ? &p->files : NULL);
    }
    pending_free(p);
}

/* the message the item seq is, as the agent gets it (text: its translation, or as written), with what goes around it:
 * the conversation so far when its agent was switched, the roles named, the notice after the app went; then its turn
 * goes on. The item is there and its turn begun (cmd_prompt). own_files: the item's (a message translated first) */
static void prompt_send(yc_thread *t, int seq, const char *text, const char *files_json, bool own_files) {
    int at = -1;
    for (int i = t->nitems - 1; i >= 0 && at < 0; i--) if (t->items[i].seq == seq) at = i;
    if (at < 0) return;
    if (own_files) files_json = t->items[at].input;   /* (a translated one's input is its files: never cards, TS1) */
    pending_prompt *p = calloc(1, sizeof *p);
    if (!p) abort();
    /* the first message since its agent was switched: the conversation so far goes with it (the item shows the message) */
    if (t->handoff_from >= 0) {
        char from[128] = "";   /* the agent it was: the last switch's note names it ("\x01core-agent-switched…\x1f<was>\x1f<now>") */
        static const char tag[] = "\x01" "core-agent-switched", again[] = "\x01" "core-reverted-fresh";
        int note = -1;
        bool restart = false;   /* G28: the newest is a revert in a new session: worded as the same agent starting again */
        for (int i = t->nitems - 1; i >= 0 && note < 0; i--) {
            const char *nt = t->items[i].kind == IT_INFO ? t->items[i].text.p : NULL;
            if (!nt) continue;
            if (!strncmp(nt, again, sizeof again - 1)) { note = i; restart = true; }
            else if (!strncmp(nt, tag, sizeof tag - 1)) {
                note = i;
                const char *s = strchr(nt, '\x1f');
                if (s) yb_snprintf(from, sizeof from, "%.*s", (int)strcspn(s + 1, "\x1f"), s + 1);
            }
        }
        /* G25: the agent's window is not known yet (it has not run here): the default budget */
        yc_handoff_opts ho = { .after = t->handoff_from, .from = from[0] ? from : NULL, .message = text,
                               .budget = yc_handoff_budget(0, strlen(text)), .thread_id = t->id, .restart = restart };
        p->text = yc_handoff_make(t->items, at, &ho);   /* (the items before this message) */
        if (note >= 0) {   /* G26: the note shows what went (its input) and whether some was left out (its output: the count) */
            yc_item *n = &t->items[note];
            yb_replace(&n->input, p->text);
            free(n->output);
            n->output = yb_printf("%d", ho.omitted);
            yc_item_emit(t, n);
        }
        t->handoff_sent = true;   /* the turn's end clears it (state.c): one that fails, the next message carries it again */
    } else p->text = yb_strdup(text);
    const char *title = t->items[at].title;
    p->words = title && !strcmp(title, "report") ? -1 : (ptrdiff_t)(strlen(p->text) - strlen(text));   /* (they end it, up to here) */
    char *named_shown = NULL;   /* J10: the user item's output: the ids named, a line each, \x1f, what the agent was told */
    if (t->named_note) {   /* J10: what the agent is told of the roles named (not in the person's own message shown) */
        char *with = yb_printf("%s%s", p->text, t->named_note);
        free(p->text);
        p->text = with;
        yb_buf nb = { 0 };
        for (int i = 0; i < t->nnamed; i++) { yb_buf_puts(&nb, t->named[i]); yb_buf_puts(&nb, "\n"); }
        yb_buf_puts(&nb, "\x1f");
        yb_buf_puts(&nb, t->named_note);
        named_shown = yb_buf_take(&nb);
        yb_buf_free(&nb);
        free(t->named_note);
        t->named_note = NULL;
    }
    if (t->interrupted) {   /* J50: the first message after the app went: the agent told what happened first */
        t->interrupted = false;
        if (!continuing) {
            char *with = yb_printf("%s\n\n%s", YC_CONTINUE_NOTICE, p->text);
            if (p->words >= 0) p->words += (ptrdiff_t)(strlen(with) - strlen(p->text));
            free(p->text);
            p->text = with;
        }
    }
    yc_files_parse(files_json, &p->files);
    if (named_shown) {   /* (J10: the named ones as chips, what the agent was told behind a link) */
        yc_item *u = &t->items[at];
        free(u->output);
        u->output = named_shown;
        yc_item_emit(t, u);
        yc_item_save(t, u);
    }
    if (t->wt_state == YC_WT_PREPARING) { t->wt_wait = p; return; }   /* its folder is being made: sent when it is there (yc_wt_settled) */
    turn_go(t, p);
}

void yc_prompt_send(yc_thread *t, int seq, const char *text) { prompt_send(t, seq, text, NULL, true); }

/* TS4: a message of the person's not sent yet (its translation failed): this one waits in the queue, held */
static void sendtr_hold(yc_thread *t, const char *text, const char *files_json) {
    if (!queue_add(t, text, files_json, false)) return;
    t->queue_held = true;
    queue_emit(t);
    yc_toast(YC_T("core-send-tr-held"), 0);
}

void yc_queue_release(yc_thread *t) {
    if (!t->queue_held) return;
    t->queue_held = false;
    queue_emit(t);
}

static void cmd_prompt(yc_thread *t, const char *text, const char *files_json) {
    if (!text || !*text) return;
    if (t->status == TH_RUNNING || t->status == TH_STARTING) { yc_toast(YC_T("core-agent-busy"), 0); return; }
    /* the person's own words may be translated before they go (translation-send.md TS1): not reports, nor from elsewhere */
    bool translate = msg_from == YC_FROM_OWNER && !prompt_is_report && !msg_cards && !continuing;
    if (translate && yc_sendtr_blocked(t)) { sendtr_hold(t, text, files_json); return; }
    if (t->origin > 0 && no_place(t)) {   /* G46: it waits for room, first in its queue */
        const int was = msg_report;
        msg_report = prompt_is_report;   /* (reports stay reports) */
        const bool kept = queue_add(t, text, files_json, true);
        msg_report = was;
        if (kept && !t->cap_wait) { t->cap_wait = ++cap_last; chain_n.cap_waits++; yc_chain_save(t); yc_lead_changed(t); }
        yc_queue_room();   /* (where there is a place, others have waited longer: theirs now) */
        return;
    }
    if (t->cap_wait) waits_no_more(t);   /* (it begins) */
    agent_next_apply(t);   /* G20: a switch chosen happens now */
    yc_lead_restart(t);    /* plan 30: it keeps the list of work now, or not any more */
    if (t->wt_state == YC_WT_FAILED || ((t->wt_state == YC_WT_PREPARING || t->wt_state == YC_WT_MISSING || t->wt_state == YC_WT_SETUP_FAILED) && t->wt_wait)) { yc_toast(YC_T("core-worktree-not-ready"), 0); return; }
    yc_item *u = yc_item_new(t, IT_USER);
    yb_buf_puts(&u->text, text);
    if (files_json && *files_json && strcmp(files_json, "[]")) u->input = yb_strdup(files_json);   /* shown as chips under the message */
    else if (msg_cards) u->input = yb_strdup(msg_cards);   /* J60: a message from another thread: its cards (msgcard.c draws them) */
    if (prompt_is_report) { u->title = yb_strdup("report"); u->resolved = yc_lead_woke(t, u->input); }   /* G41: from ycode, not the person. Plan 30: from the list it keeps */
    else u->title = t->role ? yb_printf("role:%s", t->role) : yb_printf("agent:%s", t->agent);   /* batch 8 J5: who this turn was asked of */
    yc_item_emit(t, u);
    yc_item_save(t, u);
    if (!strcmp(t->title, YC_T("core-new-thread")) || !strcmp(t->title, "New thread")) {   /* (the English one: threads made before the ids) */
        const char *of = text;   /* (what ycode brings to a bot: what it is about, not the line over it) */
        yc_evhead head;
        int kind = yc_evhead_read(text, strlen(text), &head);
        size_t n = strcspn(of, "\n");
        if (kind == YC_HEAD_FIRST) of = NULL;   /* (their first meeting: named by what its owner says) */
        else if (kind == YC_HEAD_CHANNEL && text[head.body]) { of = text + head.body; n = strcspn(of, "\n"); }
        else if (kind) { of = head.what; n = head.nwhat; }
        char *title = of ? yb_strndup(of, yb_utf8_cut(of, n, 60)) : NULL;
        if (title) yc_ev_title(t, title);
        free(title);
    }
    t->text_seq = t->thought_seq = t->plan_seq = -1;
    t->turn++;
    if (!t->parent && t->id > 0) { t->turn_open = t->turn; yc_store_set_turn_open(t->id, t->turn); }   /* J50 */
    yc_autos_turn_began(t);   /* J51 */
    t->turn_spent = YC_SPENT_NONE;   /* J54: what this turn spends, from here */
    t->turn_from = prompt_is_report ? YC_FROM_AGENT : msg_from;
    spoken_to(t, t->turn_from);
    if (yc_from_owner(t->turn_from)) yc_asks_owner_spoke(t, text);   /* BT7 */
    yc_lead_turn_began(t, yc_from_owner(t->turn_from), yc_from_owner(t->turn_from) && !msg_cards && !limit_reset ? text : NULL);   /* plan 30 */
    if (t->turn_from == YC_FROM_AGENT && t->seen_turn == t->turn - 1 && yc_lead_kept_by(t)) { t->seen_turn = t->turn; yc_store_thread_seen(t->id, t->turn); }   /* woken by what its list does: the list says what of that is the person's to see */
    t->counts_dirty = true;
    yc_set_status(t, TH_STARTING);
    int seq = u->seq;
    char lang[24];
    if (translate && yc_sendtr_wanted(t, text, lang, sizeof lang)) { yc_sendtr_start(t, seq, lang); return; }   /* sent when done */
    prompt_send(t, seq, text, files_json, false);
}

static void cmd_permission(yc_thread *t, int seq, const char *option) {
    yc_item *it = yc_item_get(t, seq);
    uint32_t from = yc_requester_now();
    if (it && it->kind == IT_PERMISSION && it->resolved && from && t->answered_seq == seq && strcmp(t->answered_by, yc_client_name(from))) {
        /* batch 9 (remote.md "同时操作"): the first answer counted; this one's client is told, and by whom */
        char *msg = yc_t("core-answered-elsewhere", t->answered_by[0] ? t->answered_by : "?", NULL);
        yc_toast(msg, 0);
        free(msg);
        return;
    }
    if (!it || it->kind != IT_PERMISSION || it->resolved || !it->token) return;
    t->answered_seq = seq;
    yb_snprintf(t->answered_by, sizeof t->answered_by, "%s", from ? yc_client_name(from) : "YCode");
    bool ours = yc_core_token(it->token);   /* asked by the core itself (plan 22; a background task) */
    char *token = ours ? yb_strdup(it->token) : NULL;
    if (!ours && t->drv) t->driver->answer(t, it, option);
    free(it->token);
    it->token = NULL;
    it->resolved = 1;
    yc_permission_settled(t);
    /* remember the chosen option's name */
    const char *name = option ? option : "Cancelled";
    yyjson_doc *d = it->input ? yyjson_read(it->input, strlen(it->input), 0) : NULL;
    size_t i, n;
    yyjson_val *o;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *oid = ya_jstr(o, "optionId");
        if (!option || !oid || strcmp(oid, option)) continue;
        if (ya_jstr(o, "name")) name = ya_jstr(o, "name");
        if (ya_jstr(o, "kind") && !strncmp(ya_jstr(o, "kind"), "reject", 6)) it->resolved = 2;   /* (its row says "not allowed") */
    }
    yyjson_doc *ad = option && !strncmp(option, "answers:", 8) ? yc_question_answers(it, option) : NULL;
    if (ad) {   /* questions answered: what was answered, "a · b"; a secret one's not kept (the agent alone has it) */
        yb_buf b = { 0 };
        size_t i2, n2, j, m;
        yyjson_val *k, *v, *x;
        yyjson_doc *fd = it->text.len ? yyjson_read(it->text.p, it->text.len, 0) : NULL;
        yyjson_obj_foreach(yyjson_doc_get_root(ad), i2, n2, k, v) {
            bool secret = false;
            size_t qi, qn;
            yyjson_val *q;
            yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(fd), YC_QUESTIONS_KEY), qi, qn, q)
                if (ya_jstr(q, "id") && !strcmp(ya_jstr(q, "id"), yyjson_get_str(k))) secret = yyjson_get_bool(yyjson_obj_get(q, "secret"));
            if (secret) { if (b.len) yb_buf_puts(&b, " \xc2\xb7 "); yb_buf_puts(&b, "\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2"); continue; }
            if (yyjson_is_str(v)) { if (b.len) yb_buf_puts(&b, " \xc2\xb7 "); yb_buf_puts(&b, yyjson_get_str(v)); }
            yyjson_arr_foreach(v, j, m, x) if (yyjson_is_str(x)) { if (b.len) yb_buf_puts(&b, " \xc2\xb7 "); yb_buf_puts(&b, yyjson_get_str(x)); }
        }
        yyjson_doc_free(fd);
        char *all = yb_buf_take(&b);
        yb_replace(&it->output, all);
        free(all);
        yyjson_doc_free(ad);
    } else yb_replace(&it->output, name);
    yyjson_doc_free(d);
    yc_item_emit(t, it);
    yc_item_save(t, it);
    if (ours) { if (yc_task_token(token)) yc_task_answer(t, token, option); else yc_srvperm_answer(t, token, option); free(token); }   /* (last: it may add items) */
}

/* Stop: nothing when no turn runs (a late one must not stop the next, G2). A turn whose prompt still
 * waits for its checkpoint ends here, and the prompt is dropped when the checkpoint is done (G1) */
static void cmd_cancel(yc_thread *t) {
    if (t->errand) { yc_errand_stop(t); return; }
    yc_errands_drop_of(t);
    if (t->wt_state == YC_WT_PREPARING) { yc_wt_cancel(t); return; }   /* its worktree being made: cancelled, rolled back */
    for (int i = 0; i < t->nitems; i++)
        if (t->items[i].kind == IT_PERMISSION && !t->items[i].resolved) cmd_permission(t, t->items[i].seq, NULL);
    yc_sendtr_cancel(t);   /* TS4: what is being translated stops (failed: retried, or sent as written); its turn had not started */
    yc_sshjob_turn_ended(t, true);   /* plan 22: its commands on servers, there too */
    yc_tree_make_cancel_of(t);       /* plan 25: a worktree its agent is waiting for */
    if (t->cap_wait && !turn_runs(t)) {   /* G46: not begun: what waits is held, as after a turn that was stopped */
        waits_no_more(t);
        yc_queue_hold(t);
        yc_lead_not_begun(t);   /* plan 30: ... and its list does not tell it again */
        yc_queue_room();
    }
    if (!turn_runs(t)) return;
    if (t->prompt_waiting) {
        t->prompt_waiting = false;
        t->turn_gen++;
        yc_ev_turn_ended(t, "cancelled", NULL);
        return;
    }
    if (t->drv) { t->driver->cancel(t); if (turn_runs(t) && !t->cancel_at) t->cancel_at = yb_now(); }
    else if (t->status != TH_IDLE) yc_ev_turn_ended(t, "cancelled", NULL);
}

/* Back to the files and the conversation as they were after `turn`. Only
 * when the agent can rewind its conversation as well; otherwise the history
 * and the files would disagree, so nothing is touched. */
static void revert_apply(yc_thread *t, int turn, bool keep_files);

static void revert_fresh(yc_thread *t, int turn, bool keep_files);

/* fresh: in a new session (G28), whatever the agent can do; else natively, which falls back to fresh when the agent
 * fails to rewind */
static void cmd_revert(yc_thread *t, int turn, bool keep_files, bool fresh) {
    if (t->status == TH_RUNNING || t->status == TH_STARTING) { yc_toast(YC_T("core-stop-first"), 0); return; }
    if (turn < 0 || turn >= t->turn || t->parent) return;
    if (t->revert_turn >= 0) { yc_toast(YC_T("core-agent-busy"), 0); return; }   /* one asked, not answered yet */
    bool native = t->driver->can_rollback(t) && !(t->handoff_turn && turn <= t->handoff_turn);   /* G20: the turns before a handoff */
    if (fresh || !native) { revert_fresh(t, turn, keep_files); return; }
    yc_bg_hold(t, true);   /* a background task it ends: its note after the turns cut, not among them */
    int r = t->driver->rollback(t, turn);
    if (r == YC_ROLLBACK_FAILED) { yc_toast(YC_T("core-rewind-fell-back"), 1); revert_fresh(t, turn, keep_files); return; }
    if (r == YC_ROLLBACK_ASKED) { t->revert_turn = turn; t->revert_keep = keep_files; yc_bg_hold(t, false); return; }   /* yc_rollback_answered */
    if (!t->drv) yc_agent_gone(t);   /* its agent ended to rewind (Claude): what it left running in the background settled */
    revert_apply(t, turn, keep_files);
    yc_bg_hold(t, false);
}

/* the agent went with a rollback asked and not answered: as refused, unless the thread went on meanwhile (then the turns
 * stay). Without this no other could be asked again */
void yc_rollback_lost(yc_thread *t, bool stopped) {
    if (t->revert_turn < 0) return;
    if (!CORE.quitting && !stopped && !turn_runs(t)) { yc_rollback_answered(t, false); return; }
    t->revert_turn = -1;
    if (!CORE.quitting) yc_toast(YC_T("core-rewind-failed"), 1);
}

void yc_rollback_answered(yc_thread *t, bool ok) {
    int turn = t->revert_turn;
    t->revert_turn = -1;
    if (turn < 0) return;
    if (!ok) { yc_toast(YC_T("core-rewind-fell-back"), 1); revert_fresh(t, turn, t->revert_keep); return; }   /* G28: refused, a new session instead */
    revert_apply(t, turn, t->revert_keep);
}

/* the conversation back to after `turn` (the agent rewound it too), the files as well unless kept */
static void revert_apply(yc_thread *t, int turn, bool keep_files) {
    /* the items of later turns go: they start at the (turn + 1)th user message */
    int users = 0, cut = -1;
    for (int i = 0; i < t->nitems; i++)
        if (t->items[i].kind == IT_USER && ++users == turn + 1) { cut = i; break; }
    if (cut >= 0) {
        int seq = t->items[cut].seq;
        yc_store_delete_items_from(t->id, seq);
        yc_translate_items_gone(t->id, seq);
        yc_store_delete_checkpoints_after(t->id, turn);
        if (t->review.turn > turn) yc_set_review(t, NULL);   /* that turn is gone */
        yc_thread_truncate(t, cut);
        yc_emit_truncate(t, seq);
    }
    t->turn = turn;
    yc_lead_unseen(t);   /* plan 30: its agent is back where it had not seen the list as it is */
    yc_knows_back(t);
    t->counts_dirty = true;
    yc_emit_summary(t);
    if (!yc_turns_back(t, turn, keep_files) && !keep_files) yc_job_restore(t, turn);   /* kept: only the conversation went back */
    yc_emit_checkpoints(t);
}

/* EV_CHECKPOINTS: the turns with checkpoints, how it can go back (YC_REVERT_*), the turn of the last handoff (the
 * turns up to it are not rewound natively) */
void yc_emit_checkpoints(yc_thread *t) {
    yc_msg *c = yc_msg_new(EV_CHECKPOINTS);
    c->thread = t->id;
    c->i1 = t->turn;
    c->i2 = t->parent || !t->driver ? 0 : (t->driver->can_rollback(t) ? YC_REVERT_NATIVE : 0) | YC_REVERT_FRESH;   /* a sub-agent's: not */
    c->i3 = t->handoff_turn;
    yc_emit(c);
}

/* G28: back to after `turn` on any agent. Its session goes, and the ones parked (they have the later turns too);
 * the next message starts a new session carrying the conversation as it is then (handoff.c, worded as a restart);
 * the turns up to `turn` are not rewound natively after (handoff_turn). The files as for a rewind */
static void revert_fresh(yc_thread *t, int turn, bool keep_files) {
    yc_bg_hold(t, true);   /* (as cmd_revert's) */
    if (t->drv) yc_agent_stop(t);
    free(t->session);
    t->session = NULL;
    free(t->resume_at);
    t->resume_at = NULL;
    yc_save_resume(t);
    free(t->parked);
    t->parked = NULL;
    t->handoff_from = 0;
    t->handoff_turn = turn;
    if (t->id > 0) { yc_store_set_handoff(t->id, t->handoff_turn); yc_store_set_parked(t->id, t->handoff_from, NULL); }
    revert_apply(t, turn, keep_files);
    yc_add_note(t, IT_INFO, YC_T("core-reverted-fresh"));
    yc_bg_hold(t, false);
    yc_save_thread(t);
    yc_emit_thread(t);
}

/* F3: the items of before the search existed, indexed FTS_CHUNK at a time every FTS_TICK_MS (a small write on the loop
 * each), until done; it goes on at the next start where it stopped */
#define FTS_TICK_MS 200
static uv_timer_t fts_timer;
static void fts_tick(uv_timer_t *h) {
    if (CORE.quitting || !yc_store_fts_backfill()) { uv_timer_stop(h); uv_close((uv_handle_t *)h, NULL); }
}
/* C7: deleted threads' and projects' rows, a step each PURGE_TICK_MS while some are left (at start: what the last run
 * left), never all at once on the loop */
#define PURGE_TICK_MS 100
static uv_timer_t purge_timer;
static bool purge_on, purge_inited;
static void purge_tick(uv_timer_t *h) {
    if (CORE.quitting || !yc_store_purge_step()) { uv_timer_stop(h); purge_on = false; }
}
void yc_purge_kick(void) {
    if (purge_on || CORE.quitting) return;
    if (!purge_inited) { uv_timer_init(&CORE.loop, &purge_timer); uv_unref((uv_handle_t *)&purge_timer); purge_inited = true; }
    purge_on = true;
    uv_timer_start(&purge_timer, purge_tick, PURGE_TICK_MS, PURGE_TICK_MS);
}

static void fts_backfill_start(void) {
    uv_timer_init(&CORE.loop, &fts_timer);
    uv_unref((uv_handle_t *)&fts_timer);   /* it never keeps the loop */
    uv_timer_start(&fts_timer, fts_tick, FTS_TICK_MS, FTS_TICK_MS);
}

/* CMD_REVEAL: a folder in the file manager, on the IO lane (it is looked at first: only a folder) */
static void reveal_work(void *u) {
    uv_fs_t req;
    bool dir = uv_fs_stat(NULL, &req, (const char *)u, NULL) == 0 && (req.statbuf.st_mode & 0170000) == 0040000;   /* (S_IFMT, S_IFDIR) */
    uv_fs_req_cleanup(&req);
    if (dir && !getenv("YCODE_HIDDEN") && !getenv("YCODE_SELFTEST")) yb_reveal((const char *)u);   /* (a test opens nothing on the screen) */
}
static void reveal_after(void *u, bool ran) { (void)ran; free(u); }
void yc_reveal_later(const char *path) {
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE }, reveal_work, reveal_after, yb_strdup(path));
}

/* ---- dispatch ---- */

/* ---- the login shell's environment: captured on a thread of its own (env_thread) ----
 * Loading the database, listing and reading files, saving: none of these needs it, and they go on
 * at once. What starts a program does (an agent, a shell, git, a formatter, the trash): such a
 * command waits in ENV.held, in order, until the environment is there (on_env_ready). Files read
 * meanwhile come without their changed lines (git), and are read again then. */
static struct {
    uv_thread_t thread;
    uv_async_t ready;
    bool apart, up;
    bool cached;   /* V11: the one kept on disk was there: up at once, the shell's replaces it when it answers */
    bool joined;   /* the shell's thread is done and joined, its handle let go */
    char *cache;   /* <data>/env.cache */
    yc_msg *held, *held_tail;
    int nheld;   /* commands held (at most ENV_HELD_MAX) */
} ENV;
#define ENV_HELD_MAX 1024   /* B7: commands waiting for the environment; past it one is refused (a toast) */

#define QUIT_GRACE_MS 2000   /* C4: saves, commits, checkpoints may finish within this; then they are stopped (a push stuck on the network) */
static uv_timer_t quit_timer;
static void quit_late(uv_timer_t *h) { (void)h; yb_sched_stop_all(); uv_close((uv_handle_t *)&quit_timer, NULL); }

static void cmd_quit(void) {
    if (CORE.quitting) return;
    CORE.quitting = true;
    uv_timer_init(&CORE.loop, &quit_timer);
    uv_timer_start(&quit_timer, quit_late, QUIT_GRACE_MS, 0);
    uv_unref((uv_handle_t *)&quit_timer);   /* it does not keep the loop: done sooner, the core ends sooner */
    uv_timer_stop(&L.flush);
    yc_flush_everything();
    yc_catalog_shutdown();   /* a probe running: ended */
    yc_seltr_shutdown();   /* (before the text jobs: its entries' jobs go with them) */
    yc_intros_shutdown();
    yc_leads_close();
    yc_textjob_shutdown();   /* a translation running: ended */
    yc_translate_shutdown();
    yc_errands_quit();
    yc_isocheck_stop();
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (t->drv) { yc_config_keep(t); t->driver->shutdown(t); }   /* G7: a restart starts it as it was */
        yc_bg_gone(t);   /* its background tasks end with it: a note each, seen at the next start */
    }
    yc_term_close_all();
    yc_remote_host_stop();   /* batch 9: the remote host's helper ends with the core */
#ifdef YC_HAVE_TOOLS
    yc_tools_stop();         /* and the files' and the ports' */
#endif
#ifdef YC_HAVE_DESK
    yc_desk_stop();          /* plan 19: and the desk agent */
#endif
    yc_hooks_stop();
    yc_watch_stop_all();     /* plan 29: the bots' commands kept running */
    yc_tasks_quit();
    yc_shrun_kill_all();
    yc_srv_shutdown();       /* plan 22: the servers' connections, their questions */
    yc_mcp_stop();
    yc_mcp_lib_stop();
    yc_mcp_oauth_stop();
    yc_files_shutdown();
    yc_themes_stop();   /* S6: its watch, so the loop can end */
    yc_syntaxes_stop();   /* Y4: the same */
    yc_usage_stop();      /* batch 13: its batch stops at the next file */
    yc_quota_stop();
    yc_chans_stop();       /* the bots' channels, their timers */
    yb_net_shutdown();     /* requests out: ended (their curl processes killed) */
    yb_ws_shutdown();      /* WebSocket connections dropped */
    yb_sched_shutdown();   /* what waits goes (but saves, commits, checkpoints); running commands stop */
    if (ENV.apart && !ENV.joined) {   /* quitting before the shell answered: wait for it, then let its handle go */
        uv_thread_join(&ENV.thread);
        ENV.joined = true;
        ENV.up = true;
        uv_close((uv_handle_t *)&ENV.ready, NULL);
        for (yc_msg *m = ENV.held, *n; m; m = n) { n = m->next; yc_msg_free(m); }
        ENV.held = ENV.held_tail = NULL;
        ENV.nheld = 0;
    }
    if (L.in) uv_mutex_lock(&L.lock);   /* (set up by core_setup; a fuzz target's core has none) */
    L.closed = true;
    if (L.in) uv_mutex_unlock(&L.lock);
    uv_close((uv_handle_t *)&L.async, NULL);
    uv_close((uv_handle_t *)&L.flush, NULL);
    yc_queues_close();
    yc_clients_stop();   /* a core process: its clients' connections and the endpoint */
}

static void handle(yc_msg *m);

/* A command, as its client's: what it causes goes back to that client (sched.h yc_requester, proto/route.h) */
/* ---- J50: a turn cut off when the app went: found at start, said, and gone on with ---- */
static void continue_turn(yc_thread *t);

/* its items are in (stale_fix has made the tool that ran "skipped" and the question asked "expired"): what it was doing, a
 * note with "Continue" (chat.c), its queue held for that; the thread driving it told (a report: it decides). Said once: a
 * second restart before it went on finds the note already its last item */
static void goes_on(yc_thread *t, int from) {   /* continued now, by itself */
    msg_from = from;
    continue_turn(t);
    msg_from = YC_FROM_OWNER;
}

static void interrupted_found(yc_thread *t) {
    if (!t->turn_open || t->interrupted) return;
    t->interrupted = true;
    t->queue_held = true;
    if (t->nqueue) queue_emit(t); else yc_chain_save(t);
    const yc_item *last = t->nitems ? &t->items[t->nitems - 1] : NULL;
    if (last && last->kind == IT_INFO && last->title && !strcmp(last->title, "interrupted")) { if (yc_lead_goes_on(t)) goes_on(t, YC_FROM_AGENT); return; }
    int users = -1;
    for (int i = 0; i < t->nitems; i++) if (t->items[i].kind == IT_USER) users = i;
    const char *tool = NULL, *ask = NULL;
    for (int i = users + 1; i < t->nitems; i++) {
        const yc_item *it = &t->items[i];
        if (it->kind == IT_TOOL && it->status == TS_SKIPPED && it->title) tool = it->title;
        if (it->kind == IT_PERMISSION && it->resolved == 2 && it->title && it->output && !strcmp(it->output, "Expired")) ask = it->title;
    }
    char *note = ask ? yc_t("core-turn-interrupted-ask", ask, NULL) : tool ? yc_t("core-turn-interrupted-tool", tool, NULL) : yc_t("core-turn-interrupted", NULL, NULL);
    yc_item *n = yc_item_new(t, IT_INFO);
    n->title = yb_strdup("interrupted");
    yb_buf_puts(&n->text, note);
    yc_item_emit(t, n);
    yc_item_save(t, n);
    free(note);
    yc_thread *d = t->driven > 0 && !t->report_quiet ? yc_thread_get(t->driven) : NULL;
    if (d) {
        char *doing = ask ? yb_printf(" (it was waiting for an approval: %s)", ask) : tool ? yb_printf(" (it was running: %s)", tool) : yb_strdup("");
        char *text = yb_printf("[A report from ycode: thread %lld (\"%s\"), which you started, was cut off when ycode quit%s. It is not a "
                               "message of the person.] To have it go on, send_to_thread it \"continue\"; if it is not needed, stop_thread "
                               "it, or tell the person.", (long long)t->id, t->title ? t->title : "", doing);
        yc_card c = { .kind = YC_CARD_INTERRUPTED, .from = t, .end = -1, .files = -1 };
        yc_queue_report(d, text, &c);
        free(text);
        free(doing);
    }
    if (t->resume_auto) {   /* an automation's run its bot goes on with after a restart: continued now, as the automation */
        t->resume_auto = false;
        goes_on(t, YC_FROM_AUTO);
    } else if (yc_lead_goes_on(t)) goes_on(t, YC_FROM_AGENT);   /* plan 30: an item of a list: the program had it done, the program has it go on */
}

/* "Continue" (the note's, or the person's): its session resumed as any next message's, told to go on; what waited after */
static void continue_turn(yc_thread *t) {
    if (!t->interrupted) return;
    if (turn_runs(t)) return;
    yc_card c = { .kind = YC_CARD_CONTINUE, .end = -1, .files = -1, .body_len = strlen(YC_CONTINUE_TEXT) };
    char *one = yc_card_json(&c, 0), *arr = yb_printf("[%s]", one);
    msg_cards = arr;
    continuing = true;
    cmd_message(t, YC_CONTINUE_TEXT, NULL, false);
    continuing = false;
    msg_cards = NULL;
    free(arr);
    free(one);
}

/* AC1: "Go on with this account" under the error that said the session is another account's: the message is sent again */
static bool account_go_on(yc_thread *t) {
    const yc_item *last = t->nitems ? &t->items[t->nitems - 1] : NULL;
    if (!last || last->kind != IT_ERROR || !last->title || strcmp(last->title, YC_NOTE_ACCOUNT_STOP)) return false;
    if (turn_runs(t)) return true;
    int user = -1;
    for (int i = 0; i < t->nitems; i++) if (t->items[i].kind == IT_USER) user = i;
    if (user < 0) return true;
    yc_set_account_ok(t, true);
    char *text = yb_strdup(t->items[user].text.p), *files = yb_strdup(t->items[user].input);
    cmd_message(t, text ? text : "", files, false);
    free(text);
    free(files);
    return true;
}

/* once, when the environment is here (agents may start): the turns cut off found (their items read first), and what
 * waited in the queues of the others goes on (a person's stop or a failure still holds it: J50) */
static void restart_chain(void) {
    static bool done;
    if (done) return;
    done = true;
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (t->parent || t->id <= 0) continue;
        if (t->turn_open) {
            yc_msg *m = yc_msg_new(CMD_INTERRUPTED);
            m->thread = t->id;
            yc_core_handle(m);
            yc_msg_free(m);
        } else if (t->cap_wait) uv_timer_start(&queue_timer, on_queue, 0, 0);   /* (in the order they waited) */
        else if (t->nqueue && !t->queue_held) { t->queue_due = true; uv_timer_start(&queue_timer, on_queue, 0, 0); }
    }
}

void yc_core_handle(yc_msg *m) {
    uint32_t was = yc_requester;
    yc_requester = m->from;
    handle(m);
    yc_requester = was;
}

static void handle(yc_msg *m) {
    /* a thread's commands name the thread; a folder's (files, search, git, backups, run configurations,
     * terminals) name its root (msg.h), whose folder is yc_root_path's */
    yc_thread *t = m->thread > 0 ? yc_thread_get(m->thread) : NULL;
    const char *folder = m->thread > 0 ? yc_root_path(m->thread) : NULL;
    if (t && !t->loaded && (m->kind == CMD_PROMPT || m->kind == CMD_REVERT || m->kind == CMD_SET_AGENT || m->kind == CMD_EXPORT_THREAD ||
                               m->kind == CMD_CONTINUE || m->kind == CMD_INTERRUPTED || m->kind == CMD_HANDBACK ||
                               (m->kind == CMD_WORK && m->i1 == YC_WORKCMD_HAND) ||
                               (m->kind == CMD_CANCEL && t->deferred) ||   /* a stop after a message that waits: it stops that one */
                               (m->kind == CMD_TRANSLATE && m->i1 >= YC_TRANSLATE_SEND_RETRY))) { yc_thread_defer(t, m); return; }   /* they need its items */
    switch (m->kind) {
    case CMD_ADD_PROJECT: cmd_add_project(m->s1, (int64_t)m->ver); break;
    case CMD_SPACE: yc_space_cmd(m); break;
    case CMD_PROJECT_SPACE: yc_project_space_cmd(m); break;
    case CMD_INTRO: yc_intro_cmd(m); break;
    case CMD_GROUP: yc_group_cmd(m); break;
    case CMD_LEAD: yc_lead_cmd(m); break;
    case CMD_WORK: yc_work_cmd(m); break;
    case CMD_THREAD_SEEN: {   /* batch 14 D1: the person saw a turn's end: no longer "done, not seen" */
        yc_thread *t = yc_thread_get(m->thread);
        int turn = t && m->i1 > t->turn ? t->turn : m->i1;
        if (t && turn > t->seen_turn) {
            t->seen_turn = turn;
            yc_store_thread_seen(t->id, turn);
            yc_project_dirty(t->project);
            yc_emit_summary(t);   /* (12-11: its "not seen" bit, which makes it one to review) */
        }
        break;
    }
    case CMD_PROJECT_MOVE: yc_project_place(m->project, (int64_t)m->ver); break;
    case CMD_TRANSLATE:
        if (m->i1 == YC_TRANSLATE_SEND_RETRY || m->i1 == YC_TRANSLATE_SEND_ORIGINAL) yc_sendtr_cmd(t, m->seq, m->i1);   /* TS4 */
        else yc_translate_cmd(m);
        break;
    case CMD_UPDATE: yc_update_cmd(m->i1); break;
    case CMD_DIRECT_TEST: yc_direct_test(m->s1); break;
    case CMD_TRANSLATE_TEXT: yc_seltr_cmd(m); break;
    case CMD_PROJECT_ICON: {   /* batch 14 D6: its picture chosen, its initials chosen, or found in its folder again; 12-10: a name */
        yc_project *p = yc_project_get(m->project);
        bool named = m->s1 && m->s1[0] == '=';
        if (!p || (m->s1 && strcmp(m->s1, "-") && !named && !yb_path_absolute(m->s1))) break;
        if (named && !tile_label_ok(m->s1 + 1)) break;
        bool was_named = p->icon && p->icon[0] == '=';
        yb_replace(&p->icon, m->s1);
        yc_store_project_icon(p->id, p->icon);
        yc_res_invalidate_kind(RK_PROJECT_ICON);
        if (named || was_named) yc_emit_project(p);   /* (the name is EV_PROJECT's s3) */
        break;
    }
    case CMD_REMOVE_PROJECT:
        if (yc_bot_of_project(m->project)) yc_bot_delete(yc_bot_of_project(m->project));   /* a bot's: the bot goes with it */
        else if (!yc_group_delete(m->project)) yc_remove_project(m->project, true);   /* (its threads kept: back when its folder is added again) */
        break;
    case CMD_BOT_CREATE: yc_bot_create(m->s1, m->s2, m->s3, m->i1, m->s4); break;
    case CMD_BOT_LOOK: yc_look_command((int64_t)m->ver, m->i1, m->thread); break;
    case CMD_BOT_PACK: yc_botmove_command((int)m->i1, (int64_t)m->ver, m->blob, m->nblob, m->seq); break;
    case CMD_BOT_DELETE: yc_bot_delete((int64_t)m->ver); break;
    case CMD_BOT_PAUSE: yc_bot_pause((int64_t)m->ver, m->i1 != 0); break;
    case CMD_BOT_LIMITS: yc_bot_limits_set((int64_t)m->ver, m->s1); break;   /* J51 */
    case CMD_BOT_CHANNEL: yc_chan_command((int64_t)m->ver, (int)m->i1, m->s1); break;   /* bot step 3 */
    case CMD_BOT_PROJECTS: yc_bot_projects_set((int64_t)m->ver, m->s1); break;   /* J55 */
    case CMD_BOT_HOME_NEW: yc_bot_home_new((int64_t)m->ver); break;
    case CMD_BOT_SKILL: yc_botskill_command((int64_t)m->ver, m->i1, m->s1, m->thread); break;
    case CMD_BOT_MEMORY: yc_memory_command((int64_t)m->ver, m->i1, (int64_t)m->i2, m->s1, m->s2); break;
    case CMD_AUTOMATION_SET: yc_auto_set((int64_t)m->ver, m->s1); break;
    case CMD_AUTOMATION_DELETE: yc_auto_delete((int64_t)m->ver); break;
    case CMD_BOT_ANSWER: yc_ask_answer((int64_t)m->ver, m->i1, (int)m->i2, m->s1); break;   /* BT7 */
    case CMD_AUTOMATION_RUN: yc_auto_run_now((int64_t)m->ver); break;
    case CMD_CONFLICT_TAKE: yc_conflict_take_cmd((int64_t)m->ver, m->s1, m->i1, m->seq); break;   /* F7 */
    case CMD_GIT_STASH: yc_stash_cmd((int64_t)m->ver, m->i1, m->s1); break;   /* F7's stash */
    case CMD_EXPORT_THREAD: if (t) export_thread(t, m->s1); break;   /* F9 */
    case CMD_THEME_NEW: yc_theme_new(); break;   /* S6 */
    case CMD_THEMES_REVEAL: yc_themes_reveal(); break;
    case CMD_SYNTAX: yc_syntax_cmd(m->i1); break;   /* Y4 */
    case CMD_USAGE: yc_usage_asked(m->i1 == 1); break;   /* batch 13 */
    case CMD_QUOTA: yc_quota_refresh(m->s1); break;
    case CMD_QUOTA_TEST: yc_quota_test(m->seq, m->s1); break;
    case CMD_ROLE: yc_role_command(m->i1, m->s1, m->s2, m->s3, m->s4, m->i2, m->blob, m->nblob); break;   /* batch 8 */
    case CMD_STORAGE: yc_storage_command(m->i1, (int64_t)m->ver, m->s1, m->seq); break;   /* worktree step 6 */
    case CMD_BG_STOP: if (t && yc_task_stop_id(t, m->s1)) break; if (t && t->drv && t->driver->bg_stop && yc_bg_stoppable(t, m->s1)) t->driver->bg_stop(t, m->s1); break;   /* F5 */
    case CMD_NEW_THREAD: {   /* blob: the worktree's options (JSON, worktree.c), when it has one */
        char *opts = m->blob && m->nblob && m->nblob < 4096 ? yb_strndup(m->blob, m->nblob) : NULL;
        yc_thread *nt = cmd_new_thread(m->project, m->s1, m->i1 != 0, m->s2, m->s3, m->s4, opts, NULL);
        if (nt) yc_prefs_new_thread(nt, m->s4);   /* the person's draft: its agent and choices, kept once its agent takes them */
        free(opts);
        break;
    }
    case CMD_DELETE_THREAD: if (t) { if (m->i1 == 1 || m->i1 == 2) yc_wt_delete(t, m->i1 == 2); yc_wt_delete_attached(t, m->s1); yc_thread_delete(t); } break;   /* its worktree first: it needs the thread */
    case CMD_SET_AGENT: if (t) cmd_set_agent(t, m->s1, m->s2); break;   /* P5b: a bot's threads too (who_in: still the bot) */
    case CMD_PROMPT:   /* a sub-agent's is the agent's to write. J53 (was J15's refusal): one another drives hears the person, and
                        * its driver is told (with its next report) */
        if (t && t->driven && !t->parent) { said_add(t, m->s1); t->driven_turns = 0; yc_chain_save(t); }
        if (t && !t->parent) {
            person_spoke(t);
            named_set(t, m->s3);   /* J10: s3 the roles named, a line each */
            yb_replace(&t->named_text, t->nnamed ? m->s1 : NULL);
            if (t->nnamed && !can_dispatch(t)) {   /* J12: the agent cannot send them work: ycode does, with the person's words */
                for (int i = 0; i < t->nnamed; i++) direct_dispatch(t, t->named[i], m->s1);
                t->nnamed = 0;
                free(t->named_note);
                t->named_note = NULL;
                break;
            }
            cmd_message(t, m->s1, m->s2, m->i1 == 1);
        }
        break;
    case CMD_QUEUE: if (t) cmd_queue(t, m->i1, m->seq, m->s1); break;   /* (J53: a driven thread's queue the person's too) */
    case CMD_HANDBACK: if (t) hand_back(t); break;   /* J53 */
    case CMD_TAKEOVER: if (t) take_over(t); break;   /* J18 */
    case CMD_DIRECT: if (t && m->s1) direct_dispatch(t, m->s1, m->s2); break;   /* J12: "send it to X directly" */
    case CMD_CONTINUE: if (t && !account_go_on(t)) continue_turn(t); break;   /* AC1, J50 */
    case CMD_INTERRUPTED: if (t) interrupted_found(t); break;   /* J50: (deferred at start until its items were in) */
    case CMD_SKILL:   /* J31; J32 turned on or off */
        if (m->i1 == YC_SKILL_ENABLE) yc_skill_enable(m->s1, m->i2 != 0);
        else yc_skill_command(m->i1, m->s1, m->s2, m->i2, (int64_t)m->ver);
        break;
    case CMD_MCP: yc_mcp_command(m->i1, m->s1, m->s2, m->s3, m->i2, m->blob, m->nblob); break;   /* step 5 */
    case CMD_FORCE_STOP: if (t) cmd_force_stop(t); break;
    case CMD_NO_AUTO_CONTINUE: if (t) yc_limit_off(t); break;
    case CMD_IMPORT_THREAD: yc_import_thread(m->s1, m->s2, m->s3, m->s4); break;
    case CMD_THREAD_MARK: if (t) cmd_mark(t, m->i1, (int64_t)(uint32_t)m->seq); break;
    case CMD_CANCEL: if (t) cmd_cancel(t); break;
    case CMD_PERMISSION: if (t) cmd_permission(t, m->seq, m->s1); break;
    case CMD_SET_CONFIG:
        if (t && m->s1 && !strcmp(m->s1, YC_AUTO_OPTION)) { set_auto(t, m->s2 && !strcmp(m->s2, "1")); break; }   /* batch 15 AA: YCode's, never the agent's */
        if (t && !yc_role_mode_allowed(t, m->s1, m->s2)) { yc_toast(YC_T("core-role-mode-ceiling"), 2); yc_emit_thread(t); break; }   /* batch 8 J1 */
        if (t && t->agent_next) { agent_next_put(t, m->s1, m->s2); break; }   /* a switch chosen: the next agent's choice, its start takes it */
        if (t) yc_prefs_pending(t, m->s1, m->s2);   /* the person's: kept once its agent takes it */
        if (t && t->drv) t->driver->set_config(t, m->s1, m->s2);
        else if (t) yc_want_put(t, m->s1, m->s2);   /* no session yet: its start takes it (an old thread shows its agent's last options) */
        break;
    case CMD_RENAME_THREAD:
        if (!t || !m->s1 || !*m->s1) break;
        yc_ev_title(t, m->s1);
        if (t->driver && t->driver->rename) t->rename_pending = !(t->drv && t->driver->rename(t, t->title));   /* the agent's own list too */
        break;
    case CMD_REVERT:   /* seq: 1 keep the files, 2 in a new session, 4 the last one's files as they were before it */
        if (t && m->seq & 4) yc_turns_undo(t);
        else if (t) cmd_revert(t, m->i1, (m->seq & 1) != 0, (m->seq & 2) != 0);
        break;
    case CMD_WORKTREE:
        if (m->i1 == YC_WT_ADOPT || m->i1 == YC_WT_DELETE || m->ver) { cmd_tree(t, m); break; }   /* plan 25 */
        if (t && (m->i1 == YC_WT_SETUP_AGAIN || m->i1 == YC_WT_SETUP_SKIP)) yc_wt_command(t, m->i1);   /* step 6 */
        else if (t && m->i1 >= YC_WT_APPLY) yc_wt_back(t, m->i1, m->seq == 1);   /* step 5 */
        else if (t) yc_wt_command(t, m->i1);
        break;
    case CMD_REVEAL: if (m->s1 && *m->s1) yc_reveal_later(m->s1); break;
    case CMD_REVIEWED: if (t && t->review.turn && (m->i1 == 0 || m->i1 == t->review.turn)) yc_set_review(t, NULL); break;
    case CMD_ATTACH_IMAGE: yc_attach_image(m->thread, m->project, m->seq, m->blob, m->nblob, (int)m->i1, m->s1); m->blob = NULL; m->nblob = 0; break;   /* the bytes are its */
    case CMD_REFRESH_AGENTS: yc_agents_load(); yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL }); yc_catalog_probe_stale(false); break;
    case CMD_AGENT_ACCOUNT:
        if (m->i1 == 2) yc_agent_provider_save(m->s1);
        else if (m->i1 == 3) yc_agent_entry_save(m->s1);
        else if (m->i1 == 4) yc_agent_instructions(m->s1);
        else yc_agent_account(m->i1 != 0, m->s1, m->s2, m->s3, m->i2 != 0);
        break;
    case CMD_AGENT_AUTH: yc_agent_auth(m->s1, m->i1, m->s2, m->s3); break;
    case CMD_PROVIDER_MODELS: yc_provider_models(m->seq, m->s1, m->s2, m->s3, m->s4); break;
    case CMD_SUB:
        if (m->i1 == RK_SRVDIR && !(yc_clients_full() & yc_client_bit(m->from ? m->from : 1))) break;   /* (listing logs in to a server) */
        yc_res_sub(m->from ? (int)m->from : 1, yc_msg_key(m), m->i3 & RES_PRIO_MASK, m->ver, (m->i3 & RES_FRESH) != 0); break;
    case CMD_UNSUB: yc_res_unsub(m->from ? (int)m->from : 1, yc_msg_key(m)); break;
    case CMD_HELLO: {   /* a client's first command: everything it shows, then EV_HELLO (s2 its name, for its window's state) */
        if (m->s2 && !strcmp(m->s2, "raise")) break;   /* a second launch that only raises the window: nothing to show it */
        yc_client_set_caps(m->from ? m->from : 1, m->ver);
        if (m->i1 != YC_PROTO_VERSION) yc_toast(YC_T("core-protocol"), 2);
        yc_client_named(m->from ? m->from : 1, m->s2);
        yc_greet(m->from ? m->from : 1, m->s2);
        break;
    }
    case CMD_GIT_COMMIT: case CMD_GIT_PUSH: if (folder) yc_job_git(m->kind, yc_root_project(m->thread), m->thread, folder, m->s1, m->s2, m->i1); break;
    case CMD_GIT_DISCARD: if (folder && m->s1) yc_job_git(m->kind, yc_root_project(m->thread), m->thread, folder, NULL, m->s1, 0); break;
    case CMD_GIT_SWITCH: if (folder && m->s1) yc_job_git(m->kind, yc_root_project(m->thread), m->thread, folder, NULL, m->s1, m->i1); break;
    case CMD_GIT_CANCEL: if (folder) yc_job_git_cancel(folder); break;
    case CMD_GIT_PULL: case CMD_GIT_FETCH: case CMD_GIT_PR: if (folder) yc_job_git(m->kind, yc_root_project(m->thread), m->thread, folder, NULL, NULL, 0); break;
    case CMD_GIT_MESSAGE: if (folder) yc_job_git(m->kind, yc_root_project(m->thread), m->thread, folder, NULL, m->s2, 0); break;
    case CMD_GIT_STAGE: if (folder && m->s1) yc_job_stage(yc_root_project(m->thread), folder, m->s1, m->s2); break;
    /* the terminals' commands carry a root in `thread` (termhost.c), not a thread */
    case CMD_TERM_OPEN: yc_term_open(m->thread, m->i3, m->i1, m->i2, m->seq, m->ver, m->s1, m->s2, m->s3, m->s4, (int64_t)m->base); break;
    case CMD_TERM_DETACH: yc_term_detach(m->thread, m->i3); break;
    case CMD_RUN_CONFIGS: if (folder) yc_term_run_configs(m->thread); break;
    case CMD_TERM_INPUT: yc_term_input(m->thread, m->i3, m->s1, (size_t)m->i1, m->seq == 1); break;
    case CMD_TERM_ACK: yc_term_ack(m->thread, m->i3, m->seq, m->ver); break;
    case CMD_TERM_RESIZE: yc_term_resize(m->thread, m->i3, m->i1, m->i2, m->seq == 1); break;
    case CMD_TERM_CLOSE: yc_term_close(m->thread, m->i3); break;
    case CMD_FILE_OP: if (folder) yc_files_op(m->thread, m->i1, m->s1, m->s2); break;
    case CMD_PICTURE: if (folder) { yc_files_picture(m->thread, m->seq, m->s1, m->blob, m->nblob); m->blob = NULL; m->nblob = 0; } break;   /* (the bytes are its) */
    case CMD_FETCH_FILE: yc_files_fetch(m->thread, m->seq, m->s1); break;
    case CMD_SEARCH_REPLACE: if (folder) yc_search_replace(m->thread, m->s1, m->s2, m->s3, m->i1); break;
    case CMD_BACKUP_SAVE: if (folder) yc_backup_save(m->thread, m->s1, m->s2, (uint32_t)m->i1); break;
    case CMD_FORMAT: if (folder && m->s1 && m->s2) yc_format(m->thread, m->seq, m->s1, m->s2); break;
    case CMD_SAVE_FILE: if (folder && m->s2 && !yc_memory_save(m->thread, m->s1, m->s2, (size_t)m->i1)) yc_files_save(m->thread, m->s1, m->s2, (size_t)m->i1); break;
    case CMD_UI_STATE_SAVE:   /* its window's; s2 a remote environment's (batch 9: kept here, by this computer's core) */
        if (m->s1) { char *key = m->s2 && *m->s2 ? yb_printf("env:%s", m->s2) : yc_window_key(m->from); yc_store_put_ui(key, m->s1); free(key); }
        break;
    case CMD_UI_STATE_GET: yc_envs_ui_state(m->s2); break;
    case CMD_ENV:
        if (m->i1 == YC_ENV_CACHE || m->i1 == YC_ENV_CACHE_GET) { yc_envs_cache(m->i1, m->s1, m->blob, m->nblob); m->blob = NULL; m->nblob = 0; }
        else if (m->i1 == YC_ENV_BACKUP || m->i1 == YC_ENV_BACKUPS_GET) { yc_envs_backup((int)m->i1, m->s1, m->s2, m->s3, m->blob, m->nblob, (uint32_t)m->i2, m->i3 == 1); m->blob = NULL; m->nblob = 0; }   /* (its bytes are theirs) */
        else if (m->i1 == YC_ENV_HOSTBUILD) yc_hostbuild_cmd(m->s1, m->i2 == 1);
        else yc_envs_command(m->i1, m->s1, m->s2, m->s3);
        break;
    case CMD_REMOTE:
        if (m->i1 == YC_REMOTE_LINK) yc_remote_host_link();
        else if (m->i1 == YC_REMOTE_RELAY) yc_remote_host_relay(m->s1);
        else if (m->i1 == YC_REMOTE_FETCH) yc_remote_platform_fetch(m->s1);
        else if (m->i1 == YC_REMOTE_SHARE || m->i1 == YC_REMOTE_PLATFORM || m->i1 == YC_REMOTE_CLAIM) yc_remote_host_text(m->i1, m->s1);
        else yc_remote_host_command(m->i1, m->i2);
        break;
    case CMD_DEVICE: yc_devices_command(m->i1, m->s1, m->i2); break;
    case CMD_SRV: yc_srv_command(m->i1, m->s1, m->s2); break;   /* plan 22 (ssh/servers.c) */
    case CMD_SRV_FILE: yc_srvfile_command((int)m->i1, m->s1, m->s2, m->s3, (int)m->i2, m->i2 == 1); break;   /* (ssh/sshfile.c) */
    case CMD_SRV_LINK: yc_srvlink_command(m->from, (int)m->i1, m->seq, m->s1, (int)m->i2); break;   /* (ssh/srvlink.c) */
    case CMD_SRV_ANSWER:
        yc_sshask_answer(m->seq, m->i1 == 1, m->s1, m->i2 == 1);
        if (m->s1) for (volatile char *p = m->s1; *p; p++) *p = 0;   /* (a password: not left in freed memory) */
        break;
#ifdef YC_HAVE_TOOLS
    case CMD_TOOLS: yc_tools_command(m); break;   /* (remote/tools.c) */
#endif
#ifdef YC_HAVE_DESK
    case CMD_DESK_OPEN: yc_desk_open(m->from, (uint32_t)m->seq, m->s1, (unsigned)m->i2, m->s2); break;   /* plan 19 (remote/desk.c) */
    case CMD_DESK: yc_desk_command((int)m->i1, m->i2); break;
#else
    case CMD_DESK_OPEN: { yc_msg *e = yc_msg_new(EV_DESK); e->seq = m->seq; e->s2 = yb_strdup("core-desk-os"); e->to = yc_client_bit(m->from); yc_emit(e); break; }
    case CMD_DESK: break;
#endif   /* `ycode remote enable / disable`: host.json changed */
    case CMD_QUIT: if (m->from && !CORE.quitting) yc_clients_bye(); cmd_quit(); break;   /* a client's: every client goes */
    case CMD_RAISE: yc_clients_raise(m->from, m->s1); break;
    case CMD_PING: { yc_msg *p = yc_msg_new(EV_PONG); p->base = (uint64_t)(yb_now() * 1000.0); yc_emit(p); break; }   /* to the client that asked */
    case CMD_SETTINGS_SET: yc_settings_set(m->s1, m->s2, m->seq); break;
    }
}


static bool needs_env(int kind) {
    switch (kind) {
    case CMD_SAVE_FILE: case CMD_BACKUP_SAVE: case CMD_UI_STATE_SAVE: case CMD_PING: case CMD_ENV: case CMD_UI_STATE_GET: case CMD_REMOTE: case CMD_DEVICE: case CMD_DESK_OPEN: case CMD_DESK:
    case CMD_RENAME_THREAD: case CMD_RUN_CONFIGS: case CMD_TERM_ACK: case CMD_QUIT: case CMD_SETTINGS_SET:
    case CMD_TOOLS: case CMD_REVIEWED: case CMD_SUB: case CMD_UNSUB: case CMD_HELLO: case CMD_ATTACH_IMAGE: case CMD_RAISE:   /* recorded at once; kinds that need it wait inside res.c */
        return false;
    default:
        return true;
    }
}

/* a file only its owner reads, written beside and renamed (the token, the pid) */
static bool write_private(const char *path, const char *text) {
    return yb_fs_write_atomic(path, text, strlen(text), YB_FS_FILE_PRIVATE, NULL);
}

/* a command, from the in-process queue or a client's connection (clients.c): handled, or kept for the environment */
void yc_core_accept(yc_msg *m) {
    m->next = NULL;
    if (!ENV.up && !CORE.quitting && needs_env(m->kind)) {   /* kept for when the environment is there */
        if (ENV.nheld >= ENV_HELD_MAX) { yc_toast(YC_T("core-busy-starting"), 2); yc_msg_free(m); return; }   /* B7: refused, said so */
        ENV.nheld++;
        if (ENV.held_tail) ENV.held_tail->next = m;
        else ENV.held = m;
        ENV.held_tail = m;
        return;
    }
    if (!CORE.quitting || m->kind == CMD_QUIT) yc_core_handle(m);
    yc_msg_free(m);
}

static void on_async(uv_async_t *a) {
    (void)a;
    for (yc_msg *m = yc_queue_take_all(L.in), *n; m; m = n) {
        n = m->next;
        yc_core_accept(m);
    }
}

static void env_thread(void *arg) {
    (void)arg;
    yb_env_init();
    yb_env_save_cache(ENV.cache);   /* V11: on this thread, not the loop's (a file written); the next start uses it */
    uv_async_send(&ENV.ready);
}

static void env_arrived(void) {
    ENV.up = true;
    yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });   /* which agents are installed: PATH */
    yc_res_env_ready();
    yc_turns_start();   /* plan 26 step 3b */
    yb_net_env_ready();   /* (requests wait for the environment's proxies) */
    yc_skills_catalog_refresh();
    yc_catalog_probe_stale(false);   /* the agents with no catalog yet, or an old one: their models before a draft needs them */
    for (yc_msg *m = ENV.held, *n; m; m = n) {   /* what waited, in order */
        n = m->next;
        if (!CORE.quitting) yc_core_handle(m);
        yc_msg_free(m);
    }
    ENV.held = ENV.held_tail = NULL;
    ENV.nheld = 0;
    restart_chain();
    yc_tasks_go();
    yc_leads_start();   /* plan 30: the lists go on (after the turns cut off were found) */
}

/* V11: the shell answered after the kept environment was used: what depends on it again, when it differs (an agent
 * installed since, PATH changed) */
static void env_changed(void) {
    yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });
    yc_res_env_changed();
    yc_skills_catalog_refresh();
    yc_catalog_probe_stale(false);   /* (an agent installed since) */
}

static void on_env_ready(uv_async_t *a) {
    (void)a;
    if (ENV.joined) return;
    uv_thread_join(&ENV.thread);
    ENV.joined = true;
    uv_close((uv_handle_t *)&ENV.ready, NULL);
    if (!ENV.up) env_arrived();
    else if (yb_env_changed()) env_changed();
}

/* ---- a core of its own process (research/ycode-core拆分设计.html 8): it stays while it has work, and for
 * YC_CORE_LINGER after its last client went with nothing to do; then it ends ---- */
#define YC_CORE_LINGER 600   /* seconds; YCODE_CORE_LINGER in tests */
#define SUCCESSOR_WAIT 30    /* seconds the core this one starts at its end waits for the data folder */
#define FIRST_CLIENT_WAIT 10 /* seconds a core waits at the least for its first client */

static struct {
    bool serving, retiring;
    bool service;      /* a system's service keeps it (`ycoded service`): it never lingers out, and comes back by itself */
    bool successor;    /* it retires with something that must go on (resident): it starts the next one itself */
    char build[128];   /* the build of ~/.ycode/bin it is, "" another program */
    double idle_since, linger;
    bool visited;      /* a client has been here */
#ifndef _WIN32
    uv_signal_t term;
#endif
} SERVE;

/* a client of another build came: this core ends as soon as it has nothing to do, whoever is connected (they reconnect
 * to a new core of their build) */
void yc_core_retire(void) {
    if (SERVE.retiring) return;
    SERVE.retiring = true;
    fprintf(stderr, "ycode core: a client of another build: retiring once idle\n");
}

/* plan 29 BR6: an SSH window's bridge says which build this machine is to run now (NULL not one of those), or a service waits
 * for the data folder. This core ends once idle when it is another of the builds installed so */
void yc_core_superseded(const char *current, bool take_over) {
    if (take_over && !SERVE.service) { yc_core_retire(); return; }
    if (current && SERVE.build[0] && strcmp(current, SERVE.build)) yc_core_retire();
}

/* work that must not stop when the windows go: a turn, a message waiting its turn, a limit to go on after, a
 * question asked (it waits for its answer, however long), an agent's background task or sub-agent */
int yc_core_work(void) {
    int n = 0;
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        bool w = t->status == TH_RUNNING || t->status == TH_STARTING || t->pending || t->bg || t->limit_until || (t->nqueue && !t->queue_held);
        for (int k = 0; k < t->nsubs && !w; k++) w = !t->subs[k].ended_ms;
        n += w;
    }
    return n + yc_tasks_going() + (yc_term_busy() ? 1 : 0);
}

static bool working(void) { return yc_core_work() > 0 || yc_sshjob_running() > 0; }

/* a bot's schedule that can fire keeps a core with no tray too (headless; docs/design/product/tray-resident.md), and a channel
 * somebody may write on (plan 29 BR6); remote on: remote clients come through its helper (batch 9) */
static bool resident(void) { return yc_autos_resident() || yc_chans_resident() || yc_remote_host_running(); }

static void check_linger(void) {
    if (!SERVE.serving || CORE.quitting) return;
    if (SERVE.retiring && !working()) {   /* (what is resident goes on in the next one: its times, its channels are in the database) */
        SERVE.successor = resident() && !SERVE.service;
        fprintf(stderr, "ycode core: retired (another build's windows came)\n");
        cmd_quit();
        return;
    }
    if (SERVE.service) return;
    double now = yb_now();
    /* the tray in process is a client for as long as the core runs: a resident core never lingers out (batch 11) */
    if (yc_clients_count() > 0 || yc_clients_inproc() || working() || resident()) { SERVE.idle_since = 0; return; }
    if (!SERVE.idle_since) SERVE.idle_since = now;
    /* nobody yet: the window that started it is still to come (it tries every 2 s at the least: ui/link_socket.c) */
    double linger = !SERVE.visited && SERVE.linger < FIRST_CLIENT_WAIT ? FIRST_CLIENT_WAIT : SERVE.linger;
    if (now - SERVE.idle_since >= linger) {
        fprintf(stderr, "ycode core: no client and nothing to do for %.0f s: ending\n", linger);
        cmd_quit();
    }
}

static void client_gone(void) { SERVE.visited = true; SERVE.idle_since = 0; check_linger(); }

/* ---- J52: a request nobody is there to answer (a thread another drives, a run an automation started): refused after
 * agents.unattendedAsk minutes (YCODE_UNATTENDED_SECS in tests), the agent told why and what to do, the conversation and
 * the run saying so. The person's own threads wait for them as before ---- */
#define UNATTENDED_SCAN 64   /* the last items looked at for requests (they are the turn's, at its end) */
static bool unattended(const yc_thread *t) {   /* (an item of a list waits for the person: the list says so) */
    return (t->driven > 0 && !yc_lead_work_of(t, NULL)) || t->turn_from == YC_FROM_AUTO || yc_from_channel(t->turn_from) || yc_autos_chain_bot(t, NULL);   /* (J51: a run's turns its reports woke) */
}

void yc_queue_hold(yc_thread *t) { if (!t->queue_held) { t->queue_held = true; queue_emit(t); } }

/* batch 15 AA4: the person's own list of what YCode still asks about when it answers for a thread ("agents.stillAsk", a
 * comma or a new line between, matched without case in the request's title and text); at most YC_STILL_ASK_LINES lines are read, the rest
 * left out (it helps with the usual ways, it stops nothing written on purpose) */
#define YC_STILL_ASK_LINES 32
#define YC_STILL_ASK_BYTES (YC_STILL_ASK_LINES * 201)
bool yc_still_ask(const char *words) {
    char list[YC_STILL_ASK_BYTES];
    if (!words || !yc_setting_str("agents.stillAsk", list, sizeof list)) return false;
    int lines = 0;
    for (char *line = list; line && *line && lines < YC_STILL_ASK_LINES; lines++) {
        char *end = strpbrk(line, ",\n");   /* (the settings row is one line: commas between) */
        if (end) *end = 0;
        while (*line == ' ' || *line == '\t') line++;
        size_t n = strlen(line);
        while (n && (line[n - 1] == ' ' || line[n - 1] == '\t' || line[n - 1] == '\r')) line[--n] = 0;
        for (const char *p = words; n && *p; p++) if (!strncasecmp(p, line, n)) return true;
        line = end ? end + 1 : NULL;
    }
    return false;
}

/* A request YCode answers itself, "allow once", said on its card: J51's (an unattended run whose bot or automation has auto
 * mode on, within its cap) or batch 15's (the thread's own switch, AA). Not one on the "still ask" list (the bot's, else the
 * person's), not a question (its options are answers, not an "allow": the person answers those) */
/* bot step 3: a request answered on a channel by the bot's owner (botchan.c): as the card would; false when it was
 * answered already (or gone) */
bool yc_permission_answer(yc_thread *t, int seq, const char *option, const char *said) {
    yc_item *it = yc_item_get(t, seq);
    if (!it || it->kind != IT_PERMISSION || it->resolved || !it->token) return false;
    cmd_permission(t, seq, option);
    yc_item *x = yc_item_get(t, seq);
    if (x && said) { yb_replace(&x->output, said); yc_item_emit(t, x); yc_item_save(t, x); }
    return true;
}

/* the option of a request that allows it this once (malloc'd), NULL none */
static char *allow_once(const yc_item *it) {
    yyjson_doc *d = it->input ? yyjson_read(it->input, strlen(it->input), 0) : NULL;
    size_t i, n;
    yyjson_val *o;
    char *opt = NULL;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) if (ya_jstr(o, "kind") && !strcmp(ya_jstr(o, "kind"), "allow_once")) { opt = yb_strdup(ya_jstr(o, "optionId")); break; }
    yyjson_doc_free(d);
    return opt;
}

/* the words of a request the "still ask" list is looked for in (malloc'd) */
static char *asked_words(const yc_item *it) {
    return yb_printf("%s %.*s", it->title ? it->title : "", (int)(it->text.p ? yb_utf8_cut(it->text.p, it->text.len, 4096) : 0), it->text.p ? it->text.p : "");
}

bool yc_tree_enter_asked(yc_thread *t, yc_item *it) {
    if (!it->token || !it->title || !it->text.p || t->driver != &YA_DRIVER_CLAUDE || strncmp(it->title, "EnterWorktree", 13)) return false;
    const char *json = strchr(it->text.p, '{');   /* (its reason may come before the arguments) */
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    const char *path = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "path"));
    yc_tree *w = path ? yc_tree_at_path(path) : NULL;
    yyjson_doc_free(d);
    if (!w || !w->fresh || w->state != YC_WT_READY || yc_tree_how(w, t->id) != YC_TREE_TOOL) return false;
    char *words = asked_words(it), *option = allow_once(it);
    bool ask = !option || yc_still_ask(words);   /* (the person's own list goes first) */
    free(words);
    if (ask) { free(option); return false; }
    w->fresh = false;
    int seq = it->seq;
    cmd_permission(t, seq, option);
    free(option);
    yc_item *x = yc_item_get(t, seq);
    if (x) { yb_replace(&x->output, YC_T("core-tree-enter-approved")); yc_item_emit(t, x); yc_item_save(t, x); }
    return true;
}

bool yc_permission_auto(yc_thread *t, yc_item *it) {
    bool on = false;
    int64_t bot = yc_autos_chain_bot(t, &on);
    bool chain = bot && on;
    if ((!chain && !t->auto_approve) || !it->token || yc_srvperm_token(it->token)) return false;   /* (plan 22: a server's are the person's own to answer) */
    if (it->text.len > 3 && !strncmp(it->text.p, "{\"" YC_QUESTIONS_KEY "\"", strlen(YC_QUESTIONS_KEY) + 3)) return false;
    char *option = allow_once(it);
    if (!option) return false;
    char *words = asked_words(it);
    bool ask = chain ? yc_bot_still_ask(bot, words) : yc_still_ask(words);
    free(words);
    if (ask) { free(option); return false; }
    int seq = it->seq;
    cmd_permission(t, seq, option);
    free(option);
    yc_item *x = yc_item_get(t, seq);
    if (x) { yb_replace(&x->output, chain ? YC_T("core-auto-approved") : YC_T("core-session-approved")); yc_item_emit(t, x); yc_item_save(t, x); }
    if (chain) yc_autos_approved(t);
    else { t->auto_approved++; yc_emit_summary(t); }   /* AA7: counted, the composer's tip says it */
    return true;
}

/* AA4: a role whose mode has a ceiling below "anything" is not answered for (its ceiling is the person's) */
static bool auto_allowed(const yc_thread *t) { return yc_role_mode_allowed(t, "mode", "bypassPermissions"); }

/* AA3, AA5: the thread's switch; on, the requests waiting now are answered at once (the person means "go ahead") */
static void set_auto(yc_thread *t, bool on) {
    if (on && !auto_allowed(t)) { yc_toast(YC_T("core-role-mode-ceiling"), 2); yc_emit_summary(t); return; }
    if (t->auto_approve != on) { t->auto_approve = on; if (t->id > 0) yc_store_set_auto(t->id, on); }
    if (on) {
        int seqs[64], n = 0;   /* (gathered first: an answer changes the items) */
        for (int i = 0; i < t->nitems && n < 64; i++)
            if (t->items[i].kind == IT_PERMISSION && !t->items[i].resolved && t->items[i].token) seqs[n++] = t->items[i].seq;
        for (int k = 0; k < n; k++) { yc_item *it = yc_item_get(t, seqs[k]); if (it && !it->resolved && it->token) yc_permission_auto(t, it); }
    }
    yc_emit_summary(t);
}

/* AA3: a draft's choices' "_auto": taken out (never the agent's option), the thread's switch set */
static void take_auto(yc_thread *t) {
    if (!t->want_config || !strstr(t->want_config, "\"" YC_AUTO_OPTION "\"")) return;
    yyjson_doc *d = yyjson_read(t->want_config, strlen(t->want_config), 0);
    yyjson_mut_doc *md = d ? yyjson_doc_mut_copy(d, NULL) : NULL;
    yyjson_doc_free(d);
    yyjson_mut_val *root = md ? yyjson_mut_doc_get_root(md) : NULL;
    if (!yyjson_mut_is_obj(root)) { yyjson_mut_doc_free(md); return; }
    yyjson_mut_val *v = yyjson_mut_obj_remove_key(root, YC_AUTO_OPTION);
    bool on = v && ((yyjson_mut_is_str(v) && !strcmp(yyjson_mut_get_str(v), "1")) || yyjson_mut_is_true(v));
    free(t->want_config);
    t->want_config = yyjson_mut_write(md, 0, NULL);
    yyjson_mut_doc_free(md);
    if (on) set_auto(t, true);
}
static double unattended_secs(void) {
    const char *e = getenv("YCODE_UNATTENDED_SECS");
    if (e && atof(e) > 0) return atof(e);
    int m = yc_setting_int("agents.unattendedAsk", 30);
    return (m < 1 ? 1 : m > 1440 ? 1440 : m) * 60.0;
}

void yc_permission_refuse(yc_thread *t, int seq, const char *why) {
    yc_item *it = yc_item_get(t, seq);
    if (!it || it->kind != IT_PERMISSION || it->resolved || !it->token) return;
    const char *opt = NULL;   /* its "reject once" (or "reject always"); none: cancelled */
    yyjson_doc *d = it->input ? yyjson_read(it->input, strlen(it->input), 0) : NULL;
    size_t i, n;
    yyjson_val *o;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *k = ya_jstr(o, "kind");
        if (k && !strcmp(k, "reject_once")) { opt = ya_jstr(o, "optionId"); break; }
        if (k && !strcmp(k, "reject_always") && !opt) opt = ya_jstr(o, "optionId");
    }
    char *option = yb_strdup(opt);
    yyjson_doc_free(d);
    bool ours = yc_core_token(it->token);   /* (its tool's answer says it) */
    yc_answer_reason = why;
    cmd_permission(t, seq, option);
    yc_answer_reason = NULL;
    if (!ours && strcmp(t->driver->id, "claude") && turn_runs(t)) cmd_message(t, why, NULL, true);   /* (Claude has it in its "deny": the others told after) */
    free(option);
}

static void refuse_unanswered(yc_thread *t, yc_item *it, double secs) {
    int mins = (int)(secs / 60 + 0.5);
    char *why = yb_printf("Nobody answered within %d minute%s (nobody is at this thread: it is driven by another, or an automation's). "
                          "Do it another way that needs no approval, or end your turn and say what you need.", mins < 1 ? 1 : mins, mins == 1 ? "" : "s");
    yc_permission_refuse(t, it->seq, why);
    char m[16];
    yb_snprintf(m, sizeof m, "%d", mins < 1 ? 1 : mins);
    char *note = yc_t("core-unattended-refused", m, NULL);
    yc_add_note(t, IT_INFO, note);
    yc_autos_note(t, note);
    free(note);
    free(why);
}

static void check_unattended(void) {
    double now = yb_now(), secs = -1;
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (!t->pending || !t->loaded || !unattended(t)) continue;
        if (secs < 0) secs = unattended_secs();
        for (int i = t->nitems - 1; i >= 0 && i >= t->nitems - UNATTENDED_SCAN; i--) {
            yc_item *it = &t->items[i];
            if (it->kind == IT_PERMISSION && !it->resolved && it->token && it->asked_at > 0 && now - it->asked_at >= secs) { refuse_unanswered(t, it, secs); break; }
        }
    }
}

static void prune_background(void) {   /* the background tasks just ended, past showing: their state freed */
    for (yc_thread *t = CORE.threads; t; t = t->next) if (t->bgs) yc_bg_prune(t);
}

static void on_flush(uv_timer_t *h) { (void)h; yc_flush_all(); prune_background(); check_stops(); check_limits(); check_unattended(); check_snoozes(); check_hibernation(); yc_autos_tick(); yc_storage_tick(); check_linger(); yc_clients_tick(); yc_leads_tick(); yc_tasks_tick(); }

/* ---- startup: load the database and show it ---- */

static void load_project(void *u, const yc_project_row *r) {
    (void)u;
    const char *name = r->name;
    yc_project *p = calloc(1, sizeof *p);
    if (!p) abort();
    p->id = r->id;
    p->sort_order = r->sort_order;
    p->icon = yb_strdup(r->icon);
    p->space = yc_space_known(r->space) ? r->space : 0;
    p->group = r->group;
    p->path = folder_path(r->path);   /* added before paths were trimmed: "b/" shows as "b" */
    p->name = name && *name && name[strlen(name) - 1] != '/' ? yb_strdup(name) : yb_strdup(yb_basename(p->path));
    yc_project **pp = &CORE.projects;
    while (*pp) pp = &(*pp)->next;
    *pp = p;
}

/* a thread's row: its counts, not its items (read when needed, state.c) */
static void load_thread(void *u, const yc_thread_row *r) {
    (void)u;
    yc_thread *t = yc_thread_alloc(r->id, r->project);
    t->updated = r->updated;
    t->seen_turn = r->seen_turn;
    t->auto_approve = r->auto_approve;
    t->bot_low = r->bot_low;
    t->title = yb_strdup(r->title ? r->title : "Thread");
    t->title[yb_utf8_trim(t->title, strlen(t->title))] = 0;   /* one cut inside a character before 2026-12-07 (saved again with the thread) */
    t->agent = yb_strdup(r->agent ? r->agent : "omp");
    t->session = yb_strdup(r->session);
    t->branch = yb_strdup(r->branch);
    t->worktree = yb_path_fwd_dup(r->worktree);   /* (Windows: made with "\\" before 2026-12-08) */
    t->turn = r->turns;
    t->total_items = r->items;
    t->last_seq = r->last_seq;
    t->next_seq = r->last_seq + 1;
    yc_review_get(r->review, &t->review);
    if (t->review.turn && *yc_review_list(r->review)) t->review_list = yb_strdup(yc_review_list(r->review));
    t->usage = yb_strdup(r->usage);
    t->parent = r->parent;
    t->parent_seq = r->parent_seq;
    yc_queue_read(t, r->queue);   /* what waited: held after a restart */
    t->turn_open = r->turn_open;   /* J50: not 0, cut off when the app went (restart_chain) */
    t->queue_held = t->nqueue > 0 && (r->queue_held || r->turn_open);   /* J50: only when the person stopped it, it failed, or it was cut off */
    t->report_quiet = r->report_quiet;   /* J56 */
    t->driven_turns = r->driven_turns;
    t->cap_wait = r->cap_wait;
    if (t->cap_wait > cap_last) cap_last = t->cap_wait;
    t->chain_saved = -1;
    t->taken = r->taken;   /* J53 */
    t->spent = t->turn_spent = YC_SPENT_NONE;   /* J54: its row's "in out cache_read cache_write usd" */
    if (r->spent) {
        long long a = 0, b = 0, c = 0, d = 0;
        double usd = -1;
        if (sscanf(r->spent, "%lld %lld %lld %lld %lf", &a, &b, &c, &d, &usd) >= 4 && a >= 0 && b >= 0 && c >= 0 && d >= 0)
            t->spent = (yc_spent){ a, b, c, d, usd };
    }
    t->pinned = r->pinned;
    t->archived = r->archived;
    t->snooze_until = r->snooze_until;
    t->handoff_turn = r->handoff;
    t->handoff_from = r->handoff_from;
    t->parked = yb_strdup(r->parked);
    t->refs_ns = yb_strdup(r->refs_ns);
    t->origin = r->origin;
    t->resume_at = yb_strdup(r->resume_at);
    t->limit_until = r->limit_until;
    t->limit_item = r->limit_item;
    if (r->role && *r->role) t->role = yb_strdup(r->role);
    t->driven = r->driven;   /* (a role deleted since: its id kept, "a deleted role") */
    if (r->agent_next && *r->agent_next) {   /* "agent \t model" */
        const char *tab = strchr(r->agent_next, '\t');   /* (then "\t choices" since 2026-12-04) */
        t->agent_next = tab ? yb_strndup(r->agent_next, (size_t)(tab - r->agent_next)) : yb_strdup(r->agent_next);
        const char *tab2 = tab ? strchr(tab + 1, '\t') : NULL;
        if (tab && tab[1] && tab[1] != '\t') t->agent_next_model = tab2 ? yb_strndup(tab + 1, (size_t)(tab2 - tab - 1)) : yb_strdup(tab + 1);
        if (tab2 && tab2[1] == '{' && strlen(tab2 + 1) < 4096) t->agent_next_config = yb_strdup(tab2 + 1);
    }
    t->wt_base = yb_strdup(r->worktree_base);
    t->wt_id = r->worktree_id;
    t->wt_state = r->worktree_id ? r->worktree_state : YC_WT_NONE;
    t->at_tree = r->at_worktree;
    t->account_ok = r->account_ok;
    t->work = r->work;
    t->work_of = r->work_of;
    t->part_told = r->part_told && r->turn_open ? YC_PART_LOST : r->part_told;   /* (cut off when the app went: the message with it may never have got there) */
    t->cut_off = r->turn_open;
    if (r->want_config && *r->want_config == '{' && strlen(r->want_config) < 4096) t->want_config = yb_strdup(r->want_config);
    if (r->config_now && *r->config_now == '{' && strlen(r->config_now) < 4096) t->config_now = yb_strdup(r->config_now);
    t->loaded = false;
    const yc_agent *a = yc_agent_find(t->agent);
    t->driver = a ? a->driver : &YA_DRIVER_ACP;
    yc_thread **pp = &CORE.threads;
    while (*pp) pp = &(*pp)->next;
    *pp = t;
}

#ifndef NDEBUG
/* a debug build's check: the loop, once it runs and until the core quits, writes no file (they go on the pool) */
static void loop_write(const char *path) {
    if (!yb_on_loop_thread() || CORE.quitting || yc_loop_may_write) return;
    fprintf(stderr, "ycode core: written on the loop: %s\n", path);
    assert(!"a file written on the core's loop");
}
#endif

static void core_main(void *arg) {
    yb_sched_set_loop_thread();   /* the loop runs here (in process its handles were made on the UI's thread) */
    yb_run_forbid_here();   /* the loop never waits on a command: they go on the pool (a debug build asserts) */
    yb_env_prepare();
    CORE.data_dir = yb_data_dir();
    yb_fs_mkdirs(CORE.data_dir, YB_FS_SHARED, NULL);
    /* V11: the environment of the last run first (no wait of 1-5 s for the shell), the shell asked as always meanwhile */
    ENV.cache = yb_printf("%s/env.cache", CORE.data_dir);
    ENV.cached = !getenv("YCODE_NO_ENV_CACHE") && yb_env_load_cache(ENV.cache);
    uv_async_init(&CORE.loop, &ENV.ready, on_env_ready);
    ENV.apart = uv_thread_create(&ENV.thread, env_thread, NULL) == 0;
    if (!ENV.apart) { yb_env_init(); yb_env_save_cache(ENV.cache); ENV.joined = true; uv_close((uv_handle_t *)&ENV.ready, NULL); }
    if (yb_env_ready()) yb_net_env_ready();   /* the last run's environment, or the shell's already */
    yc_install_id();   /* read (or made) now, before the loop runs: the refs of new threads are under it */
    yb_machine_id();   /* the same (each client is told it: clients.c) */
    yc_agents_load();
    yc_roles_load();   /* batch 8 */
    yc_skills_sweep();   /* J31: what an install left half done */
    yc_skills_off_load();   /* J32 */
    yc_skills_catalog_refresh();   /* J32, J33 (again when the login shell's environment came: its agents. HOME is
                                     * yb_home_dir's, never the captured one: that is still being written here) */
    yc_mcp_lib_load();   /* step 5: ycode's MCP library */
    yc_srv_load();       /* plan 22: the servers */
    char *db = yb_printf("%s/state.sqlite", CORE.data_dir);
    if (!yc_store_open(db)) yc_toast(yc_store_newer() ? YC_T("core-db-newer") : YC_T("core-db-failed"), 2);
    yc_agent_opts_load();
    yc_direct_load();   /* api-client.md: what "test direct" found before */
    yc_catalog_load();

    free(db);
    yc_spaces_load();   /* (before the projects: each one's is looked for among them) */
    yc_store_load(&(yc_store_load_cb){ load_project, load_thread }, NULL);
    yc_trees_load(0);
    yc_intros_load(0);   /* plan 26: what each project is */
    yc_groups_load();
    yc_mcp_own_refresh();   /* J43: Claude's own servers, for sessions that turn some off */
    yc_bots_load();
    yc_memory_load();
    yc_autos_load();
    yc_asks_load();
    yc_chans_load();   /* bot step 3: its channels, their tokens read on the IO lane, then started */
    yc_themes_start();   /* S6: <data>/themes made and watched */
    yc_syntaxes_start();   /* Y4: <data>/syntaxes made and watched, the core's language set built */
    yc_tasks_load();
    yc_leads_load(0);   /* plan 30: the lists of work, as they were left (before the next: it says which worktrees were being made) */
    yc_wt_startup();   /* worktrees the last run left half made: rolled back */
    /* B9. The next one is read after the pruning: it deletes t's children (never t), and one of them may be next */
    for (yc_thread *t = CORE.threads; t; t = t->next) if (!t->parent) yc_prune_children(t->id);
    yc_attach_sweep();
    yc_provider_sweep();
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .key = "fs-temps" }, temps_work, temps_done, yb_strdup(CORE.data_dir));
    yc_update_start();   /* the in-app update: its first check a minute from now */
    yc_meta_start();   /* models.dev's table from the cache (and a fetch when there is none or it is a week old) */
    yc_usage_start();  /* batch 13: the usage statistics' index, a first look a little later */
    yc_quota_start();  /* batch 13: the quotas' last answers, a timer for the ones shown */
    yc_settings_load();
    fts_backfill_start();   /* F3: the conversations of before the search, indexed a few at a time */
    yc_purge_kick();        /* C7: what the last run left deleted */
    if (SERVE.serving) yc_remote_host_init();   /* batch 9: remote on, a core of its own process runs its helper */
#ifdef YC_HAVE_DESK
    if (SERVE.serving) yc_desk_init();          /* plan 19: the remote desktop allowed, its agent started */
#endif
    if (!ENV.apart || ENV.cached) env_arrived();   /* a client's first view is sent when it says hello (yc_greet) */
#ifndef NDEBUG
    yb_fs_write_watch = loop_write;
#endif
    uv_run(&CORE.loop, UV_RUN_DEFAULT);   /* commands that need the environment wait for it there (on_env_ready) */
    uv_run(&CORE.loop, UV_RUN_DEFAULT);   /* agents and shells finish exiting */
    free(ENV.cache);   /* (its thread joined: at quitting, or when it answered) */
    ENV.cache = NULL;
    yc_update_at_exit();   /* a downloaded update put in place (by a process of its own) now that the core is done */
    yc_leads_free();   /* (what is not written yet is) */
    yc_store_close();
    yc_settings_free();
    yc_srv_free();
    yc_autos_free();
    yc_asks_free();
    yc_chans_shutdown();
    yc_bots_free();
    yc_groups_free();
    yc_turns_free();
    if (SERVE.successor) {   /* (it waits for the lock this process has till its end) */
        char *dir = yb_data_dir(), *err = NULL;
        if (!yc_core_launch(dir, SUCCESSOR_WAIT, &err)) fprintf(stderr, "ycode core: the next core could not be started: %s\n", err ? err : "?");
        free(dir); free(err);
    }
}

/* a thread as a client first sees it (its first view, or its project taken back) */
static void emit_thread_all(yc_thread *t) {
    yc_emit_thread(t);
    yc_emit_summary(t);   /* its items wait until the client looks at it (RK_ITEMS) */
    yc_emit_usage(t);
    if (t->nqueue) queue_emit(t);
    if (t->pinned || t->archived || t->snooze_until) marks_emit(t);
    if (t->wt_state != YC_WT_NONE) yc_emit_worktree(t);
    if (t->agent_next) agent_next_emit(t);
    if (yc_trees_any(t)) yc_trees_emit(t);
    yc_emit_checkpoints(t);
}

/* A client's first view (research/ycode-core拆分设计.html 5.3), to it alone: settings (its language and theme from its
 * first frame), the projects, each thread with its summary, usage, queue, marks and turns, its window's state (by
 * its name: "local", or none, is the window's of before), then EV_HELLO with the epoch and its id. All in memory. */
void yc_greet(uint32_t client, const char *name) {
    yc_route_only(yc_client_bit(client));
    int caps = yc_client_remote(client) ? (int)(yc_client_caps(client) & YC_CAPS) : 0;   /* (a local one keeps the plain frames) */
#ifndef YC_HAVE_TOOLS
    caps &= ~YC_CAP_TOOLS;
#endif
    if (getenv("YCODE_REMOTE_CAPS")) caps &= atoi(getenv("YCODE_REMOTE_CAPS"));   /* (the comparisons' "off": docs/testing.md) */
    if ((caps & YC_CAP_EARLY) && (caps & (YC_CAP_COMPACT | YC_CAP_ZSTD))) {   /* the choice first: the greeting compact and compressed */
        yc_msg *e = yc_msg_new(EV_CAPS);
        e->seq = caps;
        yc_emit(e);
    }
    yc_settings_emit();
    yc_spaces_emit();
    for (yc_project *p = CORE.projects; p; p = p->next) yc_emit_project(p);
    yc_projsum_all();   /* their summaries, to it */
    yc_bots_emit();
    yc_groups_emit();
    yc_leads_emit();
    yc_sshask_greet(client);   /* plan 22: a server's question still open */
    if (!yc_client_remote(client)) yc_envs_emit();   /* batch 9: this computer's environments, to its own windows */
    for (yc_thread *t = CORE.threads; t; t = t->next)
        if (!t->parent) emit_thread_all(t);   /* B9: a sub-agent's conversation goes when its parent's items are looked at (yc_items_sub) */
    (void)name;
    char *key = yc_window_key(client);
    char *ui_state = yc_store_get_ui(key);
    free(key);
    if (ui_state) {
        yc_msg *u = yc_msg_new(EV_UI_STATE);
        u->s1 = ui_state;
        yc_emit(u);
    }
    yc_msg *h = yc_msg_new(EV_HELLO);
    h->i1 = YC_PROTO_VERSION;
    h->ver = yc_res_epoch();
    h->i2 = (int)client;
    h->i3 = (int)(yc_clients_alone_for() + 0.999);   /* it ran with no window before this one (EV_HELLO's i3) */
    h->base = (uint64_t)(yb_now() * 1000.0);   /* R7: the core's clock */
    h->seq = caps;
    h->s1 = yc_hello_about(client);
    yc_emit(h);
    yc_route_only(0);
}

/* the loop and what runs on it, before its thread (in process) or this one (a core process) runs it */
static void core_setup(void) {
    L.in = yc_queue_new();
    uv_mutex_init(&L.lock);
    yc_core_out = yc_queue_new();
    uv_loop_init(&CORE.loop);
    yc_core_sched_init(&CORE.loop);
    yb_net_setup(&CORE.loop, YC_LANE_IO);   /* docs/design/os/network.md: every outgoing request */
    ya_rpc_backlog = yc_clients_backlog;    /* B7: an agent's output not read while the clients have 32 MB waiting (YAgent's rpc/acp.h) */
    yc_yahost_install();                    /* YAgent's drivers: what the core gives them (agent/yahost.c) */
    yb_ws_setup(&CORE.loop);    /* (N9: WebSocket connections) */
    yc_res_init();
    yc_wire_on();   /* read YCODE_WIRE once, before the threads that ask */   /* before anything reaches the pool: it sets the pool's size */
    uv_async_init(&CORE.loop, &L.async, on_async);
    yc_queues_init(&CORE.loop);
    uv_timer_init(&CORE.loop, &L.flush);
    uv_timer_start(&L.flush, on_flush, 1000, 1000);
    yc_leads_init(&CORE.loop);
    yc_projsum_init(&CORE.loop);   /* batch 14 D1: the projects' summaries, counted again at a turn's end */
    yc_appends_init(&CORE.loop);   /* K1: streamed text as one EV_APPEND a thread a loop turn */
    yc_mcp_start();   /* the agents' tools (core/mcp/mcp.c): a port of this computer only */
}

static bool inproc_start(yc_wake_fn wake) {
    yc_core_wake = wake;
    core_setup();
    uv_thread_create(&L.thread, core_main, NULL);
    return true;
}

static void inproc_send(yc_msg *cmd) {
    if (!cmd->from) cmd->from = 1;   /* in process: the one client (in the resident process: the tray, also 1) */
    if (yc_wire_on()) cmd = yc_wire_roundtrip(cmd);   /* YCODE_WIRE: every message as bytes and back */
    uv_mutex_lock(&L.lock);
    if (L.closed) yc_msg_free(cmd);   /* the core has quit: nobody takes it */
    else { yc_queue_push(L.in, cmd); uv_async_send(&L.async); }
    uv_mutex_unlock(&L.lock);
}

static yc_msg *inproc_take(void) { return yc_queue_take_all(yc_core_out); }

static void inproc_stats(yc_queue_stats *events, yc_queue_stats *commands) {
    if (events) yc_queue_get_stats(yc_core_out, events);
    if (commands) yc_queue_get_stats(L.in, commands);
}

static void inproc_stop(void) {
    inproc_send(yc_msg_new(CMD_QUIT));
    uv_thread_join(&L.thread);
}

static int inproc_state(void) { return YC_LINK_LOCAL; }

const yc_link_impl YC_LINK_INPROC = { inproc_start, NULL, inproc_stop, inproc_send, inproc_take, inproc_stats, inproc_state, NULL };

/* `ycode --core`: the core as a process of its own (research/ycode-core拆分设计.html 9). The data folder's lock first
 * (another core has it: exit 3, the window connects to that one); then the token and pid files, the endpoint, and the
 * core as in process. 0 ready; else the exit status. with_inproc: the tray is a client in process too (batch 11). */
#ifndef _WIN32
static void on_term(uv_signal_t *s, int sig) { (void)s; (void)sig; fprintf(stderr, "ycode core: told to end\n"); cmd_quit(); }
#endif

static int serve_prepare(bool with_inproc) {
    char *dir = yb_data_dir(), *run = yb_printf("%s/run", dir);
    yb_fs_mkdirs(run, YB_FS_SHARED, NULL);
    char *lock = yb_printf("%s/core.lock", run);
    /* a service waits as long as another core has the folder; one started by a core that was ending, some seconds */
    const char *sv = getenv("YCODE_SERVICE"), *af = getenv("YCODE_CORE_AFTER");
    SERVE.service = sv && !strcmp(sv, "1");
    double until = yb_now() + (af ? atof(af) : 0);
    uv_os_unsetenv("YCODE_SERVICE");   /* (not its agents', nor a core one of them starts) */
    uv_os_unsetenv("YCODE_CORE_AFTER");
    for (bool said = false; !yb_lock_take(lock); said = true) {
        if (!SERVE.service && yb_now() >= until) { fprintf(stderr, "ycode core: another core has %s\n", dir); return 3; }
        if (!said) fprintf(stderr, "ycode core: another core has %s: waiting for it to end\n", dir);
        uv_sleep(SERVE.service ? 500 : 100);
    }
    const char *slow = getenv("YCODE_TEST_CORE_SLOW_MS");   /* a test: it has the folder and does not listen for so long (tests/run.sh) */
    if (slow) uv_sleep((unsigned)atoi(slow));
    unsigned char r[32];
    char tok[65];
    if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) { fprintf(stderr, "ycode core: no randomness for its token\n"); return 1; }
    for (int i = 0; i < 32; i++) yb_snprintf(tok + i * 2, 3, "%02x", r[i]);
    char *tpath = yb_printf("%s/core.token", run), *ppath = yb_printf("%s/core.pid", run);
    char pid[32];
    yb_snprintf(pid, sizeof pid, "%lld\n", (long long)yb_self_pid());
    if (!write_private(tpath, tok) || !write_private(ppath, pid)) { fprintf(stderr, "ycode core: %s not writable\n", run); return 1; }
    yc_bin_self(SERVE.build, sizeof SERVE.build);
    const char *lg = getenv("YCODE_CORE_LINGER");
    SERVE.linger = lg && *lg ? atof(lg) : YC_CORE_LINGER;
    SERVE.serving = true;
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);   /* a client gone mid-write: an error from the write, not the end of the core */
    signal(SIGHUP, SIG_IGN);
#endif
    core_setup();   /* (yc_core_out: the tray's events in the resident process; else unused, kept for the code that counts it) */
#ifndef _WIN32
    if (SERVE.service) {   /* the machine goes down, or the service is stopped: as a complete quit */
        uv_signal_init(&CORE.loop, &SERVE.term);
        uv_signal_start(&SERVE.term, on_term, SIGTERM);
        uv_unref((uv_handle_t *)&SERVE.term);
    }
#endif
    char *endpoint = yb_core_endpoint(dir);
    if (!yc_clients_listen(&CORE.loop, endpoint, tok, client_gone, with_inproc)) { fprintf(stderr, "ycode core: cannot listen on %s\n", endpoint); return 1; }
    fprintf(stderr, "ycode core: pid %s on %s%s\n", pid, endpoint, with_inproc ? " (with the tray)" : "");
    free(endpoint); free(tpath); free(ppath); free(lock); free(run); free(dir);
    return 0;
}

/* returns when it ends (complete quit, or lingering out) */
int yc_core_serve(void) {
    int rc = serve_prepare(false);
    if (rc) return rc;
    core_main(NULL);
    return 0;
}

/* ---- the resident process (batch 11, docs/design/product/tray-resident.md): the core serving on a thread of its own
 * (its loop as in process), the tray on the main thread a client in process (YC_LINK_RESIDENT). The core ending, for
 * whatever reason (a complete quit, an update retiring it), is told to the tray as EV_LINK down: it ends too. ---- */
static int resident_rc;

static void resident_main(void *arg) {
    core_main(arg);
    yc_msg *m = yc_msg_new(EV_LINK);
    m->i1 = YC_LINK_DOWN;
    if (yc_queue_push(yc_core_out, m) && yc_core_wake) yc_core_wake();
}

static bool resident_start(yc_wake_fn wake) {
    yc_core_wake = wake;
    resident_rc = serve_prepare(true);
    if (resident_rc) return false;
    uv_thread_create(&L.thread, resident_main, NULL);
    return true;
}

int yc_core_resident_status(void) { return resident_rc; }

const yc_link_impl YC_LINK_RESIDENT = { resident_start, NULL, inproc_stop, inproc_send, inproc_take, inproc_stats, inproc_state, NULL };

/* J11: in a turn where the person named roles, the agent's start_thread for one of them is answered here (allowed),
 * once per role named; the setting agents.namedNoAsk (on). ycode answering by the person's setting, not a mode of
 * the agent's (shown as answered). Seen by the request's input: a JSON object with "task" and a "role" named (Claude
 * gives the tool's input; Codex's MCP elicitation does not: asked as before) */
bool yc_permission_named(yc_thread *t, yc_item *it) {
    if (!t->nnamed || !yc_setting_bool("agents.namedNoAsk", true) || !it->text.p) return false;
    const char *json = strchr(it->text.p, '{');
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *role = yyjson_get_str(yyjson_obj_get(o, "role"));
    bool task = yyjson_is_str(yyjson_obj_get(o, "task"));
    int k = -1;
    for (int i = 0; role && task && i < t->nnamed; i++) if (!strcmp(t->named[i], role) && !(t->named_used & (1u << i))) k = i;
    yyjson_doc_free(d);
    if (k < 0) return false;
    yyjson_doc *od = it->input ? yyjson_read(it->input, strlen(it->input), 0) : NULL;   /* its "allow once" */
    const char *allow = NULL;
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_doc_get_root(od), i, n, x) if (!allow && ya_jstr(x, "kind") && !strcmp(ya_jstr(x, "kind"), "allow_once")) allow = ya_jstr(x, "optionId");
    char *opt = allow ? yb_strdup(allow) : NULL;
    yyjson_doc_free(od);
    if (!opt) return false;
    t->named_used |= 1u << k;
    cmd_permission(t, it->seq, opt);
    free(opt);
    return true;
}
