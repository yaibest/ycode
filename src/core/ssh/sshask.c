/* The questions a server's connection asks (ssh.h; servers.md SV5): ssh runs this program as its SSH_ASKPASS
 * (askpass.c), which reaches the endpoint here (<data>/run/ssh-ask-<pid>.sock, 0600; Windows a named pipe) and says which
 * connection it is by the random word that connection's ssh got. A question memory can answer (the password a person
 * gave for this server, asked in ssh's own words for the login it is for) is answered at once; else every window that may
 * answer is told (EV_SRV_ASK), the first answer counts, and nobody within YC_SRV_ASK_SECONDS is a "no".
 *
 * An answer is in one frame here for as long as it takes to write it; never in a log, a resource, the database. */
#include "core/ssh/ssh.h"
#include "os/daemon.h"
#include "os/fs.h"
#include "proto/route.h"
#include <stdlib.h>
#include <string.h>

#define ASK_FRAME 4096   /* a question's or an answer's most bytes (askpass.c's ASK_MAX) */

typedef struct ask {
    struct ask *next;
    uv_pipe_t pipe;
    uv_timer_t timer;
    int handles;              /* not closed yet */
    bool closing;
    char in[4 + ASK_FRAME];
    size_t n;
    int seq;                  /* told to the windows: its number; 0 not (yet) */
    yc_sshrun *run;           /* whose; NULL once that is gone */
    yc_ssh_ask q;
    char *text, *json;        /* ssh's words; what the dialog shows with them */
    uv_write_t w;
    char out[1 + 4 + ASK_FRAME];
    /* a question of our own (yc_sshask_own): no askpass process waits for it */
    bool own, again;
    void (*answered)(void *u, const char *answer, bool remember);
    void *u;
} ask;

static struct {
    uv_pipe_t server;
    bool on, failed;
    char path[1024];
    ask *list;
    int seq;
} K;

int yc_sshask_open(void) { int n = 0; for (ask *a = K.list; a; a = a->next) n += a->seq != 0 && !a->closing; return n; }

bool yc_sshask_waiting(const yc_sshrun *r) { for (ask *a = K.list; a; a = a->next) if (a->run == r && a->seq && !a->closing) return true; return false; }

static yc_msg *ask_msg(const ask *a, bool open) {
    yc_msg *m = yc_msg_new(EV_SRV_ASK);
    m->seq = a->seq;
    m->i1 = a->q.kind;
    m->i2 = open;
    if (open) {
        m->s1 = yb_strdup(a->run ? yc_sshrun_server(a->run) : "");
        m->s2 = yb_strdup(a->text);
        m->s3 = yb_strdup(a->json);
    }
    return m;
}

static void say_to(const ask *a, bool open, uint32_t to) {
    if (!to) return;
    yc_msg *m = ask_msg(a, open);
    m->to = to;
    yc_emit(m);
}

static void handle_gone(uv_handle_t *h) {
    ask *a = h->data;
    if (--a->handles) return;
    for (ask **p = &K.list; *p; p = &(*p)->next) if (*p == a) { *p = a->next; break; }
    memset(a->out, 0, sizeof a->out);
    free(a->text);
    free(a->json);
    free(a);
}

static void ask_close(ask *a) {
    if (a->closing) return;
    a->closing = true;
    if (a->seq) say_to(a, false, yc_clients_full());   /* the dialogs elsewhere go */
    if (!a->own) uv_close((uv_handle_t *)&a->pipe, handle_gone);
    uv_close((uv_handle_t *)&a->timer, handle_gone);
}

static void own_answer(ask *a, const char *answer, bool remember) {
    void (*f)(void *, const char *, bool) = a->answered;
    a->answered = NULL;
    if (f) f(a->u, answer, remember);
    ask_close(a);
}

static void on_written(uv_write_t *w, int status) {
    (void)status;
    ask *a = w->data;
    memset(a->out, 0, sizeof a->out);
    ask_close(a);
}

/* the answer to the askpass process, NULL: cancelled */
static void reply(ask *a, const char *answer) {
    if (a->closing) return;
    size_t n = answer ? strlen(answer) : 0;
    if (n > ASK_FRAME) { answer = NULL; n = 0; }
    a->out[0] = answer != NULL;
    a->out[1] = (char)(n & 0xff); a->out[2] = (char)((n >> 8) & 0xff); a->out[3] = a->out[4] = 0;
    if (n) memcpy(a->out + 5, answer, n);
    a->w.data = a;
    uv_timer_stop(&a->timer);
    uv_buf_t b = uv_buf_init(a->out, (unsigned)(5 + n));
    if (uv_write(&a->w, (uv_stream_t *)&a->pipe, &b, 1, on_written) != 0) ask_close(a);
}

static void on_late(uv_timer_t *t) {
    ask *a = t->data;
    if (a->own) { own_answer(a, NULL, false); return; }
    if (a->run && a->seq) yc_sshrun_answered(a->run, &a->q, NULL, false);
    reply(a, NULL);
}

static char *about_json(const ask *a) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    const yc_srv *s = yc_srv_get(yc_sshrun_server(a->run));
    char login[YC_SSH_USER + YC_SSH_HOST + 16];
    if (s) {
        yc_srv_login(s, login, sizeof login);
        yyjson_mut_obj_add_strcpy(d, o, "server", s->name);
        yyjson_mut_obj_add_strcpy(d, o, "login", login);
    }
    yc_thread *t = yc_sshrun_thread(a->run) ? yc_thread_get(yc_sshrun_thread(a->run)) : NULL;
    if (t && t->title) yyjson_mut_obj_add_strcpy(d, o, "title", t->title);
    if (yc_sshrun_about(a->run)) yyjson_mut_obj_add_strcpy(d, o, "command", yc_sshrun_about(a->run));
    if (a->q.user[0]) yyjson_mut_obj_add_strcpy(d, o, "user", a->q.user);
    if (a->q.host[0]) yyjson_mut_obj_add_strcpy(d, o, "host", a->q.host);
    if (a->q.path[0]) yyjson_mut_obj_add_strcpy(d, o, "path", a->q.path);
    if (a->q.type[0]) yyjson_mut_obj_add_strcpy(d, o, "type", a->q.type);
    if (a->q.print[0]) yyjson_mut_obj_add_strcpy(d, o, "print", a->q.print);
    if (a->again || yc_sshrun_again(a->run, &a->q)) yyjson_mut_obj_add_bool(d, o, "again", true);
    char *j = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    char *out = yb_strdup(j ? j : "{}");
    free(j);
    return out;
}

bool yc_sshask_own(yc_sshrun *r, int kind, const char *text, bool again, void (*answered)(void *, const char *, bool), void *u) {
    if (yc_sshask_open() >= YC_SRV_ASKS) return false;
    ask *a = yb_calloc(1, sizeof *a);
    a->own = true;
    a->again = again;
    a->answered = answered;
    a->u = u;
    a->run = r;
    a->q.kind = kind;
    const yc_srv *s = yc_srv_get(yc_sshrun_server(r));
    if (s && s->g_known) { yb_snprintf(a->q.user, sizeof a->q.user, "%s", s->g.user); yb_snprintf(a->q.host, sizeof a->q.host, "%s", s->g.host); }
    a->timer.data = a;
    uv_timer_init(&CORE.loop, &a->timer);
    a->handles = 1;
    a->next = K.list;
    K.list = a;
    a->text = yb_strdup(text ? text : "");
    a->json = about_json(a);
    a->seq = ++K.seq;
    uv_timer_start(&a->timer, on_late, (uint64_t)(YC_SRV_ASK_SECONDS * 1000), 0);
    say_to(a, true, yc_clients_full());
    return true;
}

/* a whole question: "\x01<run>\n<words>" */
static void question(ask *a, const char *b, size_t n) {
    const char *nl = n && *b == 1 ? memchr(b, '\n', n) : NULL;
    char token[72];
    if (!nl || (size_t)(nl - b) > sizeof token) { ask_close(a); return; }
    yb_snprintf(token, sizeof token, "%.*s", (int)(nl - b - 1), b + 1);
    a->run = yc_sshrun_of_token(token);
    if (!a->run) { reply(a, NULL); return; }   /* not one of ours, or over */
    const char *q = nl + 1;
    size_t k = n - (size_t)(q - b);
    yc_ssh_ask_read(q, k, &a->q);
    const char *known = yc_sshrun_auto(a->run, &a->q);
    if (known) { reply(a, known); return; }
    uint32_t to = yc_clients_full();
    if (yc_sshrun_quiet(a->run) || yc_sshask_open() >= YC_SRV_ASKS) { yc_sshrun_answered(a->run, &a->q, NULL, false); reply(a, NULL); return; }
    a->text = yb_strndup(q, yb_utf8_valid(q, k) ? k : 0);
    a->json = about_json(a);
    a->seq = ++K.seq;
    uv_timer_start(&a->timer, on_late, (uint64_t)(YC_SRV_ASK_SECONDS * 1000), 0);
    say_to(a, true, to);   /* (no window now: one that comes within the time is told, yc_sshask_greet) */
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) { (void)want; ask *a = h->data; *b = uv_buf_init(a->in + a->n, (unsigned)(sizeof a->in - a->n)); }

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    (void)b;
    ask *a = s->data;
    if (n < 0) { if (a->run && a->seq) yc_sshrun_answered(a->run, &a->q, NULL, false); ask_close(a); return; }   /* its ssh ended, or full */
    if (n == 0 && a->n == sizeof a->in) { ask_close(a); return; }
    if (a->seq) return;   /* (nothing more is expected; read on so that its end is seen) */
    a->n += (size_t)n;
    if (a->n < 4) return;
    size_t len = (size_t)(unsigned char)a->in[0] | (size_t)(unsigned char)a->in[1] << 8 | (size_t)(unsigned char)a->in[2] << 16 | (size_t)(unsigned char)a->in[3] << 24;
    if (len > ASK_FRAME) { ask_close(a); return; }
    if (a->n < 4 + len) return;
    question(a, a->in + 4, len);
    a->n = 0;
}

static void on_connection(uv_stream_t *srv, int status) {
    if (status < 0) return;
    ask *a = yb_calloc(1, sizeof *a);
    a->pipe.data = a->timer.data = a;
    uv_pipe_init(&CORE.loop, &a->pipe, 0);
    uv_timer_init(&CORE.loop, &a->timer);
    a->handles = 2;
    a->next = K.list;
    K.list = a;
    int open = 0;
    for (ask *x = K.list; x; x = x->next) open++;
    if (uv_accept(srv, (uv_stream_t *)&a->pipe) != 0 || open > YC_SRV_ASKS * 2) { ask_close(a); return; }
    uv_timer_start(&a->timer, on_late, 10000, 0);   /* (one that says nothing) */
    uv_read_start((uv_stream_t *)&a->pipe, on_alloc, on_read);
}

const char *yc_sshask_endpoint(void) {
    if (K.on) return K.path;
    if (K.failed) return NULL;
#ifdef _WIN32
    yb_snprintf(K.path, sizeof K.path, "\\\\.\\pipe\\ycode-ssh-ask-%lld", (long long)yb_self_pid());
#else
    char *run = yb_printf("%s/run", CORE.data_dir);
    yb_fs_mkdirs(run, YB_FS_SHARED, NULL);
    yb_snprintf(K.path, sizeof K.path, "%s/ssh-ask-%lld.sock", run, (long long)yb_self_pid());
    free(run);
    if (strlen(K.path) >= 100) {   /* a Unix socket's path is short: the temporary folder instead */
        const char *t = getenv("TMPDIR");
        yb_snprintf(K.path, sizeof K.path, "%s/ycode-ssh-ask-%lld.sock", t && *t ? t : "/tmp", (long long)yb_self_pid());
    }
    yb_fs_remove(K.path, NULL);
#endif
    uv_pipe_init(&CORE.loop, &K.server, 0);
    int rc = uv_pipe_bind(&K.server, K.path);
#ifndef _WIN32
    uv_fs_t req = { 0 };   /* only this user's processes ask (before it listens: nobody reaches it earlier) */
    if (!rc) rc = uv_fs_chmod(NULL, &req, K.path, 0600, NULL);
    uv_fs_req_cleanup(&req);
#endif
    if (rc || uv_listen((uv_stream_t *)&K.server, 16, on_connection)) {
        fprintf(stderr, "ycode core: no endpoint for ssh's questions: %s\n", K.path);
        uv_close((uv_handle_t *)&K.server, NULL);
        K.failed = true;
        return NULL;
    }
    K.on = true;
    return K.path;
}

void yc_sshask_run_gone(yc_sshrun *r) {
    for (ask *a = K.list; a; a = a->next) if (a->run == r) { a->run = NULL; ask_close(a); }
}

void yc_sshask_answer(int seq, bool ok, const char *answer, bool remember) {
    for (ask *a = K.list; a; a = a->next) {
        if (!seq || a->seq != seq || a->closing) continue;
        if (a->own) { own_answer(a, ok ? answer : NULL, remember); return; }
        if (a->run) yc_sshrun_answered(a->run, &a->q, ok ? answer : NULL, remember);
        reply(a, ok ? answer : NULL);
        return;
    }
}

void yc_sshask_greet(uint32_t client) {
    uint32_t bit = yc_client_bit(client) & yc_clients_full();
    for (ask *a = K.list; a; a = a->next) if (a->seq && !a->closing) say_to(a, true, bit);
}

void yc_sshask_shutdown(void) {
    for (ask *a = K.list; a; a = a->next) ask_close(a);
    if (!K.on) return;
    K.on = false;
    uv_close((uv_handle_t *)&K.server, NULL);
#ifndef _WIN32
    yb_fs_remove(K.path, NULL);
#endif
}
