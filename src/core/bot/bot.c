/* Bots' homes (docs/design/bot/bot.md; docs/design/roles/roles.md J7). Since 12-02 a bot is one thing: its definition
 * (persona, agent, model, ceiling, skills, MCP) is a role in roles.json (roles.c); called from another thread it is only
 * that. A record here is its home, made when first wanted: a folder of its own, which is a project of its own, its
 * memory, its automations (auto.c). One home a bot, its name the bot's.
 *
 * Made by a person only (CMD_BOT_CREATE: the window's; no MCP tool makes or changes one). Its folder,
 * <data>/bots/bot-<id>/, is a git repository (checkpoints work; its owner sees in the Git view what each turn changed of
 * it): MEMORY.md (its own), memory/ and skills/, CLAUDE.md ("@AGENTS.md") and AGENTS.md, which ycode writes again
 * before each of its turns (botfiles.c) and git ignores. Asking it is a thread in its project; its threads run as it.
 * The bots from before (a SOUL.md, no role) are moved over at start: SOUL.md read as the background. The records are
 * the loop's; the folder is made and written on the pool. */
#include "core/core_internal.h"
#include "core/agent/roles.h"
#include "core/sched.h"
#include "core/store.h"
#include "core/res.h"
#include "base/util.h"
#include "os/proc.h"
#include "os/trash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SOUL_READ_MAX (1u << 20)    /* SOUL.md, MEMORY.md read for AGENTS.md: larger ones as if empty (botfiles.c cuts) */
#define BOTS_MAX 64                 /* past it: refused, said so */

typedef struct yc_bot {
    int64_t id, project;
    char *name, *folder, *agent, *model, *mode;
    char *role;              /* the bot whose home this is (roles.c); NULL only while an older bot is moved over, or
                                when the roles were full then (it keeps its SOUL.md) */
    bool paused;
    int64_t home_thread;     /* the bot page (docs/design/bot/page.md): its main conversation, 0 none (or deleted since) */
    int64_t carry_from;      /* the one set aside by CMD_BOT_HOME_NEW: its queued messages go to the next (the loop's, not saved) */
    struct yc_bot *next;
} yc_bot;

static yc_bot *bots;

static void bot_free(yc_bot *b) {
    free(b->name); free(b->folder); free(b->agent); free(b->model); free(b->mode); free(b->role);
    free(b);
}

static char *bot_path(const yc_bot *b) { return yc_printf("%s/bots/%s", CORE.data_dir, b->folder); }

static yc_bot *bot_get(int64_t id) {
    for (yc_bot *b = bots; b; b = b->next) if (b->id == id) return b;
    return NULL;
}

static yc_bot *bot_of_project(int64_t project) {
    for (yc_bot *b = bots; b && project > 0; b = b->next) if (b->project == project) return b;
    return NULL;
}

int64_t yc_bot_of_project(int64_t project) { yc_bot *b = bot_of_project(project); return b ? b->id : 0; }
int64_t yc_bot_project(int64_t id) { yc_bot *b = bot_get(id); return b ? b->project : 0; }
bool yc_bot_paused(int64_t id) { yc_bot *b = bot_get(id); return !b || b->paused; }
char *yc_bot_folder(int64_t id) { yc_bot *b = bot_get(id); return b ? bot_path(b) : NULL; }
static const char *agent_of(const yc_bot *b) { const char *a = b->role ? yc_role_agent(b->role) : NULL; return a ? a : b->agent; }
const char *yc_bot_agent(int64_t project) { yc_bot *b = bot_of_project(project); return b ? agent_of(b) : NULL; }
const char *yc_bot_role(int64_t project) { yc_bot *b = bot_of_project(project); return b ? b->role : NULL; }

static void save(const yc_bot *b) {
    yc_bot_row r = { b->id, b->project, b->name, b->folder, b->agent, b->model, b->mode, b->paused, b->role, b->home_thread };
    yc_store_update_bot(&r);
}

static void yc_emit_bot(const yc_bot *b) {
    yc_msg *m = yc_msg_new(EV_BOT);
    m->ver = (uint64_t)b->id;
    m->project = b->project;
    m->s1 = yc_strdup(b->name);
    m->s2 = yc_strdup(agent_of(b));
    m->s3 = bot_path(b);
    m->s4 = yc_strdup(b->role);   /* step 6: its role (to edit it) */
    m->i1 = b->paused;
    int64_t next = yc_autos_next(b->id);
    m->i2 = next > 0 ? (int)(next / 60) : 0;       /* its soonest automation, in minutes (the tray's "next 18:00") */
    int pend = yc_memory_pending(b->id), wait = 0;   /* waiting for the owner: memory lines; its home's threads that ask */
    for (yc_thread *t = CORE.threads; t && b->project > 0; t = t->next) if (t->project == b->project && t->pending) wait++;
    m->i3 = (yc_autos_running(b->id) ? 1 : 0) | (yc_autos_has(b->id) ? 2 : 0) | ((pend > 255 ? 255 : pend) << 8) | ((wait > 255 ? 255 : wait) << 16);
    yc_thread *home = b->home_thread ? yc_thread_get(b->home_thread) : NULL;
    m->thread = home && home->project == b->project ? home->id : 0;
    yc_emit(m);
}

void yc_bot_changed(int64_t id) { yc_bot *b = bot_get(id); if (b) yc_emit_bot(b); }

void yc_bot_pause(int64_t id, bool paused) {   /* CMD_BOT_PAUSE: its triggers off (what falls due meanwhile: caught up or missed after) */
    yc_bot *b = bot_get(id);
    if (!b || b->paused == paused) return;
    b->paused = paused;
    save(b);
    yc_emit_bot(b);
}

void yc_bots_emit(void) { for (yc_bot *b = bots; b; b = b->next) yc_emit_bot(b); }

/* ---- the bot page (docs/design/bot/page.md P1): its main conversation ---- */
yc_thread *yc_bot_home_thread(int64_t id) {
    yc_bot *b = bot_get(id);
    yc_thread *t = b && b->home_thread ? yc_thread_get(b->home_thread) : NULL;
    return t && t->project == b->project ? t : NULL;
}

void yc_bot_home_claim(yc_thread *t) {
    yc_bot *b = t ? bot_of_project(t->project) : NULL;
    if (!b || yc_bot_home_thread(b->id)) return;   /* (one there already: this one is a side conversation) */
    b->home_thread = t->id;
    save(b);
    yc_thread *was = b->carry_from ? yc_thread_get(b->carry_from) : NULL;
    if (was) yc_thread_take_queue(t, was);   /* what the old one had queued goes on in the new one */
    b->carry_from = 0;
    yc_emit_bot(b);
}

void yc_bot_home_new(int64_t id) {
    yc_bot *b = bot_get(id);
    yc_thread *home = b ? yc_bot_home_thread(id) : NULL;
    if (!home) return;
    if (home->status == TH_RUNNING || home->status == TH_STARTING) { yc_toast(YC_T("core-bot-home-busy"), 1); return; }
    b->carry_from = home->id;
    b->home_thread = 0;
    save(b);
    yc_emit_bot(b);
}

void yc_bot_summary_changed(const yc_thread *t) {   /* (its "waiting for you" counts the home's threads that ask) */
    yc_bot *b = t ? bot_of_project(t->project) : NULL;
    if (b) yc_emit_bot(b);
}

void yc_bot_activity_changed(int64_t bot) { yc_res_invalidate((yc_rkey){ RK_BOT_ACTIVITY, bot, 0, NULL }); }

char *yc_bot_activity_extra(int64_t id) { return yc_printf("%lld", (long long)yc_bot_project(id)); }

#define BOT_ACTIVITY_SHOWN 100
YC_RES_COMPUTE(yc_res_bot_activity) {   /* the DB lane */
    (void)root;
    char *json = yc_store_bot_activity_json(key.id, extra ? atoll(extra) : 0, BOT_ACTIVITY_SHOWN, n);
    if (!json) { *err = yc_strdup(YC_T("core-load-failed")); return NULL; }
    return json;
}

int64_t yc_bot_nth(int i) {   /* the i-th bot's id, 0 past the last */
    for (yc_bot *b = bots; b; b = b->next) if (!i--) return b->id;
    return 0;
}

static void on_row(void *u, const yc_bot_row *r) {
    (void)u;
    yc_bot *b = calloc(1, sizeof *b);
    if (!b) abort();
    b->id = r->id;
    b->project = r->project;
    b->name = yc_strdup(r->name);
    b->folder = yc_strdup(r->folder);
    b->agent = yc_strdup(r->agent);
    b->model = yc_strdup(r->model);
    b->mode = yc_strdup(r->mode);
    b->role = yc_strdup(r->role);
    b->paused = r->paused;
    b->home_thread = r->home_thread;
    yc_bot **pp = &bots;
    while (*pp) pp = &(*pp)->next;
    *pp = b;
}

static void follow_name(yc_bot *b) {   /* the home is named after its bot */
    const char *name = b->role ? yc_role_name(b->role) : NULL;
    if (!name || !strcmp(name, b->name)) return;
    yc_replace(&b->name, name);
    save(b);
    if (b->project > 0) yc_project_rename(b->project, name);
}

/* J7, an older bot moved over: its SOUL.md read on the pool, then its role made (the background SOUL.md's text) */
typedef struct { int64_t id; char *path; char *soul; } move_job;

static char *read_text(const char *dir, const char *name, size_t *n);

static void move_work(void *u) {
    move_job *j = u;
    size_t n = 0;
    j->soul = read_text(j->path, "SOUL.md", &n);
    if (j->soul && (memchr(j->soul, 0, n) || n > YC_ROLE_BG_MAX)) {   /* (NULs out; past the most a background holds: cut) */
        size_t k = 0;
        for (size_t i = 0; i < n && k < YC_ROLE_BG_MAX; i++) if (j->soul[i]) j->soul[k++] = j->soul[i];
        while (k && ((unsigned char)j->soul[k] & 0xC0) == 0x80) k--;
        j->soul[k] = 0;
    }
}

static void move_after(void *u, bool ran) {
    move_job *j = u;
    yc_bot *b = bot_get(j->id);
    if (b && ran && !b->role) {
        b->role = yc_role_for_bot(b->name, b->agent, j->soul, true);
        if (b->role) { save(b); follow_name(b); yc_emit_bot(b); }
        else yc_toast(YC_T("core-bot-not-moved"), 2);   /* (the roles full: it keeps its SOUL.md) */
    }
    free(j->path); free(j->soul);
    free(j);
}

static void move_over(yc_bot *b) {
    move_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->id = b->id;
    j->path = bot_path(b);
    char *key = yc_printf("bot:%lld", (long long)b->id);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YC_TASK_KEEP, .serial = key }, move_work, move_after, j);
    free(key);
}

/* at start, after the projects and the roles: a bot whose folder was never made (quit while it was) has no project and
 * goes, the others' projects put on <data>/bots/<folder> (the path saved may be an older data folder's); the older ones
 * are moved over (J7): a role for one with none (or whose role is gone from roles.json), the
 * " (bot)" its role was made with taken off, the home named after its bot */
void yc_bots_load(void) {
    yc_store_load_bots(on_row, NULL);
    for (yc_bot **pp = &bots; *pp;) {
        yc_bot *b = *pp;
        if (b->project > 0 && yc_project_get(b->project)) {
            char *home = bot_path(b);   /* its folder is <data>/bots/<folder>: the data folder moved (12-03), it follows */
            yc_project_move(b->project, home);
            free(home);
            pp = &b->next;
            continue;
        }
        yc_store_delete_bot(b->id);
        *pp = b->next;
        bot_free(b);
    }
    for (yc_bot *b = bots; b; b = b->next) {
        if (b->role && !yc_role_name(b->role)) { free(b->role); b->role = NULL; save(b); }
        if (!b->role) { move_over(b); continue; }
        char *suffixed = yc_printf("%s (bot)", b->name);
        if (!strcmp(yc_role_name(b->role), suffixed)) yc_role_rename(b->role, b->name);   /* (another of that name: kept) */
        free(suffixed);
        follow_name(b);
    }
}

void yc_bot_role_changed(const char *role) {
    for (yc_bot *b = bots; b && role; b = b->next)
        if (b->role && !strcmp(b->role, role)) { follow_name(b); yc_emit_bot(b); if (b->project > 0) yc_bot_threads_follow(b->project, role); }
}

void yc_bot_role_gone(const char *role) {
    for (yc_bot *b = bots; b && role; b = b->next)
        if (b->role && !strcmp(b->role, role)) { yc_bot_delete(b->id); return; }
}

/* ---- made: the folder and its files, git init and a first commit (the pool), then its project (the loop) ---- */
typedef struct { int64_t id; char *path, *name, *soul; bool ok, by_role; char err[256]; } make_job;

static bool put(const char *dir, const char *name, const char *text, bool keep) {   /* keep: one there already stays */
    char *path = yc_printf("%s/%s", dir, name);
    bool ok = (keep && yc_file_exists(path)) || yc_write_atomic(path, text, strlen(text));
    free(path);
    return ok;
}

static void make_work(void *u) {
    make_job *j = u;
    char *memory = yc_printf("%s/memory", j->path), *skills = yc_printf("%s/skills", j->path);
    j->ok = yc_mkdirs(j->path) && yc_mkdirs(memory) && yc_mkdirs(skills);
    free(memory);
    free(skills);
    char *agents = j->ok ? yc_bot_agents_md_ex(j->name, j->by_role, j->soul, strlen(j->soul), "", 0) : NULL;
    j->ok = j->ok && (j->by_role || put(j->path, "SOUL.md", j->soul, false)) && put(j->path, "MEMORY.md", "", true) &&
            put(j->path, "CLAUDE.md", "@AGENTS.md\n", false) && put(j->path, ".gitignore", "AGENTS.md\n", false) &&
            put(j->path, "AGENTS.md", agents, false);
    free(agents);
    if (!j->ok) { snprintf(j->err, sizeof j->err, "%s", j->path); return; }
    char *init[] = { "git", "init", "-q", NULL };
    char *add[] = { "git", "add", "-A", NULL };
    char *commit[] = { "git", "-c", "user.name=ycode", "-c", "user.email=ycode@localhost", "-c", "commit.gpgsign=false",
                       "commit", "-q", "-m", "A new bot", NULL };
    char *out = NULL;
    int rc = yc_run(j->path, init, NULL, &out, 4096);
    if (rc == 0) { free(out); out = NULL; rc = yc_run(j->path, add, NULL, &out, 4096); }
    if (rc == 0) { free(out); out = NULL; rc = yc_run(j->path, commit, NULL, &out, 4096); }
    if (rc != 0) { j->ok = false; snprintf(j->err, sizeof j->err, "%s", out && *out ? out : "git"); }
    free(out);
}

static void make_after(void *u, bool ran) {
    make_job *j = u;
    yc_bot *b = bot_get(j->id);
    if (b && ran && j->ok) {
        yc_project *p = yc_add_project_named(j->path, b->name);
        b->project = p ? p->id : 0;
        save(b);
        yc_emit_bot(b);
    } else if (b) {   /* not made: the record goes, the reason said */
        char *why = yc_t("core-bot-not-made", j->err[0] ? j->err : "?", NULL);
        yc_toast(why, 2);
        free(why);
        for (yc_bot **pp = &bots; *pp; pp = &(*pp)->next)
            if (*pp == b) { *pp = b->next; break; }
        yc_store_delete_bot(b->id);
        yc_msg *g = yc_msg_new(EV_BOT_GONE);
        g->ver = (uint64_t)b->id;
        yc_emit(g);
        bot_free(b);
    }
    free(j->path); free(j->name); free(j->soul);
    free(j);
}

/* CMD_BOT_CREATE: a new bot with its home ("New bot…": name, agent, persona), or (role) a home for a bot there already */
void yc_bot_create(const char *name, const char *agent, const char *persona, const char *role) {
    int n = 0;
    for (yc_bot *b = bots; b; b = b->next) {
        if (role && b->role && !strcmp(b->role, role)) { yc_toast(YC_T("core-bot-has-home"), 2); return; }
        n++;
    }
    if (n >= BOTS_MAX) { yc_toast(YC_T("core-bot-too-many"), 2); return; }
    char *rid = NULL;
    if (role) {   /* J7: its name and agent its own */
        name = yc_role_name(role);
        if (!name) { yc_toast(YC_T("core-bot-gone"), 2); return; }
        agent = yc_role_agent(role);
        if (!agent || !yc_agent_find(agent)) { yc_toast(YC_T("core-bot-no-agent"), 2); return; }
        rid = yc_strdup(role);
    } else {
        if (!yc_bot_name_ok(name)) { yc_toast(YC_T("core-bot-bad-name"), 2); return; }
        if (yc_role_named(name)) { yc_toast(YC_T("core-bot-name-taken"), 2); return; }   /* (a bot's name is @'s word) */
        if (!agent || !yc_agent_find(agent)) { yc_toast(YC_T("core-bot-no-agent"), 2); return; }
        rid = yc_role_for_bot(name, agent, persona, false);
        if (!rid) { yc_toast(YC_T("core-role-too-many"), 2); return; }
    }
    yc_bot *b = calloc(1, sizeof *b);
    if (!b) abort();
    b->id = yc_store_add_bot(name, agent);
    b->name = yc_strdup(name);
    b->agent = yc_strdup(agent);   /* (the column kept for the older builds; the bot's own is its role's) */
    b->folder = yc_printf("bot-%lld", (long long)b->id);
    b->role = rid;
    save(b);
    yc_bot **pp = &bots;
    while (*pp) pp = &(*pp)->next;
    *pp = b;
    yc_emit_bot(b);   /* (project 0: being made) */
    make_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->id = b->id;
    j->path = bot_path(b);
    j->name = yc_strdup(name);
    j->soul = yc_strdup("");
    j->by_role = true;   /* (who it is: its role's background, the system prompt; no SOUL.md) */
    char *key = yc_printf("bot:%lld", (long long)b->id);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = key }, make_work, make_after, j);
    free(key);
}

/* ---- deleted: its record and project (its threads with it) at once, its folder to the trash on the pool ---- */
typedef struct { char *path; } trash_job;

static void trash_work(void *u) {
    trash_job *j = u;
    char err[256];
    if (yc_file_exists(j->path) && yc_trash(j->path, err, sizeof err) != 0) fprintf(stderr, "ycode: a bot's folder not trashed: %s\n", err);
}

static void trash_after(void *u, bool ran) {
    (void)ran;
    trash_job *j = u;
    free(j->path);
    free(j);
}

void yc_bot_delete(int64_t id) {
    yc_bot *b = bot_get(id);   /* one being made too: its folder's job and the trash's share a serial key, in order */
    if (!b) return;
    for (yc_bot **pp = &bots; *pp; pp = &(*pp)->next)
        if (*pp == b) { *pp = b->next; break; }
    yc_store_delete_bot(b->id);
    yc_autos_forget_bot(b->id);
    yc_memory_forget_bot(b->id);
    if (b->project > 0) yc_remove_project(b->project);
    yc_msg *g = yc_msg_new(EV_BOT_GONE);
    g->ver = (uint64_t)b->id;
    yc_emit(g);
    trash_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = bot_path(b);
    char *key = yc_printf("bot:%lld", (long long)b->id);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YC_TASK_KEEP, .serial = key }, trash_work, trash_after, j);
    free(key);
    bot_free(b);
}

/* ---- before each turn of a thread in a bot's folder: AGENTS.md again, with SOUL.md and MEMORY.md as they are now ---- */
typedef struct { int64_t thread; char *path, *name; bool by_role; void (*go)(int64_t thread, void *u); void *u; } prep_job;

static char *read_text(const char *dir, const char *name, size_t *n) {
    char *path = yc_printf("%s/%s", dir, name);
    char *all = yc_read_file(path, SOUL_READ_MAX, n);
    free(path);
    if (!all) *n = 0;
    return all;
}

static void prep_work(void *u) {
    prep_job *j = u;
    size_t sn = 0, mn = 0;
    char *soul = j->by_role ? NULL : read_text(j->path, "SOUL.md", &sn), *memory = read_text(j->path, "MEMORY.md", &mn);
    char *text = yc_bot_agents_md_ex(j->name, j->by_role, soul, sn, memory, mn);
    char *path = yc_printf("%s/AGENTS.md", j->path);
    size_t have_n = 0;
    char *have = yc_read_file(path, SOUL_READ_MAX * 2, &have_n);
    if (!have || have_n != strlen(text) || memcmp(have, text, have_n)) yc_write_atomic(path, text, strlen(text));   /* (the same: not touched) */
    free(have);
    free(path);
    free(text);
    free(soul);
    free(memory);
}

static void prep_after(void *u, bool ran) {
    (void)ran;   /* not run (quitting): the turn goes on, with the file as it was */
    prep_job *j = u;
    j->go(j->thread, j->u);
    free(j->path); free(j->name);
    free(j);
}

bool yc_bot_before_turn(yc_thread *t, void (*go)(int64_t thread, void *u), void *u) {
    yc_bot *b = t->worktree ? NULL : bot_of_project(t->project);
    if (!b) return false;
    prep_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    j->path = bot_path(b);
    j->name = yc_strdup(b->name);
    j->by_role = b->role != NULL && yc_role_name(b->role) != NULL;   /* (its role deleted since: as an older bot) */
    j->go = go;
    j->u = u;
    yc_memory_before_turn(t, b->id);   /* (first, on the same key: the owner's changes taken, then AGENTS.md written) */
    char *key = yc_printf("bot:%lld", (long long)b->id);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = key }, prep_work, prep_after, j);
    free(key);
    return true;
}

void yc_bots_free(void) {
    while (bots) { yc_bot *b = bots; bots = b->next; bot_free(b); }
}
