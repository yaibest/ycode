/* One connection to a server (ssh.h; servers.md SV4): the system's ssh, started for one command (or a subsystem) and
 * ended with it. No connection is shared: a shared one's socket would let any program of this user in without a
 * password, and Windows' ssh has none.
 *
 * What it resolves to is asked of ssh first (`ssh -G`, on the pool: the person's configuration may have changed), so a
 * password is given only to the login it is for. Its questions come to sshask.c, which asks here for what memory has.
 *
 * Stopping: ending the local ssh leaves the command running there (measured), so its process group, which the command
 * said as it started (sshwrap.h), is ended through a second connection, and looked at: when it cannot be shown to be
 * gone the end says so (maybe_running). */
#include "core/ssh/ssh.h"
#include "core/lanes.h"
#include "os/daemon.h"
#include "os/env.h"
#include "os/fs.h"
#include "os/proc.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#define ERR_KEPT (8u << 10)     /* ssh's own words, the end of them */
#define G_MAX (256u << 10)      /* what `ssh -G` prints */
#define G_SECONDS 5.0
#define STOP_SECONDS 15.0       /* the second connection's, and what is then waited for the first to end by itself */
#define ENV_ARGS 48

struct yc_sshrun {
    yc_sshrun *next;
    char server[24], token[33], mark[33];
    char *command, *about, *subsystem;
    yc_sshrun_opts o;            /* (its strings: the ones above) */
    double started;
    bool resolving, on, marked, dead;   /* dead: its end is on the way (nothing more is started) */
    int why;                     /* what ends it, when it is not ssh (CANCELLED, DEADLINE), 0 none */
    const char *not_started;     /* a message id, or NULL */
    char start_err[200];
    long pgid;
    uv_process_t proc;
    uv_pipe_t in, out, err;
    uv_timer_t timer;
    int handles;
    bool exited, reading, in_open;
    int64_t status; int sig;
    char tail[ERR_KEPT]; size_t ntail;
    char *hold; size_t nhold;    /* standard error before the mark: ssh's words */
    size_t unsent;
    /* passwords */
    yc_ssh_g g[2];               /* the server's, its jump server's */
    char jump[24];
    unsigned auto_used;          /* bit 0, 1: that one's password given from memory; bit 2 a passphrase */
    char *given[2]; bool keep[2];   /* a person's answers, kept once the login succeeded */
    char *phrase, *phrase_path;
    int npass, nphrase;
    yc_sshrun *stopper;          /* the second connection that ends the command */
    yc_sshrun *stops;            /* it is that one, of this run */
    bool stop_ok;
    yc_guest_ready ready; void *ready_u;   /* a guest: its ssh is run elsewhere (yc_sshguest_start) */
    bool guest;
    int asked;                   /* a guest's: passwords and passphrases answered since its output last said it is in */
};

static yc_sshrun *runs;

static void random_word(char *out33) {
    unsigned char r[16];
    if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) abort();   /* (a guessable one would be a way in) */
    for (int i = 0; i < 16; i++) yb_snprintf(out33 + i * 2, 3, "%02x", r[i]);
}

int yc_sshrun_count(void) { int n = 0; for (yc_sshrun *r = runs; r; r = r->next) n += !r->guest; return n; }   /* (a terminal's ssh: counted with the terminals) */

const char *yc_ssh_program(void) {
    static char p[1024];
    if (p[0]) return p;
    const char *t = getenv("YCODE_SSH");   /* (tests: a script that answers as an ssh) */
    if (t && *t) { yb_snprintf(p, sizeof p, "%s", t); return p; }
#ifdef _WIN32   /* the system's before one that came with Git (its paths and pipes are MSYS's) */
    const char *root = getenv("SystemRoot");
    uv_fs_t req;
    yb_snprintf(p, sizeof p, "%s\\System32\\OpenSSH\\ssh.exe", root && *root ? root : "C:\\Windows");
    bool there = uv_fs_stat(NULL, &req, p, NULL) == 0;
    uv_fs_req_cleanup(&req);
    if (there) return p;
#endif
    yb_snprintf(p, sizeof p, "ssh");
    return p;
}

/* ---- the arguments ---- */

void yc_ssh_list_free(char **a) { for (char **p = a; a && *p; p++) free(*p); free(a); }

typedef struct { char **a; int n, cap; } list;
static void push(list *l, char *s) {
    if (l->n + 1 >= l->cap) l->a = yb_realloc(l->a, (size_t)(l->cap = l->cap ? l->cap * 2 : 32) * sizeof *l->a);
    l->a[l->n++] = s;
    l->a[l->n] = NULL;
}
static void opt(list *l, const char *o) { push(l, yb_strdup("-o")); push(l, yb_strdup(o)); }

static char *key_path(const char *p) { char *x = yb_path_expand(p); return x ? x : yb_strdup(p); }

/* how a server says who it is: its key, its password */
static void auth_args(list *l, const yc_srv *s) {
    if (s->alias[0]) return;
    if (s->auth == YC_SRV_AUTH_PASSWORD) {
        opt(l, "PubkeyAuthentication=no");
        opt(l, "PreferredAuthentications=password,keyboard-interactive");
    } else if (s->auth == YC_SRV_AUTH_KEY && s->key[0]) {
        push(l, yb_strdup("-i"));
        push(l, key_path(s->key));
        opt(l, "IdentitiesOnly=yes");
    }
}

/* the jump server's: a ProxyCommand of our own (-J has no place for its key), its words fit for any shell */
static char *jump_command(const yc_srv *j, const char **why) {
    list l = { 0 };
    const char *cfg = getenv("YCODE_SSH_CONFIG");
    push(&l, yb_strdup(yc_ssh_program()));
    if (cfg && *cfg) { push(&l, yb_strdup("-F")); push(&l, yb_strdup(cfg)); }
    opt(&l, "ControlPath=none");
    opt(&l, "ClearAllForwardings=no");
    opt(&l, "ConnectTimeout=15");
    auth_args(&l, j);
    if (!j->alias[0] && j->port) { push(&l, yb_strdup("-p")); push(&l, yb_printf("%d", j->port)); }
    push(&l, yb_strdup("-W"));
    push(&l, yb_strdup("[%h]:%p"));
    push(&l, yb_strdup("--"));
    push(&l, j->alias[0] ? yb_strdup(j->alias) : j->user[0] ? yb_printf("%s@%s", j->user, j->host) : yb_strdup(j->host));
    yb_buf b = { 0 };
    for (int i = 0; i < l.n; i++) {
        if (i) yb_buf_puts(&b, " ");
        if (strpbrk(l.a[i], "\"`$\n") || (strchr(l.a[i], '\\') && !strchr(l.a[i], ':'))) *why = YB_T("core-srv-jump-words");   /* (a "C:\\…" is Windows' own) */
        yb_buf_puts(&b, "\"");
        for (const char *p = l.a[i]; *p; p++) { yb_buf_append(&b, p, 1); if (*p == '%' && p[1] != 'h' && p[1] != 'p') yb_buf_puts(&b, "%"); }   /* (ssh's own % signs) */
        yb_buf_puts(&b, "\"");
    }
    yc_ssh_list_free(l.a);
    return yb_buf_take(&b);
}

char **yc_ssh_args(const yc_srv *s, bool plain, const char **why) {
    *why = NULL;
    list l = { 0 };
    const char *cfg = getenv("YCODE_SSH_CONFIG");   /* (the tests' own, never the person's) */
    if (cfg && *cfg) { push(&l, yb_strdup("-F")); push(&l, yb_strdup(cfg)); }
    static const char *const BASE[] = { "ConnectTimeout=15", "ServerAliveInterval=15", "ServerAliveCountMax=3", "StrictHostKeyChecking=ask", "ControlPath=none", "PermitLocalCommand=no", "RemoteCommand=none" };
    static const char *const OURS[] = { "ForwardAgent=no", "ForwardX11=no", "ClearAllForwardings=yes", "LogLevel=INFO", "BatchMode=no", "EscapeChar=none", "RequestTTY=no" };
    for (size_t i = 0; i < sizeof BASE / sizeof *BASE; i++) opt(&l, BASE[i]);
    for (size_t i = 0; !plain && i < sizeof OURS / sizeof *OURS; i++) opt(&l, OURS[i]);
    auth_args(&l, s);
    if (!s->alias[0]) {
        if (s->port) { push(&l, yb_strdup("-p")); push(&l, yb_printf("%d", s->port)); }
        if (s->jump[0]) {
            const yc_srv *j = yc_srv_get(s->jump);
            if (!j) { *why = YB_T("core-srv-jump-gone"); yc_ssh_list_free(l.a); return NULL; }
            char *c = jump_command(j, why);
            push(&l, yb_strdup("-o"));
            push(&l, yb_printf("ProxyCommand=%s", c));
            free(c);
            if (*why) { yc_ssh_list_free(l.a); return NULL; }
        }
    }
    push(&l, s->alias[0] ? yb_strdup(s->alias) : s->user[0] ? yb_printf("%s@%s", s->user, s->host) : yb_strdup(s->host));
    return l.a;
}

char **yc_ssh_env_own(const char *token) {
    const char *at = yc_sshask_endpoint();
    char *exe = yb_self_exe();
    char **e = yb_calloc(6, sizeof *e);
    int n = 0;
    if (at && exe) {
        e[n++] = yb_printf("SSH_ASKPASS=%s", exe);
        e[n++] = yb_strdup("SSH_ASKPASS_REQUIRE=force");
        e[n++] = yb_printf("YCODE_ASKPASS=%s", at);
        e[n++] = yb_printf("YCODE_ASKPASS_RUN=%s", token);
        if (!yb_env_get("DISPLAY")) e[n++] = yb_strdup("DISPLAY=ycode");   /* (an ssh before 8.4 asks askpass only with a display, and no terminal) */
    }
    free(exe);
    return e;
}

char **yc_ssh_env(const char *token) {
    char **own = yc_ssh_env_own(token), **env = yb_env_with(own);
    yc_ssh_list_free(own);
    return env;
}

/* ---- its end ---- */

static void finish(yc_sshrun *r) {
    yc_sshask_run_gone(r);
    yc_sshend e;
    memset(&e, 0, sizeof e);
    e.ms = (yb_now() - r->started) * 1000.0;
    if (r->why) e.why = r->why;
    else if (r->not_started) { e.why = YC_SSH_FAILED; yb_snprintf(e.line, sizeof e.line, "%s", r->not_started); }   /* (a message id) */
    else if (r->start_err[0]) { e.why = YC_SSH_NO_PROGRAM; yb_snprintf(e.line, sizeof e.line, "%s", r->start_err); }
    else if (r->sig) e.why = YC_SSH_LOST;
    else if (r->status != 255) { e.why = YC_SSH_OK; e.exit = (int)r->status; }
    else {
        e.why = yc_ssh_why(r->tail, r->ntail, e.line, sizeof e.line, e.print, sizeof e.print);
        if (r->marked) {   /* 255 is the command's own unless ssh said the connection went */
            if (e.why == YC_SSH_LOST || e.why == YC_SSH_NO_ANSWER) e.why = YC_SSH_LOST;
            else { e.why = YC_SSH_OK; e.exit = 255; e.line[0] = 0; }
        }
    }
    if (r->why && (r->marked || r->on) && !r->stops) e.maybe_running = r->marked && !r->stop_ok && !r->subsystem;
    for (yc_sshrun **p = &runs; *p; p = &(*p)->next) if (*p == r) { *p = r->next; break; }
    if (r->stops && r->stops->stopper == r) r->stops->stopper = NULL;
    if (r->stopper) { r->stopper->stops = NULL; r->stopper->o.done = NULL; }
    if (r->o.done) r->o.done(r->o.u, &e);
    if (r->ready) r->ready(r->ready_u, NULL, NULL, &e);
    for (int i = 0; i < 2; i++) yc_secret_set(&r->given[i], NULL);
    yc_secret_set(&r->phrase, NULL);
    free(r->phrase_path);
    free(r->command);
    free(r->about);
    free(r->subsystem);
    free(r->hold);
    free(r);
}

static void handle_gone(uv_handle_t *h) { yc_sshrun *r = h->data; if (!--r->handles) finish(r); }
static void shut(uv_handle_t *h) { if (!uv_is_closing(h)) uv_close(h, handle_gone); }

static void close_all(yc_sshrun *r) {
    r->dead = true;
    if (r->on) { shut((uv_handle_t *)&r->proc); shut((uv_handle_t *)&r->in); shut((uv_handle_t *)&r->out); shut((uv_handle_t *)&r->err); }
    shut((uv_handle_t *)&r->timer);
}

static void end_local(yc_sshrun *r) {   /* its ssh, and what that started (a jump server's) */
    if (!r->on || r->exited) return;
#ifndef _WIN32
    if (uv_kill(-r->proc.pid, SIGTERM) != 0)
#endif
        uv_process_kill(&r->proc, SIGTERM);
}

static void on_timer(uv_timer_t *t);

static void maybe_over(yc_sshrun *r) {   /* the process ended and its output was read to the end */
    if (r->stopper) return;   /* (its end says whether the command is gone) */
    if (r->exited && uv_is_closing((uv_handle_t *)&r->out) && uv_is_closing((uv_handle_t *)&r->err)) close_all(r);
}

static void on_exit_cb(uv_process_t *p, int64_t status, int sig) {
    yc_sshrun *r = p->data;
    r->exited = true;
    r->status = status;
    r->sig = sig;
    if (!r->reading) { r->reading = true; yc_sshrun_read(r, true); }   /* (what is in the pipes is still taken) */
    /* a grandchild may hold the pipes (a ProxyCommand that stays): not waited for longer than this */
    maybe_over(r);
    if (!r->dead && !r->stopper) uv_timer_start(&r->timer, on_timer, 2000, 0);
}

/* ---- its output ---- */

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    static char buf[64 << 10];   /* (the loop's: read, given on, used again) */
    *b = uv_buf_init(buf, sizeof buf);
}

static void keep_tail(yc_sshrun *r, const char *b, size_t n) {
    if (n >= sizeof r->tail) { memcpy(r->tail, b + n - sizeof r->tail, sizeof r->tail); r->ntail = sizeof r->tail; return; }
    if (r->ntail + n > sizeof r->tail) { size_t cut = r->ntail + n - sizeof r->tail; memmove(r->tail, r->tail + cut, r->ntail - cut); r->ntail -= cut; }
    memcpy(r->tail + r->ntail, b, n);
    r->ntail += n;
}

static void logged_in(yc_sshrun *r) {
    r->marked = true;
    const char *ids[2] = { r->server, r->jump };
    for (int i = 0; i < 2; i++) {
        yc_srv *s = r->given[i] && r->keep[i] ? yc_srv_get(ids[i]) : NULL;
        if (s) { yc_secret_set(&s->password, r->given[i]); yc_srv_changed(s); }
        yc_secret_set(&r->given[i], NULL);
    }
    if (r->phrase && r->phrase_path) yc_srv_phrase_set(r->phrase_path, r->phrase);
    yc_secret_set(&r->phrase, NULL);
    yc_srv *s = yc_srv_get(r->server);
    if (s) yc_srv_reached(s, &r->g[0]);
    if (r->o.up) r->o.up(r->o.u);
}

static void on_err(uv_stream_t *st, ssize_t n, const uv_buf_t *b) {
    yc_sshrun *r = st->data;
    if (n < 0) { shut((uv_handle_t *)st); maybe_over(r); return; }
    if (n == 0) return;
    keep_tail(r, b->base, (size_t)n);
    if (r->marked || r->subsystem) { if (r->o.err && r->marked) r->o.err(r->o.u, b->base, (size_t)n); return; }
    /* before the mark: ssh's own words (kept in the tail), the server's banner; a line may come in pieces */
    r->hold = yb_realloc(r->hold, r->nhold + (size_t)n);
    memcpy(r->hold + r->nhold, b->base, (size_t)n);
    r->nhold += (size_t)n;
    size_t from, to;
    if (yc_ssh_mark_read(r->hold, r->nhold, r->mark, &r->pgid, &from, &to)) {
        char *rest = r->hold;
        size_t k = r->nhold - to;
        r->hold = NULL;
        r->nhold = 0;
        logged_in(r);
        if (k && r->o.err && !r->dead) r->o.err(r->o.u, rest + to, k);
        free(rest);
    } else if (r->nhold > ERR_KEPT) { size_t cut = r->nhold - 256; memmove(r->hold, r->hold + cut, 256); r->nhold = 256; }   /* (the mark's line is shorter) */
}

static void on_out(uv_stream_t *st, ssize_t n, const uv_buf_t *b) {
    yc_sshrun *r = st->data;
    if (n < 0) { shut((uv_handle_t *)st); maybe_over(r); return; }
    if (n == 0) return;
    if (r->subsystem && !r->marked) logged_in(r);
    if (r->o.out && !r->dead) r->o.out(r->o.u, b->base, (size_t)n);
}

void yc_sshrun_read(yc_sshrun *r, bool on) {
    if (!r->on || r->reading == on) return;
    r->reading = on;
    uv_stream_t *s[2] = { (uv_stream_t *)&r->out, (uv_stream_t *)&r->err };
    for (int i = 0; i < 2; i++) if (!uv_is_closing((uv_handle_t *)s[i])) { if (on) uv_read_start(s[i], on_alloc, i ? on_err : on_out); else uv_read_stop(s[i]); }
}

/* ---- its input ---- */

typedef struct { uv_write_t w; yc_sshrun *r; size_t n; } wreq;
static void on_written(uv_write_t *w, int status) { (void)status; wreq *q = (wreq *)w; q->r->unsent -= q->n; memset((char *)(q + 1), 0, q->n); free(q); }

bool yc_sshrun_write(yc_sshrun *r, const char *b, size_t n) {
    if (!r->on || !r->in_open || r->dead) return false;
    wreq *q = yb_malloc(sizeof *q + n);
    memset(q, 0, sizeof *q);
    q->r = r;
    q->n = n;
    memcpy((char *)(q + 1), b, n);
    uv_buf_t u = uv_buf_init((char *)(q + 1), (unsigned)n);
    r->unsent += n;
    if (uv_write(&q->w, (uv_stream_t *)&r->in, &u, 1, on_written) != 0) { r->unsent -= n; free(q); return false; }
    return true;
}
size_t yc_sshrun_unsent(const yc_sshrun *r) { return r->unsent; }

static void in_shut(uv_shutdown_t *q, int status) { (void)status; yc_sshrun *r = q->data; free(q); shut((uv_handle_t *)&r->in); }
void yc_sshrun_eof(yc_sshrun *r) {
    if (!r->on || !r->in_open) return;
    r->in_open = false;
    uv_shutdown_t *q = yb_calloc(1, sizeof *q);   /* (what was written goes first) */
    q->data = r;
    if (uv_shutdown(q, (uv_stream_t *)&r->in, in_shut) != 0) { free(q); shut((uv_handle_t *)&r->in); }
}

/* ---- stopping ---- */

static void stop_now(yc_sshrun *r, int why);

static void stopped(void *u, const yc_sshend *e) {   /* the second connection's end */
    yc_sshrun *r = u;
    r->stopper = NULL;
    r->stop_ok = e->why == YC_SSH_OK && e->exit == 0;
    end_local(r);
    if (r->exited) maybe_over(r);
}

/* its group ended there: TERM, then KILL after 2 s, root's too when that needs no password; 0 when none is left */
static const char STOP[] =
    "l() { { ps -A -o pgid= 2>/dev/null || ps -o pgid=; } | tr -d ' ' | grep -qx %ld; }\n"
    "kill -TERM -- -%ld 2>/dev/null; i=0; while l && [ $i -lt 20 ]; do sleep 0.1 2>/dev/null || sleep 1; i=$((i+1)); done\n"
    "l || exit 0; kill -KILL -- -%ld 2>/dev/null; sudo -n kill -KILL -- -%ld 2>/dev/null; sleep 1; l && exit 9; exit 0";

static void on_timer(uv_timer_t *t) {
    yc_sshrun *r = t->data;
    if (r->exited) { close_all(r); return; }
    if (r->why) {   /* stopping took too long: the local one ended at once */
        if (r->stopper) { r->stopper->stops = NULL; yc_sshrun *s = r->stopper; r->stopper = NULL; s->o.done = NULL; stop_now(s, YC_SSH_CANCELLED); }
        uv_process_kill(&r->proc, SIGKILL);
        return;
    }
    if (r->guest) return;
    if (yc_sshask_waiting(r)) { uv_timer_start(t, on_timer, 5000, 0); return; }   /* (a person's time is not its) */
    stop_now(r, YC_SSH_DEADLINE);
}

static void stop_now(yc_sshrun *r, int why) {
    if (r->why || r->dead) return;
    r->why = why;
    if (r->resolving || r->guest) return;   /* (its after ends it; a guest's ssh gets no answer any more and ends by itself) */
    if (!r->on) { close_all(r); return; }
    uv_timer_stop(&r->timer);
    uv_timer_start(&r->timer, on_timer, (uint64_t)(STOP_SECONDS * 1000), 0);
    if (r->marked && r->pgid && !r->stops && !r->exited && !CORE.quitting) {
        char cmd[sizeof STOP + 80];
        yb_snprintf(cmd, sizeof cmd, STOP, r->pgid, r->pgid, r->pgid, r->pgid);
        const char *no;
        yc_sshrun_opts o = { .server = r->server, .command = cmd, .ncommand = strlen(cmd), .seconds = STOP_SECONDS - 1, .quiet = true, .done = stopped, .u = r };
        r->stopper = yc_sshrun_start(&o, &no);
        if (r->stopper) { r->stopper->stops = r; return; }
    }
    end_local(r);
}

void yc_sshrun_stop(yc_sshrun *r) { stop_now(r, YC_SSH_CANCELLED); }

void yc_sshrun_stop_server(const char *id) {
    for (yc_sshrun *r = runs; r; r = r->next) if (!strcmp(r->server, id) && !r->stops) stop_now(r, YC_SSH_CANCELLED);
}

void yc_sshrun_shutdown(void) {
    for (yc_sshrun *r = runs, *n; r; r = n) {
        n = r->next;
        if (!r->why) r->why = YC_SSH_CANCELLED;
        if (r->resolving) continue;
        end_local(r);
        close_all(r);
    }
}

/* ---- starting ---- */

typedef struct { yc_sshrun *r; char **args[2]; yc_ssh_g g[2]; bool ok[2]; char *why; char print[160]; } look;

static void look_work(void *u) {
    look *k = u;
    for (int i = 0; i < 2; i++) {
        if (!k->args[i]) continue;
        char *a[ENV_ARGS + 8];
        int n = 0;
        a[n++] = (char *)yc_ssh_program();
        a[n++] = "-G";
        for (char **p = k->args[i]; *p && n < ENV_ARGS + 6; p++) a[n++] = *p;
        a[n] = NULL;
        char *out = NULL;
        int rc = yb_run_merged(NULL, a, &out, G_MAX);
        k->ok[i] = rc == 0 && out && yc_ssh_g_read(out, strlen(out), &k->g[i]);
        if (!k->ok[i] && i == 0) k->why = out ? out : NULL; else free(out);
    }
    if (k->ok[0] && k->g[0].known[0]) {   /* its key in known_hosts */
        char *file = key_path(k->g[0].known), *host = k->g[0].port && k->g[0].port != 22 ? yb_printf("[%s]:%d", k->g[0].host, k->g[0].port) : yb_strdup(k->g[0].host), *out = NULL;
        char *a[] = { "ssh-keygen", "-l", "-F", host, "-f", file, NULL };
        if (yb_run(NULL, a, NULL, &out, 64u << 10) == 0 && out)   /* "# Host … found: line 3 \n<host> ED25519 SHA256:… " */
            for (char *p = out; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
                char *fp = *p == '#' ? NULL : strstr(p, " SHA256:"), *nl = strchr(p, '\n');
                if (!fp || (nl && fp > nl)) continue;
                char *t = fp;
                while (t > p && t[-1] != ' ') t--;
                char *e = fp + 1;
                while (*e && *e != ' ' && *e != '\n' && *e != '\r') e++;
                yb_snprintf(k->print, sizeof k->print, "%.*s", (int)(e - t), t);
                if (!strncmp(t, "ED25519", 7)) break;   /* (the one ssh asks about; else the last) */
            }
        free(out);
        free(host);
        free(file);
    }
}

static void spawn(yc_sshrun *r) {
    const yc_srv *s = yc_srv_get(r->server);
    char **args = s ? yc_ssh_args(s, false, &r->not_started) : NULL, *line = NULL;
    if (!args) { if (!r->not_started) r->not_started = YB_T("core-srv-gone"); close_all(r); return; }
    if (!r->subsystem) line = yc_ssh_wrap(r->command, r->o.ncommand, r->mark, r->o.cwd, &r->not_started);
    if (!r->subsystem && !line) { yc_ssh_list_free(args); close_all(r); return; }
    int na = 0;
    while (args[na]) na++;
    char *target = args[--na];
    char **a = yb_calloc((size_t)na + 8, sizeof *a);
    int n = 0;
    a[n++] = (char *)yc_ssh_program();
    a[n++] = "-T";
    for (int i = 0; i < na; i++) a[n++] = args[i];
    if (r->subsystem) a[n++] = "-s";
    a[n++] = "--";
    a[n++] = target;
    a[n++] = r->subsystem ? r->subsystem : line;
    char **env = yc_ssh_env(r->token);
    uv_pipe_init(&CORE.loop, &r->in, 0);
    uv_pipe_init(&CORE.loop, &r->out, 0);
    uv_pipe_init(&CORE.loop, &r->err, 0);
    r->proc.data = r->in.data = r->out.data = r->err.data = r;
    uv_stdio_container_t io[3] = {   /* (overlapped: Windows' ssh stops for good at its second write to a plain stderr pipe; SV4) */
        { .flags = UV_CREATE_PIPE | UV_READABLE_PIPE | UV_OVERLAPPED_PIPE, .data.stream = (uv_stream_t *)&r->in },
        { .flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE | UV_OVERLAPPED_PIPE, .data.stream = (uv_stream_t *)&r->out },
        { .flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE | UV_OVERLAPPED_PIPE, .data.stream = (uv_stream_t *)&r->err } };
    uv_process_options_t o = { .exit_cb = on_exit_cb, .file = a[0], .args = a, .env = env, .stdio = io, .stdio_count = 3, .flags = UV_PROCESS_WINDOWS_HIDE };
#ifndef _WIN32
    o.flags |= UV_PROCESS_DETACHED;   /* its own session: no terminal of ours for ssh to ask on, and a group to end */
#endif
    int rc = uv_spawn(&CORE.loop, &r->proc, &o);
    r->on = true;
    r->handles += 4;
    r->in_open = true;
    free(line);
    free(a);
    yc_ssh_list_free(args);
    yb_env_free_list(env);
    if (rc != 0) {
        yb_snprintf(r->start_err, sizeof r->start_err, "%s: %s", yc_ssh_program(), uv_strerror(rc));
        r->exited = true;
        close_all(r);
        return;
    }
    yc_sshrun_read(r, true);
    if (r->o.nhello) yc_sshrun_write(r, r->o.hello, r->o.nhello);
}

/* ---- guests ---- */

static void guest_ready(yc_sshrun *r) {
    uv_timer_stop(&r->timer);
    const yc_srv *s = yc_srv_get(r->server);
    char **args = s ? yc_ssh_args(s, true, &r->not_started) : NULL;
    if (!args) { if (!r->not_started) r->not_started = YB_T("core-srv-gone"); close_all(r); return; }
    yc_guest_ready f = r->ready;
    r->ready = NULL;   /* (told: its end is the caller's to say from now on) */
    f(r->ready_u, args, yc_ssh_env_own(r->token), NULL);
}

void yc_sshguest_in(yc_sshrun *r) {
    if (r->dead || r->why) return;
    r->asked = 0;
    logged_in(r);
}

/* what its terminal shows: after an answer, ssh says "Permission denied" or the server's own words come */
void yc_sshguest_out(yc_sshrun *r, const char *b, size_t n) {
    if (r->dead) return;
    keep_tail(r, b, n);
    if (!r->asked || yc_sshask_waiting(r)) return;
    size_t i = 0;
    while (i < n && (b[i] == '\r' || b[i] == '\n' || b[i] == ' ')) i++;
    if (i == n) return;   /* (the line's end after the answer) */
    static const char NO[] = "Permission denied";
    for (size_t k = i; k + sizeof NO - 1 <= n; k++) if (!memcmp(b + k, NO, sizeof NO - 1)) { r->asked = 0; for (int w = 0; w < 2; w++) yc_secret_set(&r->given[w], NULL); return; }
    yc_sshguest_in(r);
}

void yc_sshguest_end(yc_sshrun *r, int status, yc_sshend *e) {
    if (e) memset(e, 0, sizeof *e);
    if (r->dead) return;
    r->ready = NULL;
    yc_sshask_run_gone(r);
    if (status != 255 && !r->why && !r->marked && !r->resolving) logged_in(r);   /* (a key's login: nothing was asked) */
    if (e) {
        e->ms = (yb_now() - r->started) * 1000.0;
        if (r->why) e->why = r->why;
        else if (status != 255) e->exit = status;
        else e->why = yc_ssh_why(r->tail, r->ntail, e->line, sizeof e->line, e->print, sizeof e->print);
    }
    if (r->resolving) { r->why = YC_SSH_CANCELLED; return; }   /* (its after ends it, nobody told) */
    close_all(r);
}

yc_sshrun *yc_sshguest_start(const char *server, const char *about, yc_guest_ready ready, void *u, const char **why) {
    yc_sshrun_opts o = { .server = server, .about = about };
    yc_sshrun *r = yc_sshrun_start(&o, why);
    if (!r) return NULL;
    r->guest = true;
    r->ready = ready;
    r->ready_u = u;
    return r;
}

static void look_after(void *u, bool ran) {
    look *k = u;
    yc_sshrun *r = k->r;
    r->resolving = false;
    if (ran) {
        for (int i = 0; i < 2; i++) if (k->ok[i]) r->g[i] = k->g[i];
        yc_srv *s = yc_srv_get(r->server);
        if (s && k->ok[0]) { s->g = k->g[0]; s->g_known = true; yb_snprintf(s->keyprint, sizeof s->keyprint, "%s", k->print); }
        yc_srv *j = r->jump[0] ? yc_srv_get(r->jump) : NULL;
        if (j && k->ok[1]) { j->g = k->g[1]; j->g_known = true; }
    }
    if (r->why || !ran || CORE.quitting) { if (!r->why) r->why = YC_SSH_CANCELLED; close_all(r); }
    else if (!k->ok[0] && k->why) {   /* a configuration ssh does not take: it says why */
        r->status = 255;
        keep_tail(r, k->why, strlen(k->why));
        close_all(r);
    } else if (r->guest) guest_ready(r);
    else spawn(r);
    for (int i = 0; i < 2; i++) yc_ssh_list_free(k->args[i]);
    free(k->why);
    free(k);
}

yc_sshrun *yc_sshrun_start(const yc_sshrun_opts *o, const char **why) {
    *why = NULL;
    const yc_srv *s = yc_srv_get(o->server);
    if (!s) { *why = YB_T("core-srv-gone"); return NULL; }
    if (CORE.quitting) { *why = YB_T("core-srv-gone"); return NULL; }
    if (yc_sshrun_count() >= YC_SSH_RUNS) { *why = YB_T("core-srv-busy"); return NULL; }
    char **args = yc_ssh_args(s, false, why);
    if (!args) return NULL;
    look *k = yb_calloc(1, sizeof *k);
    k->args[0] = args;
    yc_sshrun *r = yb_calloc(1, sizeof *r);
    k->r = r;
    r->o = *o;
    r->o.server = r->server;
    yb_snprintf(r->server, sizeof r->server, "%s", s->id);
    const yc_srv *j = s->jump[0] && !s->alias[0] ? yc_srv_get(s->jump) : NULL;
    if (j) {
        const char *no;
        yb_snprintf(r->jump, sizeof r->jump, "%s", j->id);
        k->args[1] = yc_ssh_args(j, false, &no);
    }
    random_word(r->token);
    random_word(r->mark);
    if (o->command) { r->command = yb_malloc(o->ncommand + 1); memcpy(r->command, o->command, o->ncommand); r->command[o->ncommand] = 0; }
    r->subsystem = yb_strdup(o->subsystem);
    r->about = yb_strdup(o->about);
    r->o.command = r->command;
    r->o.about = r->about;
    r->o.cwd = NULL;
    if (o->cwd && *o->cwd && r->command) {   /* (kept with the command's own block) */
        size_t n = strlen(o->cwd);
        r->command = yb_realloc(r->command, o->ncommand + n + 2);
        memcpy(r->command + o->ncommand + 1, o->cwd, n + 1);
        r->o.command = r->command;
        r->o.cwd = r->command + o->ncommand + 1;
    }
    r->started = yb_now();
    r->resolving = true;
    r->next = runs;
    runs = r;
    uv_timer_init(&CORE.loop, &r->timer);
    r->timer.data = r;
    r->handles = 1;
    uv_timer_start(&r->timer, on_timer, (uint64_t)((o->seconds > 0 ? o->seconds : YC_SSH_SECONDS) * 1000), 0);
    yb_task_opts t = { .lane = YC_LANE_NET, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .seconds = G_SECONDS };
    yb_sched(&t, look_work, look_after, k);
    return r;
}

/* ---- for sshask.c ---- */

yc_sshrun *yc_sshrun_of_token(const char *token) {
    for (yc_sshrun *r = runs; r; r = r->next) if (!r->dead && !(r->guest && r->why) && strlen(token) == 32 && !strcmp(r->token, token)) return r;
    return NULL;
}
bool yc_sshrun_quiet(const yc_sshrun *r) { return r->o.quiet; }
const char *yc_sshrun_server(const yc_sshrun *r) { return r->server; }
int64_t yc_sshrun_thread(const yc_sshrun *r) { return r->o.thread; }
const char *yc_sshrun_about(const yc_sshrun *r) { return r->about; }

/* whose login a password question is about: 0 the server's, 1 its jump server's, -1 neither (asked of a person, never
 * answered from memory: a server's own words could look like one) */
static int whose(const yc_sshrun *r, const yc_ssh_ask *a) {
    if (a->kind != YC_SSH_ASK_PASSWORD) return -1;
    for (int i = 0; i < 2; i++) if (r->g[i].host[0] && !strcmp(r->g[i].host, a->host) && !strcmp(r->g[i].user, a->user)) return i;
    return -1;
}

const char *yc_sshrun_auto(yc_sshrun *r, const yc_ssh_ask *a) {
    int w = whose(r, a);
    if (w >= 0) {
        yc_srv *s = yc_srv_get(w ? r->jump : r->server);
        if (r->auto_used & 1u << w) { if (s && s->password) { yc_secret_set(&s->password, NULL); yc_srv_changed(s); } return NULL; }   /* not taken: forgotten */
        if (!s || !s->password) return NULL;
        r->auto_used |= 1u << w;
        r->npass++;
        r->asked++;
        return s->password;
    }
    if (a->kind == YC_SSH_ASK_PASSPHRASE) {
        if (r->auto_used & 4) { yc_srv_phrase_set(a->path, NULL); return NULL; }
        const char *p = yc_srv_phrase(a->path);
        if (p) { r->auto_used |= 4; r->nphrase++; r->asked++; }
        return p;
    }
    return NULL;
}

bool yc_sshrun_again(const yc_sshrun *r, const yc_ssh_ask *a) { return a->kind == YC_SSH_ASK_PASSWORD ? r->npass > 0 : a->kind == YC_SSH_ASK_PASSPHRASE && r->nphrase > 0; }

void yc_sshrun_answered(yc_sshrun *r, const yc_ssh_ask *a, const char *answer, bool remember) {
    if (!answer) {   /* no answer: this connection is over, not asked twice more by ssh */
        stop_now(r, a->kind == YC_SSH_ASK_HOSTKEY ? YC_SSH_HOSTKEY : r->o.quiet ? YC_SSH_DENIED : YC_SSH_CANCELLED);
        return;
    }
    if (a->kind == YC_SSH_ASK_HOSTKEY) {   /* confirmed, and its own (not its jump server's): what is shown for it from now on */
        yc_srv *s = yc_srv_get(r->server);
        char at[YC_SSH_HOST + 16];
        if (s && s->g_known) {
            yb_snprintf(at, sizeof at, s->g.port && s->g.port != 22 ? "[%s]:%d" : "%s", s->g.host, s->g.port);
            if (!strcmp(a->host, at)) yb_snprintf(s->keyprint, sizeof s->keyprint, "%s %s", a->type, a->print);
        }
        return;
    }
    int w = whose(r, a);
    r->asked++;
    if (a->kind == YC_SSH_ASK_PASSWORD) r->npass++;
    if (a->kind == YC_SSH_ASK_PASSPHRASE) r->nphrase++;
    if (w >= 0) { yc_secret_set(&r->given[w], answer); r->keep[w] = remember; }
    if (a->kind == YC_SSH_ASK_PASSPHRASE && remember) { yc_secret_set(&r->phrase, answer); yb_replace(&r->phrase_path, a->path); }
}
