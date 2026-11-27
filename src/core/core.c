/* The core thread: a libuv loop that takes CMD_* messages from the UI, owns
 * every project, thread and agent, and answers with EV_* messages.
 * See core_internal.h for how the core's files divide the work. */
#include "proto/link.h"
#include "core/core_internal.h"
#include "os/env.h"
#include "core/git/gitops.h"
#include "core/res.h"
#include "core/sched.h"
#include "core/store.h"
#include "proto/wire.h"
#include "os/proc.h"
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
} L;

/* ---- projects and threads ---- */

/* a folder's path without trailing slashes ("/a/b/" is "/a/b"; "/" stays), malloc'd: a project's
 * name is its last part, and a slash after it made the name "b/" */
static char *folder_path(const char *path) {
    char *p = yc_strdup(path);
    size_t n = strlen(p);
    while (n > 1 && (p[n - 1] == '/' || p[n - 1] == '\\')) p[--n] = 0;
    return p;
}

static void cmd_add_project(const char *raw) {
    if (!raw || !*raw) return;
    char *path = folder_path(raw);
    for (yc_project *p = CORE.projects; p; p = p->next)
        if (!strcmp(p->path, path)) { yc_toast(YC_T("core-already-project"), 0); free(path); return; }
    yc_project *p = calloc(1, sizeof *p);
    p->name = yc_strdup(yc_basename(path));
    p->path = path;
    p->id = yc_store_add_project(p->name, p->path);
    p->next = CORE.projects;
    CORE.projects = p;
    yc_emit_project(p);
}

static void unlink_thread(yc_thread *t) {
    for (yc_thread **pp = &CORE.threads; *pp; pp = &(*pp)->next)
        if (*pp == t) { *pp = t->next; return; }
}

static void delete_thread(yc_thread *t) {
    for (yc_thread *x = CORE.threads, *nx; x; x = nx) {   /* its sub-agents' conversations go with it */
        nx = x->next;
        if (x->parent == t->id) { delete_thread(x); nx = CORE.threads; }
    }
    unlink_thread(t);
    yc_msg *g = yc_msg_new(EV_THREAD_GONE);
    g->thread = t->id;
    yc_emit(g);
    yc_thread_free(t);
}

static void cmd_remove_project(int64_t id) {
    for (yc_thread *x = CORE.threads, *nx; x; x = nx) {
        nx = x->next;
        if (x->project == id) delete_thread(x);
    }
    for (yc_project **pp = &CORE.projects; *pp; pp = &(*pp)->next)
        if ((*pp)->id == id) {
            yc_project *p = *pp;
            *pp = p->next;
            free(p->name); free(p->path); free(p);
            break;
        }
    yc_store_delete_project(id);
    yc_msg *g = yc_msg_new(EV_PROJECT_GONE);
    g->project = id;
    yc_emit(g);
    yc_term_reclaim();   /* its folder's shells, its worktrees' */
}

static const char *default_agent(void) {
    static const char *prefer[] = { "claude-code", "codex-cli", "omp", NULL };
    for (int i = 0; prefer[i]; i++) {
        const yc_agent *a = yc_agent_find(prefer[i]);
        char **argv = a ? yc_agent_argv(a, NULL) : NULL;
        if (argv) { yc_argv_free(argv); return prefer[i]; }
    }
    return "omp";
}

static void cmd_prompt(yc_thread *t, const char *text, const char *files_json);

/* A thread, made when its first message is sent (a draft until then is the UI's): it is made, then the
 * message goes as a prompt would. With no message (the self tests), only made. */
static void cmd_new_thread(int64_t project_id, const char *agent, bool worktree, const char *prompt, const char *files_json, const char *choices) {
    yc_project *p = yc_project_get(project_id);
    if (!p) return;
    const char *aid = agent && yc_agent_find(agent) ? agent : default_agent();
    int64_t id = yc_store_add_thread(p->id, YC_T("core-new-thread"), aid);
    yc_thread *t = yc_thread_alloc(id, p->id);
    t->updated = (int64_t)time(NULL);
    t->title = yc_strdup(YC_T("core-new-thread"));
    t->agent = yc_strdup(aid);
    t->driver = yc_agent_find(aid)->driver;
    if (choices && *choices == '{' && strlen(choices) < 4096) t->want_config = yc_strdup(choices);   /* the draft's choices */
    if (worktree) {
        char *repo = yc_strdup(yc_basename(p->path));
        char *parent = yc_printf("%s/worktrees/%s", CORE.data_dir, repo);
        char *dir = yc_printf("%s/thread-%lld", parent, (long long)id);
        char *branch = yc_printf("ycode/thread-%lld", (long long)id);
        yc_mkdirs(parent);
        char *err = yc_git_worktree_add(p->path, branch, dir);
        if (err) { yc_toast(err, 2); free(err); free(branch); free(dir); }
        else { t->branch = branch; t->worktree = dir; }
        free(parent);
        free(repo);
    } else {
        t->branch = yc_git_branch(p->path);
    }
    yc_save_thread(t);
    t->next = CORE.threads;
    CORE.threads = t;
    yc_emit_thread(t);
    yc_msg *c = yc_msg_new(EV_CHECKPOINTS);
    c->thread = t->id;
    c->i2 = t->driver->can_rollback(t);
    yc_emit(c);
    if (prompt && *prompt) cmd_prompt(t, prompt, files_json);
}

static void cmd_set_agent(yc_thread *t, const char *agent) {
    /* the agent stays fixed once its session started */
    const yc_agent *a = yc_agent_find(agent);
    if (t->session || t->drv || !a) return;
    yc_replace(&t->agent, agent);
    t->driver = a->driver;
    yc_save_thread(t);
    yc_emit_thread(t);
}

/* ---- prompts ---- */

typedef struct { char *text; yc_files files; } pending_prompt;

static void pending_free(pending_prompt *p) {
    for (int i = 0; i < p->files.n; i++) free(p->files.paths[i]);
    free(p->files.paths);
    free(p->text);
    free(p);
}

/* the "before" checkpoint is in place: now the agent may start editing */
static void prompt_after_checkpoint(int64_t thread, void *u) {
    pending_prompt *p = u;
    yc_thread *t = yc_thread_get(thread);
    if (t && !CORE.quitting) t->driver->prompt(t, p->text, p->files.n ? &p->files : NULL);
    pending_free(p);
}

static void cmd_prompt(yc_thread *t, const char *text, const char *files_json) {
    if (!text || !*text) return;
    if (t->status == TH_RUNNING || t->status == TH_STARTING) { yc_toast(YC_T("core-agent-busy"), 0); return; }
    pending_prompt *p = calloc(1, sizeof *p);
    p->text = yc_strdup(text);
    yyjson_doc *fd = files_json ? yyjson_read(files_json, strlen(files_json), 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(fd);
    size_t i, n;
    yyjson_val *x;
    p->files.paths = calloc(yyjson_arr_size(arr) + 1, sizeof(char *));
    yyjson_arr_foreach(arr, i, n, x) if (yyjson_is_str(x)) p->files.paths[p->files.n++] = yc_strdup(yyjson_get_str(x));
    yyjson_doc_free(fd);
    yc_item *u = yc_item_new(t, IT_USER);
    yc_buf_puts(&u->text, text);
    if (p->files.n) u->input = yc_strdup(files_json);   /* shown as chips under the message */
    yc_item_emit(t, u);
    yc_item_save(t, u);
    if (!strcmp(t->title, YC_T("core-new-thread")) || !strcmp(t->title, "New thread")) {   /* (the English one: threads made before the ids) */
        size_t n = strcspn(text, "\n");
        char *title = yc_strndup(text, n > 60 ? 60 : n);
        yc_ev_title(t, title);
        free(title);
    }
    t->text_seq = t->thought_seq = t->plan_seq = -1;
    t->turn++;
    t->counts_dirty = true;
    yc_set_status(t, TH_STARTING);
    yc_job_checkpoint(t, t->turn - 1, prompt_after_checkpoint, p);
}

static void cmd_permission(yc_thread *t, int seq, const char *option) {
    yc_item *it = yc_item_get(t, seq);
    if (!it || it->kind != IT_PERMISSION || it->resolved || !it->token) return;
    if (t->drv) t->driver->answer(t, it, option);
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
        const char *oid = yc_jstr(o, "optionId");
        if (option && oid && !strcmp(oid, option) && yc_jstr(o, "name")) name = yc_jstr(o, "name");
    }
    yc_replace(&it->output, name);
    yyjson_doc_free(d);
    yc_item_emit(t, it);
    yc_item_save(t, it);
}

static void cmd_cancel(yc_thread *t) {
    for (int i = 0; i < t->nitems; i++)
        if (t->items[i].kind == IT_PERMISSION && !t->items[i].resolved) cmd_permission(t, t->items[i].seq, NULL);
    if (t->drv) t->driver->cancel(t);
    else if (t->status != TH_IDLE) yc_ev_turn_ended(t, "cancelled", NULL);
}

/* Back to the files and the conversation as they were after `turn`. Only
 * when the agent can rewind its conversation as well; otherwise the history
 * and the files would disagree, so nothing is touched. */
static void cmd_revert(yc_thread *t, int turn) {
    if (t->status == TH_RUNNING || t->status == TH_STARTING) { yc_toast(YC_T("core-stop-first"), 0); return; }
    if (turn < 0 || turn >= t->turn) return;
    if (!t->driver->can_rollback(t)) { yc_toast(YC_T("core-no-rewind"), 0); return; }
    if (!t->driver->rollback(t, turn)) { yc_toast(YC_T("core-rewind-failed"), 2); return; }
    /* the items of later turns go: they start at the (turn + 1)th user message */
    int users = 0, cut = -1;
    for (int i = 0; i < t->nitems; i++)
        if (t->items[i].kind == IT_USER && ++users == turn + 1) { cut = i; break; }
    if (cut >= 0) {
        int seq = t->items[cut].seq;
        yc_store_delete_items_from(t->id, seq);
        yc_store_delete_checkpoints_after(t->id, turn);
        if (t->review.turn > turn) yc_set_review(t, NULL);   /* that turn is gone */
        yc_thread_truncate(t, cut);
        yc_emit_truncate(t, seq);
    }
    t->turn = turn;
    t->counts_dirty = true;
    yc_emit_summary(t);
    yc_job_restore(t, turn);
    yc_msg *c = yc_msg_new(EV_CHECKPOINTS);
    c->thread = t->id;
    c->i1 = t->turn;
    c->i2 = 1;
    yc_emit(c);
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
    yc_msg *held, *held_tail;
} ENV;

static void cmd_quit(void) {
    CORE.quitting = true;
    uv_timer_stop(&L.flush);
    yc_flush_all();
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (t->drv) t->driver->shutdown(t);
    }
    yc_term_close_all();
    yc_files_shutdown();
    yc_sched_shutdown();   /* what waits goes (but saves, commits, checkpoints); running commands stop */
    if (ENV.apart && !ENV.up) {   /* quitting before the shell answered: wait for it, then let its handle go */
        uv_thread_join(&ENV.thread);
        ENV.up = true;
        uv_close((uv_handle_t *)&ENV.ready, NULL);
        for (yc_msg *m = ENV.held, *n; m; m = n) { n = m->next; yc_msg_free(m); }
        ENV.held = ENV.held_tail = NULL;
    }
    uv_close((uv_handle_t *)&L.async, NULL);
    uv_close((uv_handle_t *)&L.flush, NULL);
}

void yc_core_handle(yc_msg *m) {
    /* a thread's commands name the thread; a folder's (files, search, git, backups, run configurations,
     * terminals) name its root (msg.h), whose folder is yc_root_path's */
    yc_thread *t = m->thread > 0 ? yc_thread_get(m->thread) : NULL;
    const char *folder = m->thread > 0 ? yc_root_path(m->thread) : NULL;
    if (t && !t->loaded && (m->kind == CMD_PROMPT || m->kind == CMD_REVERT)) { yc_thread_defer(t, m); return; }   /* they need its items */
    switch (m->kind) {
    case CMD_ADD_PROJECT: cmd_add_project(m->s1); break;
    case CMD_REMOVE_PROJECT: cmd_remove_project(m->project); break;
    case CMD_NEW_THREAD: cmd_new_thread(m->project, m->s1, m->i1 != 0, m->s2, m->s3, m->s4); break;
    case CMD_DELETE_THREAD: if (t) { yc_store_delete_thread(t->id); delete_thread(t); yc_term_reclaim(); } break;
    case CMD_SET_AGENT: if (t) cmd_set_agent(t, m->s1); break;
    case CMD_PROMPT: if (t && !t->parent) cmd_prompt(t, m->s1, m->s2); break;   /* a sub-agent's is the agent's to write */
    case CMD_CANCEL: if (t) cmd_cancel(t); break;
    case CMD_PERMISSION: if (t) cmd_permission(t, m->seq, m->s1); break;
    case CMD_SET_CONFIG:
        if (t && t->drv) t->driver->set_config(t, m->s1, m->s2);
        else if (t) yc_want_put(t, m->s1, m->s2);   /* no session yet: its start takes it (an old thread shows its agent's last options) */
        break;
    case CMD_RENAME_THREAD: if (t) yc_ev_title(t, m->s1); break;
    case CMD_REVERT: if (t) cmd_revert(t, m->i1); break;
    case CMD_REVIEWED: if (t && t->review.turn && (m->i1 == 0 || m->i1 == t->review.turn)) yc_set_review(t, NULL); break;
    case CMD_ATTACH_IMAGE: yc_attach_image(m->thread, m->project, m->seq, m->blob, m->nblob); m->blob = NULL; m->nblob = 0; break;   /* the bytes are its */
    case CMD_REFRESH_AGENTS: yc_agents_load(); yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL }); break;
    case CMD_SUB: yc_res_sub(1, yc_msg_key(m), m->i3 & RES_PRIO_MASK, m->ver, (m->i3 & RES_FRESH) != 0); break;
    case CMD_UNSUB: yc_res_unsub(1, yc_msg_key(m)); break;
    case CMD_HELLO: {   /* one client in process: id 1 */
        if (m->i1 != YC_PROTO_VERSION) yc_toast(YC_T("core-protocol"), 2);
        yc_msg *h = yc_msg_new(EV_HELLO);
        h->i1 = YC_PROTO_VERSION;
        h->ver = yc_res_epoch();
        h->i2 = 1;
        yc_emit(h);
        break;
    }
    case CMD_GIT_COMMIT: case CMD_GIT_PUSH: if (folder) yc_job_git(m->kind, yc_root_project(m->thread), m->thread, folder, m->s1, m->s2, m->i1); break;
    case CMD_GIT_DISCARD: if (folder && m->s1) yc_job_git(m->kind, yc_root_project(m->thread), m->thread, folder, NULL, m->s1, 0); break;
    case CMD_GIT_SWITCH: if (folder && m->s1) yc_job_git(m->kind, yc_root_project(m->thread), m->thread, folder, NULL, m->s1, m->i1); break;
    case CMD_GIT_PULL: case CMD_GIT_FETCH: if (folder) yc_job_git(m->kind, yc_root_project(m->thread), m->thread, folder, NULL, NULL, 0); break;
    case CMD_GIT_STAGE: if (folder && m->s1) yc_job_stage(yc_root_project(m->thread), folder, m->s1, m->s2); break;
    /* the terminals' commands carry a root in `thread` (termhost.c), not a thread */
    case CMD_TERM_OPEN: yc_term_open(m->thread, m->i3, m->i1, m->i2, m->seq, m->s1, m->s2, m->s3); break;
    case CMD_RUN_CONFIGS: if (folder) yc_term_run_configs(m->thread); break;
    case CMD_TERM_INPUT: yc_term_input(m->thread, m->i3, m->s1, (size_t)m->i1); break;
    case CMD_TERM_ACK: yc_term_ack(m->thread, m->i3, m->seq, m->ver); break;
    case CMD_TERM_RESIZE: yc_term_resize(m->thread, m->i3, m->i1, m->i2); break;
    case CMD_TERM_CLOSE: yc_term_close(m->thread, m->i3); break;
    case CMD_FILE_OP: if (folder) yc_files_op(m->thread, m->i1, m->s1, m->s2); break;
    case CMD_SEARCH_REPLACE: if (folder) yc_search_replace(m->thread, m->s1, m->s2, m->s3, m->i1); break;
    case CMD_BACKUP_SAVE: if (folder) yc_backup_save(m->thread, m->s1, m->s2); break;
    case CMD_FORMAT: if (folder && m->s1 && m->s2) yc_format(m->thread, m->seq, m->s1, m->s2); break;
    case CMD_SAVE_FILE: if (folder && m->s2) yc_files_save(m->thread, m->s1, m->s2, (size_t)m->i1); break;
    case CMD_UI_STATE_SAVE: if (m->s1) yc_store_put_ui("window", m->s1); break;
    case CMD_QUIT: cmd_quit(); break;
    case CMD_SETTINGS_SET: yc_settings_set(m->s1, m->s2, m->seq); break;
    }
}


static bool needs_env(int kind) {
    switch (kind) {
    case CMD_SAVE_FILE: case CMD_BACKUP_SAVE: case CMD_UI_STATE_SAVE:
    case CMD_RENAME_THREAD: case CMD_RUN_CONFIGS: case CMD_TERM_ACK: case CMD_QUIT: case CMD_SETTINGS_SET:
    case CMD_REVIEWED: case CMD_SUB: case CMD_UNSUB: case CMD_HELLO: case CMD_ATTACH_IMAGE:   /* recorded at once; kinds that need it wait inside res.c */
        return false;
    default:
        return true;
    }
}

static void on_async(uv_async_t *a) {
    for (yc_msg *m = yc_queue_take_all(L.in), *n; m; m = n) {
        n = m->next;
        if (!ENV.up && !CORE.quitting && needs_env(m->kind)) {   /* kept for when the environment is there */
            m->next = NULL;
            if (ENV.held_tail) ENV.held_tail->next = m;
            else ENV.held = m;
            ENV.held_tail = m;
            continue;
        }
        if (!CORE.quitting || m->kind == CMD_QUIT) yc_core_handle(m);
        yc_msg_free(m);
    }
}

static void env_thread(void *arg) {
    (void)arg;
    yc_env_init();
    uv_async_send(&ENV.ready);
}

static void env_arrived(void) {
    ENV.up = true;
    yc_res_invalidate((yc_rkey){ RK_AGENTS, 0, 0, NULL });   /* which agents are installed: PATH */
    yc_res_env_ready();
    for (yc_msg *m = ENV.held, *n; m; m = n) {   /* what waited, in order */
        n = m->next;
        if (!CORE.quitting) yc_core_handle(m);
        yc_msg_free(m);
    }
    ENV.held = ENV.held_tail = NULL;
}

static void on_env_ready(uv_async_t *a) {
    (void)a;
    if (ENV.up) return;
    uv_thread_join(&ENV.thread);
    uv_close((uv_handle_t *)&ENV.ready, NULL);
    env_arrived();
}

static void on_flush(uv_timer_t *h) { yc_flush_all(); }

/* ---- startup: load the database and show it ---- */

static void load_project(void *u, int64_t id, const char *name, const char *path) {
    yc_project *p = calloc(1, sizeof *p);
    p->id = id;
    p->path = folder_path(path);   /* added before paths were trimmed: "b/" shows as "b" */
    p->name = name && *name && name[strlen(name) - 1] != '/' ? yc_strdup(name) : yc_strdup(yc_basename(p->path));
    yc_project **pp = &CORE.projects;
    while (*pp) pp = &(*pp)->next;
    *pp = p;
}

/* a thread's row: its counts, not its items (read when needed, state.c) */
static void load_thread(void *u, const yc_thread_row *r) {
    (void)u;
    yc_thread *t = yc_thread_alloc(r->id, r->project);
    t->updated = r->updated;
    t->title = yc_strdup(r->title ? r->title : "Thread");
    t->agent = yc_strdup(r->agent ? r->agent : "omp");
    t->session = yc_strdup(r->session);
    t->branch = yc_strdup(r->branch);
    t->worktree = yc_strdup(r->worktree);
    t->turn = r->turns;
    t->total_items = r->items;
    t->last_seq = r->last_seq;
    t->next_seq = r->last_seq + 1;
    yc_review_get(r->review, &t->review);
    t->usage = yc_strdup(r->usage);
    t->parent = r->parent;
    t->parent_seq = r->parent_seq;
    t->loaded = false;
    const yc_agent *a = yc_agent_find(t->agent);
    t->driver = a ? a->driver : &YC_DRIVER_ACP;
    yc_thread **pp = &CORE.threads;
    while (*pp) pp = &(*pp)->next;
    *pp = t;
}

/* The loop runs a few short git commands itself (a new worktree, the branch of a new thread): it may
 * not wait on them long. They belong on the pool (CLAUDE.md: the loop never waits on a child). */
#define LOOP_RUN_SECONDS 10.0

static void core_main(void *arg) {
    yc_run_limit(LOOP_RUN_SECONDS, NULL);
    yc_env_prepare();
    uv_async_init(&CORE.loop, &ENV.ready, on_env_ready);
    ENV.apart = uv_thread_create(&ENV.thread, env_thread, NULL) == 0;
    if (!ENV.apart) { yc_env_init(); uv_close((uv_handle_t *)&ENV.ready, NULL); }
    CORE.data_dir = yc_data_dir();
    yc_mkdirs(CORE.data_dir);
    yc_agents_load();
    char *db = yc_printf("%s/state.sqlite", CORE.data_dir);
    if (!yc_store_open(db)) yc_toast(YC_T("core-db-failed"), 2);
    yc_agent_opts_load();

    free(db);
    yc_store_load(&(yc_store_load_cb){ load_project, load_thread }, NULL);
    for (yc_project *p = CORE.projects; p; p = p->next) yc_emit_project(p);
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        yc_emit_thread(t);
        yc_emit_summary(t);   /* its items wait until the UI looks at it (RK_ITEMS) */
        yc_emit_usage(t);
        yc_msg *c = yc_msg_new(EV_CHECKPOINTS);
        c->thread = t->id;
        c->i1 = t->turn;
        c->i2 = !t->parent && t->driver->can_rollback(t);   /* a sub-agent's conversation is not rewound */
        yc_emit(c);
    }
    yc_attach_sweep();
    yc_settings_load();
    yc_settings_emit();   /* before EV_HELLO: the window's language and theme from its first frame */
    char *ui_state = yc_store_get_ui("window");
    if (ui_state) {
        yc_msg *u = yc_msg_new(EV_UI_STATE);
        u->s1 = ui_state;
        yc_emit(u);
    }
    if (!ENV.apart) env_arrived();
    uv_run(&CORE.loop, UV_RUN_DEFAULT);   /* commands that need the environment wait for it there (on_env_ready) */
    uv_run(&CORE.loop, UV_RUN_DEFAULT);   /* agents and shells finish exiting */
    yc_store_close();
    yc_settings_free();
}

void yc_core_start(yc_wake_fn wake) {
    yc_core_wake = wake;
    L.in = yc_queue_new();
    yc_core_out = yc_queue_new();
    uv_loop_init(&CORE.loop);
    yc_sched_init(&CORE.loop);
    yc_res_init();
    yc_wire_on();   /* read YCODE_WIRE once, before the threads that ask */   /* before anything reaches the pool: it sets the pool's size */
    uv_async_init(&CORE.loop, &L.async, on_async);
    uv_timer_init(&CORE.loop, &L.flush);
    uv_timer_start(&L.flush, on_flush, 1000, 1000);
    uv_thread_create(&L.thread, core_main, NULL);
}

void yc_core_send(yc_msg *cmd) {
    if (yc_wire_on()) cmd = yc_wire_roundtrip(cmd);   /* YCODE_WIRE: every message as bytes and back */
    yc_queue_push(L.in, cmd);
    uv_async_send(&L.async);
}

yc_msg *yc_core_take_events(void) { return yc_queue_take_all(yc_core_out); }

void yc_core_queue_stats(yc_queue_stats *events, yc_queue_stats *commands) {
    if (events) yc_queue_get_stats(yc_core_out, events);
    if (commands) yc_queue_get_stats(L.in, commands);
}

void yc_core_stop(void) {
    yc_core_send(yc_msg_new(CMD_QUIT));
    uv_thread_join(&L.thread);
}
