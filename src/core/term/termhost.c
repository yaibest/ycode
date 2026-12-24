/* The shells of a root (a project's folder or a worktree: every thread on it shares them), each on
 * a PTY (os/pty.h): up to YC_TERMS, the terminal panel's tabs, by slot. A thread does not own them:
 * switching threads leaves them be; they end when the folder has no project or thread any more
 * (yc_term_reclaim), or at quit. Output goes to the UI as EV_TERM_DATA with the root in `thread`
 * and the slot in i3; the UI owns the terminal emulators.
 *
 * A server's terminal (plan 22 SV13): the same, its program `ssh -tt` to it. Resolved first (core/ssh/sshrun.c's guest, up
 * to a few seconds: the slot waits as for a folder being made), its questions asked by the core; in no folder of the
 * root's. Its end says why (EV_TERM_EXIT ver). It keeps no core running once the windows went, as a shell at its prompt. */
#include "core/core_internal.h"
#include "proto/route.h"
#include "core/group/group.h"
#include "core/res.h"
#include "core/lanes.h"
#include "os/env.h"
#include "os/pty.h"
#include "core/term/runconfig.h"
#include "core/ssh/ssh.h"
#include "os/daemon.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A root's shells (core/state.c: a project's folder or a worktree), up to YC_TERMS, by slot. */
typedef struct term_ref term_ref;

/* A shell asked for while its folder is being made (a new worktree: worktree.c names the thread's folder before
 * `git worktree add` runs, t->wt_making): forked now it would find no folder to start in and end at once. It waits here
 * instead, one a slot, and starts when the folder is there (yc_term_folder_made), the clients that asked meanwhile
 * attached with their numbers for it; the emulator shows "Starting the shell..." meanwhile. Not made: each is told why
 * (EV_TERM_EXIT s1). Its size follows CMD_TERM_RESIZE; input meanwhile is dropped (no program to take it). */
typedef struct {
    bool on;
    int cols, rows;
    uint32_t clients;             /* a bit each */
    int gen[YC_CLIENTS];
    char *command, *cwd, *env;    /* a run configuration's (CMD_TERM_OPEN's s1..s3), the last asked; NULL: the shell */
    char *run;                    /* its name (s4), NULL none */
    int64_t at;                   /* plan 25: the root it starts in instead (CMD_TERM_OPEN's base), 0 its own */
    char server[24];              /* a server's: its id, "" none; resolved now: */
    yc_sshrun *login;
} term_wait;

typedef struct { const char *id; yc_sshrun *login; char **argv, **env; } term_srv;   /* a server's, ready to start */

typedef struct {
    int64_t root;                 /* 0: a free entry */
    struct yb_pty *pty[YC_TERMS];
    term_ref *ref[YC_TERMS];
    term_wait wait[YC_TERMS];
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
    double ack_at[YC_CLIENTS];   /* batch 9: when the last ack came (yb_now), and the delivery rate it showed (bytes/s, smoothed) */
    double rate[YC_CLIENTS];
    /* The size (CLAUDE.md 架构: one PTY, many clients): each client's grid (0: not told), and whose the PTY has -- the
     * client that last typed in it, opened a fresh emulator on it or took focus on it (CMD_TERM_RESIZE seq 1). Another
     * client's layout change is only noted: a window back from another computer gets its width again on its first key
     * or focus, without being resized by hand. The owner gone, the one attached most lately active has it. What a
     * client does on its own does not take it: attaching again after a reconnect, and its emulator's replies to the
     * shell's queries (CMD_TERM_INPUT seq 1) -- a window in the background on another computer answered each prompt's
     * queries (fish asks for the cursor and the colors at each one) and took the width back each time; the replies of a
     * client not holding the size are dropped, the shell asked one terminal. */
    int cols[YC_CLIENTS], rows[YC_CLIENTS];
    double active_at[YC_CLIENTS];   /* yb_now of its last claim */
    int owner;                      /* -1: nobody's yet */
    int pty_cols, pty_rows;         /* the PTY's size now */
    /* RK_TERMS: what every window calls it, so their tabs agree -- the number after the shell's name (1 the first: none
     * shown), one more than the highest of the root's shells running when it started; a run configuration's name */
    int num;
    char run[64];
    int64_t at;                  /* the root it started in instead of its own (an attached worktree, a project group's member), 0 its own */
    char server[24];             /* a server's terminal: its id, its login (ended with it), its line in the record */
    yc_sshrun *login;
    int64_t log;
    double since;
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

/* a client's credit (transport.md "远程终端"): a local one YC_TERM_CREDIT; a remote one what it takes in
 * YC_TERM_REMOTE_WINDOW at the rate its acks show, within [YC_TERM_CREDIT_MIN, YC_TERM_CREDIT] -- at 1 Mbit/s the bytes in
 * flight are 150 ms, not 8 s, so a Ctrl-C after `cat` of a big file is felt at once (the rest stays in the ring) */
static uint64_t credit_of(const term_ref *r, int c) {
    static int fixed = -1;   /* YCODE_TERM_CREDIT_FIXED: the local credit for every client (the comparison's "off", docs/testing.md) */
    if (fixed < 0) fixed = getenv("YCODE_TERM_CREDIT_FIXED") != NULL;
    if (fixed || !yc_client_remote((uint32_t)c + 1)) return YC_TERM_CREDIT;
    double want = r->rate[c] > 0 ? r->rate[c] * YC_TERM_REMOTE_WINDOW : YC_TERM_CREDIT_MIN;
    if (want < YC_TERM_CREDIT_MIN) want = YC_TERM_CREDIT_MIN;
    if (want > YC_TERM_CREDIT) want = YC_TERM_CREDIT;
    return (uint64_t)want;
}

/* behind the shell by more than the credit, every client attached: stop reading it; one half that behind: go on */
static void pace(term_ref *r, yb_pty *p) {
    bool all_behind = r->attached != 0, one_near = r->attached == 0;
    for (int c = 0; c < YC_CLIENTS; c++) {
        if (!(r->attached & (1u << c))) continue;
        uint64_t behind = r->sent - r->acked[c], credit = credit_of(r, c);
        if (behind <= credit) all_behind = false;
        if (behind <= credit / 2) one_near = true;
    }
    if (!r->paused && all_behind) { r->paused = true; yb_pty_pause(p, true); }
    else if (r->paused && one_near) { r->paused = false; yb_pty_pause(p, false); }
}

static void send_data(term_ref *r, int c, uint64_t at, const char *data, size_t len) {
    yc_msg *m = yc_msg_new(EV_TERM_DATA);
    m->to = 1u << c;
    m->thread = r->h->root;
    m->i3 = r->slot;
    m->seq = r->gen[c];
    m->s1 = yb_strndup(data, len);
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

static void host_release(term_host *h) {   /* its last shell ended (none waiting either): the entry is free again */
    for (int k = 0; k < YC_TERMS; k++) if (h->pty[k] || h->wait[k].on) return;
    h->root = 0;
}

static void wait_clear(term_wait *w) {
    if (w->login) yc_sshguest_end(w->login, 0, NULL);
    free(w->command);
    free(w->cwd);
    free(w->env);
    free(w->run);
    memset(w, 0, sizeof *w);
}

/* a client's terminal that will not get a shell: EV_TERM_EXIT with the reason (a YC_T id, or yc_t's), shown where its
 * output would be; the emulator otherwise stayed at "Starting the shell..." */
static void exit_msg(int64_t root, int slot, int c, int gen, int status, const char *why, bool closed) {
    yc_msg *m = yc_msg_new(EV_TERM_EXIT);
    m->to = 1u << c;
    m->thread = root;
    m->i3 = slot;
    m->seq = gen;
    m->i1 = status;
    m->i2 = closed;   /* a client closed it (CMD_TERM_CLOSE), or its folder went: every window's tab goes, not only the closer's */
    m->s1 = why ? yb_strdup(why) : NULL;
    yc_emit(m);
}
/* a server's: how it ended (ssh.h yc_sshend; s1 only what no YC_SSH_* word says) */
static void server_exit(int64_t root, int slot, int c, int gen, const yc_sshend *e) {
    yc_msg *m = yc_msg_new(EV_TERM_EXIT);
    m->to = 1u << c;
    m->thread = root;
    m->i3 = slot;
    m->seq = gen;
    m->i1 = e->why == YC_SSH_OK ? e->exit : 255;
    m->ver = (uint64_t)e->why;
    m->s1 = e->why == YC_SSH_FAILED && e->line[0] ? yb_strdup(e->line) : NULL;
    yc_emit(m);
}
static void tell_exit(int64_t root, int slot, int c, int gen, int status, const char *why) { exit_msg(root, slot, c, gen, status, why, false); }

/* the root's shells changed (one started, ended or was closed): RK_TERMS again, for every window's tabs */
static void terms_changed(int64_t root) { if (root) yc_res_invalidate_root(RK_TERMS, root); }

/* the folder of a root, as the terminals see it: being made (a worktree's `git worktree add` runs), not there (its
 * worktree failed or went), or there as far as the core knows (a folder deleted by hand: the PTY says so when it starts) */
/* plan 19: YC_ROOT_HOME (proto/msg.h) is the core's user's home folder: the remote desktop's page's terminal, of no
 * project (no run configurations, no git) */
static const char *term_folder(int64_t root) { return root == YC_ROOT_HOME ? yb_home_dir() : yc_root_path(root); }
static bool term_root_ok(int64_t root) { return root == YC_ROOT_HOME ? yb_home_dir() != NULL : yc_root_in_use(root); }

enum { FOLDER_THERE, FOLDER_MAKING, FOLDER_GONE };
static int folder_state(int64_t root) {
    if (root == YC_ROOT_HOME) return FOLDER_THERE;
    const char *folder = yc_root_path(root);
    bool gone = false;
    for (yc_thread *t = folder ? CORE.threads : NULL; t; t = t->next) {
        if (!t->worktree || strcmp(t->worktree, folder)) continue;
        if (t->wt_making) return FOLDER_MAKING;
        if (t->wt_id && (t->wt_state == YC_WT_FAILED || t->wt_state == YC_WT_MISSING)) gone = true;
    }
    return gone ? FOLDER_GONE : FOLDER_THERE;
}

static void on_data(yb_pty *p, const char *data, size_t len, void *u) {
    term_ref *r = u;
    ring_put(r, data, len);
    if (r->login) yc_sshguest_out(r->login, data, len);
    for (int c = 0; c < YC_CLIENTS; c++) if (r->attached & (1u << c)) send_data(r, c, r->sent, data, len);
    r->sent += len;
    pace(r, p);
}

static bool slot_ok(int slot) { return slot >= 0 && slot < YC_TERMS; }

static int client_index(void) { return yc_requester >= 1 && yc_requester <= YC_CLIENTS ? (int)yc_requester - 1 : 0; }

/* the PTY to this size, unless it has it (a resize is a SIGWINCH: the shell redraws its prompt) */
static void pty_size(term_ref *r, int cols, int rows) {
    yb_pty *p = r->h->pty[r->slot];
    if (!p || cols <= 0 || rows <= 0 || (cols == r->pty_cols && rows == r->pty_rows)) return;
    yb_pty_resize(p, cols, rows);
    r->pty_cols = cols;
    r->pty_rows = rows;
}

/* client c acts on the terminal (typed, opened it, focused it): the PTY takes its size */
static void claim(term_ref *r, int c) {
    r->owner = c;
    r->active_at[c] = yb_now();
    pty_size(r, r->cols[c], r->rows[c]);
}

void yc_term_ack(int64_t root, int slot, int gen, uint64_t upto) {
    term_host *h = host_of(root, false);
    term_ref *r = h && slot_ok(slot) ? h->ref[slot] : NULL;
    int c = client_index();
    if (!r || !(r->attached & (1u << c)) || r->gen[c] != gen || upto > r->sent || upto <= r->acked[c]) return;   /* an old shell's, or nothing new */
    double now = yb_now(), dt = r->ack_at[c] > 0 ? now - r->ack_at[c] : 0;
    if (dt > 0.001 && dt < 5) {   /* the rate it takes the output at (a pause between programs is not a slow link) */
        double rate = (double)(upto - r->acked[c]) / dt;
        r->rate[c] = r->rate[c] > 0 ? r->rate[c] * 0.7 + rate * 0.3 : rate;
    }
    r->ack_at[c] = now;
    r->acked[c] = upto;
    pace(r, h->pty[slot]);
}

/* the client that asked attaches to a live shell (its window came back, or another window opened its tab): from the
 * offset it holds (0: a new emulator), what the ring still has is sent, then the output as it comes */
static void attach(term_ref *r, int c, int gen, uint64_t from) {
    bool fresh = from == 0;   /* a new emulator: someone opening it here (else its link back, holding what it had) */
    r->attached |= 1u << c;
    r->gen[c] = gen;
    if (from > r->sent) from = r->sent;
    uint64_t at = from > r->start ? from : r->start;
    r->acked[c] = at;
    r->ack_at[c] = 0;
    r->rate[c] = 0;
    if (fresh || r->owner < 0 || r->owner == c) claim(r, c);   /* (its size noted by the caller) */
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
    r->cols[c] = r->rows[c] = 0;
    if (r->owner == c) {   /* the size goes to the client attached that was active last */
        int best = -1;
        for (int k = 0; k < YC_CLIENTS; k++)
            if ((r->attached & (1u << k)) && r->cols[k] && (best < 0 || r->active_at[k] > r->active_at[best])) best = k;
        r->owner = best;
        if (best >= 0) pty_size(r, r->cols[best], r->rows[best]);
    }
    if (r->h->pty[r->slot]) pace(r, r->h->pty[r->slot]);
}

/* a client no longer waits for a shell still to start; with none left it is not started at all */
static void unwait(term_host *h, int slot, int c) {
    term_wait *w = &h->wait[slot];
    if (!w->on || !(w->clients & (1u << c))) return;
    w->clients &= ~(1u << c);
    if (!w->clients) { wait_clear(w); host_release(h); }
}

void yc_term_detach(int64_t root, int slot) {
    term_host *h = host_of(root, false);
    if (!h || !slot_ok(slot)) return;
    if (h->ref[slot]) detach(h->ref[slot], client_index());
    else unwait(h, slot, client_index());
}

void yc_term_client_gone(int client) {
    if (client < 1 || client > YC_CLIENTS) return;
    for (int i = 0; i < TERM_HOSTS; i++)
        for (int k = 0; k < YC_TERMS; k++) {
            if (HOSTS[i].ref[k]) detach(HOSTS[i].ref[k], client - 1);
            else if (HOSTS[i].root) unwait(&HOSTS[i], k, client - 1);
        }
}

static void login_over(term_ref *r, int status, yc_sshend *e) {   /* e: NULL closed by the person */
    yc_sshend own;
    yc_sshguest_end(r->login, status, e ? e : &own);
    r->login = NULL;
    if (r->log) yc_srvlog_end(r->log, !e || e->why == YC_SSH_OK ? YC_SRVLOG_DONE : YC_SRVLOG_FAILED, e ? e->exit : 0, (yb_now() - r->since) * 1000.0, 0, NULL, 0, NULL, 0, e ? e->line : NULL);
    r->log = 0;
}

static void on_shell_exit(yb_pty *p, int status, void *u) {
    (void)p;
    term_ref *r = u;
    term_host *h = r->h;
    h->pty[r->slot] = NULL;
    h->ref[r->slot] = NULL;
    yc_sshend e = { 0 };
    if (r->login) login_over(r, status, &e);
    for (int c = 0; c < YC_CLIENTS; c++) {   /* each client attached, with its own number for the shell */
        if (!(r->attached & (1u << c))) continue;
        if (r->server[0]) { server_exit(h->root, r->slot, c, r->gen[c], &e); continue; }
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
    int64_t root = h->root;
    host_release(h);
    terms_changed(root);
}

static const yb_pty_handlers HANDLERS = { on_data, on_shell_exit };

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
    char *s = yb_pty_shells();
    *n = strlen(s);
    return s;
}

/* The setting terminal.shell for an interactive terminal: a full path, ~ for the home, or a name looked up on the PATH.
 * NULL: not set, or not found (told, and the default runs instead). Run configurations always run in the default. */
static char *chosen_shell(void) {
    char want[1024];
    if (!yc_setting_str("terminal.shell", want, sizeof want)) return NULL;
    char *full = yb_path_expand(want);   /* (a name stays a name: looked up on the PATH) */
    if (!full) full = yb_strdup(want);
    char *found = yb_env_which(full);   /* a path: as it is when it exists; a name: on the PATH */
    if (!found) {
        char *msg = yc_t("core-shell-missing", want, NULL);
        yc_toast(msg, 2);
        free(msg);
    }
    free(full);
    return found;
}

/* the shell (or a run configuration's command) of slot `slot`, started now for client c; false: it could not start (c
 * told why). The entry is not released here: the caller does, once done with it. */
static bool start_shell(term_host *h, int slot, int c, int gen, int cols, int rows, const char *command, const char *cwd, const char *env,
                        const char *run_name, const term_srv *srv, int64_t at) {
    /* at: an attached worktree of the same project, there still, or a member of the project group it is (plan 26); else its
     * root's own folder */
    if (at && (h->root == YC_ROOT_HOME || !yc_root_in_use(at) ||
               (yc_root_project(at) != yc_root_project(h->root) && !yc_group_has(yc_root_project(h->root), yc_root_project(at))))) at = 0;
    const char *folder = srv ? yb_home_dir() : term_folder(at ? at : h->root);
    char *err = NULL;
    term_ref *r = calloc(1, sizeof *r);
    if (!r) abort();
    r->h = h;
    r->slot = slot;
    r->at = srv ? 0 : at;
    r->attached = 1u << c;   /* the client that opened it */
    r->gen[c] = gen;
    r->cols[c] = cols;
    r->rows[c] = rows;
    r->owner = c;
    r->active_at[c] = yb_now();
    r->pty_cols = cols;
    r->pty_rows = rows;
    for (int k = 0; k < YC_TERMS; k++) if (h->ref[k] && h->ref[k]->num >= r->num) r->num = h->ref[k]->num;
    r->num++;
    yb_clean_line(r->run, sizeof r->run, run_name, run_name ? strlen(run_name) : 0, sizeof r->run - 1);   /* (no tab or newline: RK_TERMS' fields) */
    char *dir = command && cwd && *cwd && strcmp(cwd, ".") && inside(cwd) ? yb_printf("%s/%s", folder, cwd) : yb_strdup(folder);
    char *extra[33] = { NULL };   /* a run configuration's environment: NAME=value, \x1f between */
    char *envs = command && env ? yb_strdup(env) : NULL;
    int n = 0;
    for (char *p = envs; p && *p && n < 32;) {
        char *e = strchr(p, '\x1f');
        if (e) *e = 0;
        if (strchr(p, '=') && p[0] != '=') extra[n++] = p;
        p = e ? e + 1 : p + strlen(p);
    }
    bool run = command && *command;
    char *shell = run || srv ? NULL : chosen_shell(), *line = NULL;
    if (srv) {   /* ssh and its arguments in the environment: the PTY takes a program, or a line for a shell, no arguments */
        yb_buf b = { 0 };
        yb_buf_puts(&b, "YCODE_SSH_PTY=");
        yb_buf_puts(&b, yc_ssh_program());
        yb_buf_puts(&b, "\x1f-tt");
        for (char **a = srv->argv; *a; a++) { if (!a[1]) yb_buf_puts(&b, "\x1f--"); yb_buf_puts(&b, "\x1f"); yb_buf_puts(&b, *a); }
        line = yb_buf_take(&b);
        extra[n++] = line;
        for (char **e = srv->env; *e && n < 32; e++) extra[n++] = *e;
#ifdef _WIN32   /* (Windows PowerShell gives a word's own quotes on only when they are escaped) */
        const char *win = getenv("SystemRoot");
        shell = yb_printf("%s\\System32\\WindowsPowerShell\\v1.0\\powershell.exe", win && *win ? win : "C:\\Windows");
        command = "$a = @($env:YCODE_SSH_PTY.Split([char]31) | ForEach-Object { $_.Replace([string][char]34, [string][char]92 + [char]34) }); "
                  "Remove-Item Env:YCODE_SSH_PTY; $x = $a[0]; $r = $a[1..($a.Length - 1)]; & $x @r; exit $LASTEXITCODE";
        run = true;
#else
        shell = yb_self_exe();
#endif
        yb_snprintf(r->server, sizeof r->server, "%s", srv->id);
    }
    h->pty[slot] = yb_pty_open(&CORE.loop, dir, yb_env_list(), n ? extra : NULL, shell, run ? command : NULL, cols, rows, &HANDLERS, r, &err);
    free(shell);
    free(dir);
    free(envs);
    free(line);
    if (!h->pty[slot]) {
        free(r);   /* no ring yet */
        char *why = err ? yc_t("core-shell-failed-why", err, NULL) : yb_strdup(YC_T("core-shell-failed"));   /* (the OS's words) */
        tell_exit(h->root, slot, c, gen, 127, why);
        free(why);
        free(err);
        return false;
    }
    h->ref[slot] = r;
    const yc_srv *s = srv ? yc_srv_get(srv->id) : NULL;
    if (srv) { r->login = srv->login; r->since = yb_now(); }
    if (s) {
        yc_srvlog_row row = { .srv = s, .kind = YC_SRVLOG_TERMINAL, .by = YC_SRVLOG_BY_PERSON, .text = "" };
        r->log = yc_srvlog_begin(&row, YC_SRVLOG_RUNNING);
    }
    terms_changed(h->root);
    return true;
}

static void server_open(term_host *h, int slot, int c, int gen, int cols, int rows, const char *id);

void yc_term_open(int64_t root, int slot, int cols, int rows, int gen, uint64_t from, const char *command, const char *cwd, const char *env,
                  const char *run, int64_t at) {
    if (!slot_ok(slot)) return;
    int c = client_index();
    if (!term_root_ok(root)) { tell_exit(root, slot, c, gen, 127, YC_T("core-shell-failed")); return; }   /* only a project's folder, a thread's worktree, or the home folder */
    term_host *h = host_of(root, false);
    if (h && h->pty[slot]) {   /* it runs already (a window back, or another one): attached to it, the size as asked */
        term_ref *r = h->ref[slot];
        if (r) { r->cols[c] = cols; r->rows[c] = rows; attach(r, c, gen, from); }
        return;
    }
    bool server = !command && cwd && *cwd;   /* s2 with no s1: a server's (msg.h) */
    int folder = server ? FOLDER_THERE : folder_state(root);
    if (folder == FOLDER_GONE) { tell_exit(root, slot, c, gen, 127, YC_T("core-term-no-worktree")); return; }
    if (!h && !(h = host_of(root, true))) {
        yc_toast(YC_T("core-shell-limit"), 2);
        tell_exit(root, slot, c, gen, 127, YC_T("core-shell-limit"));
        return;
    }
    if (folder == FOLDER_MAKING) {   /* started when the folder is there (yc_term_folder_made) */
        term_wait *w = &h->wait[slot];
        if (!w->on || !!command != !!w->command || (command && strcmp(command, w->command))) {   /* (another command asked: the last one) */
            wait_clear(w);
            w->on = true;
            w->command = command ? yb_strdup(command) : NULL;
            w->cwd = cwd ? yb_strdup(cwd) : NULL;
            w->env = env ? yb_strdup(env) : NULL;
            w->run = run ? yb_strdup(run) : NULL;
            w->at = at;
        }
        w->clients |= 1u << c;
        w->gen[c] = gen;
        w->cols = cols;
        w->rows = rows;
        return;
    }
    if (server) { server_open(h, slot, c, gen, cols, rows, cwd); return; }
    start_shell(h, slot, c, gen, cols, rows, command, cwd, env, run, NULL, at);
    host_release(h);   /* (it could not start: the entry is free again) */
}

/* what a slot waited for is there (srv: a server's, resolved), or will not be (no: why, or a server's end): its shell
 * starts, or each client waiting is told */
static void wait_over(term_host *h, int k, const char *no, const yc_sshend *end, const term_srv *srv) {
    int64_t root = h->root;
    term_wait w = h->wait[k];
    memset(&h->wait[k], 0, sizeof h->wait[k]);   /* taken: its strings are w's now */
    w.login = NULL;   /* (srv's, or gone) */
    int first = -1;
    for (int c = 0; c < YC_CLIENTS && first < 0; c++) if (w.clients & (1u << c)) first = c;
    const char *why = no;   /* the clients not attached are told this */
    if (no || end) {}
    else if (first < 0 || !term_root_ok(root)) why = YC_T("core-shell-failed");
    else if (h->ref[k] || start_shell(h, k, first, w.gen[first], w.cols, w.rows, w.command, w.cwd, w.env, w.run, srv, w.at)) {
        for (int c = 0; c < YC_CLIENTS; c++)
            if ((w.clients & (1u << c)) && !(h->ref[k]->attached & (1u << c))) {
                h->ref[k]->cols[c] = w.cols;   /* (the last size asked: each tells its own on its next resize) */
                h->ref[k]->rows[c] = w.rows;
                attach(h->ref[k], c, w.gen[c], 0);
            }
        if (first >= 0 && h->ref[k]) claim(h->ref[k], first);   /* (the one it was started for keeps it) */
    } else {
        why = YC_T("core-shell-failed");
        w.clients &= ~(1u << first);   /* (start_shell told it, in the OS's words) */
    }
    if (srv && !(h->ref[k] && h->ref[k]->login == srv->login)) yc_sshguest_end(srv->login, 0, NULL);
    for (int c = 0; (why || end) && c < YC_CLIENTS; c++) {
        if (!(w.clients & (1u << c))) continue;
        if (end) server_exit(root, k, c, w.gen[c], end); else tell_exit(root, k, c, w.gen[c], 127, why);
    }
    wait_clear(&w);
}

/* worktree.c: a root's folder was being made and now is (ok), or will not be: the shells waiting for it start, or each
 * client waiting is told why */
void yc_term_folder_made(int64_t root, bool ok) {
    term_host *h = host_of(root, false);
    if (!h) return;
    for (int k = 0; k < YC_TERMS; k++) if (h->wait[k].on && !h->wait[k].server[0]) wait_over(h, k, ok ? NULL : YC_T("core-term-no-worktree"), NULL, NULL);
    host_release(h);
}

/* a server's: resolved (sshrun.c), its ssh starts */
typedef struct { int64_t root; int slot; yc_sshrun *login; } srv_open;

static void server_ready(void *u, char **argv, char **env, const yc_sshend *no) {
    srv_open *o = u;
    term_host *h = host_of(o->root, false);
    term_wait *w = h && h->wait[o->slot].on && h->wait[o->slot].login == o->login ? &h->wait[o->slot] : NULL;
    if (w) {
        char id[24];
        yb_snprintf(id, sizeof id, "%s", w->server);
        term_srv srv = { .id = id, .login = o->login, .argv = argv, .env = env };
        wait_over(h, o->slot, NULL, no, argv ? &srv : NULL);
        host_release(h);
    }
    yc_ssh_list_free(argv);
    yc_ssh_list_free(env);
    free(o);
}

static void server_open(term_host *h, int slot, int c, int gen, int cols, int rows, const char *id) {
    term_wait *w = &h->wait[slot];
    const yc_srv *s = yc_srv_get(id);
    const char *why = NULL;
    if (!w->on) {
        srv_open *o = yb_calloc(1, sizeof *o);
        o->root = h->root;
        o->slot = slot;
        o->login = yc_sshguest_start(id, NULL, server_ready, o, &why);
        if (!o->login) {
            free(o);
            tell_exit(h->root, slot, c, gen, 127, why);
            host_release(h);
            return;
        }
        w->on = true;
        w->login = o->login;
        w->run = yb_strdup(s ? s->name : "");
        yb_snprintf(w->server, sizeof w->server, "%s", id);
    }
    w->clients |= 1u << c;
    w->gen[c] = gen;
    w->cols = cols;
    w->rows = rows;
}

/* ---- run configurations ----
 * The list is a resource (RK_RUNCONFIGS, core/res.h); editing them writes .ycode/run.json when there
 * is none (on the pool, kept), then the list is computed again and the UI opens the file. */

char *yc_res_runconfigs(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)extra;
    (void)err; (void)key;
    bool detected = false;
    char *problems = NULL, *lines = yc_run_configs(root, &detected, &problems);
    char *s = yb_printf("%s\n%s\x1e%s", detected ? "d" : "f", problems ? problems : "", lines ? lines : "");
    free(problems);
    free(lines);
    *n = strlen(s);
    return s;
}

typedef struct { int64_t thread; char *root; } edit_job;

static void edit_work(void *u) {   /* .ycode/run.json: written from the template when there is none */
    edit_job *j = u;
    char *path = yb_printf("%s/.ycode/run.json", j->root);
    if (!yb_fs_exists(path)) {
        char *dir = yb_printf("%s/.ycode", j->root);
        yb_fs_mkdirs(dir, YB_FS_SHARED, NULL);
        free(dir);
        char *text = yc_run_template(j->root);
        yb_fs_write_atomic(path, text, strlen(text), YB_FS_FILE_SHARED, NULL);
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
    const char *folder = root == YC_ROOT_HOME ? NULL : yc_root_path(root);   /* (the home folder has none) */
    edit_job *j = folder ? calloc(1, sizeof *j) : NULL;
    if (!j) return;
    j->thread = root;   /* EV_RUN_CONFIGS goes back to the root */
    j->root = yb_strdup(folder);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = j->root }, edit_work, edit_done, j);
}

void yc_term_input(int64_t root, int slot, const char *data, size_t len, bool reply) {
    term_host *h = host_of(root, false);   /* (a shell still waiting for its folder: dropped, nothing reads it yet) */
    if (!h || !slot_ok(slot) || !h->pty[slot]) return;
    term_ref *r = h->ref[slot];
    int c = client_index();
    if (reply) {   /* answering the shell: the one holding the size answers (another's answer is of another grid) */
        if (r && r->owner >= 0 && r->owner != c && (r->attached & (1u << r->owner))) return;
    } else if (r && (r->attached & (1u << c)) && r->owner != c) claim(r, c);   /* typing here: the PTY takes this client's size */
    if (!yb_pty_write(h->pty[slot], data, len))
        yc_toast(YC_T("core-term-input-dropped"), 2);   /* the program is not reading: more than YB_PTY_INPUT_MAX waits */
}

void yc_term_resize(int64_t root, int slot, int cols, int rows, bool take) {
    term_host *h = host_of(root, false);
    if (h && slot_ok(slot) && h->pty[slot]) {
        term_ref *r = h->ref[slot];
        int c = client_index();
        if (!r || !(r->attached & (1u << c)) || cols <= 0 || rows <= 0) return;
        r->cols[c] = cols;
        r->rows[c] = rows;
        if (take || r->owner == c || r->owner < 0) claim(r, c);   /* another client's grid is only noted (claim above) */
    }
    else if (h && slot_ok(slot) && h->wait[slot].on) { h->wait[slot].cols = cols; h->wait[slot].rows = rows; }   /* started at this size */
}

static void close_slots(term_host *h, int slot) {   /* -1: every one */
    for (int k = slot < 0 ? 0 : slot; k < (slot < 0 ? YC_TERMS : slot + 1) && k < YC_TERMS; k++) {
        if (h->wait[k].on) {   /* not started yet: the clients waiting are told it ended */
            for (int c = 0; c < YC_CLIENTS; c++) if (h->wait[k].clients & (1u << c)) exit_msg(h->root, k, c, h->wait[k].gen[c], 0, NULL, true);
            wait_clear(&h->wait[k]);
        }
        if (!h->pty[k]) continue;
        yb_pty *p = h->pty[k];
        h->pty[k] = NULL;
        term_ref *ref = h->ref[k];
        h->ref[k] = NULL;
        yb_pty_close(p);   /* no callback follows, so the exit is reported here */
        if (ref && ref->login) login_over(ref, 0, NULL);
        for (int c = 0; ref && c < YC_CLIENTS; c++) {
            if (ref->attached & (1u << c)) exit_msg(h->root, k, c, ref->gen[c], 0, NULL, true);
        }
        if (ref) ring_free(ref);
        free(ref);
    }
    int64_t root = h->root;
    host_release(h);
    terms_changed(root);
}

/* RK_TERMS (id a root): its shells running, a line each: slot \t number \t a run configuration's name ("" a shell); a
 * server's: its id after the number, a space between (a window before plan 22 reads the number alone), its name the last; one
 * started in another root: "@" and that root right after the number (an older window reads the number alone) */
char *yc_res_terms_now(yc_rkey key, size_t *n, char **err) {
    (void)err;
    term_host *h = host_of(key.id, false);
    yb_buf b = { 0 };
    for (int k = 0; h && k < YC_TERMS; k++) {
        term_ref *r = h->pty[k] ? h->ref[k] : NULL;
        if (!r) continue;
        char line[192], at[24] = "";
        if (r->at) yb_snprintf(at, sizeof at, "@%lld", (long long)r->at);
        yb_snprintf(line, sizeof line, "%d\t%d%s%s%s\t%s\n", k, r->num, at, r->server[0] ? " " : "", r->server, r->run);
        yb_buf_append(&b, line, strlen(line));
    }
    *n = b.len;
    return b.p ? b.p : yb_strdup("");   /* (none running: an empty list, not "not there yet") */
}

void yc_term_close(int64_t root, int slot) {
    term_host *h = host_of(root, false);
    if (h && (slot < 0 || slot_ok(slot))) close_slots(h, slot);
}

/* after a thread or a project went: the shells of a folder no project or thread is on any more end */
void yc_term_reclaim(void) {
    for (int i = 0; i < TERM_HOSTS; i++)
        if (HOSTS[i].root && HOSTS[i].root != YC_ROOT_HOME && !yc_root_in_use(HOSTS[i].root)) close_slots(&HOSTS[i], -1);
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
        for (int k = 0; k < YC_TERMS; k++) if (HOSTS[i].pty[k] && !(HOSTS[i].ref[k] && HOSTS[i].ref[k]->server[0]) && yb_pty_foreground_busy(HOSTS[i].pty[k])) return true;
    return false;
}
