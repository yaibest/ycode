/* look.h */
#include "core/core_internal.h"
#include "core/agent/errand.h"
#include "core/bot/look.h"
#include "core/bot/lookrule.h"
#include "core/lanes.h"
#include "core/store.h"
#include "base/util.h"
#include "os/proc.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define COMMITS "8"                  /* the latest commits of a project */
#define TREES_MAX 12                 /* worktrees asked whether they are merged */

static int64_t going[YC_BOTS_MAX];   /* bots a look of which is on its way: put together, or out */

static int64_t *slot(int64_t bot) {
    for (int i = 0; i < YC_BOTS_MAX; i++) if (going[i] == bot) return &going[i];
    return NULL;
}
bool yc_look_going(int64_t bot) { return bot && slot(bot); }

static void over(int64_t bot) { int64_t *s = slot(bot); if (s) *s = 0; }

typedef struct {
    int64_t bot, last_sig;
    char *ids;                       /* "3,1": the projects', for the database */
    struct { int64_t id; char *name, *path; } p[YC_LOOK_PROJECTS];
    int np;
    char *text;
} look_job;

static void job_free(look_job *j) {
    for (int i = 0; i < j->np; i++) { free(j->p[i].name); free(j->p[i].path); }
    free(j->ids); free(j->text);
    free(j);
}

static int64_t sig_of(const char *s) {
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ull;
    return (int64_t)(h ? h : 1);
}

/* ---- put together, on the pool ---- */
static void trees(look_job *j, yb_buf *b) {   /* made by ycode, with commits what they were made from does not have */
    char *list = yc_store_look_trees(j->ids, TREES_MAX);
    bool said = false;
    for (char *l = list, *next; l && *l; l = next) {
        size_t len = strcspn(l, "\n");
        next = l + len + (l[len] == '\n');
        l[len] = 0;
        char *path = strchr(l, '\t'), *branch = path ? strchr(path + 1, '\t') : NULL, *base = branch ? strchr(branch + 1, '\t') : NULL;
        if (!base) continue;
        *path++ = *branch++ = *base++ = 0;
        const char *name = NULL, *repo = NULL;
        for (int i = 0; i < j->np; i++) if (j->p[i].id == atoll(l)) { name = j->p[i].name; repo = j->p[i].path; }
        if (!repo || *base == '-' || *branch == '-') continue;
        char *range = yb_printf("%s..%s", base, branch), *out = NULL;
        char *argv[] = { "git", "log", "--format=%h %cs %s", "-n", "20", range, "--", NULL };
        if (yb_run(repo, argv, NULL, &out, 16 << 10) == 0 && out && *out) {
            int n = 0;
            for (const char *q = out; *q; q++) n += *q == '\n';
            char *line = yb_printf("%s- [%s] %s: %d%s commits not in %s, the last: %.*s\n", said ? "" : "\n## Worktrees with work not merged\n", name, branch, n, n == 20 ? "+" : "", base,
                                   (int)yb_utf8_cut(out, strcspn(out, "\n"), 200), out);
            yb_buf_puts(b, line);
            free(line);
            said = true;
        }
        free(range); free(out);
    }
    free(list);
}

static void commits(look_job *j, yb_buf *b) {
    bool said = false;
    for (int i = 0; i < j->np && b->len < YC_LOOK_TEXT; i++) {
        char *out = NULL;
        char *argv[] = { "git", "log", "--format=- %h %cs %s", "-n", COMMITS, NULL };
        if (yb_run(j->p[i].path, argv, NULL, &out, 16 << 10) == 0 && out && *out) {
            char *line = yb_printf("%s[%s]\n%s", said ? "" : "\n## Latest commits\n", j->p[i].name, out);
            yb_buf_puts(b, line);
            free(line);
            said = true;
        }
        free(out);
    }
}

static void look_work(void *u) {
    look_job *j = u;
    yb_buf b = { 0 };
    char *db = yc_store_look_text(j->bot, j->ids, YC_ASK_DAYS);
    if (!db) return;
    yb_buf_puts(&b, db);
    free(db);
    trees(j, &b);
    commits(j, &b);
    if (b.len > YC_LOOK_TEXT) {
        b.len = yb_utf8_cut(b.p, b.len, YC_LOOK_TEXT);
        yb_buf_puts(&b, "\n(cut here: there is more)\n");
    }
    yb_buf_append(&b, "", 1);
    j->text = yb_buf_take(&b);
}

/* ---- the look's end ---- */
static void ended(int64_t bot, int state, const char *note, int64_t sig, int64_t tokens, int64_t thread) {
    yc_look_row was, r = { .at = yc_bot_now(), .state = state, .note = (char *)note, .sig = sig, .tokens = tokens, .thread = thread };
    yc_store_look_get(bot, &was);
    if (!sig) r.sig = was.sig;       /* (it did not come to its end: the same things are looked at again next time) */
    if (state == YC_LOOKED_SAME) { r.thread = was.thread; r.tokens = was.tokens; }
    yc_store_look_set(bot, &r);
    free(was.note);
    over(bot);
    yc_bot_home_changed(bot);
}

static int64_t out_sig[YC_BOTS_MAX];   /* by going[]'s place: what the one out was given */

static void back(int64_t bot, int how, const char *said, const char *why, int64_t thread, int64_t tokens) {
    int64_t *s = slot(bot);
    if (!s) return;                  /* (the bot is gone) */
    int64_t sig = out_sig[s - going];
    if (how != YC_ERRAND_FOUND) { ended(bot, how == YC_ERRAND_LATE ? YC_LOOKED_LATE : how == YC_ERRAND_FAILED ? YC_LOOKED_FAILED : YC_LOOKED_STOPPED, why, 0, tokens, thread); return; }
    yc_suggestion *now = calloc(YC_LOOK_MAX, sizeof *now);
    if (!now) abort();
    int n = said ? yc_look_parse(said, strlen(said), now) : -1;
    if (n < 0) { free(now); ended(bot, YC_LOOKED_FAILED, YC_T("core-bot-look-unread"), 0, tokens, thread); return; }
    yc_suggest_row open[YC_LOOK_MAX], no[YC_SUGGEST_NO * 2];   /* no: answered before, either way */
    int no_n = yc_store_suggest_list(bot, YC_SUGGEST_REFUSED, no, YC_SUGGEST_NO);
    no_n += yc_store_suggest_list(bot, YC_SUGGEST_TAKEN, no + no_n, YC_SUGGEST_NO);
    int open_n = yc_store_suggest_list(bot, YC_SUGGEST_OPEN, open, YC_LOOK_MAX);
    for (int i = 0; i < open_n; i++) {   /* what it did not say again does not hold any more */
        bool still = false;
        for (int k = 0; k < n; k++) if (yc_look_same(open[i].what, now[k].what)) { still = true; now[k].what[0] = 0; }
        if (!still) yc_store_suggest_drop(open[i].id);
    }
    for (int k = 0; k < n; k++) {
        bool refused = !now[k].what[0];
        for (int i = 0; i < no_n && !refused; i++) refused = yc_look_same(no[i].what, now[k].what);
        if (!refused) yc_store_suggest_add(bot, yc_bot_now(), now[k].what, now[k].why);
    }
    yc_suggest_rows_free(no, no_n);
    yc_suggest_rows_free(open, open_n);
    free(now);
    ended(bot, YC_LOOKED_DONE, NULL, sig, tokens, thread);
}

static char *lines(int64_t bot, int state, int max) {
    yc_suggest_row *r = calloc((size_t)max, sizeof *r);
    if (!r) abort();
    int n = yc_store_suggest_list(bot, state, r, max);
    yb_buf b = { 0 };
    for (int i = 0; i < n; i++) { yb_buf_puts(&b, "- "); yb_buf_puts(&b, r[i].what); yb_buf_puts(&b, "\n"); }
    yb_buf_append(&b, "", 1);
    yc_suggest_rows_free(r, n);
    free(r);
    return yb_buf_take(&b);
}

static void look_after(void *u, bool ran) {
    look_job *j = u;
    int64_t *s = slot(j->bot), sig = j->text ? sig_of(j->text) : 0;
    yc_thread *home = yc_bot_home_thread(j->bot);
    if (!s) {}                       /* (deleted meanwhile) */
    else if (!ran || !j->text) ended(j->bot, YC_LOOKED_FAILED, YC_T("core-load-failed"), 0, 0, 0);
    else if (!*j->text) {                /* nothing lies there (any more) */
        yc_suggest_row r[YC_LOOK_MAX];
        int n = yc_store_suggest_list(j->bot, YC_SUGGEST_OPEN, r, YC_LOOK_MAX);
        for (int i = 0; i < n; i++) yc_store_suggest_drop(r[i].id);
        yc_suggest_rows_free(r, n);
        ended(j->bot, YC_LOOKED_SAME, NULL, sig, 0, 0);
    } else if (sig == j->last_sig) ended(j->bot, YC_LOOKED_SAME, NULL, sig, 0, 0);   /* nothing new: nobody sent, no token spent */
    else if (!home) ended(j->bot, YC_LOOKED_NO_HOME, NULL, 0, 0, 0);
    else {
        char *open = lines(j->bot, YC_SUGGEST_OPEN, YC_LOOK_MAX), *no = lines(j->bot, YC_SUGGEST_REFUSED, YC_SUGGEST_NO), *yes = lines(j->bot, YC_SUGGEST_TAKEN, YC_SUGGEST_NO), *folder = yc_bot_folder(j->bot);
        char *prompt = yc_look_words(yc_bot_name(j->bot), j->text, open, yes, no);
        out_sig[s - going] = sig;
        if (!yc_errand_look(home, j->bot, YC_T("core-bot-look-title"), prompt, folder ? folder : ".", YC_LOOK_SECONDS, YC_LOOK_TOKENS, back))
            ended(j->bot, YC_LOOKED_NO_AGENT, NULL, 0, 0, 0);
        else yc_bot_home_changed(j->bot);
        free(open); free(yes); free(no); free(folder); free(prompt);
    }
    job_free(j);
}

/* ---- begun ---- */
static void begin(int64_t bot, bool asked) {
    if (slot(bot)) return;
    int64_t *s = slot(0);
    if (!s) return;
    yc_look_row last;
    yc_store_look_get(bot, &last);
    free(last.note);
    *s = bot;
    look_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->bot = bot;
    j->last_sig = last.sig;
    int64_t took[YC_LOOK_PROJECTS];
    yb_buf ids = { 0 };
    while (j->np < YC_LOOK_PROJECTS) {   /* the one worked in last of those not taken yet */
        const yc_project *best = NULL;
        int64_t when = 0;
        for (const yc_thread *t = CORE.threads; t; t = t->next) {
            bool had = t->updated <= when || t->parent || !yc_bot_may_go(bot, t->project) || yc_bot_of_project(t->project);
            for (int i = 0; i < j->np && !had; i++) had = took[i] == t->project;
            const yc_project *p = had ? NULL : yc_project_get(t->project);
            if (p && p->path) { best = p; when = t->updated; }
        }
        if (!best) break;
        char id[24];
        yb_snprintf(id, sizeof id, "%s%lld", j->np ? "," : "", (long long)best->id);
        yb_buf_puts(&ids, id);
        took[j->np] = j->p[j->np].id = best->id;
        j->p[j->np].name = yb_strdup(best->name ? best->name : "");
        j->p[j->np++].path = yb_strdup(best->path);
    }
    yb_buf_append(&ids, "", 1);
    j->ids = yb_buf_take(&ids);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = asked ? YC_PRIO_VISIBLE : YC_PRIO_BACKGROUND, .seconds = 30 }, look_work, look_after, j);
    yc_bot_home_changed(bot);
}

void yc_look_tick(void) {
    if (!yc_bots_on() || yc_setting_bool("bots.paused", false)) return;
    int64_t now = yc_bot_now(), bot;
    struct tm tm;
    yb_localtime(now, &tm);
    if (!yc_look_due(0, now, tm.tm_wday, tm.tm_hour)) return;
    for (int i = 0; (bot = yc_bot_nth(i)); i++) {
        if (!yc_bot_looks(bot) || yc_bot_paused(bot) || slot(bot)) continue;
        yc_look_row last;
        yc_store_look_get(bot, &last);
        free(last.note);
        if (yc_look_due(last.at, now, tm.tm_wday, tm.tm_hour)) begin(bot, false);
    }
}

void yc_look_command(int64_t bot, int op, int64_t id) {
    if (!yc_bot_shown(bot)) return;
    if (op == YC_LOOK_NOW) { begin(bot, true); return; }
    if (op == YC_LOOK_NO) { yc_store_suggest_set(id, bot, YC_SUGGEST_REFUSED); yc_bot_home_changed(bot); return; }
    if (op != YC_LOOK_GO) return;
    yc_suggest_row r[YC_LOOK_MAX];
    int n = yc_store_suggest_list(bot, YC_SUGGEST_OPEN, r, YC_LOOK_MAX);
    yc_thread *home = yc_bot_home_thread(bot);
    for (int i = 0; i < n; i++)
        if (r[i].id == id && home && yc_store_suggest_set(id, bot, YC_SUGGEST_TAKEN)) {   /* what the person read, as their own message */
            char *text = *r[i].why ? yb_printf("%s\n\n%s", r[i].what, r[i].why) : yb_strdup(r[i].what);
            yc_bot_send(home, text, YC_FROM_OWNER);
            free(text);
        }
    yc_suggest_rows_free(r, n);
    yc_bot_home_changed(bot);
}

void yc_look_forget_bot(int64_t bot) { over(bot); yc_store_look_forget(bot); }
