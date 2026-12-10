/* Finding and importing the sessions an agent CLI kept itself (import.h): RK_IMPORTS lists them, newest
 * first, from a quick look at each file's start; CMD_IMPORT_THREAD reads one whole (its last
 * IMPORT_READ bytes) on the IO lane and makes a thread of it on the loop, with the session id kept so
 * the next message goes on with it. YCODE_IMPORT_HOME stands for the home folder in tests. */
#include "base/util.h"
#include "core/core_internal.h"
#include "core/agent/import.h"
#include "core/sched.h"
#include "core/store.h"
#include "core/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SCAN_FILES 5000            /* session files looked at (their dates); past them the rest are not seen */
#define IMPORT_LIST 200            /* listed, the newest */
#define IMPORT_HEAD (256u << 10)   /* read of each listed file for its folder and title */
#define IMPORT_READ (64u << 20)    /* read of the one imported: its end (a longer session starts later) */

typedef struct { char *path; int64_t mtime; int agent; } found;
typedef struct { found *f; int n, cap; } found_list;

static const char *home(void) {
    const char *h = getenv("YCODE_IMPORT_HOME");
    if (h && *h) return h;
    return yc_home_dir();
}

static void add_found(found_list *l, const char *path, int64_t mtime, int agent) {
    if (l->n == SCAN_FILES) return;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 128;
        l->f = realloc(l->f, sizeof l->f[0] * (size_t)l->cap);
        if (!l->f) abort();
    }
    l->f[l->n++] = (found){ yc_strdup(path), mtime, agent };
}

static bool ends_with(const char *s, const char *tail) {
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && !strcmp(s + a - b, tail);
}

/* dir's *.jsonl (depth 0), or its folders' down to depth */
static void walk(found_list *l, const char *dir, int depth, int agent) {
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t ent;
    while (uv_fs_scandir_next(&req, &ent) != UV_EOF && l->n < SCAN_FILES) {
        char *p = yc_printf("%s/%s", dir, ent.name);
        if (ent.type == UV_DIRENT_DIR && depth > 0) walk(l, p, depth - 1, agent);
        else if (depth == 0 && ent.type != UV_DIRENT_DIR && ends_with(ent.name, ".jsonl")) {
            uv_fs_t st;
            if (uv_fs_stat(NULL, &st, p, NULL) == 0) add_found(l, p, (int64_t)st.statbuf.st_mtim.tv_sec, agent);
            uv_fs_req_cleanup(&st);
        }
        free(p);
    }
    uv_fs_req_cleanup(&req);
}

static int newest_first(const void *a, const void *b) {
    int64_t x = ((const found *)a)->mtime, y = ((const found *)b)->mtime;
    return x < y ? 1 : x > y ? -1 : 0;
}

/* up to max bytes of path, from its start or (tail) its end; *n its length; NULL unreadable */
static char *read_part(const char *path, size_t max, bool tail, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    long size = 0;
    if (tail && fseek(f, 0, SEEK_END) == 0) {
        size = ftell(f);
        if (size > (long)max) fseek(f, size - (long)max, SEEK_SET);
        else fseek(f, 0, SEEK_SET);
    }
    char *buf = malloc(max + 1);
    if (!buf) { fclose(f); return NULL; }   /* a big read refused: nothing imported, no abort */
    *n = fread(buf, 1, max, f);
    buf[*n] = 0;
    fclose(f);
    return buf;
}

static void field(yc_buf *b, const char *s, bool last) {
    for (; s && *s; s++) yc_buf_append(b, *s == '\t' || *s == '\n' || *s == '\r' ? " " : s, 1);
    yc_buf_append(b, last ? "\n" : "\t", 1);
}

/* the loop's: the sessions ycode has, "agent \t session \t thread" a line each, for the list to mark */
char *yc_import_known_sessions(void) {
    yc_buf b = { 0 };
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (!t->session || !t->agent) continue;
        char *line = yc_printf("%s\t%s\t%lld\n", t->agent, t->session, (long long)t->id);
        yc_buf_puts(&b, line);
        free(line);
    }
    return b.len ? yc_buf_take(&b) : yc_strdup("");
}

static int64_t known_thread(const char *known, const char *agent, const char *session) {
    char *needle = yc_printf("%s\t%s\t", agent, session);
    const char *at = known ? strstr(known, needle) : NULL;
    int64_t id = 0;
    if (at && (at == known || at[-1] == '\n')) id = atoll(at + strlen(needle));
    free(needle);
    return id;
}

/* RK_IMPORTS, on the pool: "agent \t session \t mtime \t folder \t title \t file \t thread (0 not imported)" a line each */
char *yc_res_imports(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)err;
    found_list l = { 0 };
    const char *h = home();
    if (h) {
        char *claude = yc_printf("%s/.claude/projects", h), *codex = yc_printf("%s/.codex/sessions", h);
        walk(&l, claude, 1, YC_IMPORT_CLAUDE);   /* projects/<folder>/<session>.jsonl */
        walk(&l, codex, 3, YC_IMPORT_CODEX);     /* sessions/YYYY/MM/DD/rollout-*.jsonl */
        free(claude);
        free(codex);
    }
    yc_qsort(l.f, (size_t)l.n, sizeof l.f[0], newest_first);
    yc_buf b = { 0 };
    for (int i = 0, listed = 0; i < l.n && listed < IMPORT_LIST; i++) {
        size_t len = 0;
        char *head = read_part(l.f[i].path, IMPORT_HEAD, false, &len);
        yc_import im = { 0 };
        if (head && yc_import_parse(&im, l.f[i].agent, head, len, true)) {
            const char *agent = l.f[i].agent == YC_IMPORT_CLAUDE ? "claude-code" : "codex-cli";
            char when[32], thread[32];
            yc_snprintf(when, sizeof when, "%lld", (long long)l.f[i].mtime);
            yc_snprintf(thread, sizeof thread, "%lld", (long long)known_thread(extra, agent, im.session));
            field(&b, agent, false); field(&b, im.session, false); field(&b, when, false); field(&b, im.cwd, false);
            field(&b, im.title ? im.title : "", false); field(&b, l.f[i].path, false); field(&b, thread, true);
            listed++;
        }
        yc_import_free(&im);
        free(head);
    }
    for (int i = 0; i < l.n; i++) free(l.f[i].path);
    free(l.f);
    *n = b.len;
    return b.len ? yc_buf_take(&b) : yc_strdup("");
}

/* ---- one imported ---- */

typedef struct {
    char *path, *agent, *session;
    int64_t project;
    yc_import im;
    bool ok;
} import_job;

static void import_work(void *u) {
    import_job *j = u;
    size_t len = 0;
    char *data = read_part(j->path, IMPORT_READ, true, &len);
    if (!data) return;
    j->ok = yc_import_parse(&j->im, strcmp(j->agent, "codex-cli") ? YC_IMPORT_CLAUDE : YC_IMPORT_CODEX, data, len, false) &&
            j->im.n > 0;
    free(data);
}

static void import_done(void *u, bool ran) {
    import_job *j = u;
    yc_project *p = yc_project_get(j->project);
    const yc_agent *a = yc_agent_find(j->agent);
    if (!ran || !j->ok || !p || !a) yc_toast(YC_T("core-import-failed"), 2);
    else {
        const char *title = j->im.title && *j->im.title ? j->im.title : YC_T("core-new-thread");
        int64_t id = yc_store_add_thread(p->id, title, j->agent);
        yc_thread *t = yc_thread_alloc(id, p->id);
        t->updated = (int64_t)time(NULL);
        t->title = yc_strdup(title);
        t->agent = yc_strdup(j->agent);
        t->driver = a->driver;
        t->session = yc_strdup(j->im.session);   /* the next message goes on with it */
        if (j->im.dropped) yc_add_note(t, IT_INFO, YC_T("core-import-dropped"));   /* its start was left out */
        for (int i = 0; i < j->im.n; i++) {
            yc_import_item *s = &j->im.items[i];
            yc_item *it = yc_item_new(t, s->kind);
            if (s->text) yc_buf_puts(&it->text, s->text);
            it->status = s->kind == IT_TOOL ? s->status : 0;
            it->title = s->title; s->title = NULL;
            it->input = s->input; s->input = NULL;
            it->output = s->output; s->output = NULL;
            it->tool_id = s->id; s->id = NULL;
            if (s->kind == IT_USER) t->turn++;
        }
        t->text_seq = t->thought_seq = t->plan_seq = -1;
        t->counts_dirty = true;
        yc_save_thread(t);
        t->next = CORE.threads;
        CORE.threads = t;
        yc_emit_thread(t);
        yc_emit_summary(t);
        yc_msg *c = yc_msg_new(EV_CHECKPOINTS);   /* no checkpoints: its turns were before ycode */
        c->thread = t->id;
        c->i1 = t->turn;
        c->i2 = 0;   /* nothing to go back to */
        yc_emit(c);
        yc_res_invalidate((yc_rkey){ RK_IMPORTS, 0, 0, NULL });
    }
    yc_import_free(&j->im);
    free(j->path); free(j->agent); free(j->session);
    free(j);
}

/* the project for a session's folder: that folder's, else the nearest one holding it */
static yc_project *project_for(const char *cwd) {
    yc_project *best = NULL;
    size_t best_len = 0;
    char buf[4096];
    for (yc_project *p = CORE.projects; p; p = p->next) {
        size_t n = strlen(p->path);
        bool in = yc_path_same(p->path, cwd) || yc_path_under(p->path, cwd, buf, sizeof buf);   /* (either separator: Windows) */
        if (in && n > best_len) { best = p; best_len = n; }
    }
    return best;
}

/* CMD_IMPORT_THREAD */
void yc_import_thread(const char *path, const char *agent, const char *cwd, const char *session) {
    if (!path || !agent || !cwd || !session || (strcmp(agent, "claude-code") && strcmp(agent, "codex-cli"))) return;
    for (yc_thread *t = CORE.threads; t; t = t->next)
        if (t->session && t->agent && !strcmp(t->session, session) && !strcmp(t->agent, agent)) { yc_toast(YC_T("core-import-already"), 0); return; }
    yc_project *p = project_for(cwd);
    if (!p) { yc_toast(YC_T("core-import-no-project"), 2); return; }
    import_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yc_strdup(path);
    j->agent = yc_strdup(agent);
    j->session = yc_strdup(session);
    j->project = p->id;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .key = NULL }, import_work, import_done, j);
}
