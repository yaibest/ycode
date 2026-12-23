/* intro.h: the projects' intros, kept, looked at, written (docs/design/group/intro.md IN2-IN5). The text side: introtext.c. */
#include "core/core_internal.h"
#include "core/agent/intro.h"
#include "core/agent/introtext.h"
#include "core/group/group.h"
#include "core/lanes.h"
#include "core/mcp/mcp.h"
#include "core/res.h"
#include "core/store.h"
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define LIST_MAX (4u << 20)     /* bytes of a repository's list of files; past it its start */
#define WALK_FILES 5000         /* a folder that is no repository: files looked at, and how deep */
#define WALK_DEEP 4
#define SECONDS 30.0            /* git's, for the list */
#define OUT_MAX (24u << 10)     /* an answer's bytes */
#define TRIES 2                 /* an answer that is not six lines: asked once more */

enum { IDLE, WAITING, READING, ASKING, SETTLING };

typedef struct intro {
    int64_t project;
    yc_intro_card c;
    char *readme;               /* its README's first sentence, till a card says better */
    bool readme_seen;           /* looked for (readme NULL: there is none) */
    bool stale;                 /* what it was written from has changed */
    bool looking;               /* being looked at now */
    double looked;              /* yb_now, 0 never */
    int64_t tried;              /* the last time it was written, or tried, by itself; seconds since 1970 */
    int state, tries;
    uint64_t gen;               /* the writing going on: what comes back of another is not taken */
    uint64_t job;
    char lang[24];              /* to write it in */
    char *error;                /* why the last writing failed */
    double queued;
    struct intro *next;
} intro;

static intro *all;
static uint64_t gens;
static bool readmes_out;        /* the READMEs being read */
static yc_intro_stats ST;

static intro *find(int64_t project) {
    for (intro *i = all; i; i = i->next) if (i->project == project) return i;
    return NULL;
}

static intro *of(int64_t project) {   /* made when there is none; NULL: not a project that has one (gone, a bot's folder) */
    intro *i = find(project);
    if (i) return i;
    if (!yc_project_get(project) || yc_bot_of_project(project) || yc_group_is(project)) return NULL;
    i = calloc(1, sizeof *i);
    if (!i) abort();
    i->project = project;
    i->next = all;
    return all = i;
}

static void changed(const intro *i) {
    yc_res_invalidate((yc_rkey){ RK_INTRO, i->project, 0, NULL });
    yc_res_invalidate((yc_rkey){ RK_INTROS, 0, 0, NULL });
}

static void keep(intro *i) {
    char *json = yc_intro_card_json(&i->c);
    yc_store_put_intro(i->project, json);
    free(json);
}

static void loaded(void *u, int64_t project, const char *json) {
    (void)u;
    intro *i = json && !find(project) ? of(project) : NULL;   /* (bots are read after this: a bot's folder has none kept) */
    if (i && yc_intro_card_read(json, strlen(json), &i->c)) i->tried = i->c.written;
}

void yc_intros_load(int64_t project) { yc_store_load_intros(project, loaded, NULL); }

typedef struct work work;
static void work_free(work *w);
static int64_t project_of(const work *w);
static work *gathered;   /* of the one being written, till its answer is settled */
static void drop_gathered(const intro *i) { if (gathered && project_of(gathered) == i->project) { work_free(gathered); gathered = NULL; } }

static void free_one(intro *i) {
    if (i->job) yc_textjob_cancel(i->job);
    drop_gathered(i);
    yc_intro_card_free(&i->c);
    free(i->readme); free(i->error);
    free(i);
}

static void next_one(void);

void yc_intro_project_gone(int64_t project) {   /* (its row goes with the project's; one set aside keeps it) */
    for (intro **p = &all; *p; p = &(*p)->next)
        if ((*p)->project == project) { intro *i = *p; *p = i->next; free_one(i); break; }
    next_one();
}

void yc_intros_shutdown(void) {
    while (all) { intro *i = all; all = i->next; i->job = 0; free_one(i); }   /* (the text jobs are over already) */
}

bool yc_intro_known(int64_t project) { const intro *i = find(project); return i && yc_intro_card_any(&i->c); }

const char *yc_intro_what(int64_t project) {
    const intro *i = find(project);
    return !i ? NULL : i->c.text[YC_INTRO_WHAT] && *i->c.text[YC_INTRO_WHAT] ? i->c.text[YC_INTRO_WHAT] : i->readme;
}

char *yc_intro_brief(int64_t project) {
    const intro *i = find(project);
    const yc_project *p = yc_project_get(project);
    return i && p ? yc_intro_card_text(&i->c, p->name ? p->name : "") : NULL;
}

/* ---- what is gathered of a repository (on the pool) ---- */

struct work {
    int64_t project;
    uint64_t gen;               /* 0: only looked at */
    char *root;
    char *files;                /* its list */
    size_t nfiles;
    char *text, *sources, *readme;
    uint64_t hash;
    /* an answer settled: */
    char *answer;
    size_t nanswer;
    char *line[YC_INTRO_LINES];
    int got, dropped;
};
static int64_t project_of(const work *w) { return w->project; }

static void work_free(work *w) {
    free(w->root); free(w->files); free(w->text); free(w->sources); free(w->readme); free(w->answer);
    for (int i = 0; i < YC_INTRO_LINES; i++) free(w->line[i]);
    free(w);
}

static char *head_of(const char *root, const char *rel, size_t nrel, size_t cap, size_t *n) {   /* a file's start, at a character; NULL: not one, or not text */
    char *path = yb_printf("%s/%.*s", root, (int)nrel, rel);
    FILE *f = yb_fs_kind_of(path, false) == YB_FS_FILE ? fopen(path, "rb") : NULL;   /* (a link is not followed: it may lead out) */
    free(path);
    if (!f) return NULL;
    char *b = malloc(cap + 1);
    if (!b) abort();
    size_t got = fread(b, 1, cap, f);
    fclose(f);
    if (memchr(b, 0, got)) { free(b); return NULL; }
    if (got == cap) got = yb_utf8_trim(b, got);
    b[got] = 0;
    *n = got;
    return b;
}

static void walk(const char *root, const char *rel, int depth, yb_buf *b, int *files) {   /* no repository: its files, a few levels */
    static const char *const NOT[] = { "node_modules", "build", "dist", "target", "vendor", "venv", "__pycache__", "Pods" };
    char *dir = *rel ? yb_printf("%s/%s", root, rel) : yb_strdup(root);
    uv_fs_t req;
    int r = uv_fs_scandir(NULL, &req, dir, 0, NULL);
    free(dir);
    uv_dirent_t e;
    while (r >= 0 && *files < WALK_FILES && !yb_cancel_is_set(yb_run_limits_now().cancel) && uv_fs_scandir_next(&req, &e) != UV_EOF) {
        char *path = *rel ? yb_printf("%s/%s", rel, e.name) : yb_strdup(e.name);
        bool skip = e.name[0] == '.' && e.type == UV_DIRENT_DIR;
        for (size_t k = 0; k < sizeof NOT / sizeof NOT[0] && !skip; k++) skip = e.type == UV_DIRENT_DIR && !strcmp(e.name, NOT[k]);
        if (e.type == UV_DIRENT_FILE && !strchr(path, '\n')) { yb_buf_puts(b, path); yb_buf_append(b, "\n", 1); ++*files; }
        else if (e.type == UV_DIRENT_DIR && !skip && depth < WALK_DEEP) walk(root, path, depth + 1, b, files);
        free(path);
    }
    uv_fs_req_cleanup(&req);
}

static void list_files(work *w) {
    bool cut = false;
    char *with[] = { "git", "ls-files", "--recurse-submodules", NULL }, *without[] = { "git", "ls-files", NULL };
    yb_run_limits was = yb_run_limit(SECONDS, yb_run_limits_now().cancel);
    int rc = yb_run_bytes_head(w->root, with, &w->files, &w->nfiles, LIST_MAX, &cut);
    if (rc) { free(w->files); w->files = NULL; w->nfiles = 0; rc = yb_run_bytes_head(w->root, without, &w->files, &w->nfiles, LIST_MAX, &cut); }
    yb_run_limit_restore(was);
    if (rc || !w->files || !w->nfiles) {
        free(w->files);
        yb_buf b = { 0 };
        int n = 0;
        walk(w->root, "", 0, &b, &n);
        w->nfiles = b.len;
        w->files = yb_buf_take(&b);
    }
}

static void gather(work *w) {
    list_files(w);
    yc_intro_src src[YC_INTRO_SOURCES];
    int n = yc_intro_pick(w->files ? w->files : "", w->nfiles, src);
    yb_buf b = { 0 }, from = { 0 };
    char *dirs = yc_intro_folders(w->files ? w->files : "", w->nfiles);
    yb_buf_puts(&b, "== files ==\n");
    yb_buf_puts(&b, dirs);
    free(dirs);
    size_t read = 0, docs = 0;
    for (int i = 0; i < n && read < YC_INTRO_READ; i++) {
        if (src[i].more && docs > 2048) continue;   /* (it says enough about itself) */
        size_t k = 0, room = YC_INTRO_READ - read;
        char *s = head_of(w->root, src[i].path, src[i].n, (size_t)src[i].cap < room ? (size_t)src[i].cap : room, &k);
        if (!s) continue;
        read += k;
        if (src[i].doc) docs += k;
        if (src[i].doc && !w->readme && !strncasecmp(src[i].path, "readme", 6)) w->readme = yc_intro_first_sentence(s, k);
        w->hash = yc_intro_hash(yc_intro_hash(w->hash, src[i].path, src[i].n), s, k);
        char *head = yb_printf("\n== %.*s ==\n", (int)src[i].n, src[i].path);
        yb_buf_puts(&b, head);
        free(head);
        yb_buf_append(&b, s, k);
        if (k == (size_t)src[i].cap) yb_buf_puts(&b, "\n[...]");
        yb_buf_puts(&b, "\n");
        if (from.len) yb_buf_append(&from, "\n", 1);
        yb_buf_append(&from, src[i].path, src[i].n);
        free(s);
    }
    if (!w->hash) w->hash = yc_intro_hash(0, w->files ? w->files : "", w->nfiles);   /* (nothing to read: its names) */
    yb_buf_append(&b, "", 1);
    w->text = yb_buf_take(&b);
    yb_buf_append(&from, "", 1);
    w->sources = yb_buf_take(&from);
}

static void gather_work(void *u) { gather(u); }

/* ---- looked at: out of date? ---- */

static bool write_one(intro *i, const char *lang);
static bool by_itself(void) { return yc_setting_bool("intros.auto", true); }

static void language(char *out, size_t cap) {   /* the one chosen for the interface, else the last one an intro was asked in, else "" the repository's own */
    char set[24] = "";
    if (yc_setting_str("ui.language", set, sizeof set) && set[0] && strcmp(set, "auto")) { yb_snprintf(out, cap, "%s", set); return; }
    const intro *last = NULL;
    for (const intro *i = all; i; i = i->next) if (i->c.written && i->c.lang[0] && (!last || i->c.written > last->c.written)) last = i;
    yb_snprintf(out, cap, "%s", last ? last->c.lang : "");
}

static void looked(void *u, bool ran) {
    work *w = u;
    intro *i = find(w->project);
    if (i && i->looking) {
        i->looking = false;
        if (ran) {
            i->looked = yb_now();
            i->readme_seen = true;
            char *had = i->readme;
            i->readme = w->readme;
            w->readme = NULL;
            bool was = i->stale, other = (i->readme != NULL) != (had != NULL) || (had && strcmp(had, i->readme));
            free(had);
            i->stale = i->c.written && w->hash != i->c.hash;
            if (i->stale && !was) ST.stale++;
            if (i->stale != was || other) changed(i);
            if (i->stale && by_itself() && time(NULL) - i->tried > YC_INTRO_AGAIN) write_one(i, i->c.lang);
        }
    }
    work_free(w);
}

static work *work_for(const intro *i) {
    const yc_project *p = yc_project_get(i->project);
    work *w = calloc(1, sizeof *w);
    if (!w) abort();
    w->project = i->project;
    w->root = yb_strdup(p && p->path ? p->path : "");
    return w;
}

static double look_secs(void) {   /* tests: sooner */
    const char *e = getenv("YCODE_INTRO_LOOK_SECS");
    return e && atof(e) > 0 ? atof(e) : YC_INTRO_LOOK;
}

static void look(intro *i, double since) {
    if (i->looking || i->state != IDLE || (i->looked && yb_now() - i->looked < since)) return;
    i->looking = true;
    ST.looks++;
    char key[48];
    yb_snprintf(key, sizeof key, "intro-look:%lld", (long long)i->project);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_BACKGROUND, .key = key }, gather_work, looked, work_for(i));
}

void yc_intro_use(int64_t project) {
    intro *i = of(project);
    if (!i) return;
    if (i->c.written) look(i, look_secs());
    else if (!yc_intro_card_any(&i->c) && by_itself() && time(NULL) - i->tried > YC_INTRO_AGAIN) write_one(i, NULL);
}

/* ---- written ---- */

static void fail(intro *i, const char *why) {
    i->state = IDLE;
    i->job = 0;
    ST.failed++;
    yb_replace(&i->error, why);
    changed(i);
    next_one();
}

static void ask(intro *i, const char *text);

/* the answer read, the paths in it looked for, on the pool (a list of files may be megabytes) */
static void settle_work(void *u) {
    work *w = u;
    w->got = yc_intro_answer(w->answer, w->nanswer, w->line);
    static const int CHECKED[] = { YC_INTRO_PARTS, YC_INTRO_OFFERS };   /* (the others name what is elsewhere, or built) */
    for (size_t k = 0; k < 2; k++) {
        char **l = &w->line[CHECKED[k]];
        int missing = 0, n = *l ? yc_intro_paths(*l, w->files ? w->files : "", w->nfiles, &missing) : 0;
        if (missing) fprintf(stderr, "ycode: intro of project %lld: %d of %d paths in %s not found%s\n", (long long)w->project, missing, n, yc_intro_key(CHECKED[k]), missing * 2 > n ? ": the line left out" : "");
        if (missing * 2 > n) { free(*l); *l = NULL; w->dropped++; }
    }
}

static void settled(void *u, bool ran) {
    work *w = u;
    intro *i = find(w->project);
    if (!i || i->state != SETTLING || i->gen != w->gen) { work_free(w); next_one(); return; }
    ST.dropped += (unsigned long)w->dropped;
    if (!ran) fail(i, YC_T("core-translate-busy"));
    else if (!w->got || !w->line[YC_INTRO_WHAT]) {
        if (i->tries < TRIES) {   /* not six lines: once more */
            ST.retried++;
            i->state = ASKING;
            free(w->answer);
            w->answer = NULL;
            for (int k = 0; k < YC_INTRO_LINES; k++) { free(w->line[k]); w->line[k] = NULL; }
            w->got = w->dropped = 0;
            gathered = w;
            ask(i, w->text);
            return;
        }
        fail(i, YC_T("core-intro-unread"));
    } else {
        for (int k = 0; k < YC_INTRO_LINES; k++) {
            char **to = i->c.mine[k] ? &i->c.fresh[k] : &i->c.text[k];
            free(*to);
            *to = w->line[k];
            w->line[k] = NULL;
        }
        free(i->c.sources);
        i->c.sources = w->sources;
        w->sources = NULL;
        i->c.hash = w->hash;
        i->c.written = (int64_t)time(NULL);
        yb_snprintf(i->c.lang, sizeof i->c.lang, "%s", i->lang);
        i->stale = false;
        i->looked = yb_now();
        i->state = IDLE;
        free(i->error);
        i->error = NULL;
        ST.written++;
        keep(i);
        changed(i);
        next_one();
    }
    work_free(w);
}

static void on_text(void *u, int what, const char *text, size_t n, bool cut) {
    (void)cut;
    if (what == YC_TEXTJOB_DELTA) return;
    intro *i = all;
    while (i && i->gen != (uint64_t)(uintptr_t)u) i = i->next;
    if (!i || i->state != ASKING || !gathered || gathered->gen != i->gen) return;
    i->job = 0;
    work *w = gathered;
    gathered = NULL;
    if (what == YC_TEXTJOB_FAILED) {
        char *why = n ? yb_strndup(text, n) : yb_strdup(YC_T("core-intro-unread"));
        work_free(w);
        fail(i, why);
        free(why);
        return;
    }
    w->answer = yb_strndup(text, n);
    w->nanswer = n;
    i->state = SETTLING;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, settle_work, settled, w);
}

static void ask(intro *i, const char *text) {
    char *agent, *model, *effort;
    const char *why = yc_translate_pick(&agent, &model, &effort);   /* (the text tasks': as a commit message's) */
    if (!why) {
        char *prompt = yc_intro_prompt(i->lang, text);
        yb_replace(&i->c.agent, agent);
        yb_replace(&i->c.model, model);
        i->tries++;
        ST.asked++;
        yc_textjob_req r = { agent, model, effort, yc_intro_system(), prompt, "intro", OUT_MAX, false };
        i->job = yc_textjob_start(&r, on_text, (void *)(uintptr_t)i->gen);
        free(prompt); free(agent); free(model); free(effort);
        if (i->job) return;
        why = YC_T("core-translate-busy");
    }
    if (gathered) { work_free(gathered); gathered = NULL; }
    fail(i, why);
}

static void read_done(void *u, bool ran) {
    work *w = u;
    intro *i = find(w->project);
    if (!i || i->state != READING || i->gen != w->gen) { work_free(w); next_one(); return; }
    if (!ran) { work_free(w); fail(i, YC_T("core-translate-busy")); return; }
    i->readme_seen = true;
    free(i->readme);
    i->readme = w->readme ? yb_strdup(w->readme) : NULL;
    i->state = ASKING;
    gathered = w;
    ask(i, w->text);
    changed(i);
}

static void next_one(void) {   /* the one that has waited longest, when none is being written */
    intro *n = NULL;
    for (intro *i = all; i; i = i->next) {
        if (i->state > WAITING) return;
        if (i->state == WAITING && (!n || i->queued < n->queued)) n = i;
    }
    if (!n || gathered || CORE.quitting) return;
    n->state = READING;
    n->gen = ++gens;
    n->tries = 0;
    work *w = work_for(n);
    w->gen = n->gen;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, gather_work, read_done, w);
    changed(n);
}

static bool write_one(intro *i, const char *lang) {
    if (i->state != IDLE) return true;
    int waiting = 0;
    for (const intro *x = all; x; x = x->next) waiting += x->state == WAITING;
    if (waiting >= YC_INTRO_QUEUE) { ST.refused++; return false; }
    i->tried = (int64_t)time(NULL);
    i->state = WAITING;
    i->queued = yb_now();
    if (lang && *lang) yb_snprintf(i->lang, sizeof i->lang, "%s", lang);
    else language(i->lang, sizeof i->lang);
    free(i->error);
    i->error = NULL;
    changed(i);
    next_one();
    return true;
}

static void stop(intro *i) {
    if (i->state == IDLE) return;
    if (i->job) yc_textjob_cancel(i->job);
    i->job = 0;
    drop_gathered(i);
    i->state = IDLE;   /* (a task on the pool ends by itself: its gen is not this one's any more) */
    i->gen = ++gens;
    ST.stopped++;
    changed(i);
    next_one();
}

/* ---- the person's words ---- */

bool yc_intro_say(int64_t project, int line, const char *text) {
    intro *i = line >= 0 && line < YC_INTRO_LINES ? of(project) : NULL;
    if (!i || !text) return false;
    char *s = yc_intro_line_clean(text, strlen(text), line);
    const char *now = i->c.text[line] ? i->c.text[line] : "";
    if (i->c.mine[line] && !strcmp(now, s ? s : "")) { free(s); return true; }
    if (!i->c.mine[line]) { i->c.fresh[line] = i->c.text[line]; i->c.text[line] = NULL; }   /* (what was written stays beside it) */
    i->c.mine[line] = true;
    free(i->c.text[line]);
    i->c.text[line] = s ? s : yb_strdup("");
    keep(i);
    changed(i);
    return true;
}

static void give_back(intro *i, int line) {   /* written by itself again: what was written since, at once */
    if (!i->c.mine[line]) return;
    i->c.mine[line] = false;
    free(i->c.text[line]);
    i->c.text[line] = i->c.fresh[line];
    i->c.fresh[line] = NULL;
    keep(i);
    changed(i);
}

void yc_intro_cmd(const yc_msg *m) {
    intro *i = of(m->project);
    if (!i) return;
    switch (m->i1) {
    case YC_INTRO_SAY: yc_intro_say(m->project, m->i2, m->s1 ? m->s1 : ""); break;
    case YC_INTRO_GIVE_BACK: if (m->i2 >= 0 && m->i2 < YC_INTRO_LINES) give_back(i, m->i2); break;
    case YC_INTRO_WRITE: if (!write_one(i, m->s1 && strlen(m->s1) < sizeof i->lang ? m->s1 : NULL)) yc_toast(YC_T("core-intro-busy"), 2); break;
    case YC_INTRO_STOP: stop(i); break;
    default: break;
    }
}

/* ---- the READMEs of those with nothing else ---- */

typedef struct { int n; struct { int64_t project; char *root, *said; } of[YC_INTRO_READMES]; } readmes;

static void readmes_work(void *u) {
    readmes *r = u;
    static const char *const NAMES[] = { "README.md", "readme.md", "Readme.md", "README", "README.rst", "README.txt", "README.zh-CN.md" };
    for (int k = 0; k < r->n && !yb_cancel_is_set(yb_run_limits_now().cancel); k++)
        for (size_t j = 0; j < sizeof NAMES / sizeof NAMES[0] && !r->of[k].said; j++) {
            size_t n = 0;
            char *s = head_of(r->of[k].root, NAMES[j], strlen(NAMES[j]), YC_INTRO_README, &n);
            if (s) r->of[k].said = yc_intro_first_sentence(s, n);
            free(s);
        }
}

static void readmes_done(void *u, bool ran) {
    readmes *r = u;
    readmes_out = false;
    for (int k = 0; k < r->n; k++) {
        intro *i = find(r->of[k].project);
        if (i) {
            i->readme_seen = true;   /* (dropped before it ran: as if there were none, till it is looked at) */
            if (ran && !i->readme) { i->readme = r->of[k].said; r->of[k].said = NULL; }
        }
        free(r->of[k].root); free(r->of[k].said);
    }
    free(r);
    yc_mcp_poke();
    yc_res_invalidate((yc_rkey){ RK_INTROS, 0, 0, NULL });
}

bool yc_intros_ready(bool (*wanted)(const yc_thread *t, int64_t project), const yc_thread *t) {
    if (readmes_out) return false;
    readmes *r = NULL;
    for (const yc_project *p = CORE.projects; p && (!r || r->n < YC_INTRO_READMES); p = p->next) {
        if (!wanted(t, p->id)) continue;
        intro *i = of(p->id);
        if (!i || i->readme_seen || (i->c.text[YC_INTRO_WHAT] && *i->c.text[YC_INTRO_WHAT])) continue;
        if (!r && !(r = calloc(1, sizeof *r))) abort();
        r->of[r->n].project = p->id;
        r->of[r->n++].root = yb_strdup(p->path ? p->path : "");
        ST.readmes++;
    }
    if (!r) return true;
    readmes_out = true;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .key = "intro-readmes" }, readmes_work, readmes_done, r);
    return false;
}

/* ---- RK_INTRO ---- */

char *yc_res_intro_now(yc_rkey key, size_t *n, char **err) {
    intro *i = of(key.id);
    if (!i) { *err = yb_strdup(YC_T("core-intro-none")); return NULL; }
    look(i, look_secs() / 60 < 1 ? look_secs() : look_secs() / 60);   /* (its window is open: once a minute at most) */
    static const char *const STATES[] = { "idle", "waiting", "reading", "asking", "asking" };
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *a;
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "state", STATES[i->state]);
    if (i->error) yyjson_mut_obj_add_str(d, o, "error", i->error);
    if (i->stale) yyjson_mut_obj_add_bool(d, o, "stale", true);
    a = yyjson_mut_obj_add_arr(d, o, "lines");
    for (int k = 0; k < YC_INTRO_LINES; k++) {
        yyjson_mut_val *l = yyjson_mut_arr_add_obj(d, a);
        yyjson_mut_obj_add_str(d, l, "text", i->c.text[k] ? i->c.text[k] : "");
        if (i->c.mine[k]) yyjson_mut_obj_add_bool(d, l, "mine", true);
        if (i->c.mine[k] && i->c.fresh[k]) yyjson_mut_obj_add_str(d, l, "fresh", i->c.fresh[k]);
    }
    if (i->readme) yyjson_mut_obj_add_str(d, o, "readme", i->readme);
    if (i->c.sources) yyjson_mut_obj_add_str(d, o, "sources", i->c.sources);
    if (i->c.written) {
        yyjson_mut_obj_add_sint(d, o, "written", i->c.written);
        if (i->c.agent) yyjson_mut_obj_add_str(d, o, "agent", i->c.agent);
        if (i->c.model) yyjson_mut_obj_add_str(d, o, "model", i->c.model);
    }
    char *s = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return s;
}

/* ---- RK_INTROS ---- */

static bool any_project(const yc_thread *t, int64_t project) { (void)t; (void)project; return true; }

char *yc_res_intros_now(yc_rkey key, size_t *n, char **err) {
    (void)key; (void)err;
    yc_intros_ready(any_project, NULL);   /* (READMEs not looked at yet: read now, sent again when they are) */
    yb_buf b = { 0 };
    for (const yc_project *p = CORE.projects; p; p = p->next) {
        const char *what = yc_intro_what(p->id);
        if (!what) continue;
        char id[32];
        yb_buf_append(&b, id, (size_t)yb_snprintf(id, sizeof id, "%lld\t", (long long)p->id));
        for (size_t i = 0, k = yb_utf8_cut(what, strlen(what), YC_INTROS_LINE); i < k; i++) yb_buf_append(&b, (unsigned char)what[i] < 0x20 ? " " : &what[i], 1);
        yb_buf_append(&b, "\n", 1);
    }
    *n = b.len;
    return b.len ? yb_buf_take(&b) : yb_strdup("");
}

void yc_intro_get_stats(yc_intro_stats *out) {
    *out = ST;
    out->kept = out->waiting = 0;
    for (const intro *i = all; i; i = i->next) { out->kept += yc_intro_card_any(&i->c); out->waiting += i->state == WAITING; }
}
