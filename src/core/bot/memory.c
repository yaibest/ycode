/* A bot's memory kept (docs/design/bot/memory.md M1-M3): its MEMORY.md against a record of it kept outside its home,
 * <data>/bots/memory/<bot>.md, which neither the bot nor its git can touch.
 *
 * Before a turn (no other turn running in the home): the file's changes since are the owner's, taken into the record;
 * a marker (<record>.turn) says a turn runs. After a turn: memlines.c's reconcile: what the file lost put back, a turn
 * not the owner's marked, the owner's kinds it wrote kept for the owner (pending). The tools (remember, forget) and
 * the window's edits (accept, edit, forget, undo) change the file and the record alike. Each change is a row of
 * history (store.c, at most MEM_HISTORY_KEEP a home), each line kept out a pending row (MEM_PENDING_KEEP).
 *
 * Every job of a home runs on the IO lane under its serial key ("bot:<id>", with the folder's own jobs), in order;
 * the files are read and written there, the rows written after, on the loop. A turn cut off (the marker left at a
 * start) is reconciled as not the owner's.
 *
 * M4, tidying up (a switch a home, each night at TIDY_HOUR, or now from the dialog): the numbered lines shown to the
 * bot in a thread of its home, its answer's operations (drop these, add those) checked and made by ycode, the owner's
 * lines untouched; one row of history, undone like any. A line a tidy-up took out that a turn not the owner's writes
 * back within TIDY_GUARD_DAYS goes to memory/archive.md instead. Three failures in a row turn the switch off. */
#include "core/core_internal.h"
#include "core/bot/memlines.h"
#include "core/res.h"
#include "core/lanes.h"
#include "core/store.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _MSC_VER
#ifdef _WIN32
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif
#endif
#include <yyjson.h>

#define MEM_READ_MAX (1u << 20)   /* MEMORY.md and its record; a larger one is left alone (said) */
#define MEM_HISTORY_KEEP 1000     /* history rows a home; past it the oldest go */
#define MEM_PENDING_KEEP 50       /* lines waiting for the owner; past it the oldest go (said in the history) */
#define MEM_WRITE_TRIES 3         /* the file changed while it was worked on: read again, at most so often */
#define MEM_TOOL_SECONDS 30       /* a tool's answer waits at most this long */
#define TIDY_HOUR 4               /* each night's tidy-up: in this hour (local), once a day; missed: not caught up */
#define TIDY_GUARD_DAYS 14        /* what a tidy-up took out stays out this long (written back: archived) */
#define TIDY_FAILS 3              /* in a row: the switch off (said) */
#define TIDY_RUNS 16              /* tidy-ups going at once (one a home); past it refused */

enum { OP_BEGIN, OP_TURN, OP_REMEMBER, OP_FORGET, OP_ACCEPT, OP_EDIT, OP_UNDO, OP_TIDY_PREP, OP_TIDY, OP_SAVE };

static struct { int64_t bot, thread; char *keys; int count; } tidies[TIDY_RUNS];   /* the tidy-ups going: their numbered lines' identities */

typedef struct {
    int op, by;
    int64_t bot, thread;           /* thread: the turn's, or the tool's caller (answered); 0 the window's */
    int64_t root;                  /* OP_SAVE: the root its EV_FILE_SAVED goes back to */
    bool tool, accept, last, may_prot, pending_only;
    char *dir, *rec, *label;
    yc_mem_turn turn;
    char *a1, *a2, *a3;            /* the op's: a line, a query, a key and its new line, an undo's added, removed, later */
    char *left;                    /* OP_TURN: the memory view of the file as the turn left it (its session saw its own writes) */
    /* out */
    yb_buf added, removed, pending, archived;   /* archived: kept out by the guard, appended to memory/archive.md once written */
    int nadded, nremoved, npending, nrestored, why;
    bool failed;
} mem_job;

static int pending_counts[256];    /* by bot id (small ids; past them asked of the store) */

static char *record_path(int64_t bot) { return yb_printf("%s/bots/memory/%lld.md", CORE.data_dir, (long long)bot); }

static bool in_home(const yc_thread *t) { return t && !t->worktree && yc_bot_of_project(t->project) > 0; }

static bool turn_running(const yc_thread *t) { return t->status == TH_RUNNING || t->status == TH_STARTING; }

/* another turn in the home works now (only those not the owner's when asked so) */
static bool others(const yc_thread *t, bool not_owner) {
    for (yc_thread *x = CORE.threads; x; x = x->next)
        if (x != t && x->project == t->project && !x->worktree && turn_running(x) && (!not_owner || !yc_from_owner(x->turn_from))) return true;
    return false;
}

static bool owner_turn(const yc_thread *t) { return yc_from_owner(t->turn_from) && !others(t, true); }

static int by_of(const yc_thread *t) {
    return t->turn_from == YC_FROM_AUTO ? YC_MEMBY_AUTO : t->turn_from == YC_FROM_AGENT ? YC_MEMBY_AGENT : t->turn_from == YC_FROM_TIDY ? YC_MEMBY_TIDY
         : t->turn_from == YC_FROM_CHANNEL ? YC_MEMBY_CHANNEL : YC_MEMBY_BOT;
}

static void today(char out[11]) {
    struct tm tm;
    yb_localtime(yc_bot_now(), &tm);
    strftime(out, 11, "%Y-%m-%d", &tm);
}

static mem_job *job_new(int op, int64_t bot) {
    mem_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->op = op;
    j->bot = bot;
    j->dir = yc_bot_folder(bot);
    j->rec = record_path(bot);
    static char date[11];
    today(date);
    j->turn.date = yb_strdup(date);
    return j;
}

static void job_free(mem_job *j) {
    free(j->dir); free(j->rec); free(j->label); free((char *)j->turn.date); free((char *)j->turn.from);
    free(j->a1); free(j->a2); free(j->a3); free(j->left);
    yb_buf_free(&j->added); yb_buf_free(&j->removed); yb_buf_free(&j->pending); yb_buf_free(&j->archived);
    free(j);
}

/* ---- on the pool ---- */
static char *read_text(const char *path, size_t *n, bool *too_big) {   /* NULs out; NULL missing (or too big: said) */
    char *s = yb_fs_read(path, MEM_READ_MAX, n);
    *too_big = !s && yb_fs_exists(path);
    if (!s) { *n = 0; return NULL; }
    size_t k = 0;
    for (size_t i = 0; i < *n; i++) if (s[i]) s[k++] = s[i];
    s[k] = 0;
    *n = k;
    return s;
}

/* written only while it is still what was read (another writer meanwhile: false, read again) */
static bool write_if_same(const char *path, const char *was, size_t was_n, const char *text) {
    size_t n = 0;
    bool big;
    char *now = read_text(path, &n, &big);
    bool same = now ? n == was_n && !memcmp(now, was, n) : was_n == 0 && !big;
    free(now);
    return same && yb_fs_write_atomic(path, text, strlen(text), YB_FS_FILE_SHARED, NULL);
}

static void lines_to(yb_buf *b, int *count, const char *lines) {
    for (const char *p = lines; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len) { yb_buf_append(b, p, len); yb_buf_puts(b, "\n"); (*count)++; }
        p = nl ? nl + 1 : p + len;
    }
}

/* the lines whose identity a later change touched left out (an undo leaves those as they are) */
static char *not_later(const char *lines, const char *later) {
    yb_buf b = { 0 };
    for (const char *p = lines; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char *key = yc_mem_key_of(p, len);
        bool touched = false;
        for (const char *q = later; key && q && *q && !touched;) {
            const char *qn = strchr(q, '\n');
            size_t ql = qn ? (size_t)(qn - q) : strlen(q);
            char *k2 = yc_mem_key_of(q, ql);
            touched = k2 && !strcmp(k2, key);
            free(k2);
            q = qn ? qn + 1 : q + ql;
        }
        if (key && !touched) { yb_buf_append(&b, p, len); yb_buf_puts(&b, "\n"); }
        free(key);
        p = nl ? nl + 1 : p + len;
    }
    char *s = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    return s;
}

static char *op_on(const mem_job *j, const char *text, size_t n, int *why) {   /* the op on one text, NULL unchanged */
    switch (j->op) {
    case OP_REMEMBER: case OP_ACCEPT: return yc_mem_add(text, n, j->a1);
    case OP_FORGET: return yc_mem_forget(text, n, j->a1, j->may_prot, why);
    case OP_EDIT: return yc_mem_replace(text, n, j->a1, j->a2);
    case OP_UNDO: return yc_mem_undo(text, n, j->a1, j->a2);
    default: return NULL;
    }
}

/* P5a, the owner's save in the editor (a1 the text): written, and what it changed against the file just before (not
 * against the record: what a turn running wrote meanwhile is that turn's, its end compares it) is the owner's. No turn
 * running (no marker): the record is the file now */
static void save_work(mem_job *j, const char *mpath, const char *mark) {
    size_t fn = 0, rn = 0, sn = strlen(j->a1);
    bool big_f, big_r;
    char *F = read_text(mpath, &fn, &big_f), *R = read_text(j->rec, &rn, &big_r);
    if (!yb_fs_write_atomic(mpath, j->a1, sn, YB_FS_FILE_SHARED, NULL)) { j->failed = true; free(F); free(R); return; }
    if (big_f || big_r) { free(F); free(R); return; }   /* (past MEM_READ_MAX: written, the record left alone) */
    if (!F) F = yb_strdup("");
    yc_mem_diff(F, fn, j->a1, sn, &j->added, &j->removed, &j->nadded, &j->nremoved);
    char *newR = NULL;
    if (!R || !yb_fs_exists(mark)) newR = yb_strdup(j->a1);
    else if (j->nadded || j->nremoved) newR = yc_mem_undo(R, rn, j->removed.p ? j->removed.p : "", j->added.p ? j->added.p : "");
    if (newR) yb_fs_write_atomic(j->rec, newR, strlen(newR), YB_FS_FILE_SHARED, NULL);
    free(newR); free(F); free(R);
}

static void mem_work(void *u) {
    mem_job *j = u;
    if (!j->dir) { j->failed = true; return; }
    char *mpath = yb_printf("%s/MEMORY.md", j->dir), *mark = yb_printf("%s.turn", j->rec), *rdir = yb_printf("%s/bots/memory", CORE.data_dir);
    yb_fs_mkdirs(rdir, YB_FS_SHARED, NULL);
    free(rdir);
    if (j->op == OP_UNDO) { char *a = not_later(j->a1, j->a3), *r = not_later(j->a2, j->a3); free(j->a1); free(j->a2); j->a1 = a; j->a2 = r; }
    if (j->op == OP_SAVE) { save_work(j, mpath, mark); free(mpath); free(mark); return; }
    for (int tries = 0; tries < MEM_WRITE_TRIES; tries++) {
        size_t fn = 0, rn = 0;
        bool big_f, big_r;
        char *F = read_text(mpath, &fn, &big_f), *R = read_text(j->rec, &rn, &big_r);
        if (big_f || big_r) { j->failed = true; free(F); free(R); break; }   /* (past MEM_READ_MAX: left alone) */
        if (!F) F = yb_strdup("");
        bool have_rec = R != NULL;
        const char *base = have_rec ? R : F;
        size_t bn = have_rec ? rn : fn;
        char *newF = NULL, *newR = NULL;
        yb_buf_free(&j->added); yb_buf_free(&j->removed); yb_buf_free(&j->pending); yb_buf_free(&j->archived);
        j->nadded = j->nremoved = j->npending = j->nrestored = 0;
        if (j->op == OP_BEGIN) {
            if (j->accept && (!have_rec || rn != fn || memcmp(R, F, fn))) {   /* between turns: the owner's */
                if (have_rec) yc_mem_diff(R, rn, F, fn, &j->added, &j->removed, &j->nadded, &j->nremoved);
                newR = yb_strdup(F);
            }
            yb_fs_write_atomic(mark, "1", 1, YB_FS_FILE_SHARED, NULL);
        } else if (j->op == OP_TURN) {
            free(j->left);
            j->left = yc_bot_memory_view(F, fn);
            if (!have_rec) newR = yb_strdup(F);   /* (none yet: the file as it is) */
            else {
                yc_mem_result r;
                j->turn.guard = j->a3;
                yc_mem_reconcile(R, rn, F, fn, &j->turn, &r);
                newF = r.file;
                r.file = NULL;
                if (r.narchived) { j->archived = r.archived; memset(&r.archived, 0, sizeof r.archived); }   /* (appended once MEMORY.md is written) */
                const char *after = newF ? newF : F;
                if (strlen(after) != rn || memcmp(after, R, rn)) newR = yb_strdup(after);
                lines_to(&j->added, &j->nadded, r.added.p);
                lines_to(&j->removed, &j->nremoved, r.removed.p);
                lines_to(&j->pending, &j->npending, r.pending.p);
                j->nrestored = r.nrestored;
                yc_mem_result_free(&r);
            }
        } else if (j->op == OP_TIDY_PREP) {   /* the lines numbered, for the bot; nothing written */
            yb_buf shown = { 0 }, keys = { 0 };
            int count = 0;
            yc_mem_tidy_list(F, fn, &shown, &keys, &count);
            free(j->a1); free(j->a2);
            j->a1 = shown.len ? yb_buf_take(&shown) : yb_strdup("");
            j->a2 = keys.len ? yb_buf_take(&keys) : yb_strdup("");
            j->why = count;
            yb_buf_free(&shown); yb_buf_free(&keys);
        } else if (j->op == OP_TIDY) {   /* a1 the identities to take out (the owner's left), a2 the lines to add */
            char *cur[2] = { yb_strndup(F, fn), yb_strndup(base, bn) };
            bool changed[2] = { false, false };
            for (int s = 0; s < 2; s++) {
                yc_mem_facts fs;
                yc_mem_parse(cur[s], strlen(cur[s]), &fs);
                for (const char *p = j->a1; p && *p;) {
                    const char *nl = strchr(p, '\n');
                    char *key = yb_strndup(p, nl ? (size_t)(nl - p) : strlen(p));
                    bool owners = false;
                    for (int i = 0; i < fs.n; i++) if (!strcmp(fs.f[i].key, key)) owners |= fs.f[i].prot;
                    char *next = owners ? NULL : yc_mem_replace(cur[s], strlen(cur[s]), key, "");
                    if (next) { free(cur[s]); cur[s] = next; changed[s] = true; }
                    free(key);
                    p = nl ? nl + 1 : p + strlen(p);
                }
                yc_mem_facts_free(&fs);
                for (const char *p = j->a2; p && *p;) {
                    const char *nl = strchr(p, '\n');
                    char *line = yb_strndup(p, nl ? (size_t)(nl - p) : strlen(p));
                    char *next = yc_mem_add(cur[s], strlen(cur[s]), line);
                    if (next) { free(cur[s]); cur[s] = next; changed[s] = true; }
                    free(line);
                    p = nl ? nl + 1 : p + strlen(p);
                }
            }
            if (changed[0]) newF = cur[0]; else free(cur[0]);
            if (changed[1] || !have_rec) newR = changed[1] ? cur[1] : yb_strdup(newF ? newF : F);
            if (!(changed[1] || !have_rec)) free(cur[1]);
            if (newR) yc_mem_diff(base, bn, newR, strlen(newR), &j->added, &j->removed, &j->nadded, &j->nremoved);
        } else if (j->op == OP_REMEMBER && j->pending_only) {
            lines_to(&j->pending, &j->npending, j->a1);
        } else {
            int why = 0, why_r = 0;
            newF = op_on(j, F, fn, &why);
            newR = op_on(j, base, bn, &why_r);
            /* (a line gone from the file still counts as the record has it: the owner's says so) */
            j->why = newF || newR ? 0 : why == 2 || why_r == 2 ? 2 : why == 3 || why_r == 3 ? 3 : 1;
            if (newR) yc_mem_diff(base, bn, newR, strlen(newR), &j->added, &j->removed, &j->nadded, &j->nremoved);
            if (!newR && have_rec == false && newF) newR = yb_strdup(newF);
        }
        bool wrote = !newF || write_if_same(mpath, F, fn, newF);
        if (wrote && newR) yb_fs_write_atomic(j->rec, newR, strlen(newR), YB_FS_FILE_SHARED, NULL);
        free(F); free(R); free(newF); free(newR);
        if (wrote && j->archived.len) {   /* M4: written back after a tidy-up took it out: into memory/archive.md instead */
            char *ap = yb_printf("%s/memory/archive.md", j->dir);
            size_t an = 0;
            bool abig;
            char *old = read_text(ap, &an, &abig);
            char *all = yb_printf("%s%s%s", old ? old : "", old && an && old[an - 1] != '\n' ? "\n" : "", j->archived.p);
            if (!abig) yb_fs_write_atomic(ap, all, strlen(all), YB_FS_FILE_SHARED, NULL);
            free(all); free(old); free(ap);
        }
        if (wrote) break;
        if (tries == MEM_WRITE_TRIES - 1) j->failed = true;   /* (it kept changing: the record stays, the next turn's end again) */
    }
    if (j->op == OP_TURN && j->last && !j->failed) yb_fs_remove(mark, NULL);
    free(mpath); free(mark);
}

/* ---- back on the loop ---- */
static int pending_count(int64_t bot) {
    if (bot > 0 && bot < (int64_t)(sizeof pending_counts / sizeof *pending_counts)) return pending_counts[bot];
    return yc_store_mem_pending_count(bot);
}

int yc_memory_pending(int64_t bot) { return pending_count(bot); }

static void count_again(int64_t bot) {
    if (bot > 0 && bot < (int64_t)(sizeof pending_counts / sizeof *pending_counts)) pending_counts[bot] = yc_store_mem_pending_count(bot);
}

static void tidy_start(mem_job *j);
static void tidy_failed(int64_t bot, bool said);

static void mem_after(void *u, bool ran) {
    mem_job *j = u;
    bool home = yc_bot_project(j->bot) > 0;
    if (j->op == OP_TIDY_PREP) { if (ran && home && !j->failed) tidy_start(j); else tidy_failed(j->bot, false); job_free(j); return; }
    if (ran && home && (j->nadded || j->nremoved))
        yc_store_mem_history_add(j->bot, j->by, j->label, j->thread, j->added.p ? j->added.p : "", j->removed.p ? j->removed.p : "", MEM_HISTORY_KEEP);
    if (ran && home && j->npending) {
        int dropped = 0;
        for (const char *p = j->pending.p; p && *p;) {
            const char *nl = strchr(p, '\n');
            char *line = yb_strndup(p, nl ? (size_t)(nl - p) : strlen(p));
            dropped += yc_store_mem_pending_add(j->bot, j->label, line, MEM_PENDING_KEEP);
            free(line);
            p = nl ? nl + 1 : p + strlen(p);
        }
        if (dropped) yc_toast(YC_T("core-memory-pending-full"), 1);
        count_again(j->bot);
    }
    if (home) { yc_res_invalidate((yc_rkey){ RK_BOT_MEMORY, j->bot, 0, NULL }); yc_bot_home_changed(j->bot); yc_bot_changed(j->bot); }
    if (j->op == OP_TURN && ran && j->left) {   /* what the turn wrote is known to its session: not told back as a change */
        yc_thread *t = yc_thread_get(j->thread);
        if (t && t->drv) { yc_bot_memory_seen(t, j->left); j->left = NULL; }
    }
    if (j->op == OP_SAVE) {   /* as files.c's save answers */
        yc_msg *m = yc_msg_new(EV_FILE_SAVED);
        m->thread = j->root;
        m->s1 = yb_strdup("MEMORY.md");
        m->i1 = ran && !j->failed;
        if (!m->i1) m->s2 = yc_t("core-save-failed", "MEMORY.md", NULL);
        yc_emit(m);
    }
    if (j->failed && !j->tool && j->op != OP_BEGIN && j->op != OP_SAVE) yc_toast(YC_T("core-memory-not-kept"), 1);
    if (j->tool) {
        const char *text = !ran || j->failed ? "MEMORY.md could not be changed now: try again later."
                         : j->pending_only ? "Kept for your owner to confirm: rules, preferences and decisions are theirs to make. Do not write it into MEMORY.md yourself."
                         : j->op == OP_REMEMBER ? (j->why == 0 ? "Remembered: the line is in MEMORY.md." : "MEMORY.md has that line already.")
                         : j->why == 0 ? "Forgotten: the line is out of MEMORY.md."
                         : j->why == 2 ? "That line is your owner's (a rule, a preference or a decision): only they can take it out. Ask them."
                         : j->why == 3 ? "More than one line matches: give more of its words, or the whole line."
                         : "No line of MEMORY.md matches that.";
        yc_mcp_memory_done(j->thread, text, !ran || j->failed || (j->op == OP_FORGET && j->why != 0), j->pending_only);
    } else if (j->op == OP_FORGET && j->why == 2) yc_toast(YC_T("core-memory-forget-failed"), 1);
    job_free(j);
}

static void run(mem_job *j) {
    char *key = yb_printf("bot:%lld", (long long)j->bot);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = key }, mem_work, mem_after, j);
    free(key);
}

/* ---- M4: tidying up ---- */
static const char TIDY_PROMPT[] =
    "[ycode: tidy your memory] These are the lines of your MEMORY.md, numbered. Those marked * are your owner's (rules, preferences, "
    "decisions): leave them. Take out lines that are repeated, out of date or no longer useful, and merge lines that say the same "
    "thing into one. Aim for at most 60 lines. Do not edit any file and do not use tools: answer with only one JSON object, "
    "{\"drop\": [the numbers of the lines to take out], \"add\": [at most 6 new lines, each \"Fact: ...\" or \"Lesson(scope): ...\", "
    "such as a merge of lines you drop]}. ycode makes the change.\n\n";

static int tidy_find(int64_t bot, int64_t thread) {
    for (int i = 0; i < TIDY_RUNS; i++) if (tidies[i].bot && (bot ? tidies[i].bot == bot : tidies[i].thread == thread)) return i;
    return -1;
}

static void tidy_forget(int i) { free(tidies[i].keys); memset(&tidies[i], 0, sizeof tidies[i]); }

static void tidy_failed(int64_t bot, bool said) {   /* in a row: at TIDY_FAILS the switch goes off */
    bool on;
    char day[16];
    int fails;
    yc_store_bot_tidy(bot, &on, day, sizeof day, &fails);
    fails++;
    if (fails >= TIDY_FAILS && on) { on = false; fails = 0; yc_toast(YC_T("core-memory-tidy-off"), 1); }
    else if (said) yc_toast(YC_T("core-memory-tidy-failed"), 1);
    yc_store_bot_tidy_set(bot, on, day, fails);
    int i = tidy_find(bot, 0);
    if (i >= 0) tidy_forget(i);
    yc_res_invalidate((yc_rkey){ RK_BOT_MEMORY, bot, 0, NULL });
}

static void tidy_start(mem_job *j) {   /* the numbered lines there: a thread of its home asked */
    int i = tidy_find(j->bot, 0);
    if (i < 0) return;
    if (j->why == 0) { tidy_forget(i); yc_res_invalidate((yc_rkey){ RK_BOT_MEMORY, j->bot, 0, NULL }); return; }   /* (nothing to tidy) */
    char *prompt = yb_printf("%s%s", TIDY_PROMPT, j->a1);
    yc_thread *t = yc_bot_new_thread_as(yc_bot_project(j->bot), YC_T("core-memory-tidy-title"), prompt, NULL, YC_FROM_TIDY, false);
    free(prompt);
    if (!t) { tidy_failed(j->bot, true); return; }
    tidies[i].thread = t->id;
    tidies[i].keys = j->a2;
    tidies[i].count = j->why;
    j->a2 = NULL;
}

static void tidy_now(int64_t bot) {
    if (yc_bot_project(bot) <= 0 || tidy_find(bot, 0) >= 0) return;   /* (one a home at a time) */
    int i = 0;
    while (i < TIDY_RUNS && tidies[i].bot) i++;
    if (i == TIDY_RUNS) return;
    tidies[i].bot = bot;
    char date[11];
    today(date);
    bool on;
    char day[16];
    int fails;
    yc_store_bot_tidy(bot, &on, day, sizeof day, &fails);
    yc_store_bot_tidy_set(bot, on, date, fails);
    yc_res_invalidate((yc_rkey){ RK_BOT_MEMORY, bot, 0, NULL });
    run(job_new(OP_TIDY_PREP, bot));
}

/* its answer, at its turn's end (after the turn's own reconcile: the same key, in order) */
static void tidy_answer(yc_thread *t, int i) {
    const char *answer = NULL;
    size_t an = 0;
    for (int k = t->nitems - 1; k >= 0 && !answer; k--)
        if (t->items[k].kind == IT_TEXT && t->items[k].text.p) { answer = t->items[k].text.p; an = t->items[k].text.len; }
    int64_t bot = tidies[i].bot;
    int *drop = malloc(sizeof(int) * YC_MEM_TIDY_DROPS), ndrop = 0, nadd = 0;
    if (!drop) abort();
    yb_buf adds = { 0 };
    char date[11];
    today(date);
    if (!answer || !yc_mem_tidy_ops(answer, an, tidies[i].count, drop, &ndrop, &adds, &nadd, date)) { free(drop); yb_buf_free(&adds); tidy_failed(bot, true); return; }
    yb_buf keys = { 0 };
    for (int d = 0; d < ndrop; d++) {   /* its numbers back to the lines' identities */
        int k = 1;
        for (const char *p = tidies[i].keys; p && *p; k++) {
            const char *nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            if (k == drop[d]) { yb_buf_append(&keys, p, len); yb_buf_puts(&keys, "\n"); break; }
            p = nl ? nl + 1 : p + len;
        }
    }
    free(drop);
    mem_job *j = job_new(OP_TIDY, bot);
    j->a1 = keys.len ? yb_buf_take(&keys) : yb_strdup("");
    j->a2 = adds.len ? yb_buf_take(&adds) : yb_strdup("");
    j->by = YC_MEMBY_TIDY;
    j->thread = t->id;
    yb_buf_free(&keys); yb_buf_free(&adds);
    bool on;
    char day[16];
    int fails;
    yc_store_bot_tidy(bot, &on, day, sizeof day, &fails);
    yc_store_bot_tidy_set(bot, on, day, 0);
    tidy_forget(i);
    run(j);
}

void yc_memory_tick(void) {   /* each night's, for the homes whose switch is on */
    struct tm tm;
    yb_localtime(yc_bot_now(), &tm);
    if (tm.tm_hour != TIDY_HOUR) return;
    char date[11];
    today(date);
    for (int i = 0;; i++) {
        int64_t b = yc_bot_nth(i);
        if (!b) break;
        bool on;
        char day[16];
        int fails;
        yc_store_bot_tidy(b, &on, day, sizeof day, &fails);   /* (a small read a home, once a tick) */
        if (on && strcmp(day, date) && !yc_bot_paused(b)) tidy_now(b);
    }
}

/* P5a: CMD_SAVE_FILE in a bot's home: its MEMORY.md as the owner's change; AGENTS.md and CLAUDE.md, which ycode writes
 * again each turn, refused. False: not one of those (an ordinary save) */
bool yc_memory_save(int64_t root, const char *rel, const char *data, size_t n) {
    int64_t project = yc_root_project(root), bot = project > 0 ? yc_bot_of_project(project) : 0;
    if (bot <= 0 || !rel || !yc_root_path(root) || !yc_project_get(project) || strcmp(yc_root_path(root), yc_project_get(project)->path)) return false;
    if (!strcmp(rel, "AGENTS.md") || !strcmp(rel, "CLAUDE.md")) {
        yc_msg *m = yc_msg_new(EV_FILE_SAVED);
        m->thread = root;
        m->s1 = yb_strdup(rel);
        m->s2 = yc_t("core-bot-generated", rel, NULL);
        yc_emit(m);
        return true;
    }
    if (strcmp(rel, "MEMORY.md") || memchr(data, 0, n)) return false;   /* (a NUL in it: saved as any file, the turn's end reads it) */
    mem_job *j = job_new(OP_SAVE, bot);
    j->a1 = yb_strndup(data, n);
    j->root = root;
    j->by = YC_MEMBY_OWNER;
    run(j);
    return true;
}

/* ---- the turns ---- */
void yc_memory_before_turn(yc_thread *t, int64_t bot) {   /* bot.c, before its AGENTS.md is written (the same key: in order) */
    mem_job *j = job_new(OP_BEGIN, bot);
    j->accept = !others(t, false);   /* no other turn in the home: the file's changes since are the owner's */
    j->by = YC_MEMBY_OWNER;
    bool accept = j->accept;
    run(j);
    if (accept) yc_botskill_before_turn(t, bot);   /* (its skills the same way: botskill.c) */
}

void yc_memory_turn_ended(yc_thread *t) {
    if (!in_home(t)) return;
    int64_t bot = yc_bot_of_project(t->project);
    mem_job *j = job_new(OP_TURN, bot);
    j->turn.owner = owner_turn(t);
    j->turn.from = j->turn.owner ? NULL : yb_strdup(t->title && *t->title ? t->title : "?");
    j->label = yb_strdup(t->title ? t->title : "");
    j->by = j->turn.owner ? YC_MEMBY_BOT : by_of(t);
    j->thread = t->id;
    j->last = !others(t, false);
    yc_botskill_turn_ended(t, bot, j->turn.owner);   /* (first: the marker goes with this job) */
    if (!j->turn.owner) {   /* M4: what tidy-ups took out lately, by identity ("\nkey\n" each) */
        char *lines = yc_store_mem_tidied(bot, yc_bot_now() - (int64_t)TIDY_GUARD_DAYS * 86400);
        yb_buf g = { 0 };
        for (const char *p = lines; p && *p;) {
            const char *nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            char *key = yc_mem_key_of(p, len);
            if (key) { yb_buf_puts(&g, "\n"); yb_buf_puts(&g, key); yb_buf_puts(&g, "\n"); }
            free(key);
            p = nl ? nl + 1 : p + len;
        }
        j->a3 = g.len ? yb_buf_take(&g) : NULL;
        yb_buf_free(&g);
        free(lines);
    }
    run(j);
    int ti = tidy_find(0, t->id);
    if (ti >= 0) tidy_answer(t, ti);
}

/* at start: pending counts; a home whose turn was cut off (its marker left) reconciled as not the owner's */
void yc_memory_load(void) {
    for (size_t b = 1; b < sizeof pending_counts / sizeof *pending_counts; b++) pending_counts[b] = 0;
    for (int i = 0;; i++) {
        int64_t b = yc_bot_nth(i);
        if (!b) break;
        if (yc_bot_project(b) <= 0) continue;
        count_again(b);
        char *rec = record_path(b), *mark = yb_printf("%s.turn", rec);
        bool cut = yb_fs_exists(mark);   /* (a small stat at start, before the loop runs) */
        free(rec); free(mark);
        yc_botskill_load(b, cut);
        if (!cut) continue;
        mem_job *j = job_new(OP_TURN, b);
        j->turn.owner = false;
        j->turn.from = yb_strdup(YC_T("core-memory-cut-off"));
        j->label = yb_strdup(j->turn.from);
        j->by = YC_MEMBY_INTERRUPTED;
        j->last = true;
        run(j);
    }
}

/* a home taken down: its rows now, its record and marker on the pool */
static void forget_work(void *u) { char *rec = u, *mark = yb_printf("%s.turn", rec); yb_fs_remove(rec, NULL); yb_fs_remove(mark, NULL); free(mark); }
static void forget_after(void *u, bool ran) { (void)ran; free(u); }

void yc_memory_forget_bot(int64_t bot) {
    yc_store_mem_forget_bot(bot);
    if (bot > 0 && bot < (int64_t)(sizeof pending_counts / sizeof *pending_counts)) pending_counts[bot] = 0;
    char *key = yb_printf("bot:%lld", (long long)bot);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP, .serial = key }, forget_work, forget_after, record_path(bot));
    free(key);
}

/* ---- the tools (mcp.c): true when the answer comes later (yc_mcp_memory_done), else *now the answer at once ---- */
static int kind_of(const char *s) {
    for (int k = 1; s && k < YC_MEM_KINDS; k++) if (!strcasecmp(s, yc_mem_kind_word(k))) return k;
    return s && *s ? -1 : YC_MEM_FACT;
}

bool yc_memory_tool(yc_thread *t, const char *name, const char *text, const char *kind, const char *scope, char **now) {
    *now = NULL;
    if (!in_home(t)) { *now = yb_strdup("Memory tools work in a bot's home only."); return false; }
    int64_t bot = yc_bot_of_project(t->project);
    bool owner = owner_turn(t);
    char date[11];
    today(date);
    if (!strcmp(name, "remember")) {
        int k = kind_of(kind);
        if (k < 0) { *now = yb_strdup("kind is one of Rule, Prefers, Decided, Lesson, Fact."); return false; }
        char *line = yc_mem_line(k, scope, text, date, owner ? NULL : (t->title ? t->title : "?"));
        if (!line) { *now = yb_strdup("The line could not be made: one line of text (up to 1000 bytes), a scope up to 40 without brackets."); return false; }
        mem_job *j = job_new(OP_REMEMBER, bot);
        j->a1 = line;
        j->pending_only = !owner && yc_mem_owner_kind(k);   /* the owner's kinds, in a turn not theirs: asked about */
        j->tool = true;
        j->thread = t->id;
        j->label = yb_strdup(t->title ? t->title : "");
        j->by = owner ? YC_MEMBY_BOT : by_of(t);
        run(j);
        return true;
    }
    if (!strcmp(name, "forget")) {
        if (!text || !*text) { *now = yb_strdup("text: the line, or enough of its words."); return false; }
        mem_job *j = job_new(OP_FORGET, bot);
        j->a1 = yb_strdup(text);
        j->may_prot = owner;
        j->tool = true;
        j->thread = t->id;
        j->label = yb_strdup(t->title ? t->title : "");
        j->by = owner ? YC_MEMBY_BOT : by_of(t);
        run(j);
        return true;
    }
    *now = yb_strdup("Unknown memory tool.");
    return false;
}

/* ---- the window's (CMD_BOT_MEMORY): the owner's own ---- */
void yc_memory_command(int64_t bot, int op, int64_t row, const char *s1, const char *s2) {
    if (yc_bot_project(bot) <= 0) return;
    if (op == YC_MEMCMD_DROP) {   /* a pending line not taken */
        free(yc_store_mem_pending_take(row, bot));
        count_again(bot);
        yc_res_invalidate((yc_rkey){ RK_BOT_MEMORY, bot, 0, NULL });
        yc_bot_changed(bot);
        return;
    }
    if (op == YC_MEMCMD_TIDY) { tidy_now(bot); return; }
    if (op == YC_MEMCMD_TIDY_AUTO) {
        bool on;
        char day[16];
        int fails;
        yc_store_bot_tidy(bot, &on, day, sizeof day, &fails);
        yc_store_bot_tidy_set(bot, row != 0, day, 0);
        yc_res_invalidate((yc_rkey){ RK_BOT_MEMORY, bot, 0, NULL });
        return;
    }
    mem_job *j = NULL;
    if (op == YC_MEMCMD_ACCEPT) {
        char *line = yc_store_mem_pending_take(row, bot);
        count_again(bot);
        if (!line) return;
        j = job_new(OP_ACCEPT, bot);
        j->a1 = line;
    } else if (op == YC_MEMCMD_EDIT && s1 && s2) {
        char *key = yc_mem_key_of(s1, strlen(s1));
        if (!key) return;
        j = job_new(OP_EDIT, bot);
        j->a1 = key;
        j->a2 = yb_strdup(s2);
    } else if (op == YC_MEMCMD_FORGET && s1) {
        j = job_new(OP_FORGET, bot);
        j->a1 = yb_strdup(s1);
        j->may_prot = true;
    } else if (op == YC_MEMCMD_UNDO) {
        char *added, *removed, *later;
        if (!yc_store_mem_undo_info(row, bot, &added, &removed, &later)) return;
        j = job_new(OP_UNDO, bot);
        j->a1 = added;
        j->a2 = removed;
        j->a3 = later;
        j->by = YC_MEMBY_UNDO;
    }
    if (!j) return;
    if (op != YC_MEMCMD_UNDO) j->by = YC_MEMBY_OWNER;
    run(j);
}

/* ---- RK_BOT_MEMORY: extra its home's folder (the loop's); on the IO lane: the facts as the file has them, the
 * pending lines and the newest changes ---- */
char *yc_memory_extra(int64_t bot) {   /* its folder \t its switch \t a tidy-up going (the loop's) */
    char *dir = yc_bot_folder(bot);
    bool on;
    char day[16];
    int fails;
    yc_store_bot_tidy(bot, &on, day, sizeof day, &fails);
    char *s = yb_printf("%s\t%d\t%d", dir ? dir : "", on, tidy_find(bot, 0) >= 0);
    free(dir);
    return s;
}

YC_RES_COMPUTE(yc_res_bot_memory) {
    (void)root;
    char *store = yc_store_mem_json(key.id, n);
    if (!store) { *err = yb_strdup(YC_T("core-load-failed")); return NULL; }
    yyjson_doc *sd = yyjson_read(store, *n, 0);
    free(store);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_doc_get_root(sd) ? yyjson_val_mut_copy(d, yyjson_doc_get_root(sd)) : yyjson_mut_obj(d);
    yyjson_doc_free(sd);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_val *pv, *pa = yyjson_mut_obj_get(o, "pending");   /* each pending line's kind and words, as the facts' */
    size_t pi, pn;
    yyjson_mut_arr_foreach(pa, pi, pn, pv) {
        const char *line = yyjson_mut_get_str(yyjson_mut_obj_get(pv, "line"));
        yc_mem_facts one;
        yc_mem_parse(line, line ? strlen(line) : 0, &one);
        if (one.n) {
            yyjson_mut_obj_add_strncpy(d, pv, "text", line + one.f[0].text_at, one.f[0].text_len);
            yyjson_mut_obj_add_int(d, pv, "kind", one.f[0].kind);
        }
        yc_mem_facts_free(&one);
    }
    const char *t1 = extra ? strchr(extra, '\t') : NULL, *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
    yyjson_mut_obj_add_bool(d, o, "tidy", t1 && t1[1] == '1');
    yyjson_mut_obj_add_bool(d, o, "tidying", t2 && t2[1] == '1');
    char *path = extra ? yb_printf("%.*s/MEMORY.md", (int)(t1 ? (size_t)(t1 - extra) : strlen(extra)), extra) : NULL;
    size_t fn = 0;
    bool big = false;
    char *text = path ? read_text(path, &fn, &big) : NULL;
    free(path);
    yc_mem_facts fs;
    yc_mem_parse(text, fn, &fs);
    yyjson_mut_val *facts = yyjson_mut_arr(d);
    for (int i = 0; i < fs.n; i++) {
        yyjson_mut_val *f = yyjson_mut_arr_add_obj(d, facts);
        yyjson_mut_obj_add_strncpy(d, f, "line", text + fs.f[i].at, fs.f[i].len);
        yyjson_mut_obj_add_strncpy(d, f, "text", text + fs.f[i].text_at, fs.f[i].text_len);
        yyjson_mut_obj_add_int(d, f, "kind", fs.f[i].kind);
        yyjson_mut_obj_add_bool(d, f, "owner", fs.f[i].prot);
        yyjson_mut_obj_add_bool(d, f, "marked", fs.f[i].marked);
        if (fs.f[i].marked) {   /* where it came from: after its mark */
            const char *ls = text + fs.f[i].at, *le = ls + fs.f[i].len, *m = NULL;
            for (const char *q = ls; q + 9 <= le; q++) if (!memcmp(q, " \xc2\xb7 from: ", 9)) m = q + 9;
            if (m) yyjson_mut_obj_add_strncpy(d, f, "from", m, (size_t)(le - m));
        }
    }
    yyjson_mut_obj_add_val(d, o, "facts", facts);
    yyjson_mut_obj_add_bool(d, o, "more", fs.more || big);
    yc_mem_facts_free(&fs);
    free(text);
    char *out = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return out;
}
