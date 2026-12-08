/* The shells of a root (a project's folder or a worktree: every thread on it shares them), each on
 * a PTY (os/pty.h): up to YC_TERMS, the terminal panel's tabs, by slot. A thread does not own them:
 * switching threads leaves them be; they end when the folder has no project or thread any more
 * (yc_term_reclaim), or at quit. Output goes to the UI as EV_TERM_DATA with the root in `thread`
 * and the slot in i3; the UI owns the terminal emulators. */
#include "core/core_internal.h"
#include "proto/route.h"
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

/* What a PTY's callbacks get (research/ycode-core拆分设计.html 7). sent: the offset of the shell's output so far.
 * The clients attached (a bit each) get it as it comes, each with its own gen (its CMD_TERM_OPEN's, echoed) and
 * credit (CLAUDE.md: 背压): acked what it took (CMD_TERM_ACK); when every one attached is YC_TERM_CREDIT behind
 * the shell is not read until one is half that behind, so a program printing fast blocks in the kernel instead of
 * a queue growing without end. With nobody attached (every window closed) it is read on: the output goes only
 * into the ring, the last YC_TERM_RING bytes, from which a client attaching (again) is given what it lacks. */
#define YC_TERM_RING (2u << 20)          /* a terminal's output kept for a client that attaches later; the oldest goes */
#define TERM_RING_FIRST (64u << 10)      /* a ring starts this small and doubles as the output grows */
#define TERM_RING_TOTAL (64u << 20)      /* every terminal's rings together: past it a ring stops growing */
#define TERM_REPLAY_CHUNK (64u << 10)    /* the ring sent to a client attaching, in pieces of this */
struct term_ref {
    term_host *h;
    int slot;
    uint64_t sent;
    bool paused;
    uint32_t attached;
    int gen[YC_CLIENTS];
    uint64_t acked[YC_CLIENTS];
    char *ring;                  /* the bytes from offset start to sent, at offset % cap */
    size_t cap;
    uint64_t start;
};
static size_t ring_total;        /* every ring's cap, for TERM_RING_TOTAL */

/* K8: len bytes at stream offset at, into a ring of cap bytes (offset % cap) / out of it: two memcpys at most */
static void ring_in(char *ring, size_t cap, uint64_t at, const char *data, size_t len) {
    size_t i = (size_t)(at % cap), first = len < cap - i ? len : cap - i;
    memcpy(ring + i, data, first);
    if (len > first) memcpy(ring, data + first, len - first);
}

static void ring_out(const char *ring, size_t cap, uint64_t at, char *out, size_t len) {
    size_t i = (size_t)(at % cap), first = len < cap - i ? len : cap - i;
    memcpy(out, ring + i, first);
    if (len > first) memcpy(out + first, ring, len - first);
}

/* the shell's output from offset r->sent on, len bytes, into the ring (grown first while it may) */
static void ring_put(term_ref *r, const char *data, size_t len) {
    uint64_t end = r->sent + len;
    size_t want = r->cap ? r->cap : TERM_RING_FIRST;
    while (want < YC_TERM_RING && want < end - r->start) want *= 2;
    if (want > YC_TERM_RING) want = YC_TERM_RING;
    if (want > r->cap && ring_total + (want - r->cap) <= TERM_RING_TOTAL) {   /* grown: the bytes in it laid out again */
        char *n = malloc(want);
        if (n) {
            for (uint64_t o = r->start; o < r->sent;) {   /* in pieces that wrap in neither ring */
                size_t piece = (size_t)(r->sent - o), a = r->cap - (size_t)(o % r->cap), b = want - (size_t)(o % want);
                if (piece > a) piece = a;
                if (piece > b) piece = b;
                memcpy(n + o % want, r->ring + o % r->cap, piece);
                o += piece;
            }
            free(r->ring);
            ring_total += want - r->cap;
            r->ring = n;
            r->cap = want;
        }
    }
    if (!r->cap) { r->start = end; return; }   /* no room for a ring at all: nothing kept */
    uint64_t at = r->sent;
    if (len > r->cap) { data += len - r->cap; at = end - r->cap; len = r->cap; }   /* only its end fits */
    ring_in(r->ring, r->cap, at, data, len);
    if (end - r->start > r->cap) r->start = end - r->cap;
}

static void ring_free(term_ref *r) {
    ring_total -= r->cap;
    free(r->ring);
    r->ring = NULL;
    r->cap = 0;
}

/* behind the shell by more than the credit, every client attached: stop reading it; one half that behind: go on */
static void pace(term_ref *r, yc_pty *p) {
    bool all_behind = r->attached != 0, one_near = r->attached == 0;
    for (int c = 0; c < YC_CLIENTS; c++) {
        if (!(r->attached & (1u << c))) continue;
        uint64_t behind = r->sent - r->acked[c];
        if (behind <= YC_TERM_CREDIT) all_behind = false;
        if (behind <= YC_TERM_CREDIT / 2) one_near = true;
    }
    if (!r->paused && all_behind) { r->paused = true; yc_pty_pause(p, true); }
    else if (r->paused && one_near) { r->paused = false; yc_pty_pause(p, false); }
}

static void send_data(term_ref *r, int c, uint64_t at, const char *data, size_t len) {
    yc_msg *m = yc_msg_new(EV_TERM_DATA);
    m->to = 1u << c;
    m->thread = r->h->root;
    m->i3 = r->slot;
    m->seq = r->gen[c];
    m->s1 = yc_strndup(data, len);
    m->i1 = (int)len;
    m->ver = at;
    yc_emit(m);
}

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
    ring_put(r, data, len);
    for (int c = 0; c < YC_CLIENTS; c++) if (r->attached & (1u << c)) send_data(r, c, r->sent, data, len);
    r->sent += len;
    pace(r, p);
}

static bool slot_ok(int slot) { return slot >= 0 && slot < YC_TERMS; }

static int client_index(void) { return yc_requester >= 1 && yc_requester <= YC_CLIENTS ? (int)yc_requester - 1 : 0; }

void yc_term_ack(int64_t root, int slot, int gen, uint64_t upto) {
    term_host *h = host_of(root, false);
    term_ref *r = h && slot_ok(slot) ? h->ref[slot] : NULL;
    int c = client_index();
    if (!r || !(r->attached & (1u << c)) || r->gen[c] != gen || upto > r->sent || upto <= r->acked[c]) return;   /* an old shell's, or nothing new */
    r->acked[c] = upto;
    pace(r, h->pty[slot]);
}

/* the client that asked attaches to a live shell (its window came back, or another window opened its tab): from the
 * offset it holds (0: a new emulator), what the ring still has is sent, then the output as it comes */
static void attach(term_ref *r, int gen, uint64_t from) {
    int c = client_index();
    r->attached |= 1u << c;
    r->gen[c] = gen;
    if (from > r->sent) from = r->sent;
    uint64_t at = from > r->start ? from : r->start;
    r->acked[c] = at;
    char chunk[TERM_REPLAY_CHUNK];
    while (at < r->sent) {
        size_t n = r->sent - at > TERM_REPLAY_CHUNK ? TERM_REPLAY_CHUNK : (size_t)(r->sent - at);
        ring_out(r->ring, r->cap, at, chunk, n);
        send_data(r, c, at, chunk, n);
        at += n;
    }
    pace(r, r->h->pty[r->slot]);
}

/* a client went (its connection closed, or it let go of the terminal): the shell is read on for the others, or for
 * the ring alone */
static void detach(term_ref *r, int c) {
    r->attached &= ~(1u << c);
    r->acked[c] = 0;
    if (r->h->pty[r->slot]) pace(r, r->h->pty[r->slot]);
}

void yc_term_detach(int64_t root, int slot) {
    term_host *h = host_of(root, false);
    if (h && slot_ok(slot) && h->ref[slot]) detach(h->ref[slot], client_index());
}

void yc_term_client_gone(int client) {
    if (client < 1 || client > YC_CLIENTS) return;
    for (int i = 0; i < TERM_HOSTS; i++)
        for (int k = 0; k < YC_TERMS; k++) if (HOSTS[i].ref[k]) detach(HOSTS[i].ref[k], client - 1);
}

static void on_shell_exit(yc_pty *p, int status, void *u) {
    (void)p;
    term_ref *r = u;
    term_host *h = r->h;
    h->pty[r->slot] = NULL;
    h->ref[r->slot] = NULL;
    for (int c = 0; c < YC_CLIENTS; c++) {   /* each client attached, with its own number for the shell */
        if (!(r->attached & (1u << c))) continue;
        yc_msg *m = yc_msg_new(EV_TERM_EXIT);
        m->to = 1u << c;
        m->thread = h->root;
        m->i3 = r->slot;
        m->seq = r->gen[c];
        m->i1 = status;
        yc_emit(m);
    }
    ring_free(r);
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

/* RK_SHELLS: the shells installed, a full path a line, the default first (os/pty.h; the settings' Terminal page) */
char *yc_res_shells(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)extra; (void)err;
    char *s = yc_pty_shells();
    *n = strlen(s);
    return s;
}

/* The setting terminal.shell for an interactive terminal: a full path, ~ for the home, or a name looked up on the PATH.
 * NULL: not set, or not found (told, and the default runs instead). Run configurations always run in the default. */
static char *chosen_shell(void) {
    char want[1024];
    if (!yc_setting_str("terminal.shell", want, sizeof want)) return NULL;
    const char *home = yc_home_dir();
    char *full = want[0] == '~' && (want[1] == '/' || want[1] == '\\' || !want[1]) && home ? yc_printf("%s%s", home, want + 1) : yc_strdup(want);
    char *found = yc_env_which(full);   /* a path: as it is when it exists; a name: on the PATH */
    if (!found) {
        char *msg = yc_t("core-shell-missing", want, NULL);
        yc_toast(msg, 2);
        free(msg);
    }
    free(full);
    return found;
}

void yc_term_open(int64_t root, int slot, int cols, int rows, int gen, uint64_t from, const char *command, const char *cwd, const char *env) {
    if (!slot_ok(slot) || !yc_root_in_use(root)) return;   /* only a project's folder or a thread's worktree */
    const char *folder = yc_root_path(root);
    term_host *h = host_of(root, false);
    if (h && h->pty[slot]) {   /* it runs already (a window back, or another one): attached to it, the size as asked */
        yc_pty_resize(h->pty[slot], cols, rows);
        if (h->ref[slot]) attach(h->ref[slot], gen, from);
        return;
    }
    if (!h && !(h = host_of(root, true))) { yc_toast(YC_T("core-shell-limit"), 2); return; }
    char *err = NULL;
    term_ref *r = calloc(1, sizeof *r);
    if (!r) abort();
    r->h = h;
    r->slot = slot;
    r->attached = 1u << client_index();   /* the client that opened it */
    r->gen[client_index()] = gen;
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
    bool run = command && *command;
    char *shell = run ? NULL : chosen_shell();
    h->pty[slot] = yc_pty_open(&CORE.loop, dir, yc_env_list(), n ? extra : NULL, shell, run ? command : NULL, cols, rows, &HANDLERS, r, &err);
    free(shell);
    free(dir);
    free(envs);
    if (!h->pty[slot]) {
        free(r);   /* no ring yet */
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
    if (h && slot_ok(slot) && h->pty[slot] && !yc_pty_write(h->pty[slot], data, len))
        yc_toast(YC_T("core-term-input-dropped"), 2);   /* the program is not reading: more than YC_PTY_INPUT_MAX waits */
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
        yc_pty_close(p);   /* no callback follows, so the exit is reported here */
        for (int c = 0; ref && c < YC_CLIENTS; c++) {
            if (!(ref->attached & (1u << c))) continue;
            yc_msg *m = yc_msg_new(EV_TERM_EXIT);
            m->to = 1u << c;
            m->thread = h->root;
            m->i3 = k;
            m->seq = ref->gen[c];
            m->i1 = 0;
            yc_emit(m);
        }
        if (ref) ring_free(ref);
        free(ref);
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

/* a program running in a terminal, in front of its shell (a build, a dev server): the core stays for it when the windows
 * go (research/ycode-core拆分设计.html 8.2). A run configuration's terminal counts while it runs; a plain shell idle at its
 * prompt does not. */
bool yc_term_busy(void) {
    for (int i = 0; i < TERM_HOSTS; i++)
        for (int k = 0; k < YC_TERMS; k++) if (HOSTS[i].pty[k] && yc_pty_foreground_busy(HOSTS[i].pty[k])) return true;
    return false;
}
