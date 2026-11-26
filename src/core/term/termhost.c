/* The shells of a root (a project's folder or a worktree: every thread on it shares them), each on
 * a PTY (os/pty.h): up to YC_TERMS, the terminal panel's tabs, by slot. A thread does not own them:
 * switching threads leaves them be; they end when the folder has no project or thread any more
 * (yc_term_reclaim), or at quit. Output goes to the UI as EV_TERM_DATA with the root in `thread`
 * and the slot in i3; the UI owns the terminal emulators. */
#include "core/core_internal.h"
#include "core/res.h"
#include "core/sched.h"
#include "os/env.h"
#include "os/pty.h"
#include "core/term/runconfig.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A root's shells (core/state.c: a project's folder or a worktree), up to YC_TERMS, by slot. */
typedef struct term_ref term_ref;
typedef struct {
    int64_t root;                 /* 0: a free entry */
    struct yc_pty *pty[YC_TERMS];
    term_ref *ref[YC_TERMS];
} term_host;

/* Roots with shells at once. At the limit a shell for one more root is refused with a toast:
 * every entry holds live shells, none can be dropped without ending someone's program. */
#define TERM_HOSTS 64
static term_host HOSTS[TERM_HOSTS];

/* What a PTY's callbacks get. gen: the UI's, echoed. The credit (CLAUDE.md: 背压): sent is the
 * offset of the shell's output sent to the UI, acked what the UI took (CMD_TERM_ACK); a shell
 * YC_TERM_CREDIT ahead of the UI is not read until the UI is half that behind, so a program printing
 * fast blocks in the kernel instead of the queue to the UI growing without end. */
struct term_ref { term_host *h; int slot, gen; uint64_t sent, acked; bool paused; };

static term_host *host_of(int64_t root, bool create) {
    term_host *free_one = NULL;
    for (int i = 0; i < TERM_HOSTS; i++) {
        if (HOSTS[i].root == root && root) return &HOSTS[i];
        if (!HOSTS[i].root && !free_one) free_one = &HOSTS[i];
    }
    if (!create || !free_one) return NULL;
    memset(free_one, 0, sizeof *free_one);
    free_one->root = root;
    return free_one;
}

static void host_release(term_host *h) {   /* its last shell ended: the entry is free again */
    for (int k = 0; k < YC_TERMS; k++) if (h->pty[k]) return;
    h->root = 0;
}

static void on_data(yc_pty *p, const char *data, size_t len, void *u) {
    term_ref *r = u;
    yc_msg *m = yc_msg_new(EV_TERM_DATA);
    m->thread = r->h->root;
    m->i3 = r->slot;
    m->seq = r->gen;
    m->s1 = yc_strndup(data, len);
    m->i1 = (int)len;
    m->ver = r->sent;
    r->sent += len;
    yc_emit(m);
    if (!r->paused && r->sent - r->acked > YC_TERM_CREDIT) { r->paused = true; yc_pty_pause(p, true); }
}

static bool slot_ok(int slot) { return slot >= 0 && slot < YC_TERMS; }

void yc_term_ack(int64_t root, int slot, int gen, uint64_t upto) {
    term_host *h = host_of(root, false);
    term_ref *r = h && slot_ok(slot) ? h->ref[slot] : NULL;
    if (!r || r->gen != gen || upto > r->sent || upto <= r->acked) return;   /* an old shell's, or nothing new */
    r->acked = upto;
    if (r->paused && r->sent - r->acked <= YC_TERM_CREDIT / 2) { r->paused = false; yc_pty_pause(h->pty[slot], false); }
}

static void on_shell_exit(yc_pty *p, int status, void *u) {
    (void)p;
    term_ref *r = u;
    term_host *h = r->h;
    h->pty[r->slot] = NULL;
    h->ref[r->slot] = NULL;
    yc_msg *m = yc_msg_new(EV_TERM_EXIT);
    m->thread = h->root;
    m->i3 = r->slot;
    m->seq = r->gen;
    m->i1 = status;
    yc_emit(m);
    free(r);
    host_release(h);
}

static const yc_pty_handlers HANDLERS = { on_data, on_shell_exit };

/* a relative folder inside the root, no ".." part */
static bool inside(const char *rel) {
    if (!rel || rel[0] == '/' || rel[0] == '\\' || strchr(rel, ':')) return false;
    for (const char *p = rel; *p;) {
        const char *e = p;
        while (*e && *e != '/' && *e != '\\') e++;
        if (e - p == 2 && p[0] == '.' && p[1] == '.') return false;
        p = *e ? e + 1 : e;
    }
    return true;
}

void yc_term_open(int64_t root, int slot, int cols, int rows, int gen, const char *command, const char *cwd, const char *env) {
    if (!slot_ok(slot) || !yc_root_in_use(root)) return;   /* only a project's folder or a thread's worktree */
    const char *folder = yc_root_path(root);
    term_host *h = host_of(root, false);
    if (h && h->pty[slot]) { yc_pty_resize(h->pty[slot], cols, rows); return; }
    if (!h && !(h = host_of(root, true))) { yc_toast(YC_T("core-shell-limit"), 2); return; }
    char *err = NULL;
    term_ref *r = malloc(sizeof *r);
    if (!r) abort();
    *r = (term_ref){ h, slot, gen, 0, 0, false };
    char *dir = command && cwd && *cwd && strcmp(cwd, ".") && inside(cwd) ? yc_printf("%s/%s", folder, cwd) : yc_strdup(folder);
    char *extra[33] = { NULL };   /* a run configuration's environment: NAME=value, \x1f between */
    char *envs = command && env ? yc_strdup(env) : NULL;
    int n = 0;
    for (char *p = envs; p && *p && n < 32;) {
        char *e = strchr(p, '\x1f');
        if (e) *e = 0;
        if (strchr(p, '=') && p[0] != '=') extra[n++] = p;
        p = e ? e + 1 : p + strlen(p);
    }
    h->pty[slot] = yc_pty_open(&CORE.loop, dir, yc_env_list(), n ? extra : NULL, command && *command ? command : NULL, cols, rows, &HANDLERS, r, &err);
    free(dir);
    free(envs);
    if (!h->pty[slot]) {
        free(r);
        host_release(h);
        yc_toast(err ? err : YC_T("core-shell-failed"), 2);
        free(err);
        return;
    }
    h->ref[slot] = r;
}

/* ---- run configurations ----
 * The list is a resource (RK_RUNCONFIGS, core/res.h); editing them writes .ycode/run.json when there
 * is none (on the pool, kept), then the list is computed again and the UI opens the file. */

char *yc_res_runconfigs(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    (void)err; (void)key;
    bool detected = false;
    char *problems = NULL, *lines = yc_run_configs(root, &detected, &problems);
    char *s = yc_printf("%s\n%s\x1e%s", detected ? "d" : "f", problems ? problems : "", lines ? lines : "");
    free(problems);
    free(lines);
    *n = strlen(s);
    return s;
}

typedef struct { int64_t thread; char *root; } edit_job;

static void edit_work(void *u) {   /* .ycode/run.json: written from the template when there is none */
    edit_job *j = u;
    char *path = yc_printf("%s/.ycode/run.json", j->root);
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    else {
        char *dir = yc_printf("%s/.ycode", j->root);
        yc_mkdirs(dir);
        free(dir);
        char *text = yc_run_template(j->root);
        f = fopen(path, "wb");
        if (f) { fwrite(text, 1, strlen(text), f); fclose(f); }
        free(text);
    }
    free(path);
}

static void edit_done(void *u, bool ran) {
    edit_job *j = u;
    if (ran) {
        yc_res_invalidate_root(RK_RUNCONFIGS, yc_root_of(j->root));
        yc_msg *m = yc_msg_new(EV_RUN_CONFIGS);   /* the file is there: the UI opens it */
        m->thread = j->thread;
        yc_emit(m);
    }
    free(j->root);
    free(j);
}

void yc_term_run_configs(int64_t root) {
    const char *folder = yc_root_path(root);
    edit_job *j = folder ? calloc(1, sizeof *j) : NULL;
    if (!j) return;
    j->thread = root;   /* EV_RUN_CONFIGS goes back to the root */
    j->root = yc_strdup(folder);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = j->root }, edit_work, edit_done, j);
}

void yc_term_input(int64_t root, int slot, const char *data, size_t len) {
    term_host *h = host_of(root, false);
    if (h && slot_ok(slot) && h->pty[slot]) yc_pty_write(h->pty[slot], data, len);
}

void yc_term_resize(int64_t root, int slot, int cols, int rows) {
    term_host *h = host_of(root, false);
    if (h && slot_ok(slot) && h->pty[slot]) yc_pty_resize(h->pty[slot], cols, rows);
}

static void close_slots(term_host *h, int slot) {   /* -1: every one */
    for (int k = slot < 0 ? 0 : slot; k < (slot < 0 ? YC_TERMS : slot + 1) && k < YC_TERMS; k++) {
        if (!h->pty[k]) continue;
        yc_pty *p = h->pty[k];
        h->pty[k] = NULL;
        term_ref *ref = h->ref[k];
        h->ref[k] = NULL;
        int gen = ref ? ref->gen : 0;
        yc_pty_close(p);   /* no callback follows, so the exit is reported here */
        free(ref);
        yc_msg *m = yc_msg_new(EV_TERM_EXIT);
        m->thread = h->root;
        m->i3 = k;
        m->seq = gen;
        m->i1 = 0;
        yc_emit(m);
    }
    host_release(h);
}

void yc_term_close(int64_t root, int slot) {
    term_host *h = host_of(root, false);
    if (h && (slot < 0 || slot_ok(slot))) close_slots(h, slot);
}

/* after a thread or a project went: the shells of a folder no project or thread is on any more end */
void yc_term_reclaim(void) {
    for (int i = 0; i < TERM_HOSTS; i++)
        if (HOSTS[i].root && !yc_root_in_use(HOSTS[i].root)) close_slots(&HOSTS[i], -1);
}

void yc_term_close_all(void) {
    for (int i = 0; i < TERM_HOSTS; i++) if (HOSTS[i].root) close_slots(&HOSTS[i], -1);
}

int yc_term_hosts(void) {   /* roots with shells now (the self test, the fuzz target) */
    int n = 0;
    for (int i = 0; i < TERM_HOSTS; i++) n += HOSTS[i].root != 0;
    return n;
}
