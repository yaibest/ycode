/* Projects, threads and their items, kept on the core thread, persisted to
 * SQLite and mirrored to the UI as EV_* messages. Drivers report what the
 * agent does through the yc_ev_* functions; they never touch items directly. */
#include "core/core_internal.h"
#include "core/agent/errand.h"
#include "core/agent/logintext.h"
#include "core/agent/tasks.h"
#include "core/usage/usage.h"
#include "present/toolrow.h"
#include "tool/tooldetail.h"
#include "proto/route.h"
#include "core/mcp/mcp.h"
#include "core/mcp/owncall.h"
#include "core/res.h"
#include "proto/items.h"
#include "core/lanes.h"
#include "core/lead/leads.h"
#include "core/store.h"
#include "core/git/turnfolders.h"
#include "core/git/wttrees.h"
#include "proto/wire.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

/* K1 (below, yc_appends_flush): the threads whose streamed text waits for the loop turn's end; past APPEND_THREADS the
 * oldest is sent first */
#define APPEND_THREADS 64
static int64_t append_waiting[APPEND_THREADS];
static int nappend_waiting;
static uv_check_t append_check;

yc_core CORE;

extern void (*yc_core_wake)(void);

/* ---- roots: each folder a project or a worktree is, numbered: the id of its resources' keys ---- */

static char **roots;
static int nroots, caproots;

int64_t yc_root_of(const char *raw) {
    if (!raw) return 0;
    char fwd[4096], *path = fwd;   /* one key for "C:\\a" and "C:/a" (Windows) */
    size_t n = strlen(raw);
    if (n < sizeof fwd) { memcpy(fwd, raw, n + 1); yb_path_fwd(fwd); } else path = (char *)raw;
    for (int i = 0; i < nroots; i++) if (!strcmp(roots[i], path)) return i + 1;
    if (nroots == caproots) {
        caproots = caproots ? caproots * 2 : 16;
        roots = realloc(roots, sizeof *roots * (size_t)caproots);
        if (!roots) abort();
    }
    roots[nroots++] = yb_strdup(path);
    return nroots;
}

const char *yc_root_path(int64_t id) { return id >= 1 && id <= nroots ? roots[id - 1] : NULL; }

bool yc_root_in_use(int64_t id) {
    const char *path = yc_root_path(id);
    if (!path) return false;
    for (yc_project *p = CORE.projects; p; p = p->next) if (p->path && !strcmp(p->path, path)) return true;
    for (yc_thread *t = CORE.threads; t; t = t->next) if (!strcmp(yc_thread_cwd(t), path)) return true;
    const yc_tree *w = yc_tree_at_path(path);
    return w && w->state != YC_WT_DELETED;
}

void yc_emit(yc_msg *m) {
    switch (m->kind) {   /* batch 14 D1: a thread changed: its project's EV_PROJECT_SUMMARY counted again at the end of this turn */
    case EV_THREAD: case EV_THREAD_GONE: case EV_LEAD: yc_project_dirty(m->project); break;
    case EV_STATUS: case EV_SUMMARY: { yc_thread *t = yc_thread_get(m->thread); if (t) { yc_project_dirty(t->project); yc_project_dirty(t->home); } break; }
    default: break;
    }
    yc_route(m);   /* clients.c: to whom */
}

void yc_toast(const char *text, int tone) {
    yc_msg *m = yc_msg_new(EV_TOAST);
    m->s1 = yb_strdup(text);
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

/* the project a root is of: the one whose folder it is, or whose thread's worktree it is (its own, or an attached one); 0 none */
int64_t yc_root_project(int64_t root) {
    const char *folder = yc_root_path(root);
    if (!folder) return 0;
    for (yc_project *p = CORE.projects; p; p = p->next) if (p->path && !strcmp(p->path, folder)) return p->id;
    for (yc_thread *t = CORE.threads; t; t = t->next) if (t->worktree && !strcmp(t->worktree, folder)) return t->project;
    const yc_tree *w = yc_tree_at_path(folder);
    if (w) return w->project;
    return 0;
}

const char *yc_thread_cwd(yc_thread *t) {
    if (t->errand) return yc_errand_cwd(t);
    if (t->worktree && *t->worktree) return t->worktree;
    yc_project *p = yc_project_get(t->project);
    return p ? p->path : ".";
}

void yc_emit_project(yc_project *p) {
    yc_msg *m = yc_msg_new(EV_PROJECT);
    m->project = p->id;
    m->s1 = yb_strdup(p->name);
    m->s2 = yb_strdup(p->path);
    m->i1 = (int)yc_root_of(p->path);
    m->i2 = (int)yc_bot_of_project(p->id);   /* a bot's folder: its id, 0 none */
    m->i3 = p->sort_order;
    m->ver = (uint64_t)p->space;
    m->seq = p->group;
    if (p->icon && p->icon[0] == '=') m->s3 = yb_strdup(p->icon + 1);   /* its tile's name (12-10) */
    yc_emit(m);
    yc_project_dirty(p->id);   /* (a new one: its first summary) */
}

void yc_emit_thread(yc_thread *t) {
    yc_msg *m = yc_msg_new(EV_THREAD);
    m->thread = t->id;
    m->project = t->project;
    m->s1 = yb_strdup(t->title);
    m->s2 = yb_strdup(t->agent);
    m->s3 = yb_strdup(t->branch);
    m->s4 = yb_strdup(t->worktree);
    m->i1 = t->status;
    m->i2 = (int)(uint32_t)t->updated;   /* seconds, as 32 bits without a sign (to 2106): the list orders by them, a minute is too coarse */
    m->i3 = (int)yc_root_of(yc_thread_cwd(t));
    m->ver = (uint64_t)(t->parent > 0 ? t->parent : 0);
    m->seq = t->parent_seq;
    m->base = (uint64_t)(t->origin > 0 ? t->origin : 0);   /* G44: the thread that started it */
    const int64_t back = t->taken && t->origin > 0 ? t->origin : 0;
    const int64_t home = yc_thread_home(t);
    if (t->role || t->driven || back || t->work || home != t->project) {   /* (msg.h: what is after the last that is there is left out) */
        const char *role = t->role ? t->role : "";
        const long long by = back ? 0 : (long long)t->driven;
        m->blob = home != t->project && !t->parent ? yb_printf("%s\x1f%lld\x1f%lld\x1f%lld\x1f%lld", role, by, (long long)back, (long long)t->work, (long long)home)
                : t->work ? yb_printf("%s\x1f%lld\x1f%lld\x1f%lld", role, by, (long long)back, (long long)t->work)
                : back ? yb_printf("%s\x1f" "0\x1f%lld", role, (long long)back)
                : t->driven ? yb_printf("%s\x1f%lld", role, by) : yb_strdup(role);
        m->nblob = strlen(m->blob);
    }
    yc_emit(m);
}

static int64_t now_ms(void) { return (int64_t)(yb_now() * 1000.0); }

void yc_set_status(yc_thread *t, int status) {
    bool turn_starts = status == TH_STARTING || (status == TH_RUNNING && t->status != TH_RUNNING && t->status != TH_STARTING);
    t->status = status;
    t->idle_since = status == TH_IDLE ? yb_now() : 0;
    yc_msg *m = yc_msg_new(EV_STATUS);
    m->thread = t->id;
    m->i1 = status;
    yc_emit(m);
    if (turn_starts) {   /* the last turn's changes are not waiting any more: the person went on */
        t->turn_started_ms = now_ms();
        t->tells = 0;   /* J57: tell_driver's count is a turn's */
        t->errands = 0;
        int keep = 0;   /* the last turn's sub-agents go, those still running stay */
        for (int k = 0; k < t->nsubs; k++) if (!t->subs[k].ended_ms) t->subs[keep++] = t->subs[k];
        t->nsubs = keep;
        if (t->review.turn) yc_set_review(t, NULL);
        else yc_emit_summary(t);
        if (t->id > 0 && !t->parent) {   /* it works now: the list's newest (sorted by this time), not where its last turn left it */
            yc_save_thread(t);
            yc_emit_thread(t);
        }
    }
    if (turn_starts || status == TH_IDLE || status == TH_ERROR)   /* its agent's changes start, or end with the turn */
        yc_res_invalidate((yc_rkey){ RK_AGENTCHG, t->id, 0, NULL });
}

/* s's first line (to a tab or a newline) is kind */
static bool kind_is(const yb_buf *s, const char *kind) {
    size_t n = strlen(kind);
    return s->len >= n && !strncmp(s->p, kind, n) && (s->len == n || s->p[n] == '\t' || s->p[n] == '\n');
}

/* n bytes of text as one field of a line: tabs and newlines as spaces, at most YC_BG_WHAT bytes, not cut inside a character */
static void field(yb_buf *b, const char *text, size_t n) {
    if (n > YC_BG_WHAT) { n = YC_BG_WHAT; while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) n--; }
    for (size_t i = 0; i < n; i++) { char c = text[i] == '\t' || text[i] == '\n' || text[i] == '\r' ? ' ' : text[i]; yb_buf_append(b, &c, 1); }
}

/* ---- background tasks: their times, the ones just ended (msg.h EV_SUMMARY) ---- */

typedef struct yc_bg_state {
    struct { char id[YC_BG_ID]; int64_t ms; } since[YC_BG_TASKS];   /* when each listed task was first seen (Unix ms):
                                                                     * kept across the agent's new lists by id */
    int nsince;
    struct {
        char id[YC_BG_ID], kind[8], what[YC_BG_WHAT + 1];
        int how;                 /* YC_BG_END_* */
        bool note_due;           /* its note waits for the hold's release (yc_bg_hold) */
        int64_t since, ended, limit;   /* Unix ms; limit ms, 0 none known */
    } ended[YC_BG_ENDED];        /* oldest first; past YC_BG_ENDED the oldest dropped */
    int nended;
    bool hold;
    /* RK_BGCMD: each task's command whole (yc_ev_bg_command), oldest first; kept while its task is listed or just ended, or
     * for YC_BG_LINGER_MS after it came (the agent may name it before it lists it); past YC_BG_CMDS the oldest dropped */
    struct { char id[YC_BG_ID]; char *cmd; int64_t at; } cmds[YC_BG_CMDS];
    int ncmds;
} yc_bg_state;

static yc_bg_state *bgs_of(yc_thread *t) {
    if (!t->bgs && !(t->bgs = calloc(1, sizeof *t->bgs))) abort();
    return t->bgs;
}

/* field k (0 the id) of a line of n bytes: its start and length; NULL (length 0) past the line's fields */
static const char *bg_field(const char *line, size_t n, int k, size_t *len) {
    const char *f = line, *end = line + n;
    for (int i = 0; i < k; i++) {
        const char *tab = memchr(f, '\t', (size_t)(end - f));
        if (!tab) { *len = 0; return NULL; }
        f = tab + 1;
    }
    const char *tab = memchr(f, '\t', (size_t)(end - f));
    *len = (size_t)((tab ? tab : end) - f);
    return f;
}

static void bg_copy(char *dst, size_t cap, const char *src, size_t n) {   /* cut at a character when it does not fit */
    if (!src) n = 0;
    if (n >= cap) n = yb_utf8_cut(src, n, cap - 1);
    if (n) memcpy(dst, src, n);
    dst[n] = 0;
}

static bool bg_same(const char *kept, const char *id, size_t n) {
    if (n >= YC_BG_ID) n = YC_BG_ID - 1;
    return strlen(kept) == n && !memcmp(kept, id, n);
}

static int64_t bg_since_of(const yc_thread *t, const char *id, size_t n) {
    for (int k = 0; t->bgs && k < t->bgs->nsince; k++) if (bg_same(t->bgs->since[k].id, id, n)) return t->bgs->since[k].ms;
    return 0;
}

static int bg_ended_find(const yc_thread *t, const char *id, size_t n) {
    for (int k = 0; t->bgs && k < t->bgs->nended; k++) if (bg_same(t->bgs->ended[k].id, id, n)) return k;
    return -1;
}

static bool bg_listed(const char *lines, const char *id, size_t n) {
    for (const char *line = lines; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line), idn;
        const char *f = bg_field(line, len, 0, &idn);
        if (f && idn == n && !memcmp(f, id, n)) return true;
        line = end ? end + 1 : NULL;
    }
    return false;
}

static void bg_took(char *out, size_t cap, int64_t ms) {   /* "1:02:03", "2:03": no words (the core sends no English) */
    long long s = ms > 0 ? (long long)(ms / 1000) : 0;
    if (s >= 3600) yb_snprintf(out, cap, "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    else yb_snprintf(out, cap, "%lld:%02lld", s / 60, s % 60);
}

static void bg_note(yc_thread *t, int i) {
    yc_bg_state *b = t->bgs;
    if (b->hold) { b->ended[i].note_due = true; return; }
    b->ended[i].note_due = false;
    int how = b->ended[i].how;
    char took[32];
    if (how == YC_BG_END_TIMEOUT) bg_took(took, sizeof took, b->ended[i].limit);   /* its limit */
    else bg_took(took, sizeof took, b->ended[i].since > 0 ? b->ended[i].ended - b->ended[i].since : 0);   /* how long it ran */
    const char *id = how == YC_BG_END_FAILED ? "core-bg-failed" : how == YC_BG_END_TIMEOUT ? "core-bg-timeout" : how == YC_BG_END_GONE ? "core-bg-gone" : "core-bg-killed";
    char *note = yc_t(id, b->ended[i].what[0] ? b->ended[i].what : b->ended[i].id, took);
    yc_add_note(t, IT_INFO, note);
    free(note);
}

static void bg_set_how(yc_thread *t, int i, int how) {
    yc_bg_state *b = t->bgs;
    /* killed at its time limit (its start is when the core saw it, a little late: 3 s of slack) */
    if (how == YC_BG_END_KILLED && b->ended[i].limit > 0 && b->ended[i].since > 0 && b->ended[i].ended - b->ended[i].since >= b->ended[i].limit - 3000)
        how = YC_BG_END_TIMEOUT;
    b->ended[i].how = how;
    if (how == YC_BG_END_FAILED || how == YC_BG_END_TIMEOUT || how == YC_BG_END_KILLED || how == YC_BG_END_GONE) bg_note(t, i);
}

/* one of the list's lines (n bytes) into the ended ones; one there already only gets how, when it was not told */
static void bg_end(yc_thread *t, const char *line, size_t n, int how, int64_t now) {
    size_t idn, kn, wn, ln;
    const char *id = bg_field(line, n, 0, &idn), *kind = bg_field(line, n, 1, &kn), *what = bg_field(line, n, 2, &wn), *lim = bg_field(line, n, 5, &ln);
    if (!idn || (kind && kn == 5 && !memcmp(kind, "agent", 5))) return;   /* a sub-agent: its row says how it ended */
    int i = bg_ended_find(t, id, idn);
    if (i >= 0) { if (t->bgs->ended[i].how == YC_BG_END_LEFT && how != YC_BG_END_LEFT) bg_set_how(t, i, how); return; }
    yc_bg_state *b = bgs_of(t);
    if (b->nended == YC_BG_ENDED) { memmove(&b->ended[0], &b->ended[1], sizeof b->ended[0] * (YC_BG_ENDED - 1)); b->nended--; }   /* the oldest dropped */
    i = b->nended++;
    memset(&b->ended[i], 0, sizeof b->ended[i]);
    bg_copy(b->ended[i].id, sizeof b->ended[i].id, id, idn);
    bg_copy(b->ended[i].kind, sizeof b->ended[i].kind, kind, kn);
    bg_copy(b->ended[i].what, sizeof b->ended[i].what, what, wn);
    char num[24];
    bg_copy(num, sizeof num, lim, ln);
    b->ended[i].limit = strtoll(num, NULL, 10);
    b->ended[i].since = bg_since_of(t, id, idn);
    b->ended[i].ended = now;
    bg_set_how(t, i, how);
}

static void bg_cmds_free(yc_bg_state *b) {
    for (int i = 0; i < b->ncmds; i++) free(b->cmds[i].cmd);
    b->ncmds = 0;
}

void yc_bg_prune(yc_thread *t) {
    yc_bg_state *b = t->bgs;
    if (!b) return;
    int64_t old = now_ms() - YC_BG_LINGER_MS;
    int k = 0;
    for (int i = 0; i < b->nended; i++) if (b->ended[i].ended >= old || b->ended[i].note_due) b->ended[k++] = b->ended[i];
    b->nended = k;
    k = 0;
    for (int i = 0; i < b->ncmds; i++) {   /* a command: while its task is listed or just ended, or it came a moment ago */
        const char *id = b->cmds[i].id;
        size_t n = strlen(id);
        if (b->cmds[i].at >= old || bg_listed(t->bg, id, n) || bg_ended_find(t, id, n) >= 0) b->cmds[k++] = b->cmds[i];
        else free(b->cmds[i].cmd);
    }
    b->ncmds = k;
    if (!t->bg && !b->nended && !b->hold && !b->ncmds) { free(b); t->bgs = NULL; }
}

void yc_bg_free(yc_thread *t) {
    if (t->bgs) bg_cmds_free(t->bgs);
    free(t->bgs);
    t->bgs = NULL;
}

void yc_ev_bg_command(yc_thread *t, const char *id, const char *cmd) {
    size_t idn = id ? strlen(id) : 0, n = cmd ? strlen(cmd) : 0;
    if (!idn || !n) return;
    yc_bg_state *b = bgs_of(t);
    int i = 0;
    while (i < b->ncmds && !bg_same(b->cmds[i].id, id, idn)) i++;
    char *whole;
    if (n > YC_BG_CMD_MAX) {   /* cut at a character, marked */
        size_t keep = yb_utf8_cut(cmd, n, YC_BG_CMD_MAX);
        whole = yb_printf("%.*s \xe2\x80\xa6", (int)keep, cmd);
    } else whole = yb_strdup(cmd);
    if (i < b->ncmds) {
        bool same = !strcmp(b->cmds[i].cmd, whole);
        free(b->cmds[i].cmd);
        b->cmds[i].cmd = whole;
        b->cmds[i].at = now_ms();
        if (same) return;
    } else {
        if (b->ncmds == YC_BG_CMDS) { free(b->cmds[0].cmd); memmove(&b->cmds[0], &b->cmds[1], sizeof b->cmds[0] * (YC_BG_CMDS - 1)); b->ncmds--; }   /* the oldest dropped */
        i = b->ncmds++;
        bg_copy(b->cmds[i].id, sizeof b->cmds[i].id, id, idn);
        b->cmds[i].cmd = whole;
        b->cmds[i].at = now_ms();
    }
    yc_res_invalidate((yc_rkey){ RK_BGCMD, t->id, 0, b->cmds[i].id });
}

/* RK_BGCMD (in memory, on the loop): the command kept for the task, "" none */
char *yc_res_bgcmd_now(yc_rkey key, size_t *n, char **err) {
    (void)err;
    const yc_thread *t = key.id > 0 ? yc_thread_get(key.id) : NULL;
    const char *ours = yc_task_command(key.id, key.path);
    if (ours) { *n = strlen(ours); return yb_strdup(ours); }
    size_t idn = key.path ? strlen(key.path) : 0;
    for (int i = 0; t && t->bgs && idn && i < t->bgs->ncmds; i++)
        if (bg_same(t->bgs->cmds[i].id, key.path, idn)) { *n = strlen(t->bgs->cmds[i].cmd); return yb_strdup(t->bgs->cmds[i].cmd); }
    *n = 0;
    return yb_strdup("");
}

void yc_bg_hold(yc_thread *t, bool hold) {
    if (hold) { bgs_of(t)->hold = true; return; }
    if (!t->bgs) return;
    t->bgs->hold = false;
    for (int i = 0; i < t->bgs->nended; i++) if (t->bgs->ended[i].note_due) bg_note(t, i);
    yc_bg_prune(t);
}

/* EV_SUMMARY's blob: the background tasks (a sub-agent among them dropped while its row is listed; one already ended,
 * not), then those just ended, then the sub-agent rows (msg.h); NULL none */
static char *summary_tasks(yc_thread *t) {
    yb_buf b = { 0 };
    for (const char *line = t->bg; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line), idn;
        const char *kind = memchr(line, '\t', n), *id = bg_field(line, n, 0, &idn);
        bool agent = kind && !strncmp(kind + 1, "agent\t", 6);
        if ((!agent || !t->nsubs) && bg_ended_find(t, id, idn) < 0) {   /* its six fields (the missing ones empty), then since */
            yb_buf_append(&b, line, n);
            int tabs = 0;
            for (size_t i = 0; i < n; i++) tabs += line[i] == '\t';
            for (; tabs < 5; tabs++) yb_buf_puts(&b, "\t");
            char since[32];
            yb_snprintf(since, sizeof since, "\t%lld\n", (long long)bg_since_of(t, id, idn));
            yb_buf_puts(&b, since);
        }
        line = end ? end + 1 : NULL;
    }
    yc_tasks_lines(t, &b);
    int64_t old = now_ms() - YC_BG_LINGER_MS;
    for (int i = 0; t->bgs && i < t->bgs->nended; i++) {
        if (t->bgs->ended[i].ended < old) continue;
        char head[160];
        yb_buf_puts(&b, "!");
        yb_buf_puts(&b, t->bgs->ended[i].id);
        yb_buf_puts(&b, "\t");
        yb_buf_puts(&b, t->bgs->ended[i].kind);
        yb_buf_puts(&b, "\t");
        yb_buf_puts(&b, t->bgs->ended[i].what);
        yb_snprintf(head, sizeof head, "\t%d\t%lld\t%lld\t%lld\n", t->bgs->ended[i].how, (long long)t->bgs->ended[i].since,
                    (long long)t->bgs->ended[i].ended, (long long)t->bgs->ended[i].limit);
        yb_buf_puts(&b, head);
    }
    int listed = 0;
    for (const yc_thread *x = CORE.threads; x && listed < YC_SUBAGENTS; x = x->next) {   /* plan 26: those it sent to look something up */
        int status, steps;
        int64_t started, tokens;
        const char *last;
        if (x->parent != t->id || !yc_errand_line(x, &status, &started, &steps, &tokens, &last)) continue;
        char head[160];
        yb_snprintf(head, sizeof head, "@0\t%d\t%lld\t0\t%d\t%lld\t", status, (long long)started, steps, (long long)(tokens < INT32_MAX ? tokens : INT32_MAX));
        yb_buf_puts(&b, head);
        field(&b, x->title ? x->title : "", strcspn(x->title ? x->title : "", "\n"));
        yb_buf_puts(&b, "\t");
        if (last) field(&b, last, strcspn(last, "\n"));
        yb_snprintf(head, sizeof head, "\t%lld\n", (long long)x->id);
        yb_buf_puts(&b, head);
        listed++;
    }
    for (int k = 0; k < t->nsubs && listed < YC_SUBAGENTS; k++) {
        const yc_item *it = yc_item_get(t, t->subs[k].seq);
        if (!it) continue;
        listed++;
        int steps = 0;
        const char *last = NULL;
        for (size_t i = 0; i < it->text.len; i++) if (it->text.p[i] == '\n') { steps++; last = it->text.p + i + 1; }
        char head[160];
        yb_snprintf(head, sizeof head, "@%d\t%d\t%lld\t%lld\t%d\t%d\t", it->seq, it->status, (long long)t->subs[k].started_ms,
                 (long long)t->subs[k].ended_ms, steps, t->subs[k].tokens);
        yb_buf_puts(&b, head);
        const char *title = it->title ? it->title : "";
        field(&b, title, strcspn(title, "\n"));
        yb_buf_puts(&b, "\t");
        if (last) field(&b, last, (size_t)(it->text.p + it->text.len - last));
        yb_buf_puts(&b, "\n");
    }
    return b.len ? yb_buf_take(&b) : (yb_buf_free(&b), NULL);
}

void yc_emit_summary(yc_thread *t) {
    yc_bot_summary_changed(t);   /* (a bot's home: its "waiting for you" again) */
    yc_lead_changed(t);   /* plan 30: the item it does */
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
    char *blob = summary_tasks(t);   /* its background tasks and this turn's sub-agents */
    if (blob) { m->blob = blob; m->nblob = strlen(blob); }
    if (t->review.turn) m->s4 = yc_review_text(t);   /* the turn waiting for review, its new problems listed */
    {   /* J18, J19: the threads it drives: waiting for the person (bits 0-15), running (16-31), all (32-47) */
        uint64_t waiting = 0, running = 0, all = 0;
        for (yc_thread *x = CORE.threads; x; x = x->next) {
            if (x->driven != t->id || x->home) continue;   /* (one with a row of its own says it itself) */
            all++;
            waiting += x->pending > 0;
            running += x->status == TH_RUNNING || x->status == TH_STARTING;
        }
        m->base = (waiting & 0xffff) | ((running & 0xffff) << 16) | ((all & 0xffff) << 32);
    }
    if (t->turn > t->seen_turn) m->base |= YC_SUMMARY_UNSEEN;
    if (yc_lead_tells(t)) m->base |= YC_SUMMARY_LISTED;   /* plan 30: its item's to tell of */
    if (t->auto_approve) m->base |= YC_SUMMARY_AUTO;   /* batch 15 AA: its switch, and how many it answered */
    m->base |= (uint64_t)(t->auto_approved < YC_SUMMARY_AUTO_MAX ? t->auto_approved : YC_SUMMARY_AUTO_MAX) << YC_SUMMARY_AUTO_SHIFT;   /* 12-11: to review, an error not seen (the UI's ui_thread_to_review) */
    if (ask) {
        m->seq = ask->seq;
        m->s1 = yb_strdup(ask->title);
        m->s2 = yb_strdup(ask->input);
        bool form = ask->text.len > 3 && (!strncmp(ask->text.p, "{\"" YC_QUESTIONS_KEY "\"", strlen(YC_QUESTIONS_KEY) + 3) || yc_core_token(ask->token));   /* questions, a server's, a background task's: whole */
        ya_mcp_name mcp;   /* plan 25: a call of ycode's own tools whole too: the card says each of its arguments (views/ownask.c) */
        form = form || (ask->title && ya_mcp_name_of(ask->title, &mcp) && mcp.server_n == strlen(YB_APP.id) && !memcmp(mcp.server, YB_APP.id, mcp.server_n));
        size_t most = form ? YC_ASK_QUESTIONS : YC_ASK_DETAIL;
        size_t n = ask->text.len < most ? ask->text.len : most;
        while (n < ask->text.len && n > 0 && ((unsigned char)ask->text.p[n] & 0xC0) == 0x80) n--;   /* not inside a character */
        if (n) m->s3 = yb_strndup(ask->text.p, n);
    }
    yc_emit(m);
    yc_thread *driver = t->driven ? yc_thread_get(t->driven) : NULL;   /* (its counts change with it; drivers drive no further) */
    if (driver && !driver->driven) yc_emit_summary(driver);
}

void yc_set_review(yc_thread *t, const yc_review *r) { yc_set_review_list(t, r, NULL); }

/* the review and its new problems' list (lint step 3), kept in the row after the counts' line */
char *yc_review_text(const yc_thread *t) {
    char s[YC_REVIEW_TEXT];
    yc_review_put(s, sizeof s, &t->review);
    if (!s[0]) return NULL;
    return t->review_list && *t->review_list ? yb_printf("%s\n%s", s, t->review_list) : yb_strdup(s);
}

void yc_set_review_list(yc_thread *t, const yc_review *r, const char *list) {
    yc_review none = { 0 };
    t->review = r ? *r : none;
    yb_replace(&t->review_list, r ? list : NULL);
    if (t->id > 0) {
        char *s = yc_review_text(t);
        yc_store_set_review(t->id, s);
        free(s);
    }
    yc_emit_summary(t);
}

void yc_permission_settled(yc_thread *t) {
    if (t->pending > 0) t->pending--;
    yc_emit_summary(t);
}

void yc_save_thread(yc_thread *t) {
    t->updated = (int64_t)time(NULL);
    yc_store_update_thread(t->id, t->title, t->agent, t->errand ? NULL : t->session, t->branch, t->worktree);   /* (an errand's CLI keeps none: its driver's word while it runs) */
}

yc_thread *yc_thread_alloc(int64_t id, int64_t project) {
    yc_thread *t = calloc(1, sizeof *t);
    t->id = id;
    t->project = project;
    t->text_seq = t->thought_seq = t->plan_seq = -1;
    t->dirty_from = -1;
    t->handoff_from = -1;   /* no handoff waiting */
    t->revert_turn = -1;    /* no rollback asked */
    t->next_seq = 1;
    t->loaded = true;   /* a new thread has all its items: none; one from the database is not */
    t->unwatched_since = yb_now();
    t->items_ver = 1;
    t->spent = t->turn_spent = YC_SPENT_NONE;   /* J54: nothing spent, no money said */
    t->chain_saved = -1;
    return t;
}

static void item_free(yc_item *it) {
    yb_buf_free(&it->text);
    free(it->title); free(it->input); free(it->output); free(it->detail);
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
    yc_appends_flush(t);
    if (!t->items_watched) return;
    yc_msg *m = yc_msg_new(EV_TRUNCATE);
    m->to = t->items_watched;
    m->thread = t->id;
    m->seq = seq;
    m->ver = t->items_ver;
    yc_emit(m);
}

void yc_thread_free(yc_thread *t) {
    if (t->driver && t->drv) t->driver->shutdown(t);   /* its folder's shells are not its own (termhost.c: yc_term_reclaim) */
    yc_bg_free(t);
    for (int i = 0; i < t->nitems; i++) item_free(&t->items[i]);
    free(t->items);
    free(t->title); free(t->agent); free(t->session); free(t->branch); free(t->worktree); free(t->list_seen);
    yc_knows_free(t);
    free(t->config_json);
    free(t->parked);
    free(t->want_config);
    free(t->config_now);
    free(t->said);
    free(t->told);
    yc_mcp_forget(t);   /* J58 */
    yc_errand_forget(t);
    yc_owncall_forget(t->id);
    yc_trees_forget(t);
    yc_wtfound_forget(t->id);
    free(t->agent_next_config);
    free(t->pref_pending);
    free(t->usage);
    for (int i = 0; i < t->nqueue; i++) { free(t->queue[i].text); free(t->queue[i].files); free(t->queue[i].cards); }
    free(t->bg);
    free(t->resume_at);
    free(t->wt_error);
    yb_buf_free(&t->append);
    for (int i = 0; i < nappend_waiting; i++)   /* K1: it waits no more */
        if (append_waiting[i] == t->id) { append_waiting[i] = append_waiting[--nappend_waiting]; break; }
    free(t->refs_ns);
    free(t->agent_next);
    free(t->role);
    free(t->named_note);
    free(t->named_text);
    free(t->agent_next_model);
    free(t->wt_base);
    free(t->review_list);
    yc_pending_free(t->wt_wait);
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
    if (it->out_full || it->kind != IT_TOOL) return yb_strdup(it->output);   /* cut already, or not a tool's */
    size_t n = strlen(it->output);
    char *cut = yc_out_cut(it->output, n);
    if (!cut) return yb_strdup(it->output);
    *full = n;
    return cut;
}

long yc_sizes_counted;   /* K3: items whose sizes were counted again (the unit test reads it) */

static yc_index_entry item_entry(yc_item *it) {
    if (it->sizes_key != it->ver + 1 || it->sizes_len != it->text.len) {   /* K3: changed since last counted */
        it->lines = yc_count_lines(it->text.p, it->text.len);
        it->out_len = !it->out_full && it->kind == IT_TOOL && it->output ? (uint32_t)strlen(it->output) : 0;
        it->sizes_key = it->ver + 1;
        it->sizes_len = it->text.len;
        yc_sizes_counted++;
    }
    yc_index_entry e = { it->seq, it->kind, it->status, it->resolved, it->ver, (uint32_t)it->text.len, it->lines, it->out_full };
    if (!e.out_full && it->out_len > YC_OUT_KEEP) e.out_full = it->out_len;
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
    it->live_only = false;
    int i = (int)(it - t->items);
    if (t->dirty_from < 0 || i < t->dirty_from) t->dirty_from = i;
}

static uint32_t flush_no;   /* the flush under way (its transaction), 0 none */
static uint32_t flushes;

long yc_items_saved;   /* the unit tests read it: rows written */

bool yc_item_save(yc_thread *t, yc_item *it) {
    yc_item_row r = { t->id, it->seq, it->kind, it->status, it->resolved, it->text.p ? it->text.p : "", it->title, it->input, it->output,
                      it->out_full != 0, it->detail };
    if (!yc_store_put_item(&r)) { yc_item_dirty(t, it); return false; }   /* SC7: written with a later flush */
    yc_items_saved++;
    it->dirty = it->live_only = false;
    it->flush_no = flush_no;
    it->saved_len = it->text.len;
    if ((it->kind == IT_USER || it->kind == IT_STEER) && !t->parent) yc_res_invalidate((yc_rkey){ RK_PROMPTS, t->project, 0, NULL });   /* Up's list */
    return true;
}

/* it->output is another string now, not the one yc_ev_tool_output grows */
static void output_given(yc_item *it) { it->live_len = it->live_cap = 0; }

/* B10: a tool that ended: its whole output is in the database, only its head and tail stay in memory (RK_TOOLOUT reads
 * the rest), so a long session's outputs do not stay whole while the agent runs. SC7: once it really is there */
static void cut_output(yc_thread *t, yc_item *it) {
    if (it->kind != IT_TOOL || (it->status != TS_DONE && it->status != TS_FAILED) || !it->output || it->out_full || t->id <= 0) return;
    size_t n = strlen(it->output);
    char *cut = yc_out_cut(it->output, n);
    if (!cut) return;
    if (it->dirty && !yc_item_save(t, it)) { free(cut); t->uncut = true; return; }
    free(it->output);
    it->output = cut;
    output_given(it);
    it->out_full = (uint32_t)(n > 0xffffffffu ? 0xffffffffu : n);
}

/* K5: a text still streaming in (its thread running, its text or thought the open one) waits to be written till it
 * stops for STREAM_SETTLE, doubles, or the turn ends (an abnormal exit loses at most the last 2 s of it; the agent's own
 * session file has it). Written each second before, its whole text each time */
#define STREAM_SETTLE 2.0
static bool stream_waits(const yc_thread *t, const yc_item *it, double now) {
    /* SC19: a running tool's row is there; what it prints is written once, when it ends (its row whole each second before,
     * up to LIVE_OUT_MAX). An abnormal exit loses it; the agent's own session file has it */
    if (it->live_only && t->drv && it->kind == IT_TOOL && (it->status == TS_RUNNING || it->status == TS_PENDING)) return true;
    if (t->status != TH_RUNNING || (it->seq != t->text_seq && it->seq != t->thought_seq)) return false;
    return now - it->grew_at < STREAM_SETTLE && it->text.len < 2 * it->saved_len;
}

/* to the UI while it subscribes to the thread's items; the version goes up either way, so a UI that
 * subscribes again later can tell it missed something (RK_ITEMS) */
void yc_item_emit(yc_thread *t, yc_item *it) {
    yc_appends_flush(t);   /* K1: the text that came before this goes before it */
    t->items_ver++;
    it->ver = t->items_ver;
    yc_item_dirty(t, it);
    if (!t->items_watched) return;
    yc_msg *m = yc_msg_new(EV_ITEM);
    m->to = t->items_watched;
    m->ver = t->items_ver;
    m->thread = t->id;
    m->seq = it->seq;
    m->i1 = it->kind;
    m->i2 = it->status;
    m->i3 = it->resolved;
    m->s1 = yb_strdup(it->text.p ? it->text.p : "");
    m->s2 = yb_strdup(it->title);
    m->s3 = yb_strdup(it->input);
    size_t full = 0;
    m->s4 = item_output(it, &full);
    m->base = full;
    if (it->detail) { m->blob = yb_strdup(it->detail); m->nblob = strlen(it->detail); }   /* a tool's detail (s1..s4 are taken) */
    yc_emit(m);
}

void yc_add_note(yc_thread *t, int kind, const char *text) { yc_add_note_titled(t, kind, NULL, text); }

void yc_add_note_titled(yc_thread *t, int kind, const char *title, const char *text) {
    yc_item *it = yc_item_new(t, kind);
    it->title = yb_strdup(title);
    yb_buf_puts(&it->text, text);
    yc_item_emit(t, it);
    yc_item_save(t, it);
}

/* every second, and when a turn ends: only from each thread's first dirty item on (most changes are
 * at the end, a turn streaming), and no transaction at all when nothing changed. At most cap items a call (0: all):
 * an import's thousands (C7) go over a few seconds, not in one long write on the loop; the rest stay dirty */
#define FLUSH_STEP 500
static void flush_some(int cap) {
    bool any = false;
    for (yc_thread *t = CORE.threads; t && !any; t = t->next) any = t->dirty_from >= 0 || t->counts_dirty;
    if (!any) return;
    int saved = 0;
    bool ok = true;
    double now = yb_now();
    yc_store_begin();
    if (!(flush_no = ++flushes)) flush_no = ++flushes;
    for (yc_thread *t = CORE.threads; t && ok; t = t->next) {
        if (t->dirty_from >= 0) {
            int i = t->dirty_from, left = -1;   /* left: the first one still dirty (a streaming text waiting, K5) */
            for (; i < t->nitems && (!cap || saved < cap); i++) {
                if (!t->items[i].dirty) continue;
                if (cap && stream_waits(t, &t->items[i], now)) { if (left < 0) left = i; continue; }   /* (at shutdown: all) */
                if (!yc_item_save(t, &t->items[i])) { ok = false; break; }   /* (no use trying the others: all again in a second) */
                saved++;
            }
            while (i < t->nitems && !t->items[i].dirty) i++;
            if (left < 0 && i < t->nitems) left = i;   /* (past the cap: from here next time) */
            t->dirty_from = left;
        }
        if (t->counts_dirty) { yc_store_update_counts(t->id, t->turn, t->total_items, t->last_seq); t->counts_dirty = false; t->counts_flush = flush_no; }
    }
    ok = yc_store_commit() && ok;
    for (yc_thread *t = CORE.threads; !ok && t; t = t->next) {   /* SC7: undone as a whole: what it wrote is to be written again */
        if (t->counts_flush == flush_no) t->counts_dirty = true;
        for (int i = 0; i < t->nitems; i++) if (t->items[i].flush_no == flush_no) yc_item_dirty(t, &t->items[i]);
    }
    flush_no = 0;
    if (!ok) return;
    yc_store_works();
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        if (!t->uncut || t->dirty_from >= 0) continue;   /* (some of it still to be written) */
        t->uncut = false;
        for (int i = 0; i < t->nitems; i++) cut_output(t, &t->items[i]);
    }
}

/* SC7: writes fail (the disk full, the file damaged): said once, and once more when they work again. What is on the
 * screen stays in memory and is tried again every second */
static void tell_store(void) {
    static bool told;
    const char *why = yc_store_failing();
    if (!why == !told) return;
    told = why != NULL;
    if (!why) { yc_toast(YC_T("core-store-works"), 1); return; }
    char *say = yc_t("core-store-failed", why, NULL);
    yc_toast(say, 2);
    free(say);
}

void yc_flush_everything(void) { flush_some(0); yc_agent_opts_flush(); yc_catalog_flush(); }   /* at shutdown */

void yc_flush_all(void) {
    flush_some(FLUSH_STEP);
    tell_store();
    yc_agent_opts_flush();
    yc_catalog_flush();
    /* the items of threads nobody looks at go from memory a while after (all written now) */
    double now = yb_now();
    for (yc_thread *t = CORE.threads; t; t = t->next)
        if (t->loaded && t->id > 0 && t->nitems && !t->items_watched && !t->drv && !t->deferred && !t->limit_until && t->unwatched_since > 0 && t->dirty_from < 0 &&
            now - t->unwatched_since > YC_UNLOAD_SECONDS && (t->status == TH_IDLE || t->status == TH_ERROR)) {
            for (int i = 0; i < t->nitems; i++) item_free(&t->items[i]);
            free(t->items);
            t->items = NULL;
            t->nitems = t->cap = 0;
            t->loaded = false;
            yc_knows_free(t);
            /* the index and the pages come from the database now, whose items' versions are 0: a UI that holds the index
             * of memory (versions above 0) must not be told RES_SAME, or every page it asks the database for is older
             * than its entries (model.c page_fill) and never fills in */
            t->items_ver++;
        }
}

/* ---- normalized events ---- */

static void close_streams(yc_thread *t) { t->text_seq = t->thought_seq = -1; }

void yc_ev_session(yc_thread *t, const char *session_id) {
    if (!session_id) return;
    const bool other = t->session && strcmp(t->session, session_id);
    if (other) yc_lead_unseen(t);   /* (Claude Code's /clear) */
    yc_knows_session(t, other);
    yb_replace(&t->session, session_id);
    yc_save_thread(t);
}

/* The stored session is gone (the CLI cleaned it up, the folder moved, the worktree went): the thread goes on
 * in a new one that is told everything so far (the whole handoff, handoff.c), the message being sent last.
 * handoff_sent: a turn that fails carries it again (as cmd_prompt's) */
char *yc_session_lost(yc_thread *t, const char *note) {
    free(t->session);
    t->session = NULL;
    yc_set_account_ok(t, false);
    yc_save_thread(t);
    int user = -1;   /* the message being sent: the last one of the user's */
    for (int i = t->nitems - 1; i >= 0 && user < 0; i--) if (t->items[i].kind == IT_USER) user = i;
    const bool report = user >= 0 && t->items[user].title && !strcmp(t->items[user].title, "report");
    const char *part = user < 0 || report ? NULL : yc_lead_reminder(t);   /* plan 30: before the words, as core.c prompt_to_agent */
    char *msg = yb_printf("%s%s", part ? part : "", user >= 0 && t->items[user].text.p ? t->items[user].text.p : "");
    int window = 0;   /* G25: the same agent: its window as it last said ("used size\tcost") */
    if (t->usage) sscanf(t->usage, "%*d %d", &window);
    yc_handoff_opts ho = { .message = msg, .budget = yc_handoff_budget(window, strlen(msg)), .thread_id = t->id };
    char *text = yc_handoff_make(t->items, user >= 0 ? user : t->nitems, &ho);
    free(msg);
    yc_add_note(t, IT_INFO, note);
    t->handoff_from = 0;
    t->handoff_sent = true;
    char *list = t->status == TH_RUNNING || t->status == TH_STARTING ? yc_lead_delta(t) : NULL;   /* plan 30: the message had what the old one was to be told; the new one has seen no list. (Stopped meanwhile: this goes nowhere) */
    if (list) { char *with = yb_printf("%s%s", list, text); free(text); free(list); text = with; }
    return text;
}

#define YC_ITEM_TEXT_MAX ((size_t)16 << 20)   /* B10: one item's text; past it cut, and said so */

/* ---- K1: the streamed text of a loop turn sent as one EV_APPEND a thread (CLAUDE.md: 每轮 loop 合并成一条消息) ----
 * yc_ev_text adds to the item and to t->append; a uv_check (the loop turn's end) sends what waits. Any other event of
 * the thread's items (a new item, a truncation) sends it first, so the order stays. At most APPEND_THREADS threads wait
 * at once; one more sends the oldest's first */

void yc_appends_flush(yc_thread *t) {
    if (!t->append.len) return;
    if (t->items_watched) {
        yc_msg *m = yc_msg_new(EV_APPEND);
        m->to = t->items_watched;
        m->ver = t->items_ver;
        m->thread = t->id;
        m->seq = t->append_seq;
        m->s1 = yb_buf_take(&t->append);
        yc_emit(m);
    }
    yb_buf_free(&t->append);
    for (int i = 0; i < nappend_waiting; i++)
        if (append_waiting[i] == t->id) { append_waiting[i] = append_waiting[--nappend_waiting]; break; }
}

static void appends_at_turn_end(uv_check_t *h) {
    (void)h;
    while (nappend_waiting) {
        yc_thread *t = yc_thread_get(append_waiting[nappend_waiting - 1]);
        if (t) yc_appends_flush(t);
        else nappend_waiting--;
    }
}

/* ---- a running tool's output as it comes (yc_ev_tool_output) ----
 * Each chunk goes onto the item at once; the window hears of it at most every LIVE_EVERY ms (its EV_ITEM carries the
 * output's head and tail, yc_out_cut), so a command that prints fast costs a few messages a second. Kept to
 * LIVE_OUT_MAX bytes: past it the middle goes (LIVE_HEAD from the start, the rest from the end) with a line saying how
 * much; the agent's whole output at its end replaces it (yc_ev_tool) */
#define LIVE_OUT_MAX (256u << 10)
#define LIVE_HEAD (16u << 10)
#define LIVE_EVERY 100
#define LIVE_ITEMS 64   /* items whose output waits to be told; one more tells them all at once */
static struct { int64_t thread; int seq; } live_waiting[LIVE_ITEMS];
static int nlive;
static uv_timer_t live_timer;
static bool live_timer_on, live_ready;   /* ready: the timer was made (yc_appends_init); before it each is told at once */
long yc_live_sent;   /* the unit test and the self test read it: EV_ITEMs sent for live output */

/* told to the window; for the database the row is as it was but for its output (stream_waits) */
static void live_emit(yc_thread *t, yc_item *it) {
    bool row = it->dirty && !it->live_only;   /* more of it to write already */
    yc_item_emit(t, it);
    it->live_only = !row;
}

static void live_flush(uv_timer_t *h) {
    (void)h;
    live_timer_on = false;
    for (int i = 0; i < nlive; i++) {
        yc_thread *t = yc_thread_get(live_waiting[i].thread);
        yc_item *it = t ? yc_item_get(t, live_waiting[i].seq) : NULL;
        if (it) { live_emit(t, it); yc_live_sent++; }
    }
    nlive = 0;
}

void yc_ev_tool_output(yc_thread *t, const char *tool_id, const char *chunk, size_t n) {
    if (!tool_id || !chunk || !n) return;
    yc_item *it = NULL;
    for (int i = t->nitems - 1; i >= 0; i--)
        if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tool_id)) { it = &t->items[i]; break; }
    if (!it || it->out_full || (it->status != TS_RUNNING && it->status != TS_PENDING)) return;   /* not here, or over: its whole output came */
    if (it->live_seen > (uint64_t)1 << 40) return;   /* (a counter that cannot wrap) */
    if (!it->live_cap) it->live_len = it->output ? strlen(it->output) : 0;   /* (given whole before) */
    if (it->live_len + n + 1 > it->live_cap) {   /* doubled: a command's many small pieces copy it a few times, not each time */
        size_t cap = it->live_cap ? it->live_cap : 4096;
        while (cap < it->live_len + n + 1) cap *= 2;
        char *p = realloc(it->output, cap);
        if (!p) abort();
        it->output = p;
        it->live_cap = cap;
    }
    char *o = it->output;
    memcpy(o + it->live_len, chunk, n);
    for (char *z = o + it->live_len, *e = z + n; (z = memchr(z, 0, (size_t)(e - z))); ) *z = '?';   /* a C string: no NUL in it */
    it->live_len += n;
    it->live_seen += n;
    if (it->live_len > LIVE_OUT_MAX) {   /* the start kept, a line for what is left out, the end */
        size_t head = LIVE_HEAD, from = it->live_len - LIVE_OUT_MAX / 2;
        while (head > 0 && ((unsigned char)o[head] & 0xc0) == 0x80) head--;
        while (from < it->live_len && ((unsigned char)o[from] & 0xc0) == 0x80) from++;
        char note[96];
        int nn = yb_snprintf(note, sizeof note, "\n[ycode: %llu bytes of output left out here]\n", (unsigned long long)(it->live_seen - head - (it->live_len - from)));
        memmove(o + head + nn, o + from, it->live_len - from);   /* (from is past head + the note: LIVE_OUT_MAX / 2 > LIVE_HEAD + 96) */
        memcpy(o + head, note, (size_t)nn);
        it->live_len = head + (size_t)nn + (it->live_len - from);
        if (it->live_cap > 4 * LIVE_OUT_MAX) {   /* (one piece of many MB: its room given back) */
            char *p = realloc(o, 2 * LIVE_OUT_MAX);
            if (p) { it->output = o = p; it->live_cap = 2 * LIVE_OUT_MAX; }
        }
    }
    o[it->live_len] = 0;
    t->items_ver++;   /* (not written to the database: the whole output at its end is) */
    it->ver = t->items_ver;
    if (!live_ready) { live_emit(t, it); yc_live_sent++; return; }
    for (int i = 0; i < nlive; i++) if (live_waiting[i].thread == t->id && live_waiting[i].seq == it->seq) return;   /* told soon */
    if (nlive == LIVE_ITEMS) live_flush(NULL);
    live_waiting[nlive].thread = t->id;
    live_waiting[nlive++].seq = it->seq;
    if (!live_timer_on) { live_timer_on = true; uv_timer_start(&live_timer, live_flush, LIVE_EVERY, 0); }
}

void yc_appends_init(uv_loop_t *loop) {
    uv_check_init(loop, &append_check);
    uv_check_start(&append_check, appends_at_turn_end);
    uv_unref((uv_handle_t *)&append_check);
    uv_timer_init(loop, &live_timer);
    uv_unref((uv_handle_t *)&live_timer);
    live_ready = true;
}

void yc_ev_text(yc_thread *t, bool thought, const char *msg_id, const char *text, size_t len) {
    if (!text || !len) return;
    int *open = thought ? &t->thought_seq : &t->text_seq;
    yc_item *it = *open >= 0 ? yc_item_get(t, *open) : NULL;
    /* a new item when something else came in between, or the message changed */
    if (it && (t->items[t->nitems - 1].seq != it->seq || (msg_id && it->msg_id && strcmp(msg_id, it->msg_id)))) it = NULL;
    if (!it) {
        it = yc_item_new(t, thought ? IT_THOUGHT : IT_TEXT);
        it->msg_id = yb_strdup(msg_id);
        *open = it->seq;
        if (thought) t->text_seq = -1; else t->thought_seq = -1;
        yc_item_emit(t, it);
    }
    static const char cut_note[] = "\n\n[ycode: the rest of this text was left out: it is past 16 MB]";
    if (it->text.len >= YC_ITEM_TEXT_MAX) return;   /* B10: cut already (said at its end) */
    if (it->text.len + len > YC_ITEM_TEXT_MAX) {   /* the part that fits, then the note: whole lines are not looked for */
        len = YC_ITEM_TEXT_MAX - it->text.len;
        while (len && ((unsigned char)text[len] & 0xC0) == 0x80) len--;   /* not in the middle of a character */
        yb_buf_append(&it->text, text, len);
        yb_buf_append(&it->text, cut_note, sizeof cut_note - 1);
        text = it->text.p + it->text.len - len - (sizeof cut_note - 1);
        len += sizeof cut_note - 1;   /* what goes to the window: the part that fit and the note */
    } else yb_buf_append(&it->text, text, len);
    yc_item_dirty(t, it);
    it->grew_at = yb_now();
    bool counted = it->sizes_key == it->ver + 1 && it->sizes_len + len == it->text.len;   /* K3: up to date before this append */
    t->items_ver++;
    it->ver = t->items_ver;
    if (counted) {
        for (size_t i = 0; i < len; i++) it->lines += text[i] == '\n';
        it->sizes_key = it->ver + 1;
        it->sizes_len = it->text.len;
    }
    if (!t->items_watched) return;
    if (t->append.len && t->append_seq != it->seq) yc_appends_flush(t);   /* another item's: it goes first */
    if (!t->append.len) {   /* waits for the loop turn's end */
        if (nappend_waiting == APPEND_THREADS) { yc_thread *o = yc_thread_get(append_waiting[0]); if (o) yc_appends_flush(o); else append_waiting[0] = append_waiting[--nappend_waiting]; }
        append_waiting[nappend_waiting++] = t->id;
    }
    t->append_seq = it->seq;
    yb_buf_append(&t->append, text, len);
}

/* the row's first line, "agent \t seconds \t tokens", once its time or tokens are known */
static void sub_stats(yc_item *it, int secs, int tokens) {
    char head[64];
    int n = yb_snprintf(head, sizeof head, "agent\t%d\t%d", secs, tokens);
    size_t old = strcspn(it->text.p ? it->text.p : "", "\n");
    if (old > it->text.len) old = it->text.len;
    yb_buf b = { 0 };
    yb_buf_append(&b, head, (size_t)n);
    yb_buf_append(&b, it->text.p + old, it->text.len - old);
    yb_buf_free(&it->text);
    it->text = b;
}

/* a sub-agent row seen: its entry (its start now), its end once it no longer runs; true while it is listed.
 * Full: one that ended makes room, else it is not listed */
static bool sub_track(yc_thread *t, yc_item *it) {
    int k = 0;
    while (k < t->nsubs && t->subs[k].seq != it->seq) k++;
    if (k == t->nsubs) {
        if (it->status != TS_RUNNING && it->status != TS_PENDING) return false;   /* an old row, done: not this turn's */
        if (k == YC_SUBAGENTS) {
            for (k = 0; k < t->nsubs && !t->subs[k].ended_ms; k++) {}
            if (k == t->nsubs) return false;
        } else t->nsubs++;
        t->subs[k].seq = it->seq;
        t->subs[k].started_ms = now_ms();
        t->subs[k].ended_ms = 0;
        t->subs[k].tokens = 0;
    }
    bool running = it->status == TS_RUNNING || it->status == TS_PENDING;
    if (!running && !t->subs[k].ended_ms) {
        t->subs[k].ended_ms = now_ms();
        sub_stats(it, (int)((t->subs[k].ended_ms - t->subs[k].started_ms + 500) / 1000), t->subs[k].tokens);
    } else if (running) t->subs[k].ended_ms = 0;   /* again (Claude: started, its result, then its task's end) */
    return true;
}

static yc_item *tool_row(yc_thread *t, const char *tool_id) {
    for (int i = t->nitems - 1; i >= 0 && tool_id; i--)
        if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tool_id)) return &t->items[i];
    return NULL;
}

yc_thread *yc_sub_thread_of(yc_thread *parent, const char *tool_id) {
    const yc_item *row = tool_row(parent, tool_id);
    for (yc_thread *x = CORE.threads; x && row; x = x->next) if (x->parent == parent->id && x->parent_seq == row->seq) return x;
    return NULL;
}

yc_thread *yc_sub_thread(yc_thread *parent, const char *tool_id, const char *title, const char *prompt) {
    const yc_item *row = tool_row(parent, tool_id);
    if (!row || parent->id <= 0 || parent->parent) return NULL;   /* a sub-agent's sub-agents: steps on its row only */
    yc_thread *x = yc_sub_thread_of(parent, tool_id);
    if (x) return x;
    int64_t id = yc_store_add_thread(parent->project, title && *title ? title : row->title, parent->agent);
    yc_store_set_parent(id, parent->id, row->seq);
    x = yc_thread_alloc(id, parent->project);
    x->parent = parent->id;
    x->parent_seq = row->seq;
    x->title = yb_strdup(title && *title ? title : row->title ? row->title : "Sub-agent");
    x->agent = yb_strdup(parent->agent);
    x->branch = yb_strdup(parent->branch);
    x->worktree = yb_strdup(parent->worktree);   /* its folder: the parent's */
    x->driver = parent->driver;
    x->loaded = true;
    x->status = TH_RUNNING;
    yc_thread **pp = &CORE.threads;
    while (*pp) pp = &(*pp)->next;
    *pp = x;
    yc_save_thread(x);
    yc_emit_thread(x);
    yc_prune_children(parent->id);   /* B9: the newest YC_SUB_KEEP of them stay */
    if (prompt && *prompt) {   /* what it was asked: its first message */
        yc_item *u = yc_item_new(x, IT_USER);
        yb_buf_puts(&u->text, prompt);
        yc_item_emit(x, u);
    }
    return x;
}

void yc_sub_thread_end(yc_thread *x, bool failed) {
    if (!x || x->status != TH_RUNNING) return;
    for (int i = 0; i < x->nitems; i++) {   /* what it left open */
        yc_item *it = &x->items[i];
        if (it->kind == IT_TOOL && (it->status == TS_PENDING || it->status == TS_RUNNING)) { it->status = failed ? TS_FAILED : TS_SKIPPED; yc_item_emit(x, it); }
    }
    close_streams(x);
    x->status = failed ? TH_ERROR : TH_IDLE;
    yc_msg *m = yc_msg_new(EV_STATUS);
    m->thread = x->id;
    m->i1 = x->status;
    yc_emit(m);
    yc_save_thread(x);
    yc_emit_thread(x);
}

void yc_ev_limits(yc_thread *t, const char *limits_json) {
    if (!t->agent || !limits_json) return;
    char *key = yb_printf("limits:%s", t->agent);
    yc_agent_opts_put(key, limits_json);   /* the account's, not the thread's: every thread of that agent shows it */
    free(key);
    yc_quota_session_said(t->agent);   /* batch 13: RK_QUOTA shows them too */
}

/* G8: where it goes on (a rewound session, a usage limit's reset), in its row: a restart keeps them */
void yc_save_resume(yc_thread *t) { if (t->id > 0) yc_store_set_resume(t->id, t->resume_at, t->limit_until, t->limit_item); }

void yc_ev_limit_hit(yc_thread *t, int64_t resets) {
    if (resets > (int64_t)time(NULL)) { t->limit_until = resets; yc_save_resume(t); }
}

void yc_ev_tool_tokens(yc_thread *t, const char *tool_id, int tokens) {
    yc_item *it = NULL;
    for (int i = t->nitems - 1; i >= 0 && tool_id && !it; i--)
        if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tool_id)) it = &t->items[i];
    if (!it || tokens <= 0) return;
    for (int k = 0; k < t->nsubs; k++) {
        if (t->subs[k].seq != it->seq || t->subs[k].tokens == tokens) continue;
        t->subs[k].tokens = tokens;
        if (t->subs[k].ended_ms) sub_stats(it, (int)((t->subs[k].ended_ms - t->subs[k].started_ms + 500) / 1000), tokens);
        yc_item_emit(t, it);
        yc_emit_summary(t);
    }
}

void yc_ev_tool(yc_thread *t, const char *tool_id, const char *title, const char *kind, int status,
                const char *input, const char *output) {
    yc_item *it = NULL;
    for (int i = t->nitems - 1; i >= 0 && tool_id; i--)
        if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tool_id)) { it = &t->items[i]; break; }
    bool had = it != NULL;
    if (!it) {
        it = yc_item_new(t, IT_TOOL);
        it->tool_id = yb_strdup(tool_id);
        close_streams(t);
    }
    char *srv = title ? yc_srvtool_title(title, input ? input : it->input) : NULL;   /* plan 22: "web-1 $ df -h" */
    if (srv) kind = "execute";
    /* an agent that sends its running command's output whole each time (ACP): as yc_ev_tool_output's, not a change of the row */
    bool grows = had && output && !input && (status < 0 || status == it->status) && (!title || (it->title && !strcmp(srv ? srv : title, it->title)));
    if (title) yb_replace(&it->title, srv ? srv : title);
    char *said = srv ? yc_srvtool_output(output) : NULL;
    if (said) output = said;
    bool ours = srv != NULL;
    free(srv);
    if (kind && !it->text.len) yb_buf_puts(&it->text, kind);   /* the tool kind rides in text */
    if (status >= 0) it->status = status;
    if (it->status != TS_RUNNING && it->status != TS_PENDING) it->runs_on = false;   /* ended: nothing goes on */
    if (input) yb_replace(&it->input, input);
    if (output) { yb_replace(&it->output, output); output_given(it); it->out_full = 0; }   /* whole again */
    free(said);
    if (yc_owncall_row(t, it, title)) grows = false;   /* plan 25: a call of ycode's own tools that came before its row */
    bool listed = kind_is(&it->text, "agent") && sub_track(t, it);
    if (grows) live_emit(t, it); else yc_item_emit(t, it);
    if (listed) yc_emit_summary(t);
    if (!ours && status == TS_RUNNING && kind_is(&it->text, "execute") && it->input && !it->output) {   /* plan 22 SV11: its own ssh, not asked about */
        int seq = it->seq;
        yc_srv_own_ran(t, it->title, it->input);
        it = yc_item_get(t, seq);
    }
    if (it && (input || title || status >= 0) && kind_is(&it->text, "execute")) yc_wtfound_tool(t, it);   /* plan 25: a command about worktrees */
    if (it) cut_output(t, it);
}

void yc_ev_tool_runs_on(yc_thread *t, const char *tool_id) {
    for (int i = t->nitems - 1; i >= 0 && tool_id; i--)
        if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tool_id)) {
            yc_item *it = &t->items[i];
            if (it->status == TS_RUNNING || it->status == TS_PENDING) it->runs_on = true;
            return;
        }
}

void yc_ev_tool_detail(yc_thread *t, const char *tool_id, const char *detail) {
    if (!tool_id || !detail) return;
    yc_item *it = NULL;
    for (int i = t->nitems - 1; i >= 0; i--)
        if (t->items[i].kind == IT_TOOL && t->items[i].tool_id && !strcmp(t->items[i].tool_id, tool_id)) { it = &t->items[i]; break; }
    if (!it) return;   /* its tool not reported (yet) */
    char *merged = ya_detail_merge(it->detail, detail);
    if (!merged) return;
    if (it->detail && !strcmp(it->detail, merged)) { free(merged); return; }
    free(it->detail);
    it->detail = merged;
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
    yb_buf_puts(&it->text, "\n");
    yb_buf_append(&it->text, line, n);
    yc_item_emit(t, it);
    for (int k = 0; k < t->nsubs; k++) if (t->subs[k].seq == it->seq) { yc_emit_summary(t); break; }   /* its step, in the list */
}

void yc_ev_background(yc_thread *t, const char *lines) {
    if (lines && !*lines) lines = NULL;
    if ((!lines && !t->bg) || (lines && t->bg && !strcmp(lines, t->bg))) return;
    char *was = t->bg;
    t->bg = lines ? yb_strdup(lines) : NULL;
    int64_t now = now_ms();
    for (const char *line = was; line && *line;) {   /* those it no longer lists: ended (how, when told) */
        const char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line), idn;
        const char *id = bg_field(line, n, 0, &idn);
        if (idn && !bg_listed(t->bg, id, idn)) bg_end(t, line, n, YC_BG_END_LEFT, now);
        line = end ? end + 1 : NULL;
    }
    /* each task's start: the one kept for its id, else now (R7: the core's clock); those gone, dropped */
    struct { char id[YC_BG_ID]; int64_t ms; } since[YC_BG_TASKS];
    int n = 0;
    for (const char *line = t->bg; line && *line && n < YC_BG_TASKS;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line), idn;
        const char *id = bg_field(line, len, 0, &idn);
        if (idn) {
            int64_t ms = bg_since_of(t, id, idn);
            int e = bg_listed(was, id, idn) ? -1 : bg_ended_find(t, id, idn);
            if (e >= 0) {   /* listed again (an id used once more): a new task, not the one that ended */
                memmove(&t->bgs->ended[e], &t->bgs->ended[e + 1], sizeof t->bgs->ended[0] * (size_t)(t->bgs->nended - e - 1));
                t->bgs->nended--;
            }
            bg_copy(since[n].id, sizeof since[n].id, id, idn);
            since[n++].ms = ms ? ms : now;
        }
        line = end ? end + 1 : NULL;
    }
    if (n) memcpy(bgs_of(t)->since, since, sizeof since[0] * (size_t)n);
    if (t->bgs) t->bgs->nsince = n;
    free(was);
    yc_bg_prune(t);
    yc_emit_summary(t);
}

void yc_ev_bg_ended(yc_thread *t, const char *id, int how) {
    size_t idn = id ? strlen(id) : 0;
    if (!idn) return;
    int i = bg_ended_find(t, id, idn);
    if (i >= 0) {   /* it left the list first: now how */
        if (t->bgs->ended[i].how == YC_BG_END_LEFT && how != YC_BG_END_LEFT) { bg_set_how(t, i, how); yc_emit_summary(t); }
        return;
    }
    for (const char *line = t->bg; line && *line;) {   /* still listed: ended now (the list that drops it comes after) */
        const char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line), fn;
        const char *f = bg_field(line, n, 0, &fn);
        if (f && fn == idn && !memcmp(f, id, idn)) { bg_end(t, line, n, how, now_ms()); yc_emit_summary(t); return; }
        line = end ? end + 1 : NULL;
    }
}

void yc_bg_gone(yc_thread *t) {
    if (!t->bg) return;
    int64_t now = now_ms();
    for (const char *line = t->bg; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line);
        bg_end(t, line, n, YC_BG_END_GONE, now);
        line = end ? end + 1 : NULL;
    }
    free(t->bg);
    t->bg = NULL;
    if (t->bgs) t->bgs->nsince = 0;
    yc_bg_prune(t);
    yc_emit_summary(t);
}

void yc_ev_plan(yc_thread *t, const char *entries_json) {
    yc_item *it = t->plan_seq >= 0 ? yc_item_get(t, t->plan_seq) : NULL;
    if (!it) { it = yc_item_new(t, IT_PLAN); t->plan_seq = it->seq; }
    it->text.len = 0;
    yb_buf_puts(&it->text, entries_json ? entries_json : "[]");
    yc_item_emit(t, it);
    yc_lead_planned(t, entries_json);   /* plan 30: how far its item is */
}

yc_item *yc_ev_permission(yc_thread *t, const char *title, const char *detail, const char *options_json, const char *token) {
    yc_item *it = yc_item_new(t, IT_PERMISSION);
    it->title = yb_strdup(title ? title : YC_T("core-permission"));
    it->input = yb_strdup(options_json ? options_json : "[]");
    it->token = yb_strdup(token);
    if (detail) yb_buf_puts(&it->text, detail);
    it->asked_at = yb_now();   /* J52: nobody there to answer it: refused in agents.unattendedAsk */
    close_streams(t);
    yc_item_emit(t, it);
    yc_item_save(t, it);
    t->pending++;
    yc_emit_summary(t);   /* the sidebar's "waiting for you", without the items */
    int seq = it->seq;
    if (yc_srvperm_token(token)) { yc_botchan_permission(t, it); return it; }   /* plan 22: nobody answers it but the person */
    if (yc_srv_own_asked(t, it)) return yc_item_get(t, seq);     /* plan 22 SV11: its own ssh to a server set to refuse it */
    it = yc_item_get(t, seq);   /* (a note may have been added) */
    if (yc_tree_enter_asked(t, it)) return yc_item_get(t, seq);   /* plan 25: into the worktree it was just let make */
    if (yc_permission_named(t, it)) return yc_item_get(t, seq);   /* J11: a named role's start, answered by the setting */
    if (yc_permission_auto(t, it)) return yc_item_get(t, seq);    /* J51: its bot's auto mode, within its cap */
    yc_botchan_permission(t, it);   /* bot step 3: a channel's turn: asked of the bot's owner there too (the card stays) */
    return it;
}

/* a text cut at most bytes, not inside a character: its length */
static size_t cut_utf8(const char *s, size_t most) {
    size_t n = strlen(s);
    if (n <= most) return n;
    n = most;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    return n;
}

static void add_cut(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, const char *v, size_t most) {
    if (v) yyjson_mut_obj_add_strncpy(d, o, key, v, cut_utf8(v, most));
}

/* the questions as the form takes them (proto/msg.h YC_QUESTIONS_KEY), at most `nq` of them, descriptions or not */
static char *questions_form(yyjson_val *questions, bool other_default, size_t nq, bool descriptions) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d);
    size_t i, n, k = 0;
    yyjson_val *q;
    yyjson_arr_foreach(questions, i, n, q) {
        const char *text = ya_jstr(q, "question"), *id = ya_jstr(q, "id");
        if (!text || k == nq) continue;
        yyjson_mut_val *x = yyjson_mut_obj(d);
        add_cut(d, x, "id", id ? id : text, id ? 200 : (size_t)-1);   /* Claude's answers are keyed by the question whole */
        add_cut(d, x, "header", ya_jstr(q, "header"), 64);
        add_cut(d, x, "question", text, 1000);
        yyjson_mut_obj_add_bool(d, x, "multi", yyjson_get_bool(yyjson_obj_get(q, "multiSelect")));
        yyjson_val *other = yyjson_obj_get(q, "isOther");
        yyjson_mut_obj_add_bool(d, x, "other", yyjson_is_bool(other) ? yyjson_get_bool(other) : other_default);
        yyjson_mut_obj_add_bool(d, x, "secret", yyjson_get_bool(yyjson_obj_get(q, "isSecret")));
        yyjson_mut_val *opts = yyjson_mut_arr(d);
        size_t j, m, kept = 0;
        yyjson_val *o;
        yyjson_arr_foreach(yyjson_obj_get(q, "options"), j, m, o) {
            const char *label = ya_jstr(o, "label");
            if (!label || kept == YC_QUESTION_OPTIONS) continue;
            yyjson_mut_val *ox = yyjson_mut_obj(d);
            add_cut(d, ox, "label", label, 160);
            if (descriptions) add_cut(d, ox, "description", ya_jstr(o, "description"), 400);
            yyjson_mut_arr_append(opts, ox);
            kept++;
        }
        yyjson_mut_obj_add_val(d, x, "options", opts);
        yyjson_mut_arr_append(arr, x);
        k++;
    }
    yyjson_mut_obj_add_val(d, root, YC_QUESTIONS_KEY, arr);
    yyjson_mut_doc_set_root(d, root);
    char *out = k ? yyjson_mut_write(d, 0, NULL) : NULL;
    yyjson_mut_doc_free(d);
    return out;
}

yc_item *yc_ev_question(yc_thread *t, yyjson_val *questions, bool other_default, const char *token) {
    /* the form whole in the summary: without descriptions when too long, then fewer questions */
    char *form = NULL;
    for (size_t nq = YC_QUESTIONS; nq > 0 && !form; nq--)
        for (int desc = 1; desc >= 0 && !form; desc--) {
            form = questions_form(questions, other_default, nq, desc);
            if (form && strlen(form) > YC_ASK_QUESTIONS) { free(form); form = NULL; }
            if (!form && !yyjson_arr_size(questions)) nq = 1;   /* (none: not worth the loop) */
        }
    yyjson_doc *fd = form ? yyjson_read(form, strlen(form), 0) : NULL;
    yyjson_val *qs = yyjson_obj_get(yyjson_doc_get_root(fd), YC_QUESTIONS_KEY), *first = yyjson_arr_get_first(qs);
    /* the options the thread list's row answers from: one question with one answer, its labels; skipping it always */
    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *opts = yyjson_mut_arr(od);
    if (yyjson_arr_size(qs) == 1 && !yyjson_get_bool(yyjson_obj_get(first, "multi"))) {
        size_t i, n;
        yyjson_val *o;
        yyjson_arr_foreach(yyjson_obj_get(first, "options"), i, n, o) {
            yyjson_mut_val *x = yyjson_mut_obj(od);
            char *oid = yb_printf("answer:%s", ya_jstr(o, "label"));
            yyjson_mut_obj_add_strcpy(od, x, "optionId", oid);
            yyjson_mut_obj_add_strcpy(od, x, "name", ya_jstr(o, "label"));
            yyjson_mut_obj_add_str(od, x, "kind", "allow_once");
            yyjson_mut_arr_append(opts, x);
            free(oid);
        }
    }
    yyjson_mut_val *skip = yyjson_mut_obj(od);
    yyjson_mut_obj_add_str(od, skip, "optionId", YC_QUESTION_SKIP);
    yyjson_mut_obj_add_str(od, skip, "name", YC_T("core-question-skip"));
    yyjson_mut_obj_add_str(od, skip, "kind", "reject_once");
    yyjson_mut_arr_append(opts, skip);
    yyjson_mut_doc_set_root(od, opts);
    char *options = yyjson_mut_write(od, 0, NULL);
    yyjson_mut_doc_free(od);
    const char *title = ya_jstr(first, "question");
    yc_item *it = yc_ev_permission(t, title ? title : YC_T("core-question"), form, options, token);
    yyjson_doc_free(fd);
    free(options); free(form);
    return it;
}

yyjson_doc *yc_question_answers(const yc_item *it, const char *option) {
    if (!option) return NULL;
    if (!strncmp(option, "answers:", 8)) {
        yyjson_doc *d = yyjson_read(option + 8, strlen(option + 8), 0);
        if (yyjson_is_obj(yyjson_doc_get_root(d))) return d;
        yyjson_doc_free(d);
        return NULL;
    }
    if (strncmp(option, "answer:", 7)) return NULL;
    /* one label: the first question's answer */
    yyjson_doc *fd = it->text.len ? yyjson_read(it->text.p, it->text.len, 0) : NULL;
    const char *id = ya_jstr(yyjson_arr_get_first(yyjson_obj_get(yyjson_doc_get_root(fd), YC_QUESTIONS_KEY)), "id");
    yyjson_mut_doc *m = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(m), *a = yyjson_mut_arr(m);
    yyjson_mut_arr_add_strcpy(m, a, option + 7);
    yyjson_mut_obj_add(root, yyjson_mut_strcpy(m, id ? id : it->title ? it->title : ""), a);
    yyjson_mut_doc_set_root(m, root);
    yyjson_doc *d = yyjson_mut_doc_imut_copy(m, NULL);
    yyjson_mut_doc_free(m);
    yyjson_doc_free(fd);
    return d;
}

static void want_save(yc_thread *t) { if (t->id > 0) yc_store_set_want(t->id, t->want_config); }

/* G7, J59: what was in effect (config_now, kept in its row as the agent reports it) becomes what its next session starts
 * with, so a sleep, a crash or a session that cannot be reopened never brings back a wider permission mode or another
 * model. Called as the agent goes and before an agent starts (a crash saw no going). A choice made meanwhile with no
 * session (want_config has it) stays as made */
void yc_config_keep(yc_thread *t) {
    if (!t->config_now) return;
    yyjson_doc *d = yyjson_read(t->config_now, strlen(t->config_now), 0);
    yyjson_doc *wd = t->want_config ? yyjson_read(t->want_config, strlen(t->want_config), 0) : NULL;
    size_t i, n;
    yyjson_val *key, *val;
    char *ids[16], *values[16];
    int k = 0;
    yyjson_obj_foreach(yyjson_doc_get_root(d), i, n, key, val) {
        const char *id = yyjson_get_str(key), *cur = yyjson_get_str(val);
        if (!id || !cur || k == 16 || yyjson_obj_get(yyjson_doc_get_root(wd), id)) continue;
        ids[k] = yb_strdup(id);
        values[k++] = yb_strdup(cur);
    }
    yyjson_doc_free(wd);
    yyjson_doc_free(d);
    for (int q = 0; q < k; q++) { yc_want_put(t, ids[q], values[q]); free(ids[q]); free(values[q]); }
}

/* the value wanted for an option, still wanted after (a driver's start reads it; it goes once in effect: apply_wanted) */
char *yc_want_get(const yc_thread *t, const char *id) {
    if (!t->want_config || !id) return NULL;
    yyjson_doc *d = yyjson_read(t->want_config, strlen(t->want_config), 0);
    yyjson_val *v = yyjson_obj_get(yyjson_doc_get_root(d), id);
    char *value = yyjson_is_str(v) ? yb_strdup(yyjson_get_str(v)) : NULL;
    yyjson_doc_free(d);
    return value;
}

char *yc_want_take(yc_thread *t, const char *id) {
    if (!t->want_config || !id) return NULL;
    yyjson_doc *d = yyjson_read(t->want_config, strlen(t->want_config), 0);
    yyjson_mut_doc *m = yyjson_doc_mut_copy(d, NULL);
    yyjson_doc_free(d);
    yyjson_mut_val *root = yyjson_mut_doc_get_root(m);
    yyjson_mut_val *v = yyjson_mut_obj_get(root, id);
    char *value = yyjson_mut_is_str(v) ? yb_strdup(yyjson_mut_get_str(v)) : NULL;
    if (value) yyjson_mut_obj_remove_key(root, id);
    free(t->want_config);
    t->want_config = yyjson_mut_obj_size(root) ? yyjson_mut_write(m, 0, NULL) : NULL;
    yyjson_mut_doc_free(m);
    if (value) want_save(t);
    return value;
}

/* the choices made before the session, as their options are reported: one already in effect (the driver started with
 * it) goes from them; one the session offers is set; an option this session lacks is kept until the first turn ends.
 * A wanted value leaves want_config only once config_now has it (J59: written before this) */
static void apply_wanted(yc_thread *t, const char *config_json) {
    if (!t->want_config || !t->drv || !t->driver->set_config) return;
    yyjson_doc *d = yyjson_read(config_json, strlen(config_json), 0);
    yyjson_doc *wd = yyjson_read(t->want_config, strlen(t->want_config), 0);
    size_t i, n, j, k;
    yyjson_val *o, *c;
    char *ids[16];
    bool set[16];
    int nids = 0;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *id = ya_jstr(o, "id"), *cur = ya_jstr(o, "currentValue");
        yyjson_val *w = id ? yyjson_obj_get(yyjson_doc_get_root(wd), id) : NULL;
        if (!yyjson_is_str(w) || nids == 16) continue;
        if (cur && !strcmp(cur, yyjson_get_str(w))) { ids[nids] = yb_strdup(id); set[nids++] = false; continue; }   /* in effect */
        yyjson_arr_foreach(yyjson_obj_get(o, "options"), j, k, c)   /* a value it offers */
            if (ya_jstr(c, "value") && !strcmp(ya_jstr(c, "value"), yyjson_get_str(w))) { ids[nids] = yb_strdup(id); set[nids++] = true; break; }
    }
    yyjson_doc_free(wd);
    yyjson_doc_free(d);
    for (int q = 0; q < nids; q++) {   /* set_config reports again: want_config already without it, no loop */
        char *value = yc_want_take(t, ids[q]);
        if (value && set[q]) t->driver->set_config(t, ids[q], value);
        free(value);
        free(ids[q]);
    }
}

#define CONFIG_NOW_MAX 4096   /* J59: config_now's JSON at most; a longer one is not kept (the one before stays) */

/* J59: each option's value in effect, {id: currentValue}, into config_now and its row when it changed */
static void config_now_put(yc_thread *t, const char *config_json) {
    yyjson_doc *d = yyjson_read(config_json, strlen(config_json), 0);
    yyjson_mut_doc *m = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(m);
    yyjson_mut_doc_set_root(m, root);
    size_t i, n;
    yyjson_val *o;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *id = ya_jstr(o, "id"), *cur = ya_jstr(o, "currentValue");
        if (id && cur && yyjson_mut_obj_size(root) < 16)   /* (the key copied too: d goes before the write) */
            yyjson_mut_obj_add(root, yyjson_mut_strcpy(m, id), yyjson_mut_strcpy(m, cur));
    }
    yyjson_doc_free(d);
    size_t len = 0;
    char *now = yyjson_mut_obj_size(root) ? yyjson_mut_write(m, 0, &len) : NULL;
    yyjson_mut_doc_free(m);
    if (now && len < CONFIG_NOW_MAX && (!t->config_now || strcmp(now, t->config_now))) {
        free(t->config_now);
        t->config_now = now;
        now = NULL;
        if (t->id > 0) yc_store_set_config_now(t->id, t->config_now);
    }
    free(now);
}

/* J59: the agent changes (switch_agent): what the old one had in effect is not the new one's */
void yc_config_now_clear(yc_thread *t) {
    if (!t->config_now) return;
    free(t->config_now);
    t->config_now = NULL;
    if (t->id > 0) yc_store_set_config_now(t->id, NULL);
}

void yc_ev_config(yc_thread *t, const char *config_json) {
    if (!config_json) return;
    char *own = yc_agent_config_models(yc_agent_find(t->agent), config_json);   /* a profile's models in the agent's place */
    if (own) config_json = own;
    yb_replace(&t->config_json, config_json);
    if (!t->errand) {   /* (an errand's choices are its own: no other session's, no draft's) */
        config_now_put(t, config_json);   /* before apply_wanted takes from want_config: one of the two always has it */
        yc_agent_opts_put(t->agent, config_json);   /* the agent's options, for a draft of it */
        yc_prefs_confirm(t, config_json);   /* the person's picks it took: kept for their next draft */
        apply_wanted(t, config_json);
    }
    yc_msg *m = yc_msg_new(EV_CONFIG);
    m->thread = t->id;
    m->s1 = yb_strdup(config_json);
    yc_emit(m);
    free(own);
}

#define USAGE_TEXT 160   /* "used size\tcost": the cost text cut there */

void yc_ev_usage(yc_thread *t, int used, int size, const char *cost) {
    char s[USAGE_TEXT];
    yb_snprintf(s, sizeof s, "%d %d\t%s", used, size, cost ? cost : "");
    if (!t->usage || strcmp(t->usage, s)) {   /* kept, so an old thread's header has it before its agent runs again */
        yb_replace(&t->usage, s);
        if (t->id > 0) yc_store_set_usage(t->id, s);
    }
    yc_emit_usage(t);
}

/* J54: what the threads t started (and, plan 26, those it sent to look something up) spent in all (computed here, not by the window); has_usd when one said its money */
static yc_spent kids_spent(const yc_thread *t) {
    yc_spent k = YC_SPENT_NONE;
    for (const yc_thread *x = CORE.threads; x && t->id > 0; x = x->next) {
        if (x->origin != t->id && x->parent != t->id) continue;
        k.in += x->spent.in; k.out += x->spent.out; k.cache_read += x->spent.cache_read; k.cache_write += x->spent.cache_write;
        if (x->spent.usd >= 0) k.usd = (k.usd < 0 ? 0 : k.usd) + x->spent.usd;
    }
    return k;
}

int64_t yc_spent_with_kids(const yc_thread *t) { yc_spent k = kids_spent(t); return yc_spent_tokens(&t->spent) + yc_spent_tokens(&k); }

/* its context (i1 used, i2 size, s1 the agent's words on money), and J54: ver its own tokens in all, base those of the threads it
 * started, s2 / s3 their money ("0.40": USD; NULL not said) */
void yc_emit_usage(yc_thread *t) {
    int used = 0, size = 0;
    const char *tab = t->usage ? strchr(t->usage, '\t') : NULL;
    bool ctx = tab && sscanf(t->usage, "%d %d", &used, &size) == 2 && used > 0;
    yc_spent k = kids_spent(t);
    if (!ctx && !yc_spent_tokens(&t->spent) && !yc_spent_tokens(&k)) return;
    yc_msg *m = yc_msg_new(EV_USAGE);
    m->thread = t->id;
    m->i1 = ctx ? used : 0;
    m->i2 = ctx ? size : 0;
    m->s1 = ctx && tab[1] ? yb_strdup(tab + 1) : NULL;
    m->ver = (uint64_t)yc_spent_tokens(&t->spent);
    m->base = (uint64_t)yc_spent_tokens(&k);
    if (t->spent.usd >= 0) m->s2 = yb_printf("%.2f", t->spent.usd);
    if (k.usd >= 0) m->s3 = yb_printf("%.2f", k.usd);
    yc_emit(m);
}

/* J54: a driver's word on what a turn spent: into the turn's and the thread's (kept), the window told, and the thread that
 * started it (its "handed out in all") */
void yc_ev_spent(yc_thread *t, const yc_spent *s) {
    if (!s || (yc_spent_tokens(s) <= 0 && s->usd <= 0)) return;
    yc_spent *both[2] = { &t->turn_spent, &t->spent };
    for (int i = 0; i < 2; i++) {
        both[i]->in += s->in; both[i]->out += s->out; both[i]->cache_read += s->cache_read; both[i]->cache_write += s->cache_write;
        if (s->usd >= 0) both[i]->usd = (both[i]->usd < 0 ? 0 : both[i]->usd) + s->usd;
    }
    if (t->id > 0) {
        char *row = yb_printf("%lld %lld %lld %lld %.6f", (long long)t->spent.in, (long long)t->spent.out, (long long)t->spent.cache_read,
                              (long long)t->spent.cache_write, t->spent.usd);
        yc_store_set_spent(t->id, row);
        free(row);
    }
    yc_emit_usage(t);
    yc_thread *o = t->origin > 0 ? yc_thread_get(t->origin) : t->parent > 0 ? yc_thread_get(t->parent) : NULL;
    if (o) yc_emit_usage(o);
}

void yc_want_put(yc_thread *t, const char *id, const char *value) {
    if (!id || !value) return;
    yyjson_doc *d = t->want_config ? yyjson_read(t->want_config, strlen(t->want_config), 0) : NULL;
    yyjson_mut_doc *m = d ? yyjson_doc_mut_copy(d, NULL) : yyjson_mut_doc_new(NULL);
    yyjson_doc_free(d);
    yyjson_mut_val *root = yyjson_mut_doc_get_root(m);
    if (!yyjson_mut_is_obj(root)) { root = yyjson_mut_obj(m); yyjson_mut_doc_set_root(m, root); }
    yyjson_mut_obj_remove_key(root, id);
    if (yyjson_mut_obj_size(root) < 16) yyjson_mut_obj_add_strcpy(m, root, id, value);   /* at most a few options a session */
    free(t->want_config);
    t->want_config = yyjson_mut_write(m, 0, NULL);
    yyjson_mut_doc_free(m);
    want_save(t);
    yc_res_invalidate_kind(RK_AGENTOPTS);   /* an old thread's options show it */
}

void yc_ev_commands(yc_thread *t, const char *commands_json) {
    if (!commands_json) return;
    if (t->agent) {   /* for a draft of its agent, and its old threads (RK_AGENTOPTS "cmds:<agent>") */
        char *key = yb_printf("cmds:%s", t->agent);
        yc_agent_opts_put(key, commands_json);
        free(key);
    }
    yc_msg *m = yc_msg_new(EV_COMMANDS);
    m->thread = t->id;
    m->s1 = yb_strdup(commands_json);
    yc_emit(m);
}


/* The compaction's row: the one running, else (its end said again, or its tokens after its end: Claude's
 * status then its boundary) the last item when it is one, else a new one. */
void yc_ev_compact(yc_thread *t, int state, const char *trigger, int before, int after) {
    yc_item *it = NULL;
    for (int i = t->nitems - 1; i >= 0 && !it && t->items[i].kind != IT_USER; i--)
        if (t->items[i].kind == IT_COMPACT && t->items[i].status == TS_RUNNING) it = &t->items[i];
    if (!it && state != 0 && t->nitems && t->items[t->nitems - 1].kind == IT_COMPACT) it = &t->items[t->nitems - 1];
    if (!it) {
        it = yc_item_new(t, IT_COMPACT);
        close_streams(t);
    }
    char was[16] = "auto";
    int b = 0, a = 0;
    if (it->text.p && it->text.len) sscanf(it->text.p, "%15[^\t]\t%d\t%d", was, &b, &a);
    char line[64];
    yb_snprintf(line, sizeof line, "%s\t%d\t%d", trigger ? trigger : was, before > 0 ? before : b, after > 0 ? after : a);
    it->text.len = 0;
    yb_buf_puts(&it->text, line);
    it->status = state == 0 ? TS_RUNNING : state == 1 ? TS_DONE : TS_FAILED;
    if (state == 1) { yc_lead_unseen(t); yc_knows_compacted(t); }   /* told again with its next message: the list, whole; what its instructions do not say */
    yc_item_emit(t, it);
}

void yc_ev_title(yc_thread *t, const char *title) {
    if (!title || !*title || (t->title && !strcmp(t->title, title))) return;   /* (an agent saying back the name it was told) */
    yb_replace(&t->title, title);
    t->title[yb_utf8_trim(t->title, strlen(t->title))] = 0;   /* an agent's title cut inside a character */
    yc_save_thread(t);
    yc_emit_thread(t);
}

void yc_rename_flush(yc_thread *t) {
    if (!t->rename_pending || !t->driver || !t->driver->rename || !t->title) return;
    t->rename_pending = false;
    t->driver->rename(t, t->title);
}

void yc_ev_turn_started(yc_thread *t) { yc_set_status(t, TH_RUNNING); }

void yc_ev_turn_unasked(yc_thread *t) {
    if (t->status == TH_RUNNING || t->status == TH_STARTING) return;
    t->turn_unasked = true;
    yc_set_status(t, TH_RUNNING);
    if (!t->parent && t->id > 0) { t->turn_open = t->turn > 0 ? t->turn : 1; yc_store_set_turn_open(t->id, t->turn_open); }   /* J50 */
    t->turn_spent = YC_SPENT_NONE;   /* J54: from here */
    yc_autos_turn_began(t);   /* J51 */
    yc_lead_turn_began(t, false, NULL);   /* plan 30 */
}

void yc_agent_stop(yc_thread *t) {
    if (t->driver && t->drv) t->driver->shutdown(t);
    yc_rollback_lost(t, true);
    yc_agent_gone(t);
}

static yc_item *turn_user_item(yc_thread *t, int turn);

/* G9: the agent's process is gone, in a turn or not (each driver's exit calls this): what it left open is settled, so
 * nothing stays "running" and busy() lets the core end. Its background tasks go; its sub-agents' conversations end;
 * its rows still running and its requests not answered are closed (a turn running ends after, as before) */
void yc_agent_gone(yc_thread *t) {
    yc_bg_gone(t);   /* each a note: ended with the process */
    for (yc_thread *x = CORE.threads; x; x = x->next) if (x->parent == t->id && x->status == TH_RUNNING && !x->errand) yc_sub_thread_end(x, true);   /* (an errand has a process of its own) */
    bool running = t->status == TH_RUNNING || t->status == TH_STARTING;
    yc_rollback_lost(t, false);
    if (running) return;   /* its turn's end settles the rows (yc_ev_turn_ended) */
    bool changed = false;
    for (int i = 0; i < t->nitems; i++) {
        yc_item *it = &t->items[i];
        if (it->kind == IT_TOOL && (it->status == TS_PENDING || it->status == TS_RUNNING)) {
            it->status = TS_FAILED;
            it->runs_on = false;
            if (kind_is(&it->text, "agent")) sub_track(t, it);
            yc_item_emit(t, it);
            yc_item_dirty(t, it);
            changed = true;
        }
        if (it->kind == IT_PERMISSION && !it->resolved) {
            it->resolved = 2;
            yb_replace(&it->output, "Expired");
            free(it->token);
            it->token = NULL;
            yc_item_emit(t, it);
            yc_item_dirty(t, it);
            changed = true;
        }
    }
    for (int k = 0; k < t->nsubs; k++) if (!t->subs[k].ended_ms) { t->subs[k].ended_ms = now_ms(); changed = true; }
    if (changed || t->pending) { t->pending = 0; yc_emit_summary(t); }
}

void yc_set_account_ok(yc_thread *t, bool ok) {
    if (t->account_ok == ok) return;
    t->account_ok = ok;
    if (t->id > 0) yc_store_set_account_ok(t->id, ok);
}

/* AC1: its CLI did not open the stored session: another account began it. The turn failed, its session kept; the error is
 * marked, for the window to offer going on under this account (CMD_CONTINUE) */
void yc_ev_account_stop(yc_thread *t, const char *why) {
    char *text = yc_t("core-account-stop", why, NULL);
    yc_ev_turn_ended(t, NULL, text);
    free(text);
    for (int i = t->nitems - 1; i >= 0; i--) {
        yc_item *it = &t->items[i];
        if (it->kind == IT_USER) break;
        if (it->kind != IT_ERROR) continue;
        yb_replace(&it->title, YC_NOTE_ACCOUNT_STOP);
        yc_item_emit(t, it);
        yc_item_save(t, it);
        break;
    }
}

/* nothing came from the agent since the last message: it may never have got that, nor what went before it */
static bool never_heard(const yc_thread *t) {
    int i = t->nitems - 1;
    while (i >= 0 && t->items[i].kind == IT_INFO) i--;
    return i >= 0 && t->items[i].kind == IT_USER;
}

void yc_ev_turn_ended(yc_thread *t, const char *stop, const char *error) {
    if (t->errand) { yc_errand_ended(t, stop, error); return; }
    if ((error || (stop && !strcmp(stop, "cancelled"))) && never_heard(t)) { yc_lead_unseen(t); yc_knows_unheard(t); }
    t->text_seq = t->thought_seq = t->plan_seq = -1;
    if (t->nnamed) yc_named_turn_ended(t);   /* J12: a named role it did not send work to: said */
    yc_autos_turn_ended(t, stop, error);   /* an automation's run: done or failed */
    yc_memory_turn_ended(t);   /* a bot's home: its MEMORY.md against its record */
    yc_botchan_turn_ended(t, error);   /* a channel's message began it: its answer goes back */
    yc_botchan_login_lost(t, error);   /* a bot's, its agent signed out: its owner told */
    if (t->handoff_sent) {   /* the turn that carried a handoff: done with it once it went through (else the next one carries it) */
        t->handoff_sent = false;
        if (!error && t->id > 0) { t->handoff_from = -1; yc_store_set_parked(t->id, -1, t->parked); }
    }
    yc_item *u = t->turn_started_ms > 0 && !t->turn_unasked ? turn_user_item(t, t->turn) : NULL;   /* (one it began: not that message's time) */
    t->turn_unasked = false;
    if (u) {   /* how long it worked, on its message: the turn's rule shows it */
        int64_t secs = (now_ms() - t->turn_started_ms + 500) / 1000;
        u->status = secs < 1 ? 1 : secs > 0x7fffffff ? 0x7fffffff : (int)secs;
        yc_item_emit(t, u);
    }
    /* settle whatever the agent left open */
    for (int i = 0; i < t->nitems; i++) {
        yc_item *it = &t->items[i];
        if (it->kind == IT_TOOL && (it->status == TS_PENDING || it->status == TS_RUNNING)) {
            if (it->runs_on && t->drv) continue;   /* it goes on in the background (a sub-agent): its own end says how it went */
            it->status = error ? TS_FAILED : TS_SKIPPED;
            it->runs_on = false;
            if (kind_is(&it->text, "agent")) sub_track(t, it);   /* its end and time; the summary below lists it */
            if (kind_is(&it->text, "execute")) yc_wtfound_tool(t, it);
            yc_item_emit(t, it);
        }
        if (it->kind == IT_COMPACT && it->status == TS_RUNNING) {   /* the agent did not say it ended: with the turn */
            it->status = error ? TS_FAILED : TS_DONE;
            yc_item_emit(t, it);
        }
        if (it->kind == IT_PERMISSION && !it->resolved) {
            it->resolved = 2;
            yb_replace(&it->output, "Expired");
            free(it->token);
            it->token = NULL;
            yc_item_emit(t, it);
        }
    }
    t->pending = 0;
    yc_sshjob_turn_ended(t, stop && !strcmp(stop, "cancelled"));   /* plan 22: what it asked to do on servers */
    yc_tasks_turn_ended(t);
    if (t->turn_started_ms > 0) t->last_turn_secs = (int)((now_ms() - t->turn_started_ms + 500) / 1000);   /* J60: its report's card */
    if (t->turn_open) { t->turn_open = 0; if (t->id > 0) yc_store_set_turn_open(t->id, 0); }   /* J50: ended (done, failed or stopped) */
    t->turn_started_ms = 0;
    t->ended_at = yb_now();   /* J58: reports that come soon after wait a little (core.c queue_report) */
    yc_emit_summary(t);
    if (!error) t->limit_until = t->net_tries = 0;   /* a limit said but the turn went well: nothing to go on with */
    bool net = false;
    if (error && !t->limit_until && yc_lead_carries(t) && yc_net_dropped(error, strlen(error))) {   /* plan 30: nobody sits before it, and it is nobody's fault */
        const char *e = getenv("YCODE_NET_WAIT");   /* (tests) */
        const int secs = yc_net_wait(t->net_tries);
        if (secs) { t->net_tries++; net = true; t->limit_until = (int64_t)time(NULL) + (e && *e ? atoi(e) : secs); }
    }
    if (error) {
        yc_add_note(t, IT_ERROR, error);
        if (t->limit_until) {   /* a usage limit: the error says when it goes on (msg.h YC_LIMIT_MARGIN) */
            yc_item *e = &t->items[t->nitems - 1];
            char *in = yb_printf("{\"continue_at\":%lld%s}", (long long)t->limit_until, net ? ",\"net\":true" : "");
            yb_replace(&e->input, in);
            free(in);
            t->limit_item = net ? -e->seq : e->seq;
            yc_item_emit(t, e);
            yc_item_save(t, e);
        }
    }
    else if (stop && !strcmp(stop, "cancelled")) yc_add_note(t, IT_INFO, YC_T("core-stopped"));
    else if (stop && strcmp(stop, "end_turn")) {
        char *note = yc_t("core-turn-ended", stop, NULL);
        yc_add_note(t, IT_INFO, note);
        free(note);
    }
    yc_save_resume(t);   /* G8: the limit it goes on after (or none now), in its row */
    if (t->turn > 0) yc_turns_after(t, t->turn);
    if (t->turn > 0) yc_job_turn_end(t, t->turn);   /* the files after this turn, and whether it changed any */
    yc_wtfound_look(t, false);   /* plan 25: a worktree its agent made */
    yc_flush_all();
    yc_save_thread(t);
    yc_emit_thread(t);   /* the session view sorts by when a thread last worked */
    t->cancel_at = 0;
    t->unresponsive = false;
    yc_set_status(t, error ? TH_ERROR : TH_IDLE);
    yc_queue_turn_ended(t, !error && (!stop || strcmp(stop, "cancelled")));   /* the next message waiting, or held */
    t->last_end = error ? YC_END_ERROR : stop && !strcmp(stop, "cancelled") ? YC_END_STOPPED : YC_END_DONE;
    yc_lead_turn_ended(t);   /* plan 30 */
    yc_owncall_turn_ended(t);
    yc_mcp_turn_ended(t);   /* an agent waiting for this thread (wait_thread) answered; else its origin told (G41) */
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
    yb_replace(&u->output, point);   /* user items have no other use for output */
    yc_item_dirty(t, u);
}

const char *yc_turn_resume_point(yc_thread *t, int turn) {
    yc_item *u = turn_user_item(t, turn);
    return u ? u->output : NULL;
}

/* ---- attachments ---- */



#define FILES_LABEL_MAX 64   /* a label's bytes: past it the label is left out (a placeholder is "[Image 12]") */

void yc_files_parse(const char *json, yc_files *f) {
    f->paths = NULL; f->b64 = NULL; f->labels = NULL; f->n = 0;
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d), *x;
    size_t i, n, cap = yyjson_is_arr(arr) ? yyjson_arr_size(arr) : 0;
    f->paths = calloc(cap + 1, sizeof(char *));
    if (!f->paths) abort();
    yyjson_arr_foreach(arr, i, n, x) {
        const char *path = yyjson_is_str(x) ? yyjson_get_str(x) : yyjson_is_obj(x) ? ya_jstr(x, "path") : NULL;
        if (!path || !*path) continue;
        const char *label = yyjson_is_obj(x) ? ya_jstr(x, "label") : NULL;
        if (label && *label && strlen(label) <= FILES_LABEL_MAX) {
            if (!f->labels) { f->labels = calloc(cap + 1, sizeof(char *)); if (!f->labels) abort(); }
            f->labels[f->n] = yb_strdup(label);
        }
        f->paths[f->n++] = yb_strdup(path);
    }
    yyjson_doc_free(d);
}




char *yc_image_base64(const char *path) {
    if (!yb_image_mime(path)) return NULL;
    size_t len = 0;
    char *data = yb_fs_read(path, YC_IMAGE_MAX, &len);
    if (!data) return NULL;
    char *b64 = yb_base64((const unsigned char *)data, len);
    free(data);
    return b64;
}

/* ---- JSON helpers ---- */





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
    yb_buf_puts(&it->text, r->text ? r->text : "");
    it->title = yb_strdup(r->title);
    it->input = yb_strdup(r->input);
    it->detail = yb_strdup(r->detail);
    /* a long tool output stays in the database: here its head and tail (RK_TOOLOUT reads it whole) */
    size_t n = r->output && r->kind == IT_TOOL ? strlen(r->output) : 0;
    char *cut = n ? yc_out_cut(r->output, n) : NULL;
    if (cut) { it->output = cut; it->out_full = (uint32_t)n; }
    else it->output = yb_strdup(r->output);
}

static void load_work(void *u) {
    load_job *j = u;
    j->ok = yc_store_read_items(j->thread, load_row, j);
}

void yc_items_free(yc_item *items, int n) {
    for (int i = 0; i < n; i++) item_free(&items[i]);
    free(items);
}

bool yc_items_read(int64_t thread, yc_item **items, int *n) {
    load_job j = { .thread = thread };
    const bool ok = yc_store_read_items(thread, load_row, &j);
    *items = j.items;
    *n = j.n;
    return ok;
}

static void send_snapshot(yc_thread *t, uint64_t have);

/* what was open when the app last quit cannot go on: a permission asked then has expired, a tool
 * running then was cut off. Applied to the items read (install) and to what the database serves while
 * a thread is not read (the index, its pages): the same either way. True when it changed something. */
static bool stale_fix(int kind, int *status, int *resolved) {
    if (kind == IT_PERMISSION && !*resolved) { *resolved = 2; return true; }
    if ((kind == IT_TOOL || kind == IT_COMPACT) && (*status == TS_PENDING || *status == TS_RUNNING)) { *status = TS_SKIPPED; return true; }
    return false;
}

/* the items read are the thread's now */
static void install(yc_thread *t, yc_item *items, int n) {
    t->items = items;
    t->nitems = t->cap = n;
    t->loaded = true;
    if (!t->items_watched) t->unwatched_since = yb_now();   /* (read for a command: here as long as after a window let go of them) */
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
        if ((it->kind == IT_USER || it->kind == IT_STEER) && it->detail) {   /* TS4: a translation the app went during: failed */
            int st = yc_send_state(it->detail, strlen(it->detail), NULL);
            if ((st == YC_SEND_WAITING || st == YC_SEND_RUNNING) && !yc_sendtr_live(t->id, it->seq)) {
                free(it->detail);
                it->detail = yc_send_detail(YC_SEND_FAILED, NULL, NULL, 0, NULL, NULL, YC_T("core-send-tr-interrupted"));
                yc_item_dirty(t, it);
                it->ver = ++t->items_ver;
            }
        }
        if (!stale_fix(it->kind, &it->status, &it->resolved)) continue;
        if (it->kind == IT_PERMISSION) yb_replace(&it->output, "Expired");
        yc_item_dirty(t, it);
        it->ver = ++t->items_ver;
    }
}

static void load_free(load_job *j) {
    yc_items_free(j->items, j->n);
    free(j);
}

static void loaded(yc_thread *t) {
    if (t->items_watched) {   /* to the clients watching (not to whoever's command read the items in) */
        bool one = !(t->items_watched & (t->items_watched - 1));
        yc_route_only(t->items_watched);
        send_snapshot(t, one ? t->snapshot_have : 0);
        yc_route_only(0);
    }
    yc_res_invalidate_root(RK_PAGE, t->id);      /* pages asked for before the items were here */
    yc_res_invalidate_root(RK_TOOLOUT, t->id);
    yc_queue_kick(t);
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
    }
    load_free(j);
    if (!t->loaded && !ran) return;   /* dropped (quitting) */
    if (!t->loaded) {   /* SC8: unreadable: not a thread with nothing in it, which the next message would then go on from */
        t->load_failed = true;
        yc_toast(YC_T("core-load-failed"), 2);
        yc_load_failed(t);
        return;
    }
    loaded(t);
}

void yc_thread_load(yc_thread *t) {
    if (t->loaded) { loaded(t); return; }
    if (t->loading) return;
    t->loading = true;
    t->load_failed = false;
    load_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    char key[48];
    yb_snprintf(key, sizeof key, "items:%lld", (long long)t->id);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_DB, .prio = YC_PRIO_VISIBLE, .key = key }, load_work, load_done, j);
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
    yb_buf b = { 0 };
    for (int i = 0; i < t->nitems; i++) {
        yc_index_entry e = item_entry(&t->items[i]);
        yc_index_put(&b, &e);
    }
    yc_msg *m = yc_msg_new(EV_RES);
    yc_msg_set_key(m, (yc_rkey){ RK_ITEMS, t->id, 0, NULL });
    m->i3 = RES_SNAP;
    m->ver = t->items_ver;
    m->nblob = b.len;
    m->blob = b.len ? yb_buf_take(&b) : NULL;
    yb_buf_free(&b);
    yc_emit(m);
}

/* RK_PAGE: from the items in memory when the thread is read; else NULL, and the pool reads the database's */
char *yc_res_page_now(yc_rkey key, size_t *n, char **err) {
    yc_thread *t = key.id > 0 ? yc_thread_get(key.id) : NULL;
    if (!t) { *err = yb_strdup(YC_T("core-no-thread")); return NULL; }
    if (!t->loaded) return NULL;   /* the database's (yc_res_page, on the pool) */
    yb_buf b = { 0 };
    int from = key.n * YC_PAGE_ITEMS;
    for (int i = from; i >= 0 && i < t->nitems && i < from + YC_PAGE_ITEMS; i++) {
        yc_item *it = &t->items[i];
        yc_index_entry e = item_entry(it);
        size_t full;
        char *out = item_output(it, &full);
        yc_page_put(&b, &e, it->text.p ? it->text.p : "", it->text.len, it->title, it->input, out, it->detail);
        free(out);
    }
    *n = b.len;
    char *data = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    return data;
}

/* RK_TOOLOUT: the output in memory when it is whole there; else NULL and *read set, for the pool
 * (yc_res_toolout, from the database) */
char *yc_res_toolout_now(yc_rkey key, size_t *n, char **err) {
    yc_thread *t = key.id > 0 ? yc_thread_get(key.id) : NULL;
    if (!t) { *err = yb_strdup(YC_T("core-no-thread")); return NULL; }
    if (!t->loaded) return NULL;   /* the database's */
    yc_item *it = yc_item_get(t, key.n);
    if (!it) { *err = yb_strdup(YC_T("core-no-item")); return NULL; }
    if (it->out_full) return NULL;   /* in the database only */
    *n = it->output ? strlen(it->output) : 0;
    return yb_strdup(it->output ? it->output : "");
}

char *yc_res_toolout(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    char *out = yc_store_read_output(key.id, key.n, n);
    if (!out) *err = yb_strdup(YC_T("core-output-failed"));

    return out;
}

/* ---- a thread not read: what the database has, without reading it into memory ---- */

typedef struct { int64_t thread; yb_buf b; bool ok; } index_job;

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
            m->blob = yb_strdup(YC_T("core-load-failed"));
            m->nblob = strlen(m->blob);
            yc_emit(m);
        } else {
            yc_msg *m = yc_msg_new(EV_RES);
            yc_msg_set_key(m, (yc_rkey){ RK_ITEMS, t->id, 0, NULL });
            m->i3 = RES_SNAP;
            m->ver = t->items_ver;   /* not read, nothing changed it: the version stands for what the database has */
            m->nblob = j->b.len;
            m->blob = j->b.len ? yb_buf_take(&j->b) : NULL;
            yc_emit(m);
        }
    }
    yb_buf_free(&j->b);
    free(j);
}

/* RK_PAGE of a thread not read: its rows from the database, as the items would be once read */
typedef struct { yb_buf b; } page_job;

static void page_row(void *u, const yc_item_row *r) {
    page_job *j = u;
    int status = r->status, resolved = r->resolved;
    const char *output = r->output;
    if (stale_fix(r->kind, &status, &resolved) && r->kind == IT_PERMISSION) output = "Expired";
    size_t n = output && r->kind == IT_TOOL ? strlen(output) : 0;
    char *cut = n ? yc_out_cut(output, n) : NULL;
    size_t tn = r->text ? strlen(r->text) : 0;
    yc_index_entry e = { r->seq, r->kind, status, resolved, 0, (uint32_t)tn, yc_count_lines(r->text, tn), cut ? (uint32_t)n : 0 };
    yc_page_put(&j->b, &e, r->text ? r->text : "", tn, r->title, r->input, cut ? cut : output, r->detail);
    free(cut);
}

char *yc_res_page(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    page_job j = { { 0 } };
    if (!yc_store_read_items_at(key.id, key.n * YC_PAGE_ITEMS, YC_PAGE_ITEMS, page_row, &j)) {
        yb_buf_free(&j.b);
        *err = yb_strdup(YC_T("core-load-failed"));
        return NULL;
    }
    *n = j.b.len;
    char *data = j.b.len ? yb_buf_take(&j.b) : yb_strdup("");
    yb_buf_free(&j.b);
    return data;
}

/* RK_THREADSEARCH (F3): key.path the query, key.id a thread (its matches in order, for the conversation's find bar) or
 * 0 (every thread's best, at most TS_SEARCH_PER_THREAD each: the thread list's search). A line each: "thread \t seq \t
 * snippet" (the text around the first place it is, a line) */
#define TS_SEARCH_ALL 60
#define TS_SEARCH_THREAD 500
#define TS_SEARCH_PER_THREAD 3
typedef struct { yb_buf b; const char *q; bool all; int64_t last; int run; } search_job;

static void search_hit(void *u, int64_t thread, int seq, int kind, const char *text) {
    (void)kind;
    search_job *j = u;
    if (thread != j->last) { j->last = thread; j->run = 0; }
    if (j->all && ++j->run > TS_SEARCH_PER_THREAD) return;   /* (all threads': ordered by rank, a thread's in a run or not) */
    char *snip = yc_search_around(text, j->q, 40, 80);
    char *line = yb_printf("%lld\t%d\t%s\n", (long long)thread, seq, snip);
    yb_buf_puts(&j->b, line);
    free(line);
    free(snip);
}

char *yc_res_threadsearch(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    search_job j = { { 0 }, key.path ? key.path : "", key.id == 0, 0, 0 };
    yc_search q = { .terms = &j.q, .nterms = strlen(j.q) >= 3 ? 1 : 0, .thread = key.id, .limit = key.id ? TS_SEARCH_THREAD : TS_SEARCH_ALL };   /* (as typed: one phrase) */
    if (!yc_store_search(&q, search_hit, &j)) { yb_buf_free(&j.b); *err = yb_strdup(YC_T("core-load-failed")); return NULL; }
    *n = j.b.len;
    char *data = j.b.len ? yb_buf_take(&j.b) : yb_strdup("");
    yb_buf_free(&j.b);
    return data;
}

/* RK_PROMPTS (the DB lane): key.id a project; see msg.h. A text seen already is left out (a hash each: YC_PROMPTS_MAX of them) */
typedef struct { yb_buf b; uint64_t seen[YC_PROMPTS_MAX]; int n; } prompts_job;

static void prompt_row(void *u, int64_t thread, const char *text) {
    prompts_job *j = u;
    size_t tn = text ? strlen(text) : 0;
    if (!tn || tn > YC_PROMPT_BYTES || j->n >= YC_PROMPTS_MAX) return;
    uint64_t h = 1469598103934665603ull;   /* FNV-1a */
    for (size_t i = 0; i < tn; i++) h = (h ^ (unsigned char)text[i]) * 1099511628211ull;
    for (int i = 0; i < j->n; i++) if (j->seen[i] == h) return;
    j->seen[j->n++] = h;
    char head[32];
    yb_snprintf(head, sizeof head, "%lld\t", (long long)thread);
    yb_buf_puts(&j->b, head);
    size_t at = j->b.len;
    yb_buf_append(&j->b, text, tn);
    for (size_t i = at; i < j->b.len; i++) if (j->b.p[i] == '\x1e') j->b.p[i] = ' ';
    yb_buf_puts(&j->b, "\x1e");
}

char *yc_res_prompts(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    prompts_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    /* more rows than kept: the ones left out (repeated, too long) leave room for older ones */
    if (!yc_store_prompts(key.id, 2 * YC_PROMPTS_MAX, prompt_row, j)) { yb_buf_free(&j->b); free(j); *err = yb_strdup(YC_T("core-load-failed")); return NULL; }
    *n = j->b.len;
    char *data = j->b.len ? yb_buf_take(&j->b) : yb_strdup("");
    yb_buf_free(&j->b);
    free(j);
    return data;
}

void yc_items_sub(int64_t thread, uint64_t have, int client) {
    yc_thread *t = thread > 0 ? yc_thread_get(thread) : NULL;
    if (!t) { send_res(thread, RES_GONE, 0); return; }   /* the answers go to the client asking (yc_requester) */
    t->items_watched |= yc_client_bit((uint32_t)client);
    t->unwatched_since = 0;
    for (yc_thread *x = CORE.threads; x; x = x->next)   /* B9: its sub-agents' conversations, to this client, now */
        if (x->parent == t->id) { yc_emit_thread(x); yc_emit_summary(x); }
    t->snapshot_have = have;
    if (t->loaded) { send_snapshot(t, have); return; }
    if (have && have == t->items_ver) { send_res(t->id, RES_SAME, have); return; }   /* not read since: nothing changed it */
    /* only looked at: the index from the database, the pages as they are shown (yc_res_page); the items
     * are read into memory when a command needs them (yc_thread_defer) */
    index_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->thread = t->id;
    char key[48];
    yb_snprintf(key, sizeof key, "index:%lld", (long long)t->id);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_DB, .prio = YC_PRIO_VISIBLE, .key = key }, index_work, index_done, j);
}

void yc_items_unsub(int64_t thread, int client) {
    yc_thread *t = thread > 0 ? yc_thread_get(thread) : NULL;
    if (!t) return;
    t->items_watched &= ~yc_client_bit((uint32_t)client);
    if (!t->items_watched) t->unwatched_since = yb_now();
}

/* F5: a background task's output file, from its line in t->bg ("id \t kind \t what \t flags \t path"); malloc'd, NULL none.
 * The loop's (res.c gives it to RK_BGOUT's computing as its extra) */
char *yc_bg_output_path(int64_t thread, const char *task) {
    yc_thread *t = yc_thread_get(thread);
    if (!t || !task) return NULL;
    char *ours = yc_task_log(thread, task);
    if (ours) return ours;
    size_t tn = strlen(task);
    for (const char *line = t->bg; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line);
        if (n > tn && !strncmp(line, task, tn) && line[tn] == '\t') {
            size_t fn;
            const char *f = bg_field(line, n, 4, &fn);   /* (a field of its own: the limit after it) */
            if (!f || !fn) return NULL;
            char *path = yb_strndup(f, fn);
            if (!yb_path_absolute(path)) { free(path); return NULL; }   /* (C:\... on Windows) */
            return path;
        }
        line = end ? end + 1 : NULL;
    }
    return NULL;
}

bool yc_bg_stoppable(yc_thread *t, const char *task) {   /* its line's flags have "s" */
    size_t tn = task ? strlen(task) : 0;
    for (const char *line = t->bg; tn && line && *line;) {
        const char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line);
        if (n > tn && !strncmp(line, task, tn) && line[tn] == '\t') {
            const char *f = line;
            for (int k = 0; k < 3 && f; k++) { f = memchr(f, '\t', (size_t)(line + n - f)); if (f) f++; }
            return f && f < line + n && *f == 's';
        }
        line = end ? end + 1 : NULL;
    }
    return false;
}

/* RK_BGOUT (the IO lane): the end of the file the extra names, cut on a line's start; "" none yet */
char *yc_res_bgout(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key;
    if (!extra || !*extra) { *n = 0; return yb_strdup(""); }
    FILE *f = fopen(extra, "rb");
    if (!f) { *n = 0; return yb_strdup(""); }   /* not written yet */
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    long from = size > (long)YC_BGOUT_TAIL ? size - (long)YC_BGOUT_TAIL : 0;
    fseek(f, from, SEEK_SET);
    char *buf = malloc((size_t)(size - from) + 1);
    if (!buf) { fclose(f); *err = yb_strdup(YC_T("core-load-failed")); return NULL; }
    size_t got = fread(buf, 1, (size_t)(size - from), f);
    fclose(f);
    buf[got] = 0;
    size_t skip = 0;
    if (from > 0) { const char *nl = memchr(buf, '\n', got); if (nl) skip = (size_t)(nl - buf) + 1; }   /* a whole first line */
    if (skip) memmove(buf, buf + skip, got - skip + 1);
    *n = got - skip;
    return buf;
}
