/* The project groups: their members, their folders, the commands (group.h). A group is a project with yc_project.group set
 * (projects.kind 1); its members are rows of group_members, kept in their order. One taken off the project list stays a
 * member, shown as gone, and is one again when it is added again. The group's folder, <data>/groups/group-<n>/, is a git
 * repository (checkpoints work) with an AGENTS.md of the person's to add to; the rules themselves go with each session's
 * instructions (yc_group_brief), so that they are this version's. */
#include "core/group/group.h"
#include "core/core_internal.h"
#include "core/agent/errand.h"
#include "core/agent/intro.h"
#include "core/git/turnfolders.h"
#include "core/lead/leads.h"
#include "core/lanes.h"
#include "core/store.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/proc.h"
#include "os/sched.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define FOLDER_TRIES 100       /* "group-<n>", then the next; past it: not made, said so */

typedef struct { int64_t id; char *name; } member;   /* its name: said when it is gone from the list */
typedef struct group { int64_t id; member m[YC_GROUP_MEMBERS]; int n; struct group *next; } group;

static group *all;
static int making;             /* folders being made */
static yc_group_stats ST;

static group *find(int64_t id) {
    for (group *g = all; g; g = g->next) if (g->id == id) return g;
    return NULL;
}

bool yc_group_is(int64_t project) { const yc_project *p = yc_project_get(project); return p && p->group; }

static int at(const group *g, int64_t project) {
    for (int i = 0; g && i < g->n; i++) if (g->m[i].id == project) return i;
    return -1;
}

bool yc_group_has(int64_t id, int64_t project) { return yc_project_get(project) && at(find(id), project) >= 0; }

int yc_group_members(int64_t id, int64_t *out) {
    const group *g = find(id);
    int n = 0;
    for (int i = 0; g && i < g->n; i++) if (yc_project_get(g->m[i].id)) out[n++] = g->m[i].id;
    return n;
}

static void clear(group *g) { while (g->n) free(g->m[--g->n].name); }

static group *make(int64_t id) {
    group *g = calloc(1, sizeof *g);
    if (!g) abort();
    g->id = id;
    group **p = &all;
    while (*p) p = &(*p)->next;
    return *p = g;
}

static void loaded(void *u, int64_t id, int64_t project, const char *name) {
    (void)u;
    group *g = find(id);
    if (g && g->n < YC_GROUP_MEMBERS) g->m[g->n++] = (member){ project, yb_strdup(name ? name : "") };
}

static char *groups_dir(const char *folder) { return yb_printf("%s/groups/%s", CORE.data_dir, folder); }

void yc_groups_load(void) {
    for (yc_project *p = CORE.projects; p; p = p->next) if (p->group) make(p->id);
    yc_store_load_groups(loaded, NULL);
    for (group *g = all; g; g = g->next) {   /* (the data folder moved: its folders with it) */
        yc_project *p = yc_project_get(g->id);
        char *now = groups_dir(yb_basename(p->path));
        yc_project_move(p->id, now);
        free(now);
    }
}

void yc_groups_free(void) { while (all) { group *g = all; all = g->next; clear(g); free(g); } }

static void emit(const group *g) {   /* EV_GROUP: a line a member, "id \t name" */
    yb_buf b = { 0 };
    for (int i = 0; i < g->n; i++) {
        char id[32];
        yb_buf_append(&b, id, (size_t)yb_snprintf(id, sizeof id, "%lld\t", (long long)g->m[i].id));
        const yc_project *p = yc_project_get(g->m[i].id);
        for (const char *c = p && p->name ? p->name : g->m[i].name; *c; c++) yb_buf_append(&b, (unsigned char)*c < 0x20 ? " " : c, 1);
        yb_buf_append(&b, "\n", 1);
    }
    yc_msg *m = yc_msg_new(EV_GROUP);
    m->project = g->id;
    m->nblob = b.len;
    m->blob = b.len ? yb_buf_take(&b) : NULL;
    if (!m->blob) yb_buf_free(&b);
    yc_emit(m);
}

void yc_groups_emit(void) { for (const group *g = all; g; g = g->next) emit(g); }

static void done(int seq, int64_t id, int why, const char *text) {
    if (why != YC_GROUP_OK) ST.refused++;
    yc_msg *m = yc_msg_new(EV_GROUP_DONE);
    m->seq = seq;
    m->project = id;
    m->i1 = why;
    m->s1 = yb_strdup(text);
    yc_emit(m);
}

/* the members named (a JSON array of ids): each a project on the list, no group, no bot's folder, once; how many. Of `was` those
 * gone from the list are kept where they are named. -1: more than there may be */
static int members_of(const char *json, const group *was, int64_t out[YC_GROUP_MEMBERS]) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    size_t i, max;
    yyjson_val *v;
    int n = 0;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, max, v) {
        int64_t id = yyjson_is_int(v) ? yyjson_get_sint(v) : 0;
        const yc_project *p = yc_project_get(id);
        bool ok = p ? !p->group && !yc_bot_of_project(id) : at(was, id) >= 0;
        for (int k = 0; k < n && ok; k++) ok = out[k] != id;
        if (!ok) continue;
        if (n == YC_GROUP_MEMBERS) { n = -1; break; }
        out[n++] = id;
    }
    yyjson_doc_free(d);
    return n;
}

static void set_members(group *g, const int64_t *ids, int n) {
    member now[YC_GROUP_MEMBERS];
    for (int i = 0; i < n; i++) {
        const yc_project *p = yc_project_get(ids[i]);
        int k = at(g, ids[i]);
        now[i] = (member){ ids[i], yb_strdup(p && p->name ? p->name : k >= 0 ? g->m[k].name : "") };
    }
    clear(g);
    memcpy(g->m, now, sizeof *now * (size_t)n);
    g->n = n;
    yc_store_group_members(g->id, ids, n);
    for (int i = 0; i < n; i++) yc_intro_use(ids[i]);   /* IN3: what each is, written when nobody has */
}

/* ---- made: its folder (the pool), then its project ---- */

typedef struct { int seq, n; int64_t space, ids[YC_GROUP_MEMBERS]; char *name, *path; bool ok; char err[256]; } make_job;

static bool put(const char *dir, const char *name, const char *text) {
    char *path = yb_printf("%s/%s", dir, name);
    bool ok = yb_fs_write_atomic(path, text, strlen(text), YB_FS_FILE_SHARED, NULL);
    free(path);
    return ok;
}

static void make_work(void *u) {
    make_job *j = u;
    static const char AGENTS[] =
        "# About this folder\n\n"
        "This is a project group's own folder in YCode. The code is in its member projects, which YCode names to each session here.\n\n"
        "Write below what everyone working on the product should know: what it is as a whole, how its parts are run together, the order "
        "they are released in. YCode does not change this file.\n";
    for (int k = 2; yb_fs_exists(j->path) && k <= FOLDER_TRIES; k++) {   /* (one left from a group deleted, on its way to the trash) */
        char *base = yb_strdup(j->path), *dash = k > 2 ? strrchr(base, '-') : NULL;
        if (dash) *dash = 0;
        free(j->path);
        j->path = yb_printf("%s-%d", base, k);
        free(base);
    }
    int why = 0;
    if (yb_fs_exists(j->path) || !yb_fs_mkdirs(j->path, YB_FS_SHARED, &why)) { yb_snprintf(j->err, sizeof j->err, "%s: %s", j->path, why ? yb_fs_err_text(why) : "exists"); return; }
    if (!put(j->path, "AGENTS.md", AGENTS) || !put(j->path, "CLAUDE.md", "@AGENTS.md\n")) { yb_snprintf(j->err, sizeof j->err, "%s", j->path); return; }
    char *init[] = { "git", "init", "-q", NULL }, *add[] = { "git", "add", "-A", NULL };
    char *commit[] = { "git", "-c", "user.name=ycode", "-c", "user.email=ycode@localhost", "-c", "commit.gpgsign=false", "commit", "-q", "-m", "A new project group", NULL };
    char **run[] = { init, add, commit };
    j->ok = true;
    for (int k = 0; k < 3 && j->ok; k++) {
        char *out = NULL;
        if (yb_run(j->path, run[k], NULL, &out, 4096) != 0) { j->ok = false; yb_snprintf(j->err, sizeof j->err, "%s", out && *out ? out : "git"); }
        free(out);
    }
}

static void make_after(void *u, bool ran) {
    make_job *j = u;
    making--;
    yc_project *p = ran && j->ok ? yc_add_project_named(j->path, j->name) : NULL;
    if (p) {
        p->group = true;
        yc_store_begin();
        yc_store_project_group(p->id);
        if (j->space && yc_space_known(j->space)) yc_project_into_space(p, j->space);
        group *g = make(p->id);
        set_members(g, j->ids, j->n);
        yc_store_commit();
        yc_emit_project(p);   /* (told as one now) */
        emit(g);
        ST.made++;
        done(j->seq, p->id, YC_GROUP_OK, NULL);
    } else {
        ST.failed++;
        done(j->seq, 0, YC_GROUP_FAILED, j->err);
    }
    free(j->name); free(j->path);
    free(j);
}

static void make_one(int seq, char *name, const int64_t *ids, int n, int64_t space) {   /* name taken */
    make_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->seq = seq;
    j->name = name;
    j->space = space;
    j->n = n;
    memcpy(j->ids, ids, sizeof *ids * (size_t)n);
    for (int k = 1; !j->path; k++) {   /* a path no project's row has, a deleted one's too (before the purge) */
        char folder[32];
        yb_snprintf(folder, sizeof folder, "group-%d", k);
        char *path = groups_dir(folder);
        if (yc_store_project_path_taken(path)) free(path); else j->path = path;
    }
    making++;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "groups" }, make_work, make_after, j);
}

void yc_group_cmd(const yc_msg *m) {
    int64_t ids[YC_GROUP_MEMBERS];
    group *g = find(m->project);
    if (m->i1 != YC_GROUP_NEW && !g) { done(m->seq, m->project, YC_GROUP_GONE, NULL); return; }
    int n = members_of(m->s2, g, ids);
    if (n <= 0) { done(m->seq, m->project, n ? YC_GROUP_MANY : YC_GROUP_NONE, NULL); return; }
    if (m->i1 == YC_GROUP_SET) {
        char *name = m->s1 ? yc_name_clean(m->s1) : NULL;
        if (m->s1 && !name) { done(m->seq, g->id, YC_GROUP_BAD_NAME, NULL); return; }
        yc_store_begin();
        if (name) yc_project_rename(g->id, name);
        free(name);
        set_members(g, ids, n);
        yc_store_commit();
        emit(g);
        done(m->seq, g->id, YC_GROUP_OK, NULL);
        return;
    }
    int have = making;
    for (const group *x = all; x; x = x->next) have++;
    char *name = m->i1 == YC_GROUP_NEW ? yc_name_clean(m->s1) : NULL;
    if (!name) { done(m->seq, 0, YC_GROUP_BAD_NAME, NULL); return; }
    if (have >= YC_GROUPS_MAX) { free(name); done(m->seq, 0, YC_GROUP_FULL, NULL); return; }
    make_one(m->seq, name, ids, n, (int64_t)m->ver);
}

bool yc_group_delete(int64_t project) {
    for (group **p = &all; *p; p = &(*p)->next) {
        if ((*p)->id != project) continue;
        group *g = *p;
        char *folder = yb_strdup(yc_project_get(project)->path);
        *p = g->next;
        clear(g);
        free(g);
        for (yc_thread *t = CORE.threads; t; t = t->next) if (t->project == project && !t->parent) yc_turns_drop(t);   /* (what it kept in its members' repositories) */
        yc_remove_project(project, false);
        yc_folder_to_trash(folder, "groups");
        return true;
    }
    return false;
}

/* ---- what its conversations are told ---- */

static group *of_thread(const yc_thread *t) { return t && !t->parent && !t->worktree ? find(t->project) : NULL; }

static int told(const group *g, yc_group_member out[YC_GROUP_MEMBERS]) {
    for (int i = 0; i < g->n; i++) {
        const yc_project *p = yc_project_get(g->m[i].id);
        out[i] = (yc_group_member){ g->m[i].id, p ? p->name : g->m[i].name, p ? p->path : NULL, p ? yc_intro_what(p->id) : NULL };
    }
    return g->n;
}

char *yc_group_brief(yc_thread *t) {
    const group *g = of_thread(t);
    if (!g) return NULL;
    yc_group_member m[YC_GROUP_MEMBERS];
    int n = told(g, m);
    const yc_project *p = yc_project_get(g->id);
    char *text = yc_group_brief_text(p->name, p->path, m, n, yc_errand_can(), yc_lead_keeps(t));
    for (int i = 0; i < n; i++) if (m[i].path) yc_intro_use(m[i].id);   /* (out of date, or never written: for the next one) */
    return text;
}

char *yc_group_told(const yc_thread *t) {
    const group *g = of_thread(t);
    if (!g) return NULL;
    yc_group_member m[YC_GROUP_MEMBERS];
    return yc_group_list_text(m, told(g, m), false);
}

char *yc_group_news(yc_thread *t, bool changed) {
    const group *g = of_thread(t);
    if (!g) return NULL;
    yc_group_member m[YC_GROUP_MEMBERS];
    char *what = changed ? yc_group_list_text(m, told(g, m), true) : yc_group_brief(t);
    char *out = yb_printf(changed ? "[ycode: the members of this project group changed. They are now:\n%s]\n\n" : "[ycode: this conversation works on a project group, as it is now:\n\n%s]\n\n", what);
    free(what);
    ST.told++;
    return out;
}

char *yc_group_mentions(yc_thread *t, const char *text) {
    const group *g = text && strchr(text, '@') ? of_thread(t) : NULL;
    if (!g) return NULL;
    yc_group_member m[YC_GROUP_MEMBERS];
    return yc_group_mentions_text(text, m, told(g, m));
}

void yc_group_get_stats(yc_group_stats *out) {
    *out = ST;
    out->groups = out->members = 0;
    for (const group *g = all; g; g = g->next) { out->groups++; out->members += g->n; }
}
