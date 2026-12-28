/* A conversation of the person's handed over to the main conversation (leads.h; docs/design/lead/lead.md LD9): from then on it is an item of
 * the list. One that works in a worktree goes on with the item itself and is told so once its turn is over; so does one of a project that is no
 * repository. One in the project's own folder does not: another is made for the item, in a worktree of its own, and takes over from it with what
 * was said and done there. What is not committed in that folder is not in the new worktree: what the conversation's agent wrote stops it, what
 * else changed while it was at work is asked about once. Files and git are read on the pool; how things stand is looked at again after that */
#include "core/lead/leads.h"
#include "core/core_internal.h"
#include "core/agent/roles.h"
#include "core/git/gitops.h"
#include "core/git/wttrees.h"
#include "core/group/group.h"
#include "core/lanes.h"
#include "os/fs.h"
#include "os/proc.h"
#include "os/sched.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <uv.h>

#define HAND_SECS 30            /* git at one, at most */
#define HAND_LIST (4u << 20)    /* bytes of one of git's lists, and of the paths its agent wrote (the newest): past them what is there is taken */

static bool runs(const yc_thread *t) { return t->status == TH_RUNNING || t->status == TH_STARTING; }

/* ---- where its work is ---- */

/* the worktree it works in, NULL the project's own folder: the one its agent says it is in; its own; the only one attached to it */
const char *yc_lead_works_in(const yc_thread *t, const char **branch, const char **base) {
    const yc_tree *w = t->at_tree ? yc_tree_get(t->at_tree) : NULL;
    if (w && (w->state != YC_WT_READY || w->project != t->project)) w = NULL;
    if (!w && t->worktree) { *branch = t->branch; *base = t->wt_base; return t->worktree; }
    if (!w) {
        yc_tree *of[YC_TREES_MAX];
        int there = 0;
        for (int i = yc_trees_of(t, of, YC_TREES_MAX) - 1; i >= 0; i--) if (of[i]->state == YC_WT_READY && of[i]->project == t->project) { w = of[i]; there++; }
        if (there != 1) w = NULL;
    }
    *branch = w ? w->branch : NULL;
    *base = w ? w->base_oid : NULL;
    return w ? w->path : NULL;
}

/* ---- what it left uncommitted, on the pool ---- */

static bool listed(const char *folder, char **argv, yb_buf *to) {   /* paths of git's, a NUL after each, after those that are there */
    char *out = NULL;
    size_t n = 0;
    bool cut = false;
    const bool ok = yb_run_bytes_head(folder, argv, &out, &n, HAND_LIST, &cut) == 0;
    while (cut && n && out[n - 1]) n--;   /* (not half of one) */
    if (ok && out) yb_buf_append(to, out, n);
    free(out);
    return ok;
}

#define NAMES_FILES "\"files\":["   /* in the row of a tool that changed files */

/* those of them in the folder, to all, a NUL after each. real: the folder with no links on the way, as an agent may say it; NULL */
static void wrote_in(const char *detail, const char *folder, const char *real, yb_buf *all) {
    static const char *const names[] = { "path", "from" };
    yyjson_doc *d = detail ? yyjson_read(detail, strlen(detail), 0) : NULL;
    yyjson_val *files = yyjson_obj_get(yyjson_doc_get_root(d), "files"), *f;
    size_t i, n;
    if (yyjson_is_arr(files)) yyjson_arr_foreach(files, i, n, f)
        for (int k = 0; k < 2; k++) {
            char in[4096];
            const char *path = yyjson_get_str(yyjson_obj_get(f, names[k]));
            if (path && yb_path_absolute(path)) {
                const char *here = yb_path_under(folder, path, in, sizeof in);
                path = here ? here : yb_path_under(real, path, in, sizeof in);
            }
            if (path && *path) yb_buf_append(all, path, strlen(path) + 1);
        }
    yyjson_doc_free(d);
}

typedef struct { const char *folder, *real; yb_buf all; } written;
static bool one_wrote(void *u, int64_t thread, int seq, const char *title, const char *output, const char *detail) {
    written *w = u;
    (void)thread; (void)seq; (void)title; (void)output;
    wrote_in(detail, w->folder, w->real, &w->all);
    return w->all.len >= HAND_LIST;
}

bool yc_lead_wrote(const char *detail, const char *folder) {
    if (!detail || !strstr(detail, NAMES_FILES)) return false;
    yb_buf all = { 0 };
    wrote_in(detail, folder, NULL, &all);
    const bool yes = all.len > 0;
    yb_buf_free(&all);
    return yes;
}

/* the first and the last of a conversation's checkpoints; refs: their names, up to the number. -1 each: there are none, or git did not say */
static void looks_of(const char *folder, const char *refs, long *first, long *last) {
    char *of = yb_printf("%s/", refs), *each[] = { "git", "for-each-ref", "--format=%(refname)", of, NULL }, *out = NULL;
    const size_t head = strlen(of);
    size_t n = 0;
    bool cut = false;
    *first = *last = -1;
    if (yb_run_bytes_head(folder, each, &out, &n, HAND_LIST, &cut) == 0 && out)
        for (const char *p = out, *end; (end = memchr(p, '\n', (size_t)(out + n - p))); p = end + 1) {
            if ((size_t)(end - p) <= head || strncmp(p, of, head)) continue;
            const char *c = p + head;
            long turn = 0;
            while (c < end && *c >= '0' && *c <= '9' && turn < 100000000) turn = turn * 10 + (*c++ - '0');
            if (c < end && *c != '\r') continue;   /* (none of its turns') */
            if (*first < 0 || turn < *first) *first = turn;
            if (turn > *last) *last = turn;
        }
    free(out);
    free(of);
}

char *yc_lead_first_look(const char *folder, const char *refs) {
    long first, last;
    looks_of(folder, refs, &first, &last);
    return first < 0 ? NULL : yb_printf("%s/%ld", refs, first);
}

/* the files that are other at the last of its checkpoints than at the first. False: there are not two, or git did not say */
static bool while_at_work(const char *folder, const char *refs, yb_buf *to) {
    long first, last;
    looks_of(folder, refs, &first, &last);
    if (last <= first) return false;
    char *a = yb_printf("%s/%ld", refs, first), *b = yb_printf("%s/%ld", refs, last);
    char *df[] = { "git", "diff", "--name-only", "--relative", "--no-renames", "-z", a, b, "--", ".", NULL };
    const bool ok = listed(folder, df, to);
    free(a);
    free(b);
    return ok;
}

/* what of the project's own folder is not committed and that conversation may have had a part in (yc_work_unsaved). With no checkpoints to go by (one
 * brought in from its CLI) that is all of it. False: git did not say */
static bool unsaved(const char *folder, int64_t thread, const char *refs, yc_unsaved *out) {
    char *edited[] = { "git", "diff", "--name-only", "--relative", "--no-renames", "-z", "HEAD", "--", ".", NULL };
    char *added[] = { "git", "ls-files", "--others", "--exclude-standard", "-z", NULL };
    yb_buf dirty = { 0 }, changed = { 0 };
    const bool ok = listed(folder, edited, &dirty) && listed(folder, added, &dirty);
    if (ok && dirty.len) {
        uv_fs_t at;
        written w = { .folder = folder, .real = uv_fs_realpath(NULL, &at, folder, NULL) == 0 ? at.ptr : NULL };
        yc_store_find_row(thread, NAMES_FILES, NULL, one_wrote, &w);
        uv_fs_req_cleanup(&at);
        const yb_buf *then = while_at_work(folder, refs, &changed) ? &changed : &dirty;
        yc_work_unsaved(dirty.p, dirty.len, w.all.p, w.all.len, then->p, then->len, out);
        yb_buf_free(&w.all);
    }
    yb_buf_free(&dirty);
    yb_buf_free(&changed);
    return ok;
}

/* ---- handed over ---- */

typedef struct {
    int64_t project, thread;
    int seq, how;                   /* how: YC_HAND_*, what they answered to MAYBE and HELD */
    char *held;                     /* what they had said there of waiting with it, and not taken back; NULL nothing */
    char *root, *refs;              /* its project's folder; its checkpoints' names there */
    char *tree, *branch, *base;     /* the worktree it works in, NULL that folder: as ycode has them, then as git says */
    yc_said said[YC_LEAD_HANDED_SAIDS];
    int nsaid;
    bool read, git;                 /* (found) all that was to be; there is a repository, with a commit */
    yc_unsaved left;
} handing;

/* whether it can be handed over as it is (YC_LEADNO_*). *item: it was already, as that one; nothing is to be done */
static int may(const yc_lead *l, const yc_thread *t, int64_t *item) {
    if (!l || !l->thread || !t) return YC_LEADNO_GONE;
    for (int i = 0; i < l->nworks; i++) {
        const yc_work *x = l->works[i];
        if (yc_work_over(x->state) || (x->thread != t->id && x->was != t->id)) continue;
        if (x->thread == t->id && (x->flags & YC_WORKF_TAKEN)) return YC_LEADNO_NOW;   /* (it is theirs until they give it back) */
        *item = x->id;
        return YC_LEADNO_OK;
    }
    if (t->parent || t->errand || t->driven || yc_bot_of_project(t->project) || yc_lead_kept_by(t) || yc_lead_work_of(t, NULL) || yc_group_is(t->project)
        || (t->project != l->project && !yc_group_has(l->project, t->project))) return YC_LEADNO_KEEPER;
    if (l->nworks >= YC_WORKS_MAX) return YC_LEADNO_FULL;
    if (t->wt_state != YC_WT_NONE && t->wt_state != YC_WT_READY) return YC_LEADNO_NOW;   /* its worktree is not there: not yet, or not any more */
    for (const yc_thread *x = CORE.threads; x; x = x->next) if (x->driven == t->id && runs(x)) return YC_LEADNO_NOW;   /* what it sent out is to come back to it */
    return YC_LEADNO_OK;
}

/* who goes on with it: as it was done until now. A role by itself; an agent with its model, its thinking and its mode, but not one that only
 * plans or reads: this is to be done */
static char *who_did(yc_thread *t) {
    static const char *const parts[] = { "model", "thought_level", "mode" };
    if (t->role && yc_role_exists(t->role) && !yc_role_is_bot(t->role)) return yc_json_with(NULL, "role", t->role);
    if (t->agent_next) {   /* another one chosen for its next message */
        char *next = yc_json_with(NULL, "agent", t->agent_next), *with = t->agent_next_model ? yc_json_with(next, "model", t->agent_next_model) : NULL;
        if (with) { free(next); next = with; }
        return next;
    }
    char *json = yc_json_with(NULL, "agent", t->agent), *kept = NULL;
    if (!t->config_json) { yc_config_keep(t); kept = yc_catalog_options(t->agent, NULL, t, 0); }   /* (it has not run since the start) */
    const char *options = t->config_json ? t->config_json : kept;
    yyjson_doc *d = options ? yyjson_read(options, strlen(options), 0) : NULL;
    for (int i = 0; i < 3; i++) {
        yyjson_val *o = yc_lead_option(yyjson_doc_get_root(d), parts[i]);
        char *chosen = o ? yc_want_get(t, yyjson_get_str(yyjson_obj_get(o, "id"))) : NULL;   /* (not in effect yet) */
        const char *v = chosen ? chosen : yyjson_get_str(yyjson_obj_get(o, "currentValue"));
        if (v && *v && !(i == 2 && yc_mode_rank(v) == 0)) { char *more = yc_json_with(json, parts[i], v); free(json); json = more; }
        free(chosen);
    }
    yyjson_doc_free(d);
    free(kept);
    return json;
}

static void hand_work(void *u) {
    handing *j = u;
    j->git = yc_git_ref_exists(j->root, "HEAD");
    if (!j->tree) { j->read = !j->git || unsaved(j->root, j->thread, j->refs, &j->left); return; }
    if (!yb_fs_exists(j->tree) || !yc_git_ref_exists(j->tree, "HEAD")) return;
    j->read = true;
    char *branch = yc_git_branch(j->tree), *head = yc_git_head_oid(j->root, NULL), *fork = NULL;
    if (branch) yb_replace(&j->branch, strcmp(branch, "HEAD") ? branch : NULL);   /* (on none: no name for it) */
    char *mb[] = { "git", "merge-base", head, "HEAD", NULL };   /* what it has that the project's folder has not begins here: it may have been brought up to date since it was made */
    if (head && yb_run(j->tree, mb, NULL, &fork, 256) == 0 && fork) {
        fork[strcspn(fork, "\r\n")] = 0;
        if (*fork) yb_replace(&j->base, fork);
    }
    free(branch);
    free(head);
    free(fork);
}

/* it is an item from now on; or why not (YC_LEADNO_*) */
static int hand(handing *j, yc_lead *l, yc_thread *t, int64_t *item) {
    const char *branch, *base, *tree = yc_lead_works_in(t, &branch, &base);
    if (!j->read || !j->nsaid || !tree != !j->tree || (tree && strcmp(tree, j->tree))) return YC_LEADNO_NOW;   /* not to be read; nobody asked it for anything yet; it went elsewhere meanwhile */
    const bool stays = tree || !j->git;
    if (!stays) {
        bool busy = !yc_lead_still(t) || t->nqueue;   /* what is under way there would not go with it */
        for (int i = 0; i < t->nsubs; i++) busy |= !t->subs[i].ended_ms;
        if (busy) return YC_LEADNO_NOW;
        if (j->left.nits) return YC_LEADNO_DIRTY;
        if (j->left.nmaybe && !(j->how & YC_HAND_SURE)) return YC_LEADNO_MAYBE;
    }
    if (j->held && !(j->how & (YC_HAND_NOW | YC_HAND_LATER))) return YC_LEADNO_HELD;
    yc_work *w = yc_lead_hand(l, ++*yc_works_last(), t->id, stays);
    if (!w) return YC_LEADNO_FULL;
    w->project = t->project;
    w->created = (int64_t)time(NULL);
    memcpy(w->said, j->said, sizeof j->said);
    w->nsaid = w->told = j->nsaid;
    j->nsaid = 0;
    if (t->title && *t->title && strcmp(t->title, YC_T("core-new-thread"))) yc_work_name(w, t->title);
    else {
        const char *s = w->said[0].text + strspn(w->said[0].text, " \t\r\n");
        char *line = yb_strndup(s, strcspn(s, "\r\n"));
        yc_work_name(w, line);
        free(line);
    }
    w->tokens = w->counted = yc_spent_tokens(&t->spent);
    if (stays) {
        w->started = w->created;
        w->plain = !tree;
        w->tree = j->tree; w->branch = j->branch; w->base = j->base;
        j->tree = j->branch = j->base = NULL;
    } else w->who = who_did(t);
    *item = w->id;
    yc_lead_log(l, w, YC_WL_HANDED, YC_BY_PERSON, t->id, NULL);
    if (j->how & YC_HAND_LATER) {   /* its conversation waits for their word; another one is not made before that */
        if (stays) {
            yc_work_on(l, w, YC_WE_WAIT);
            yc_limit_off(t);   /* (nor does it go on by itself, or with what they had queued there before) */
            if (t->nqueue) yc_queue_hold(t);
        }
        yc_work_on(l, w, YC_WE_LATER);
        yc_lead_log(l, w, YC_WL_LATER, YC_BY_PERSON, 0, j->held);
    } else if (j->how & YC_HAND_NOW) w->flags |= YC_WORKF_GOAHEAD;
    yc_lead_save(l);   /* the list first: should the app go now, its next start goes on from here (works.c found) */
    if (stays) yc_thread_handed(t, l->thread, w->id);
    else {
        char number[24];
        yb_snprintf(number, sizeof number, "%lld", (long long)w->id);
        char *note = yc_t("core-work-handed", number, NULL);
        yc_limit_off(t);   /* (it does not go on by itself, the other one does) */
        yc_add_note(t, IT_INFO, note);
        free(note);
    }
    yc_lead_due(l);
    return YC_LEADNO_OK;
}

static void hand_after(void *u, bool ran) {
    handing *j = u;
    yc_lead *l = yc_lead_of(j->project);
    yc_thread *t = yc_thread_get(j->thread);
    int64_t item = 0;
    int why = ran ? may(l, t, &item) : YC_LEADNO_NOW;
    if (why == YC_LEADNO_OK && !item) why = hand(j, l, t, &item);
    const bool its = why == YC_LEADNO_DIRTY, maybe = why == YC_LEADNO_MAYBE;
    if (!CORE.quitting) yc_lead_answer(j->seq, j->project, item, why, its ? j->left.its : maybe ? j->left.maybe : why == YC_LEADNO_HELD ? j->held : NULL, its ? j->left.nits : maybe ? j->left.nmaybe : 0);
    for (int i = 0; i < j->nsaid; i++) free(j->said[i].text);
    free(j->root); free(j->refs); free(j->tree); free(j->branch); free(j->base); free(j->left.its); free(j->left.maybe); free(j->held);
    free(j);
}

void yc_lead_hand_cmd(const yc_msg *m) {
    yc_thread *t = m->thread ? yc_thread_get(m->thread) : NULL;
    const yc_project *p = t ? yc_project_get(t->project) : NULL;
    int64_t item = 0;
    const int why = p && p->path ? may(yc_lead_of(m->project), t, &item) : YC_LEADNO_GONE;
    if (why != YC_LEADNO_OK || item) { yc_lead_answer(m->seq, m->project, item, why, NULL, 0); return; }
    const char *branch = NULL, *base = NULL, *tree = yc_lead_works_in(t, &branch, &base);
    handing *j = yb_calloc(1, sizeof *j);
    j->project = m->project;
    j->thread = t->id;
    j->seq = m->seq;
    j->how = m->i2;
    j->held = yc_lead_held(t, tree ? tree : p->path);
    j->root = yb_strdup(p->path);
    j->refs = yc_checkpoint_prefix(t);
    j->tree = yb_strdup(tree);
    j->branch = yb_strdup(branch);
    j->base = yb_strdup(base);
    j->nsaid = yc_lead_their_words(t, j->said);   /* (its items are in: core.c) */
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .seconds = HAND_SECS }, hand_work, hand_after, j);
}

/* ---- the one that takes over from it ---- */

typedef struct {
    int64_t lead, work, thread, was;
    unsigned job;
    char *folder, *refs;            /* the project's own folder, where the one before worked: what is not committed there is not in this one's worktree. NULL: it was elsewhere */
    char *told;
    yc_unsaved left;
} taking;

static void take_work(void *u) {
    taking *j = u;
    yc_item *items = NULL;
    int n = 0;
    if (yc_items_read(j->was, &items, &n)) j->told = yc_handoff_told(items, n, 0, j->was);
    yc_items_free(items, n);
    if (j->folder) unsaved(j->folder, j->was, j->refs, &j->left);
}

static void take_after(void *u, bool ran) {   /* (not run, or it is other by now: the next look does it again) */
    taking *j = u;
    yc_lead *l = yc_lead_by_id(j->lead);
    yc_work *w = l ? yc_lead_work(l, j->work) : NULL;
    if (w && w->job == j->job) {
        w->job = 0;
        yc_thread *t = yc_thread_get(j->thread);
        if (ran && t && w->thread == t->id && w->state == YC_WORK_DOING && !w->making && (w->flags & YC_WORKF_TELL) && !(w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT)) && yc_lead_still(t)) {
            const char *its = j->left.its, *maybe = j->left.maybe;
            char *left = its || maybe ? yb_printf("%s%s%s", its ? its : "", its && maybe ? "\n" : "", maybe ? maybe : "") : NULL;
            yc_lead_order_with(l, w, t, j->told, left, j->left.nits + j->left.nmaybe);
            yc_lead_save(l);
            free(left);
        }
    }
    free(j->folder); free(j->refs); free(j->told); free(j->left.its); free(j->left.maybe);
    free(j);
}

void yc_lead_take_over(yc_lead *l, yc_work *w, yc_thread *t) {
    const yc_thread *was = yc_thread_get(w->was);
    const yc_project *p = yc_project_get(w->project);
    const char *branch, *base;
    if (!was) { yc_lead_order_with(l, w, t, NULL, NULL, 0); return; }   /* deleted: what the item says is what there is */
    taking *j = yb_calloc(1, sizeof *j);
    j->lead = l->id;
    j->work = w->id;
    j->thread = t->id;
    j->was = was->id;
    j->job = yc_lead_job(w);
    if (!w->plain && p && p->path && !yc_lead_works_in(was, &branch, &base)) { j->folder = yb_strdup(p->path); j->refs = yc_checkpoint_prefix(was); }
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .seconds = HAND_SECS }, take_work, take_after, j);
}
