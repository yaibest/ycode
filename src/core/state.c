/* Projects, threads and their items, kept on the core thread, persisted to
 * SQLite and mirrored to the UI as EV_* messages. Drivers report what the
 * agent does through the yc_ev_* functions; they never touch items directly. */
#include "core/core_internal.h"
#include "core/res.h"
#include "proto/items.h"
#include "core/sched.h"
#include "core/store.h"
#include "proto/wire.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

yc_core CORE;

extern yc_queue *yc_core_out;
extern void (*yc_core_wake)(void);

/* ---- roots: each folder a project or a worktree is, numbered: the id of its resources' keys ---- */

static char **roots;
static int nroots, caproots;

int64_t yc_root_of(const char *path) {
    if (!path) return 0;
    for (int i = 0; i < nroots; i++) if (!strcmp(roots[i], path)) return i + 1;
    if (nroots == caproots) {
        caproots = caproots ? caproots * 2 : 16;
        roots = realloc(roots, sizeof *roots * (size_t)caproots);
        if (!roots) abort();
    }
    roots[nroots++] = yc_strdup(path);
    return nroots;
}

const char *yc_root_path(int64_t id) { return id >= 1 && id <= nroots ? roots[id - 1] : NULL; }

bool yc_root_in_use(int64_t id) {
    const char *path = yc_root_path(id);
    if (!path) return false;
    for (yc_project *p = CORE.projects; p; p = p->next) if (p->path && !strcmp(p->path, path)) return true;
    for (yc_thread *t = CORE.threads; t; t = t->next) if (!strcmp(yc_thread_cwd(t), path)) return true;
    return false;
}

void yc_emit(yc_msg *m) {
    if (yc_wire_on()) m = yc_wire_roundtrip(m);   /* YCODE_WIRE: every message as bytes and back */
    /* wake the UI only when the queue was empty: it takes everything there at once, so one wake per
     * batch (a streaming agent or a busy terminal sent one per message before) */
    if (yc_queue_push(yc_core_out, m) && yc_core_wake) yc_core_wake();
}

void yc_toast(const char *text, int tone) {
    yc_msg *m = yc_msg_new(EV_TOAST);
    m->s1 = yc_strdup(text);
    m->i1 = tone;
    yc_emit(m);
}

yc_project *yc_project_get(int64_t id) {
    for (yc_project *p = CORE.projects; p; p = p->next) if (p->id == id) return p;
    return NULL;
}

static void loaded(yc_thread *t);

yc_thread *yc_thread_get(int64_t id) {
    for (yc_thread *t = CORE.threads; t && id > 0; t = t->next) if (t->id == id) return t;
    return NULL;
}

/* the project a root is of: the one whose folder it is, or whose thread's worktree it is; 0 none */
int64_t yc_root_project(int64_t root) {
    const char *folder = yc_root_path(root);
    if (!folder) return 0;
    for (yc_project *p = CORE.projects; p; p = p->next) if (p->path && !strcmp(p->path, folder)) return p->id;
    for (yc_thread *t = CORE.threads; t; t = t->next) if (t->worktree && !strcmp(t->worktree, folder)) return t->project;
    return 0;
}

const char *yc_thread_cwd(yc_thread *t) {
    if (t->worktree && *t->worktree) return t->worktree;
    yc_project *p = yc_project_get(t->project);
    return p ? p->path : ".";
}

void yc_emit_project(yc_project *p) {
    yc_msg *m = yc_msg_new(EV_PROJECT);
    m->project = p->id;
    m->s1 = yc_strdup(p->name);
    m->s2 = yc_strdup(p->path);
    m->i1 = (int)yc_root_of(p->path);
    yc_emit(m);
}

void yc_emit_thread(yc_thread *t) {
    yc_msg *m = yc_msg_new(EV_THREAD);
    m->thread = t->id;
    m->project = t->project;
    m->s1 = yc_strdup(t->title);
    m->s2 = yc_strdup(t->agent);
    m->s3 = yc_strdup(t->branch);
    m->s4 = yc_strdup(t->worktree);
    m->i1 = t->status;
    m->i2 = (int)(t->updated / 60);   /* minutes: an int holds them for millennia */
    m->i3 = (int)yc_root_of(yc_thread_cwd(t));
    yc_emit(m);
}

static int64_t now_ms(void) { return (int64_t)(yc_now() * 1000.0); }

void yc_set_status(yc_thread *t, int status) {
    bool turn_starts = status == TH_STARTING || (status == TH_RUNNING && t->status != TH_RUNNING && t->status != TH_STARTING);
    t->status = status;
    yc_msg *m = yc_msg_new(EV_STATUS);
    m->thread = t->id;
    m->i1 = status;
    yc_emit(m);
    if (turn_starts) {   /* the last turn's changes are not waiting any more: the person went on */
        t->turn_started_ms = now_ms();
        if (t->review.turn) yc_set_review(t, NULL);
        else yc_emit_summary(t);
    }
    if (turn_starts || status == TH_IDLE || status == TH_ERROR)   /* its agent's changes start, or end with the turn */
        yc_res_invalidate((yc_rkey){ RK_AGENTCHG, t->id, 0, NULL });
}

void yc_emit_summary(yc_thread *t) {
    yc_msg *m = yc_msg_new(EV_SUMMARY);
    m->thread = t->id;
    m->i1 = t->pending;
    m->i2 = t->total_items;
    m->i3 = t->turn;
    m->ver = (uint64_t)(t->turn_started_ms > 0 ? t->turn_started_ms : 0);
    /* the oldest request still waiting, for answering it from the thread list: they are this turn's,
     * so the walk back stops at the first of them (t->pending counts them) */
    int left = t->pending;
    const yc_item *ask = NULL;
    for (int i = t->nitems - 1; i >= 0 && left > 0; i--)
        if (t->items[i].kind == IT_PERMISSION && !t->items[i].resolved && t->items[i].token) { ask = &t->items[i]; left--; }
    if (t->bg) { m->blob = yc_strdup(t->bg); m->nblob = strlen(t->bg); }   /* its background tasks */
    if (t->review.turn) {   /* the turn waiting for review */
        char s[YC_REVIEW_TEXT];
        yc_review_put(s, sizeof s, &t->review);
        m->s4 = yc_strdup(s);
    }
    if (ask) {
        m->seq = ask->seq;
        m->s1 = yc_strdup(ask->title);
        m->s2 = yc_strdup(ask->input);
        size_t n = ask->text.len < YC_ASK_DETAIL ? ask->text.len : YC_ASK_DETAIL;
        while (n < ask->text.len && n > 0 && ((unsigned char)ask->text.p[n] & 0xC0) == 0x80) n--;   /* not inside a character */
        if (n) m->s3 = yc_strndup(ask->text.p, n);
    }
    yc_emit(m);
}

void yc_set_review(yc_thread *t, const yc_review *r) {
    yc_review none = { 0 };
    t->review = r ? *r : none;
    if (t->id > 0) {
        char s[YC_REVIEW_TEXT];
        yc_review_put(s, sizeof s, &t->review);
        yc_store_set_review(t->id, s[0] ? s : NULL);
    }
    yc_emit_summary(t);
}

void yc_permission_settled(yc_thread *t) {
    if (t->pending > 0) t->pending--;
    yc_emit_summary(t);
}

void yc_save_thread(yc_thread *t) {
    t->updated = (int64_t)time(NULL);
    yc_store_update_thread(t->id, t->title, t->agent, t->session, t->branch, t->worktree);
}

yc_thread *yc_thread_alloc(int64_t id, int64_t project) {
    yc_thread *t = calloc(1, sizeof *t);
    t->id = id;
    t->project = project;
    t->text_seq = t->thought_seq = t->plan_seq = -1;
    t->dirty_from = -1;
    t->next_seq = 1;
    t->loaded = true;   /* a new thread has all its items: none; one from the database is not */
    t->items_ver = 1;
    return t;
}

static void item_free(yc_item *it) {
    yc_buf_free(&it->text);
    free(it->title); free(it->input); free(it->output);
    free(it->tool_id); free(it->token); free(it->msg_id);
}

void yc_thread_truncate(yc_thread *t, int keep) {
    for (int i = keep; i < t->nitems; i++) item_free(&t->items[i]);
    if (keep < t->nitems) t->nitems = keep;
    t->text_seq = t->thought_seq = t->plan_seq = -1;
    t->total_items = t->nitems;
    t->last_seq = t->nitems ? t->items[t->nitems - 1].seq : 0;
    t->counts_dirty = true;
    t->items_ver++;
    yc_emit_summary(t);
    yc_res_invalidate_root(RK_PAGE, t->id);   /* the last pages lost items */
}

void yc_emit_truncate(yc_thread *t, int seq) {
    if (!t->items_watched) return;
    yc_msg *m = yc_msg_new(EV_TRUNCATE);
    m->thread = t->id;
    m->seq = seq;
    m->ver = t->items_ver;
    yc_emit(m);
}

void yc_thread_free(yc_thread *t) {
    if (t->driver && t->drv) t->driver->shutdown(t);   /* its folder's shells are not its own (termhost.c: yc_term_reclaim) */
    for (int i = 0; i < t->nitems; i++) item_free(&t->items[i]);
    free(t->items);
    free(t->title); free(t->agent); free(t->session); free(t->branch); free(t->worktree);
    free(t->config_json);
    free(t->want_config);
    free(t->bg);
    free(t->resume_at);
    for (yc_msg *m = t->deferred, *n; m; m = n) { n = m->next; yc_msg_free(m); }
    free(t);
}

/* ---- items ---- */

yc_item *yc_item_get(yc_thread *t, int seq) {
    for (int i = t->nitems - 1; i >= 0; i--) if (t->items[i].seq == seq) return &t->items[i];
    return NULL;
}

static void load_now(yc_thread *t);

/* what goes of an item's output: a long tool output cut (proto/items.h), *full then its whole length */
static char *item_output(const yc_item *it, size_t *full) {
    *full = it->out_full;
    if (!it->output) return NULL;
    if (it->out_full || it->kind != IT_TOOL) return yc_strdup(it->output);   /* cut already, or not a tool's */
    size_t n = strlen(it->output);
    char *cut = yc_out_cut(it->output, n);
    if (!cut) return yc_strdup(it->output);
    *full = n;
    return cut;
}

static yc_index_entry item_entry(const yc_item *it) {
    yc_index_entry e = { it->seq, it->kind, it->status, it->resolved, it->ver, (uint32_t)it->text.len,
                         yc_count_lines(it->text.p, it->text.len), it->out_full };
    if (!e.out_full && it->kind == IT_TOOL && it->output && strlen(it->output) > YC_OUT_KEEP) e.out_full = (uint32_t)strlen(it->output);
    return e;
}

yc_item *yc_item_new(yc_thread *t, int kind) {
    if (!t->loaded) {   /* every path that adds items loads the thread first (yc_thread_defer): a bug, made safe */
        fprintf(stderr, "ycode: an item for thread %lld before its items were read: reading them now\n", (long long)t->id);
        load_now(t);
    }
    if (t->nitems == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 32;
        t->items = realloc(t->items, sizeof(yc_item) * (size_t)t->cap);
    }
    yc_item *it = &t->items[t->nitems++];
    memset(it, 0, sizeof *it);
    it->seq = t->next_seq++;
    it->kind = kind;
    yc_item_dirty(t, it);
    t->total_items++;
    t->last_seq = it->seq;
    t->counts_dirty = true;
    if (kind == IT_USER) yc_emit_summary(t);   /* the turn and the count: the composer knows the thread started */
    return it;
}

void yc_item_dirty(yc_thread *t, yc_item *it) {
    it->dirty = true;
    int i = (int)(it - t->items);
    if (t->dirty_from < 0 || i < t->dirty_from) t->dirty_from = i;
}

void yc_item_save(yc_thread *t, yc_item *it) {
    yc_item_row r = { t->id, it->seq, it->kind, it->status, it->resolved, it->text.p ? it->text.p : "", it->title, it->input, it->output,
                      it->out_full != 0 };
    yc_store_put_item(&r);
    it->dirty = false;
}

/* to the UI while it subscribes to the thread's items; the version goes up either way, so a UI that
 * subscribes again later can tell it missed something (RK_ITEMS) */
void yc_item_emit(yc_thread *t, yc_item *it) {
    t->items_ver++;
    it->ver = t->items_ver;
    yc_item_dirty(t, it);
    if (!t->items_watched) return;
    yc_msg *m = yc_msg_new(EV_ITEM);
    m->ver = t->items_ver;
    m->thread = t->id;
    m->seq = it->seq;
    m->i1 = it->kind;
    m->i2 = it->status;
    m->i3 = it->resolved;
    m->s1 = yc_strdup(it->text.p ? it->text.p : "");
    m->s2 = yc_strdup(it->title);
    m->s3 = yc_strdup(it->input);
    size_t full = 0;
    m->s4 = item_output(it, &full);
    m->base = full;
    yc_emit(m);
}

void yc_add_note(yc_thread *t, int kind, const char *text) {
    yc_item *it = yc_item_new(t, kind);
    yc_buf_puts(&it->text, text);
    yc_item_emit(t, it);
    yc_item_save(t, it);
}

/* every second, and when a turn ends: only from each thread's first dirty item on (most changes are
 * at the end, a turn streaming), and no transaction at all when nothing changed */
void yc_flush_all(void) {
    bool any = false;
    for (yc_thread *t = CORE.threads; t && !any; t = t->next) any = t->dirty_from >= 0 || t->counts_dirty;
    if (any) {
        yc_store_begin();
        for (yc_thread *t = CORE.threads; t; t = t->next) {
            if (t->dirty_from >= 0) {
                for (int i = t->dirty_from; i < t->nitems; i++)
                    if (t->items[i].dirty) yc_item_save(t, &t->items[i]);
                t->dirty_from = -1;
            }
            if (t->counts_dirty) { yc_store_update_counts(t->id, t->turn, t->total_items, t->last_seq); t->counts_dirty = false; }
        }
        yc_store_commit();
    }
    /* the items of threads nobody looks at go from memory a while after (all written now) */
    double now = yc_now();
    for (yc_thread *t = CORE.threads; t; t = t->next)
        if (t->loaded && t->id > 0 && t->nitems && !t->items_watched && !t->drv && !t->deferred && t->unwatched_since > 0 &&
            now - t->unwatched_since > YC_UNLOAD_SECONDS && (t->status == TH_IDLE || t->status == TH_ERROR)) {
            for (int i = 0; i < t->nitems; i++) item_free(&t->items[i]);
            free(t->items);
            t->items = NULL;
            t->nitems = t->cap = 0;
            t->loaded = false;
        }
}

/* ---- normalized events ---- */

static void close_streams(yc_thread *t) { t->text_seq = t->thought_seq = -1; }

void yc_ev_session(yc_thread *t, const char *session_id) {
    if (!session_id) return;
    yc_replace(&t->session, session_id);
    yc_save_thread(t);
}

void yc_ev_text(yc_thread *t, bool thought, const char *msg_id, const char *text, size_t len) {
    if (!text || !len) return;
    int *open = thought ? &t->thought_seq : &t->text_seq;
    yc_item *it = *open >= 0 ? yc_item_get(t, *open) : NULL;
    /* a new item when something else came in between, or the message changed */
    if (it && (t->items[t->nitems - 1].seq != it->seq || (msg_id && it->msg_id && strcmp(msg_id, it->msg_id)))) it = NULL;
    if (!it) {
        it = yc_item_new(t, thought ? IT_THOUGHT : IT_TEXT);
        it->msg_id = yc_strdup(msg_id);
        *open = it->seq;
        if (thought) t->text_seq = -1; else t->thought_seq = -1;
        yc_item_emit(t, it);
    }
    yc_buf_append(&it->text, text, len);
    yc_item_dirty(t, it);
    t->items_ver++;
    it->ver = t->items_ver;
    if (!t->items_watched) return;
    yc_msg *m = yc_msg_new(EV_APPEND);
    m->ver = t->items_ver;
    m->thread = t->id;
    m->seq = it->seq;
    m->s1 = yc_strndup(text, len);
    yc_emit(m);
}

void yc_ev_tool(yc_thread *t, const char *tool_id, const char *title, const char *kind, int status,
                const char *input, const char *output) {
    yc_item *it = NULL;
    for (int i = t->nitems - 1; i >= 0 && tool_id; i--)
        if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tool_id)) { it = &t->items[i]; break; }
    if (!it) {
        it = yc_item_new(t, IT_TOOL);
        it->tool_id = yc_strdup(tool_id);
        close_streams(t);
    }
    if (title) yc_replace(&it->title, title);
    if (kind && !it->text.len) yc_buf_puts(&it->text, kind);   /* the tool kind rides in text */
    if (status >= 0) it->status = status;
    if (input) yc_replace(&it->input, input);
    if (output) { yc_replace(&it->output, output); it->out_full = 0; }   /* whole again */
    yc_item_emit(t, it);
}

void yc_ev_tool_note(yc_thread *t, const char *tool_id, const char *line) {
    if (!tool_id || !line || !*line) return;
    yc_item *it = NULL;
    for (int i = t->nitems - 1; i >= 0; i--)
        if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tool_id)) { it = &t->items[i]; break; }
    if (!it) return;   /* its tool not reported (yet): the step is not shown */
    if (yc_count_lines(it->text.p, it->text.len) > YC_SUB_LINES) return;
    size_t n = strcspn(line, "\n");
    if (n > 300) n = 300;   /* one step, one short line */
    yc_buf_puts(&it->text, "\n");
    yc_buf_append(&it->text, line, n);
    yc_item_emit(t, it);
}

void yc_ev_background(yc_thread *t, const char *lines) {
    if (lines && !*lines) lines = NULL;
    if ((!lines && !t->bg) || (lines && t->bg && !strcmp(lines, t->bg))) return;
    yc_replace(&t->bg, lines);
    yc_emit_summary(t);
}

void yc_ev_plan(yc_thread *t, const char *entries_json) {
    yc_item *it = t->plan_seq >= 0 ? yc_item_get(t, t->plan_seq) : NULL;
    if (!it) { it = yc_item_new(t, IT_PLAN); t->plan_seq = it->seq; }
    it->text.len = 0;
    yc_buf_puts(&it->text, entries_json ? entries_json : "[]");
    yc_item_emit(t, it);
}

yc_item *yc_ev_permission(yc_thread *t, const char *title, const char *detail, const char *options_json, const char *token) {
    yc_item *it = yc_item_new(t, IT_PERMISSION);
    it->title = yc_strdup(title ? title : YC_T("core-permission"));
    it->input = yc_strdup(options_json ? options_json : "[]");
    it->token = yc_strdup(token);
    if (detail) yc_buf_puts(&it->text, detail);
    close_streams(t);
    yc_item_emit(t, it);
    yc_item_save(t, it);
    t->pending++;
    yc_emit_summary(t);   /* the sidebar's "waiting for you", without the items */
    return it;
}

char *yc_want_take(yc_thread *t, const char *id) {
    if (!t->want_config || !id) return NULL;
    yyjson_doc *d = yyjson_read(t->want_config, strlen(t->want_config), 0);
    yyjson_mut_doc *m = yyjson_doc_mut_copy(d, NULL);
    yyjson_doc_free(d);
    yyjson_mut_val *root = yyjson_mut_doc_get_root(m);
    yyjson_mut_val *v = yyjson_mut_obj_get(root, id);
    char *value = yyjson_mut_is_str(v) ? yc_strdup(yyjson_mut_get_str(v)) : NULL;
    if (value) yyjson_mut_obj_remove_key(root, id);
    free(t->want_config);
    t->want_config = yyjson_mut_obj_size(root) ? yyjson_mut_write(m, 0, NULL) : NULL;
    yyjson_mut_doc_free(m);
    return value;
}

/* the choices made before the session, set as their options are reported (one the driver took at start
 * is gone from them; an option this session lacks is kept until the first turn ends) */
static void apply_wanted(yc_thread *t, const char *config_json) {
    if (!t->want_config || !t->drv || !t->driver->set_config) return;
    yyjson_doc *d = yyjson_read(config_json, strlen(config_json), 0);
    size_t i, n, j, k;
    yyjson_val *o, *c;
    char *ids[16];
    int nids = 0;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *id = yc_jstr(o, "id");
        if (!id || nids == 16) continue;
        yyjson_arr_foreach(yyjson_obj_get(o, "options"), j, k, c) {   /* a value it offers */
            yyjson_val *w = NULL;
            yyjson_doc *wd = yyjson_read(t->want_config, strlen(t->want_config), 0);
            w = yyjson_obj_get(yyjson_doc_get_root(wd), id);
            bool match = yyjson_is_str(w) && yc_jstr(c, "value") && !strcmp(yc_jstr(c, "value"), yyjson_get_str(w));
            yyjson_doc_free(wd);
            if (match) { ids[nids++] = yc_strdup(id); break; }
        }
    }
    yyjson_doc_free(d);
    for (int q = 0; q < nids; q++) {   /* set_config reports again: want_config already without it, no loop */
        char *value = yc_want_take(t, ids[q]);
        if (value) t->driver->set_config(t, ids[q], value);
        free(value);
        free(ids[q]);
    }
}

void yc_ev_config(yc_thread *t, const char *config_json) {
    if (!config_json) return;
    yc_replace(&t->config_json, config_json);
    yc_agent_opts_put(t->agent, config_json);   /* the agent's options, for a draft of it */
    apply_wanted(t, config_json);
    yc_msg *m = yc_msg_new(EV_CONFIG);
    m->thread = t->id;
    m->s1 = yc_strdup(config_json);
    yc_emit(m);
}

void yc_ev_usage(yc_thread *t, int used, int size, const char *cost) {
    yc_msg *m = yc_msg_new(EV_USAGE);
    m->thread = t->id;
    m->i1 = used;
    m->i2 = size;
    m->s1 = yc_strdup(cost);
    yc_emit(m);
}

void yc_ev_commands(yc_thread *t, const char *commands_json) {
    yc_msg *m = yc_msg_new(EV_COMMANDS);
    m->thread = t->id;
    m->s1 = yc_strdup(commands_json);
    yc_emit(m);
}

void yc_ev_title(yc_thread *t, const char *title) {
    if (!title || !*title) return;
    yc_replace(&t->title, title);
    yc_save_thread(t);
    yc_emit_thread(t);
}

void yc_ev_turn_started(yc_thread *t) { yc_set_status(t, TH_RUNNING); }

void yc_ev_turn_ended(yc_thread *t, const char *stop, const char *error) {
    t->text_seq = t->thought_seq = t->plan_seq = -1;
    /* settle whatever the agent left open */
    for (int i = 0; i < t->nitems; i++) {
        yc_item *it = &t->items[i];
        if (it->kind == IT_TOOL && (it->status == TS_PENDING || it->status == TS_RUNNING)) {
            it->status = error ? TS_FAILED : TS_SKIPPED;
            yc_item_emit(t, it);
        }
        if (it->kind == IT_PERMISSION && !it->resolved) {
            it->resolved = 2;
            yc_replace(&it->output, "Expired");
            free(it->token);
            it->token = NULL;
            yc_item_emit(t, it);
        }
    }
    t->pending = 0;
    t->turn_started_ms = 0;
    yc_emit_summary(t);
    if (error) yc_add_note(t, IT_ERROR, error);
    else if (stop && !strcmp(stop, "cancelled")) yc_add_note(t, IT_INFO, YC_T("core-stopped"));
    else if (stop && strcmp(stop, "end_turn")) {
        char *note = yc_t("core-turn-ended", stop, NULL);
        yc_add_note(t, IT_INFO, note);
        free(note);
    }
    if (t->turn > 0) yc_job_turn_end(t, t->turn);   /* the files after this turn, and whether it changed any */
    yc_flush_all();
    yc_save_thread(t);
    yc_emit_thread(t);   /* the session view sorts by when a thread last worked */
    yc_set_status(t, error ? TH_ERROR : TH_IDLE);
}

void yc_ev_ready(yc_thread *t) {
    if (t->status == TH_STARTING) yc_set_status(t, TH_IDLE);
}

static yc_item *turn_user_item(yc_thread *t, int turn) {
    int n = 0;
    for (int i = 0; i < t->nitems; i++)
        if (t->items[i].kind == IT_USER && ++n == turn) return &t->items[i];
    return NULL;
}

void yc_ev_resume_point(yc_thread *t, const char *point) {
    yc_item *u = turn_user_item(t, t->turn);
    if (!u || !point) return;
    yc_replace(&u->output, point);   /* user items have no other use for output */
    yc_item_dirty(t, u);
}

const char *yc_turn_resume_point(yc_thread *t, int turn) {
    yc_item *u = turn_user_item(t, turn);
    return u ? u->output : NULL;
}

/* ---- attachments ---- */

yc_files *yc_files_copy(const yc_files *f) {
    if (!f || !f->n) return NULL;
    yc_files *c = calloc(1, sizeof *c);
    c->paths = calloc((size_t)f->n + 1, sizeof(char *));
    for (int i = 0; i < f->n; i++) c->paths[c->n++] = yc_strdup(f->paths[i]);
    return c;
}

void yc_files_free(yc_files *f) {
    if (!f) return;
    for (int i = 0; i < f->n; i++) free(f->paths[i]);
    free(f->paths);
    free(f);
}

char *yc_image_base64(const char *path) {
    if (!yc_image_mime(path)) return NULL;
    size_t len = 0;
    char *data = yc_read_file(path, YC_IMAGE_MAX, &len);
    if (!data) return NULL;
    char *b64 = yc_base64((const unsigned char *)data, len);
    free(data);
    return b64;
}

/* ---- JSON helpers ---- */

const char *yc_jstr(yyjson_val *o, const char *key) {
    yyjson_val *v = yyjson_obj_get(o, key);
    return yyjson_is_str(v) ? yyjson_get_str(v) : NULL;
}

/* A count an agent sent (tokens, a context's size): 0 when it is not a number or below 0 (NaN too),
 * INT_MAX when above it; a plain (int) cast of a huge one is undefined (fuzz_driver found it) */
int yc_jcount(double v) {
    if (!(v > 0)) return 0;
    return v >= 2147483647.0 ? 2147483647 : (int)v;
}

/* the thinking levels the agents report (Claude Code's --effort, Codex's reasoningEffort), named in
 * the UI's language; another level is shown as the agent says it */
const char *yc_effort_name(const char *level) {
    static const char *names[][2] = { { "none", YC_T("core-effort-none") }, { "minimal", YC_T("core-effort-minimal") }, { "low", YC_T("core-effort-low") },
                                      { "medium", YC_T("core-effort-medium") }, { "high", YC_T("core-effort-high") }, { "xhigh", YC_T("core-effort-xhigh") },
                                      { "max", YC_T("core-effort-max") }, { "ultra", YC_T("core-effort-ultra") } };
    for (size_t i = 0; level && i < sizeof names / sizeof names[0]; i++) if (!strcmp(level, names[i][0])) return names[i][1];
    return NULL;
}

char *yc_jwrite(yyjson_val *v) {
    if (!v) return NULL;
    return yyjson_val_write(v, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL);
}

/* ---- a thread's items, read when needed ----
 * A thread from the database starts with its counts only. Its items are read on the pool (a read-only
 * connection of their own) when the UI subscribes to them (RK_ITEMS) or a command needs them (a
 * prompt, a revert: yc_thread_defer), and let go a while after neither does (yc_flush_all). */

typedef struct { int64_t thread; yc_item *items; int n, cap; bool ok; } load_job;

static void load_row(void *u, const yc_item_row *r) {
    load_job *j = u;
    if (j->n == j->cap) {
        j->cap = j->cap ? j->cap * 2 : 64;
        j->items = realloc(j->items, sizeof *j->items * (size_t)j->cap);
        if (!j->items) abort();
    }
    yc_item *it = &j->items[j->n++];
    memset(it, 0, sizeof *it);
    it->seq = r->seq;
    it->kind = r->kind;
    it->status = r->status;
    it->resolved = r->resolved;
    yc_buf_puts(&it->text, r->text ? r->text : "");
    it->title = yc_strdup(r->title);
    it->input = yc_strdup(r->input);
    /* a long tool output stays in the database: here its head and tail (RK_TOOLOUT reads it whole) */
    size_t n = r->output && r->kind == IT_TOOL ? strlen(r->output) : 0;
    char *cut = n ? yc_out_cut(r->output, n) : NULL;
    if (cut) { it->output = cut; it->out_full = (uint32_t)n; }
    else it->output = yc_strdup(r->output);
}

static void load_work(void *u) {
    load_job *j = u;
    j->ok = yc_store_read_items(j->thread, load_row, j);
}

static void send_snapshot(yc_thread *t, uint64_t have);

/* what was open when the app last quit cannot go on: a permission asked then has expired, a tool
 * running then was cut off. Applied to the items read (install) and to what the database serves while
 * a thread is not read (the index, its pages): the same either way. True when it changed something. */
static bool stale_fix(int kind, int *status, int *resolved) {
    if (kind == IT_PERMISSION && !*resolved) { *resolved = 2; return true; }
    if (kind == IT_TOOL && (*status == TS_PENDING || *status == TS_RUNNING)) { *status = TS_SKIPPED; return true; }
    return false;
}

/* the items read are the thread's now */
static void install(yc_thread *t, yc_item *items, int n) {
    t->items = items;
    t->nitems = t->cap = n;
    t->loaded = true;
    /* the items are the truth: the row's counts follow them (a row written by an older ycode, or by hand) */
    int users = 0;
    for (int i = 0; i < n; i++) users += items[i].kind == IT_USER;
    if (t->total_items != n || t->turn != users || (n && t->last_seq != items[n - 1].seq)) t->counts_dirty = true;
    t->total_items = n;
    t->turn = users;
    if (n && t->next_seq <= items[n - 1].seq) t->next_seq = items[n - 1].seq + 1;
    if (n) t->last_seq = items[n - 1].seq;
    for (int i = 0; i < n; i++) {
        yc_item *it = &items[i];
        if (!stale_fix(it->kind, &it->status, &it->resolved)) continue;
        if (it->kind == IT_PERMISSION) yc_replace(&it->output, "Expired");
        yc_item_dirty(t, it);
        it->ver = ++t->items_ver;
    }
}

static void load_free(load_job *j) {
    for (int i = 0; i < j->n; i++) item_free(&j->items[i]);
    free(j->items);
    free(j);
}

static void loaded(yc_thread *t) {
    if (t->items_watched) send_snapshot(t, t->snapshot_have);
    yc_res_invalidate_root(RK_PAGE, t->id);      /* pages asked for before the items were here */
    yc_res_invalidate_root(RK_TOOLOUT, t->id);
    yc_msg *list = t->deferred;   /* in order; one may defer again only if the thread went meanwhile */
    t->deferred = t->deferred_tail = NULL;
    for (yc_msg *m = list, *n; m; m = n) {
        n = m->next;
        if (!CORE.quitting) yc_core_handle(m);
        yc_msg_free(m);
    }
}

static void load_done(void *u, bool ran) {
    load_job *j = u;
    yc_thread *t = j->thread > 0 ? yc_thread_get(j->thread) : NULL;
    if (!t) { load_free(j); return; }
    t->loading = false;
    if (ran && j->ok && !t->loaded) {
        install(t, j->items, j->n);
        j->items = NULL;
        j->n = 0;
    } else if (ran && !j->ok) yc_toast(YC_T("core-load-failed"), 2);
    load_free(j);
    if (!t->loaded && !ran) return;   /* dropped (quitting) */
    if (!t->loaded) { t->loaded = true; t->nitems = 0; }   /* unreadable: from nothing, so it can go on */
    loaded(t);
}

void yc_thread_load(yc_thread *t) {
    if (t->loaded) { loaded(t); return; }
    if (t->loading) return;
    t->loading = true;
    load_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    char key[48];
    snprintf(key, sizeof key, "items:%lld", (long long)t->id);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .key = key }, load_work, load_done, j);
}

/* the last resort (yc_item_new on a thread not read): on the loop, at once */
static void load_now(yc_thread *t) {
    load_job j = { t->id, NULL, 0, 0, false };
    if (yc_store_read_items(t->id, load_row, &j)) install(t, j.items, j.n);
    else { free(j.items); t->loaded = true; }
}

void yc_thread_defer(yc_thread *t, const yc_msg *cmd) {
    yc_msg *c = yc_msg_clone(cmd);
    if (t->deferred_tail) t->deferred_tail->next = c; else t->deferred = c;
    t->deferred_tail = c;
    yc_thread_load(t);
}

static void send_res(int64_t thread, int op, uint64_t ver) {
    yc_msg *m = yc_msg_new(EV_RES);
    yc_msg_set_key(m, (yc_rkey){ RK_ITEMS, thread, 0, NULL });
    m->i3 = op;
    m->ver = ver;
    yc_emit(m);
}

/* RK_ITEMS's answer: RES_SAME when the UI holds this version, else the index (an entry an item, no
 * text: the pages have that) */
static void send_snapshot(yc_thread *t, uint64_t have) {
    if (have && have == t->items_ver) { send_res(t->id, RES_SAME, t->items_ver); return; }
    yc_buf b = { 0 };
    for (int i = 0; i < t->nitems; i++) {
        yc_index_entry e = item_entry(&t->items[i]);
        yc_index_put(&b, &e);
    }
    yc_msg *m = yc_msg_new(EV_RES);
    yc_msg_set_key(m, (yc_rkey){ RK_ITEMS, t->id, 0, NULL });
    m->i3 = RES_SNAP;
    m->ver = t->items_ver;
    m->nblob = b.len;
    m->blob = b.len ? yc_buf_take(&b) : NULL;
    yc_buf_free(&b);
    yc_emit(m);
}

/* RK_PAGE: from the items in memory when the thread is read; else NULL, and the pool reads the database's */
char *yc_res_page_now(yc_rkey key, size_t *n, char **err) {
    yc_thread *t = key.id > 0 ? yc_thread_get(key.id) : NULL;
    if (!t) { *err = yc_strdup(YC_T("core-no-thread")); return NULL; }
    if (!t->loaded) return NULL;   /* the database's (yc_res_page, on the pool) */
    yc_buf b = { 0 };
    int from = key.n * YC_PAGE_ITEMS;
    for (int i = from; i >= 0 && i < t->nitems && i < from + YC_PAGE_ITEMS; i++) {
        yc_item *it = &t->items[i];
        yc_index_entry e = item_entry(it);
        size_t full;
        char *out = item_output(it, &full);
        yc_page_put(&b, &e, it->text.p ? it->text.p : "", it->text.len, it->title, it->input, out);
        free(out);
    }
    *n = b.len;
    char *data = b.len ? yc_buf_take(&b) : yc_strdup("");
    yc_buf_free(&b);
    return data;
}

/* RK_TOOLOUT: the output in memory when it is whole there; else NULL and *read set, for the pool
 * (yc_res_toolout, from the database) */
char *yc_res_toolout_now(yc_rkey key, size_t *n, char **err) {
    yc_thread *t = key.id > 0 ? yc_thread_get(key.id) : NULL;
    if (!t) { *err = yc_strdup(YC_T("core-no-thread")); return NULL; }
    if (!t->loaded) return NULL;   /* the database's */
    yc_item *it = yc_item_get(t, key.n);
    if (!it) { *err = yc_strdup(YC_T("core-no-item")); return NULL; }
    if (it->out_full) return NULL;   /* in the database only */
    *n = it->output ? strlen(it->output) : 0;
    return yc_strdup(it->output ? it->output : "");
}

char *yc_res_toolout(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    char *out = yc_store_read_output(key.id, key.n, n);
    if (!out) *err = yc_strdup(YC_T("core-output-failed"));

    return out;
}

/* ---- a thread not read: what the database has, without reading it into memory ---- */

typedef struct { int64_t thread; yc_buf b; bool ok; } index_job;

static void index_row(void *u, const yc_index_row *r) {
    index_job *j = u;
    int status = r->status, resolved = r->resolved;
    stale_fix(r->kind, &status, &resolved);
    yc_index_entry e = { r->seq, r->kind, status, resolved, 0, (uint32_t)r->text_len, (uint32_t)r->lines,
                         r->kind == IT_TOOL && r->out_len > YC_OUT_KEEP ? (uint32_t)r->out_len : 0 };
    yc_index_put(&j->b, &e);
}

static void index_work(void *u) {
    index_job *j = u;
    j->ok = yc_store_read_index(j->thread, index_row, j);
}

static void index_done(void *u, bool ran) {
    index_job *j = u;
    yc_thread *t = ran ? yc_thread_get(j->thread) : NULL;
    if (t && t->items_watched) {
        if (t->loaded) send_snapshot(t, 0);   /* read meanwhile (a prompt): what memory has is newer */
        else if (!j->ok) {
            yc_msg *m = yc_msg_new(EV_RES);
            yc_msg_set_key(m, (yc_rkey){ RK_ITEMS, t->id, 0, NULL });
            m->i3 = RES_ERROR;
            m->blob = yc_strdup(YC_T("core-load-failed"));
            m->nblob = strlen(m->blob);
            yc_emit(m);
        } else {
            yc_msg *m = yc_msg_new(EV_RES);
            yc_msg_set_key(m, (yc_rkey){ RK_ITEMS, t->id, 0, NULL });
            m->i3 = RES_SNAP;
            m->ver = t->items_ver;   /* not read, nothing changed it: the version stands for what the database has */
            m->nblob = j->b.len;
            m->blob = j->b.len ? yc_buf_take(&j->b) : NULL;
            yc_emit(m);
        }
    }
    yc_buf_free(&j->b);
    free(j);
}

/* RK_PAGE of a thread not read: its rows from the database, as the items would be once read */
typedef struct { yc_buf b; } page_job;

static void page_row(void *u, const yc_item_row *r) {
    page_job *j = u;
    int status = r->status, resolved = r->resolved;
    const char *output = r->output;
    if (stale_fix(r->kind, &status, &resolved) && r->kind == IT_PERMISSION) output = "Expired";
    size_t n = output && r->kind == IT_TOOL ? strlen(output) : 0;
    char *cut = n ? yc_out_cut(output, n) : NULL;
    size_t tn = r->text ? strlen(r->text) : 0;
    yc_index_entry e = { r->seq, r->kind, status, resolved, 0, (uint32_t)tn, yc_count_lines(r->text, tn), cut ? (uint32_t)n : 0 };
    yc_page_put(&j->b, &e, r->text ? r->text : "", tn, r->title, r->input, cut ? cut : output);
    free(cut);
}

char *yc_res_page(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    page_job j = { { 0 } };
    if (!yc_store_read_items_at(key.id, key.n * YC_PAGE_ITEMS, YC_PAGE_ITEMS, page_row, &j)) {
        yc_buf_free(&j.b);
        *err = yc_strdup(YC_T("core-load-failed"));
        return NULL;
    }
    *n = j.b.len;
    char *data = j.b.len ? yc_buf_take(&j.b) : yc_strdup("");
    yc_buf_free(&j.b);
    return data;
}

void yc_items_sub(int64_t thread, uint64_t have) {
    yc_thread *t = thread > 0 ? yc_thread_get(thread) : NULL;
    if (!t) { send_res(thread, RES_GONE, 0); return; }
    t->items_watched = true;
    t->unwatched_since = 0;
    t->snapshot_have = have;
    if (t->loaded) { send_snapshot(t, have); return; }
    if (have && have == t->items_ver) { send_res(t->id, RES_SAME, have); return; }   /* not read since: nothing changed it */
    /* only looked at: the index from the database, the pages as they are shown (yc_res_page); the items
     * are read into memory when a command needs them (yc_thread_defer) */
    index_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    char key[48];
    snprintf(key, sizeof key, "index:%lld", (long long)t->id);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .key = key }, index_work, index_done, j);
}

void yc_items_unsub(int64_t thread) {
    yc_thread *t = thread > 0 ? yc_thread_get(thread) : NULL;
    if (!t) return;
    t->items_watched = false;
    t->unwatched_since = yc_now();
}
