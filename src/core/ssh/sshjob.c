/* An agent's commands on the servers (ssh.h; servers.md SV4, SV6, SV10): each a job of its own, asked about first
 * (srvperm.c), then run when there is room (YC_JOB_SERVER_MAX on a server), its record begun before it starts and ended
 * with it. What is in memory of an output is its start and its end; a longer one goes to <data>/ssh/out/<record>.txt, a
 * piece at a time on the IO lane, ssh not read while too much of it waits.
 *
 * sudo: the command said begun marks (sshwrap.h yc_ssh_sudo). Until the "begun" line its standard error is sudo's: the
 * ask mark there is what makes a person be asked for the password, which goes to its standard input. After "begun" the
 * mark means nothing: a command that prints it gets nobody's password. */
#include "core/ssh/ssh.h"
#include "core/lanes.h"
#include "core/mcp/mcp.h"
#include "os/fs.h"
#include <stdlib.h>
#include <string.h>

#define SUDO_KEPT 16          /* passwords kept (a conversation, a server); past it the one that ends first goes */
#define SUDO_SAID (8u << 10)  /* what sudo wrote before "begun": its end */
#define SUDO_STALL 1.5        /* it waits, its last line without an end and no mark there: PAM words its question itself */
#define SUDO_END 2.0
#define FLUSH_AT (64u << 10)

typedef struct yc_jobio {
    yc_sshrun *run;
    char ask[40], begun[40];
    bool in;                  /* sudo said "begun" */
    char *said; size_t nsaid;
    double said_at;
    int asked;                /* times a person was */
    bool from_kept, stalled;
    char *pw; bool keep;      /* the last one given, until sudo takes it */
    bool no_answer; double no_at;   /* nobody gave it: its input closed, which ends sudo; SUDO_END later stopped */
    /* its file */
    yb_buf pend;
    int64_t filed;            /* taken for it so far */
    bool writing, file, paused;
} jobio;

static yc_sshjob *jobs;       /* oldest first */
static int next_id;
static uv_timer_t tick;
static bool tick_made;

static struct { int64_t thread; char server[24]; char *pw; double until; } kept[SUDO_KEPT];

yc_sshjob *yc_sshjob_get(int id) { for (yc_sshjob *j = jobs; j; j = j->next) if (j->id == id) return j; return NULL; }
int yc_sshjob_running(void) { int n = 0; for (yc_sshjob *j = jobs; j; j = j->next) n += j->state == YC_JOB_RUNNING || j->state == YC_JOB_QUEUED; return n; }

char *yc_ssh_text(const char *b, size_t n) {
    char *t = yb_malloc(n + 1);
    if (n) memcpy(t, b, n);
    for (size_t i = 0; i < n;) {
        if ((unsigned char)t[i] < 128) { if (!t[i]) t[i] = '?'; i++; continue; }
        size_t k = n - i < 4 ? n - i : 4, take = 0;
        for (size_t c = 2; c <= k && !take; c++) if (yb_utf8_valid(t + i, c)) take = c;
        if (take) i += take; else t[i++] = '?';
    }
    t[n] = 0;
    return t;
}

/* ---- sudo's passwords, kept for a while when the person says so (never on the disk) ---- */

static void kept_drop(int i) { yc_secret_set(&kept[i].pw, NULL); kept[i].thread = 0; }
static const char *kept_get(int64_t thread, const char *server) {
    for (int i = 0; i < SUDO_KEPT; i++) if (kept[i].pw && kept[i].thread == thread && !strcmp(kept[i].server, server)) { if (kept[i].until > yb_now()) return kept[i].pw; kept_drop(i); }
    return NULL;
}
static void kept_set(int64_t thread, const char *server, const char *pw) {
    int at = 0;
    for (int i = 0; i < SUDO_KEPT; i++) {
        if (kept[i].pw && kept[i].thread == thread && !strcmp(kept[i].server, server)) { at = i; break; }
        if (!kept[i].pw || (kept[at].pw && kept[i].until < kept[at].until)) at = i;
    }
    if (!pw) { if (kept[at].pw && kept[at].thread == thread && !strcmp(kept[at].server, server)) kept_drop(at); return; }
    yc_secret_set(&kept[at].pw, pw);
    kept[at].thread = thread;
    kept[at].until = yb_now() + YC_SUDO_KEEP;
    yb_snprintf(kept[at].server, sizeof kept[at].server, "%s", server);
}
void yc_sshjob_sudo_forget(const char *server) { for (int i = 0; i < SUDO_KEPT; i++) if (kept[i].pw && (!server || !strcmp(kept[i].server, server))) kept_drop(i); }

/* ---- the output's file ---- */

typedef struct { int job; char *path; char *b; size_t n; bool first; bool ok; } piece;

static char *out_dir(void) { return yb_printf("%s/ssh/out", CORE.data_dir); }
static char *out_path(int64_t log) { return yb_printf("%s/ssh/out/%lld.txt", CORE.data_dir, (long long)log); }

static void piece_work(void *u) {
    piece *p = u;
    if (p->first) {
        char *sl = strrchr(p->path, '/');
        *sl = 0;
        yb_fs_mkdirs(p->path, YB_FS_PRIVATE, NULL);
        *sl = '/';
    }
    uv_fs_t q;
    int fd = uv_fs_open(NULL, &q, p->path, UV_FS_O_WRONLY | UV_FS_O_CREAT | (p->first ? UV_FS_O_TRUNC : UV_FS_O_APPEND), 0600, NULL);
    uv_fs_req_cleanup(&q);
    if (fd < 0) return;
    size_t at = 0;
    while (at < p->n) {
        uv_buf_t b = uv_buf_init(p->b + at, (unsigned)(p->n - at));
        int k = uv_fs_write(NULL, &q, fd, &b, 1, -1, NULL);
        uv_fs_req_cleanup(&q);
        if (k <= 0) break;
        at += (size_t)k;
    }
    p->ok = at == p->n;
    uv_fs_close(NULL, &q, fd, NULL);
    uv_fs_req_cleanup(&q);
}

static void flush(yc_sshjob *j);
static void piece_after(void *u, bool ran) {
    piece *p = u;
    yc_sshjob *j = yc_sshjob_get(p->job);
    if (j) {
        jobio *io = j->io;
        io->writing = false;
        if (!ran || !p->ok) { io->filed = YC_JOB_FILE; yb_buf_free(&io->pend); }   /* (a full disk: what is in memory stands) */
        if (io->pend.len >= FLUSH_AT || (j->state == YC_JOB_DONE && io->pend.len)) flush(j);
        if (io->paused && io->pend.len < YC_JOB_PENDING / 2 && io->run) { io->paused = false; yc_sshrun_read(io->run, true); }
    }
    free(p->path);
    free(p->b);
    free(p);
}

static void out_serial(const yc_sshjob *j, char *key, size_t cap) { yb_snprintf(key, cap, "sshout-%d", j->id); }

static void flush(yc_sshjob *j) {
    jobio *io = j->io;
    if (io->writing || !io->pend.len || !j->log) return;
    piece *p = yb_calloc(1, sizeof *p);
    p->job = j->id;
    p->path = out_path(j->log);
    p->first = !io->file;
    p->n = io->pend.len;
    p->b = yb_buf_take(&io->pend);
    io->file = io->writing = true;
    char key[32];
    out_serial(j, key, sizeof key);
    yb_task_opts t = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = key };
    yb_sched(&t, piece_work, piece_after, p);
}

/* the folder within YC_JOB_FILES: the oldest records' files go (their names are the records' numbers) */
typedef struct { int64_t id; uint64_t size; } outfile;
static int by_id(const void *a, const void *b) { int64_t x = ((const outfile *)a)->id, y = ((const outfile *)b)->id; return x < y ? 1 : x > y ? -1 : 0; }
static void prune_work(void *u) {
    char *dir = u;
    uv_fs_t q, s;
    outfile *v = NULL;
    size_t n = 0;
    if (uv_fs_scandir(NULL, &q, dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&q, &e) != UV_EOF) {
            char *end = NULL;
            long long id = strtoll(e.name, &end, 10);
            if (id <= 0 || !end || strcmp(end, ".txt")) continue;
            char *p = yb_printf("%s/%s", dir, e.name);
            if (uv_fs_stat(NULL, &s, p, NULL) == 0) {
                if (n % 64 == 0) v = yb_realloc(v, (n + 64) * sizeof *v);
                v[n++] = (outfile){ id, s.statbuf.st_size };
            }
            uv_fs_req_cleanup(&s);
            free(p);
        }
    }
    uv_fs_req_cleanup(&q);
    if (n) yb_qsort(v, n, sizeof *v, by_id);
    uint64_t all = 0;
    for (size_t i = 0; i < n; i++) {
        all += v[i].size;
        if (all <= YC_JOB_FILES) continue;
        char *p = yb_printf("%s/%lld.txt", dir, (long long)v[i].id);
        yb_fs_remove(p, NULL);
        free(p);
    }
    free(v);
}
static void prune_after(void *u, bool ran) { (void)ran; free(u); }

/* ---- the output ---- */

static void output(yc_sshjob *j, const char *b, size_t n) {
    jobio *io = j->io;
    j->bytes += (int64_t)n;
    size_t k = j->nhead < YC_JOB_HEAD ? YC_JOB_HEAD - j->nhead : 0;
    if (k > n) k = n;
    if (k) {
        if (!j->head) j->head = yb_malloc(YC_JOB_HEAD);
        memcpy(j->head + j->nhead, b, k);
        j->nhead += k;
    }
    const char *t = b + k;
    size_t m = n - k;
    if (m) {   /* (twice its size: moved once a tail's worth, not at each piece) */
        if (!j->tail) j->tail = yb_malloc(2 * YC_JOB_TAIL);
        if (m >= YC_JOB_TAIL) { memcpy(j->tail, t + m - YC_JOB_TAIL, YC_JOB_TAIL); j->ntail = YC_JOB_TAIL; }
        else {
            if (j->ntail + m > 2 * YC_JOB_TAIL) { size_t cut = j->ntail - (YC_JOB_TAIL - m); memmove(j->tail, j->tail + cut, j->ntail - cut); j->ntail -= cut; }
            memcpy(j->tail + j->ntail, t, m);
            j->ntail += m;
        }
    }
    if (io->filed < (int64_t)YC_JOB_FILE) {
        size_t w = (size_t)((int64_t)YC_JOB_FILE - io->filed);
        if (w > n) w = n;
        yb_buf_append(&io->pend, b, w);
        io->filed += (int64_t)w;
        if (io->file ? io->pend.len >= FLUSH_AT : io->pend.len > YC_JOB_HEAD + YC_JOB_TAIL) flush(j);
        if (io->pend.len > YC_JOB_PENDING && io->writing && !io->paused && io->run) { io->paused = true; yc_sshrun_read(io->run, false); }
    }
}

static void put_text(yb_buf *b, const char *p, size_t n) { char *t = yc_ssh_text(p, n); yb_buf_puts(b, t); free(t); }

char *yc_sshjob_text(const yc_sshjob *j, int64_t from) {
    yb_buf b = { 0 };
    if (from < 0) from = 0;
    int64_t head = (int64_t)j->nhead, tail = j->bytes - (int64_t)(j->ntail > YC_JOB_TAIL ? YC_JOB_TAIL : j->ntail);
    if (!j->ntail) tail = j->bytes;
    if (from < head) put_text(&b, j->head + from, (size_t)(head - from));
    int64_t gap = from > head ? from : head;
    if (tail > gap) {
        char *g = yb_printf("%s[%lld bytes left out here: ssh_output with job %d and offset %lld has them]\n", b.len && b.p[b.len - 1] != '\n' ? "\n" : "", (long long)(tail - gap), j->id, (long long)gap);
        yb_buf_puts(&b, g);
        free(g);
        gap = tail;
    }
    if (gap < j->bytes) { size_t k = (size_t)(j->bytes - gap); put_text(&b, j->tail + j->ntail - k, k); }
    char *s = yb_buf_take(&b);
    return s ? s : yb_strdup("");
}

/* ---- ssh_output ---- */

typedef struct { char *path; int64_t at, end; char *text; void (*got)(void *, char *, int64_t, int64_t); void *u; } part;
static void part_work(void *u) {
    part *p = u;
    uv_fs_t q;
    int fd = uv_fs_open(NULL, &q, p->path, UV_FS_O_RDONLY, 0, NULL);
    uv_fs_req_cleanup(&q);
    if (fd < 0) return;
    char *b = yb_malloc(YC_JOB_READ + 4);
    uv_buf_t v = uv_buf_init(b, YC_JOB_READ + 4);
    int n = uv_fs_read(NULL, &q, fd, &v, 1, p->at, NULL);
    uv_fs_req_cleanup(&q);
    uv_fs_close(NULL, &q, fd, NULL);
    uv_fs_req_cleanup(&q);
    if (n > 0) {
        size_t k = (size_t)n > YC_JOB_READ ? yb_utf8_cut(b, (size_t)n, YC_JOB_READ) : (size_t)n;
        if (!k) k = (size_t)n;   /* (not text) */
        p->end = p->at + (int64_t)k;
        p->text = yc_ssh_text(b, k);
    }
    free(b);
}
static void part_after(void *u, bool ran) {
    (void)ran;
    part *p = u;
    p->got(p->u, p->text ? p->text : yb_strdup(""), p->at, p->end);
    free(p->path);
    free(p);
}

void yc_sshjob_read(yc_sshjob *j, int64_t at, void (*got)(void *, char *, int64_t, int64_t), void *u) {
    if (at < 0) at = 0;
    if (!j->io->file) {   /* small: whole in memory */
        size_t n = j->nhead + j->ntail, k = at < (int64_t)n ? n - (size_t)at : 0;
        char *all = yb_malloc(n + 1);
        if (j->nhead) memcpy(all, j->head, j->nhead);
        if (j->ntail) memcpy(all + j->nhead, j->tail, j->ntail);
        if (k > YC_JOB_READ) k = yb_utf8_cut(all + at, k, YC_JOB_READ);
        char *t = yc_ssh_text(all + (k ? at : 0), k);
        free(all);
        got(u, t, at, at + (int64_t)k);
        return;
    }
    flush(j);
    part *p = yb_calloc(1, sizeof *p);
    p->path = out_path(j->log);
    p->at = p->end = at;
    p->got = got;
    p->u = u;
    char key[32];
    out_serial(j, key, sizeof key);
    yb_task_opts t = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = key };
    yb_sched(&t, part_work, part_after, p);
}

/* ---- the list ---- */

static void io_free(yc_sshjob *j) {
    jobio *io = j->io;
    if (!io) return;
    yc_secret_set(&io->pw, NULL);
    free(io->said);
    io->said = NULL;
    io->nsaid = 0;
}

static void job_free(yc_sshjob *j) {
    for (yc_sshjob **p = &jobs; *p; p = &(*p)->next) if (*p == j) { *p = j->next; break; }
    io_free(j);
    yb_buf_free(&j->io->pend);
    free(j->io);
    free(j->local); free(j->under);
    free(j->name); free(j->text); free(j->cwd); free(j->why); free(j->head); free(j->tail);
    free(j);
}

static void trim(void) {
    int done = 0;
    for (yc_sshjob *j = jobs; j; j = j->next) done += j->state == YC_JOB_DONE;
    for (yc_sshjob *j = jobs, *n; j && done > YC_JOB_KEPT; j = n) { n = j->next; if (j->state == YC_JOB_DONE && !j->io->writing) { job_free(j); done--; } }
}

static void random_mark(char *out, size_t cap, const char *head) {
    unsigned char r[16];
    if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) abort();
    size_t k = (size_t)yb_snprintf(out, cap, "%s", head);
    for (int i = 0; i < 16 && k + 3 <= cap; i++, k += 2) yb_snprintf(out + k, cap - k, "%02x", r[i]);
}

yc_sshjob *yc_sshjob_new(yc_thread *t, const yc_srv *s, int kind, const char *text, size_t n) {
    int open = 0;
    for (yc_sshjob *x = jobs; x; x = x->next) open += x->state != YC_JOB_DONE;
    if (open >= YC_JOB_OPEN) return NULL;
    trim();
    yc_sshjob *j = yb_calloc(1, sizeof *j);
    j->io = yb_calloc(1, sizeof *j->io);
    j->id = ++next_id;
    j->kind = kind;
    j->thread = t->id;
    j->turn = t->turn;
    yb_snprintf(j->server, sizeof j->server, "%s", s->id);
    j->name = yb_strdup(s->name);
    j->text = yb_malloc(n + 1);
    memcpy(j->text, text, n);
    j->text[n] = 0;
    j->ntext = n;
    j->seconds = YC_JOB_SECONDS;
    j->at = yb_now();
    yc_sshjob **p = &jobs;
    while (*p) p = &(*p)->next;
    *p = j;
    return j;
}

/* its record: begun before anything is done, false when it could not be (then nothing is) */
static bool record(yc_sshjob *j, int status) {
    const yc_srv *s = yc_srv_get(j->server);
    yc_thread *t = yc_thread_get(j->thread);
    if (!s) return false;
    char *two = j->local ? yb_printf("%s \xe2\x86\x92 %s", j->kind == YC_SRVLOG_UPLOAD ? j->local : j->text, j->kind == YC_SRVLOG_UPLOAD ? j->text : j->local) : NULL;
    yc_srvlog_row r = { .srv = s, .thread = j->thread, .thread_title = t ? t->title : NULL, .turn = j->turn, .kind = j->kind, .by = j->by, .sudo = j->sudo, .text = two ? two : j->text, .cwd = j->cwd };
    j->log = yc_srvlog_begin(&r, status);
    free(two);
    return j->log != 0;
}

static void pump(void);

static void over(yc_sshjob *j, int status, const char *log_note) {
    j->state = YC_JOB_DONE;
    j->status = status;
    j->ended = yb_now();
    size_t skip = j->ntail > YC_JOB_TAIL ? j->ntail - YC_JOB_TAIL : 0;
    if (j->tail) { memmove(j->tail, j->tail + skip, j->ntail - skip); j->ntail -= skip; j->tail = yb_realloc(j->tail, j->ntail ? j->ntail : 1); }
    if (j->head && j->nhead < YC_JOB_HEAD) j->head = yb_realloc(j->head, j->nhead ? j->nhead : 1);
    if (j->log) {   /* (the record keeps less: what follows its head there is the tail's) */
        size_t h = j->nhead < YC_SRVLOG_HEAD ? j->nhead : YC_SRVLOG_HEAD;
        char *rest = yb_malloc(j->nhead - h + j->ntail + 1);
        memcpy(rest, j->head ? j->head + h : "", j->nhead - h);
        if (j->ntail) memcpy(rest + (j->nhead - h), j->tail, j->ntail);
        yc_srvlog_end(j->log, status, j->exit, j->began > 0 ? (j->ended - j->began) * 1000 : 0, j->bytes, j->head, h, rest, j->nhead - h + j->ntail, log_note);
        free(rest);
    }
    io_free(j);
    if (j->io->file) {
        flush(j);
        yb_task_opts t = { .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .key = "sshout-prune", .serial = "sshout-prune" };
        yb_sched(&t, prune_work, prune_after, out_dir());
    } else yb_buf_free(&j->io->pend);
    yc_mcp_poke();
    if (!j->thread) j->given = j->bytes;
}

void yc_sshjob_refuse(yc_sshjob *j, int status, int by, const char *note, const char *log_note) {
    if (j->state == YC_JOB_DONE || j->state == YC_JOB_RUNNING) return;
    yc_thread *t = j->state == YC_JOB_ASKED ? yc_thread_get(j->thread) : NULL;
    if (t) yc_srvperm_withdraw(t, j);   /* (its request, when it is not what was answered) */
    j->by = by;
    yb_snprintf(j->note, sizeof j->note, "%s", note);
    record(j, status);
    over(j, status, log_note);
}

/* ---- sudo ---- */

static void give(yc_sshjob *j, const char *pw) {
    jobio *io = j->io;
    size_t n = strlen(pw);
    char *line = yb_malloc(n + 2);
    memcpy(line, pw, n);
    line[n] = '\n';
    yc_sshrun_write(io->run, line, n + 1);
    memset(line, 0, n + 1);
    free(line);
}

static void no_password(yc_sshjob *j) { j->io->no_answer = true; j->io->no_at = yb_now(); yc_sshrun_eof(j->io->run); }

static void sudo_answered(void *u, const char *answer, bool remember) {
    yc_sshjob *j = yc_sshjob_get((int)(intptr_t)u);
    if (!j || j->state != YC_JOB_RUNNING || !j->io->run) return;
    j->asking = false;
    j->awake = yb_now();
    if (!answer) { no_password(j); return; }
    yc_secret_set(&j->io->pw, answer);
    j->io->keep = remember;
    give(j, answer);
}

static void sudo_ask(yc_sshjob *j, const char *words) {
    jobio *io = j->io;
    const char *k = !words && !io->from_kept && !io->asked ? kept_get(j->thread, j->server) : NULL;
    if (k) { io->from_kept = true; give(j, k); return; }
    if (io->from_kept && !io->asked) kept_set(j->thread, j->server, NULL);   /* the kept one was not taken */
    yc_secret_set(&io->pw, NULL);
    bool again = io->asked > 0 || io->from_kept;
    io->asked++;
    if (!yc_sshask_own(io->run, YC_SSH_ASK_SUDO, words ? words : "", again, sudo_answered, (void *)(intptr_t)j->id)) no_password(j);
    else j->asking = true;
}

static const char *find(const char *b, size_t n, const char *w) {
    size_t k = strlen(w);
    for (size_t i = 0; i + k <= n; i++) if (!memcmp(b + i, w, k)) return b + i;
    return NULL;
}

static void sudo_said(yc_sshjob *j, const char *b, size_t n) {
    jobio *io = j->io;
    io->said = yb_realloc(io->said, io->nsaid + n + 1);
    memcpy(io->said + io->nsaid, b, n);
    io->nsaid += n;
    io->said_at = yb_now();
    for (;;) {
        const char *in = find(io->said, io->nsaid, io->begun), *q = find(io->said, io->nsaid, io->ask);
        const char *nl = in ? memchr(in, '\n', io->nsaid - (size_t)(in - io->said)) : NULL;
        if (in && !nl) return;   /* (the line's end is on its way) */
        if (in && (!q || q > in)) {
            io->in = true;
            if (io->pw && io->keep) kept_set(j->thread, j->server, io->pw);
            char *rest = io->said;
            size_t k = io->nsaid - (size_t)(nl + 1 - io->said), at = (size_t)(nl + 1 - rest);
            io->said = NULL;
            io->nsaid = 0;
            yc_secret_set(&io->pw, NULL);
            if (k) output(j, rest + at, k);
            free(rest);
            return;
        }
        if (!q) break;
        if (io->no_answer) return;
        size_t to = (size_t)(q - io->said) + strlen(io->ask);
        memmove(io->said, io->said + to, io->nsaid - to);   /* (what came before: "Sorry, try again.") */
        io->nsaid -= to;
        sudo_ask(j, NULL);
        if (j->state != YC_JOB_RUNNING || !io->run) return;
    }
    if (io->nsaid > SUDO_SAID) { size_t cut = io->nsaid - SUDO_SAID / 2; memmove(io->said, io->said + cut, io->nsaid - cut); io->nsaid -= cut; }
}

/* ---- running one ---- */

static void job_out(void *u, const char *b, size_t n) { output(u, b, n); }
static void job_err(void *u, const char *b, size_t n) { yc_sshjob *j = u; if (j->sudo && !j->io->in) sudo_said(j, b, n); else output(j, b, n); }

static const char *why_text(int why) {
    switch (why) {
    case YC_SSH_DENIED: return "The login was not accepted";
    case YC_SSH_HOSTKEY: return "Its host key was not confirmed by the person";
    case YC_SSH_HOSTKEY_CHANGED: return "Its host key has changed: the person has to look at it in YCode's settings (Servers)";
    case YC_SSH_NO_HOST: return "Its name could not be resolved";
    case YC_SSH_NO_ANSWER: return "It could not be reached";
    case YC_SSH_LOST: return "The connection was lost while it ran: whether the command finished is not known";
    case YC_SSH_NO_PROGRAM: return "There is no ssh on this computer that could be started";
    case YC_SSH_CONFIG: return "The ssh configuration for it could not be used";
    default: return "It could not be run";
    }
}

static void job_done(void *u, const yc_sshend *e) {
    yc_sshjob *j = u;
    jobio *io = j->io;
    io->run = NULL;
    j->asking = false;
    j->exit = e->exit;
    j->maybe_running = e->maybe_running;
    const char *line = e->line[0] == '\x01' ? "" : e->line, *log_note = e->line[0] ? e->line : NULL;
    int status = YC_SRVLOG_DONE;
    if (j->sudo && !io->in && io->nsaid) output(j, io->said, io->nsaid);   /* sudo's own words: why it did not run it */
    if (io->no_answer) {
        status = YC_SRVLOG_REFUSED;
        log_note = YB_T("core-srv-no-sudo");
        yb_snprintf(j->note, sizeof j->note, "The sudo password was not given (nobody answered, or the person said no), so the command did not run.");
    } else if (e->why == YC_SSH_CANCELLED) {
        status = j->stopping ? YC_SRVLOG_STOPPED : YC_SRVLOG_FAILED;
        yb_snprintf(j->note, sizeof j->note, "%s%s", j->stopping ? "Stopped." : "The person did not answer what the connection asks (its password), so the command did not run.",
                    e->maybe_running ? " It could not be shown to have ended there: it may still be running." : j->stopping && j->began > 0 ? " Nothing of it is left running there." : "");
    } else if (e->why == YC_SSH_DEADLINE) {
        status = YC_SRVLOG_STOPPED;
        log_note = YB_T("core-srv-job-deadline");
        yb_snprintf(j->note, sizeof j->note, "It ran past its time (%d s) and was stopped.%s", (int)j->seconds, e->maybe_running ? " It could not be shown to have ended there: it may still be running." : "");
    } else if (e->why != YC_SSH_OK) {
        status = YC_SRVLOG_FAILED;
        yb_snprintf(j->note, sizeof j->note, "%s%s%s.", why_text(e->why), *line ? ": " : "", line);
    } else if (j->sudo && !io->in) {
        status = YC_SRVLOG_FAILED;
        log_note = YB_T("core-srv-sudo-refused");
        yb_snprintf(j->note, sizeof j->note, "sudo did not run it: its own words are below.%s", find(io->said ? io->said : "", io->nsaid, "tty") ? " (A server whose sudo needs a terminal is not supported.)" : "");
    }
    over(j, status, log_note);
    if (!j->thread) job_free(j);   /* its conversation is gone */
    pump();
}

static void on_tick(uv_timer_t *t) {
    bool any = false;
    double now = yb_now();
    for (yc_sshjob *j = jobs; j; j = j->next) {
        if (j->state != YC_JOB_RUNNING || !j->sudo || j->io->in) continue;
        any = true;
        jobio *io = j->io;
        if (io->no_answer && io->no_at && io->run && now - io->no_at > SUDO_END) { io->no_at = 0; yc_sshrun_stop(io->run); break; }
        if (io->nsaid && !io->stalled && !io->no_answer && io->run && !yc_sshask_waiting(io->run) && io->said[io->nsaid - 1] != '\n' && now - io->said_at > SUDO_STALL) {   /* PAM's own words */
            io->stalled = true;
            char *w = yc_ssh_text(io->said, io->nsaid);
            io->nsaid = 0;
            sudo_ask(j, w);
            free(w);
            break;   /* (the list may have changed) */
        }
    }
    for (int i = 0; i < SUDO_KEPT; i++) if (kept[i].pw) { if (kept[i].until <= now) kept_drop(i); else any = true; }
    if (!any) uv_timer_stop(t);
}

static void ticking(void) {
    if (!tick_made) { uv_timer_init(&CORE.loop, &tick); uv_unref((uv_handle_t *)&tick); tick_made = true; }
    if (!uv_is_active((uv_handle_t *)&tick)) uv_timer_start(&tick, on_tick, 500, 500);
}

/* ---- a file's (sshfile.c does it) ---- */

static void file_over(yc_sshjob *j, const yc_sferr *e) {
    char *t = e->code ? yc_sferr_text(e) : NULL, *a = e->code ? yc_sferr_agent(e) : NULL;
    bool stopped = j->stopping || e->code == YC_SF_STOPPED;
    if (a) yb_snprintf(j->note, sizeof j->note, "%s", stopped ? "Stopped." : a);
    over(j, !e->code ? YC_SRVLOG_DONE : stopped ? YC_SRVLOG_STOPPED : YC_SRVLOG_FAILED, stopped ? NULL : t);
    free(t);
    free(a);
    if (!j->thread) job_free(j);
    pump();
}

/* "2026-12-23 04:09" (UTC; the calendar by Howard Hinnant's civil_from_days: the C libraries' names for it differ) */
static void utc_text(char *out, size_t cap, int64_t t) {
    int64_t days = t >= 0 ? t / 86400 : 0, z = days + 719468, era = z / 146097;
    int doe = (int)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9, s = t >= 0 ? (int)(t % 86400) : 0;
    yb_snprintf(out, cap, "%04lld-%02d-%02d %02d:%02d", (long long)(yoe + era * 400 + (m <= 2)), m, d, s / 3600, s / 60 % 60);
}

static void listed(void *u, const yc_sfanswer *a) {
    yc_sshjob *j = yc_sshjob_get((int)(intptr_t)u);
    if (!j || j->state != YC_JOB_RUNNING) return;
    j->fop = NULL;
    if (!a->err.code) {
        j->entries = a->n + a->more;
        yb_buf b = { 0 };
        yb_buf_puts(&b, a->path);
        yb_buf_puts(&b, "\n");
        for (int i = 0; i < a->n; i++) {
            const yc_sfentry *e = &a->e[i];
            char when[32] = "-", size[32] = "-";
            if (e->mtime) utc_text(when, sizeof when, e->mtime);
            if (e->kind == YB_FS_FILE) yb_snprintf(size, sizeof size, "%llu", (unsigned long long)e->size);
            char *l = yb_printf("%c%c %04o %12s  %16s  %s%s\n", e->kind == YB_FS_DIR ? 'd' : e->kind == YB_FS_FILE ? '-' : '?', e->link ? 'l' : ' ', e->mode & 07777, size, when, e->name, e->kind == YB_FS_DIR ? "/" : "");
            yb_buf_puts(&b, l);
            free(l);
        }
        if (a->more) { char m[80]; yb_snprintf(m, sizeof m, "[and %d more, not listed]\n", a->more); yb_buf_puts(&b, m); }
        output(j, b.p, b.len);
        yb_buf_free(&b);
    }
    file_over(j, &a->err);
}

static void moved(void *u, const yc_xfer *x) {
    yc_sshjob *j = yc_sshjob_get((int)(intptr_t)u);
    if (!j || j->state != YC_JOB_RUNNING) return;
    yc_xfer_info i = yc_xfer_tell(x);
    yc_sferr e = *i.err;
    char *s = i.state == YC_XFER_DONE ? yb_printf("%s %llu bytes %s %s\nSHA-256 %s\n", j->kind == YC_SRVLOG_UPLOAD ? "Sent" : "Fetched", (unsigned long long)i.bytes, j->kind == YC_SRVLOG_UPLOAD ? "to" : "into", j->kind == YC_SRVLOG_UPLOAD ? i.remote : i.local, i.sum)
            : i.left ? yb_printf("An unfinished part of it is left there, to be removed: %s\n", i.left) : NULL;
    if (s) output(j, s, strlen(s));
    free(s);
    j->xfer = 0;
    file_over(j, &e);
}

static void file_start(yc_sshjob *j) {
    const char *why = NULL;
    if (j->kind == YC_SRVLOG_LIST) { j->fop = yc_sfop_start(YC_SF_LIST, j->server, j->thread, j->text, NULL, false, listed, (void *)(intptr_t)j->id); return; }
    yc_xfer_opts o = { .server = j->server, .thread = j->thread, .up = j->kind == YC_SRVLOG_UPLOAD, .over = j->over, .remote = j->text, .local = j->local, .under = j->under,
                       .want_size = j->fsize, .want_mtime = j->fmtime, .done = moved, .u = (void *)(intptr_t)j->id };
    j->xfer = yc_xfer_new(&o, &why);
    if (j->xfer) return;
    yb_snprintf(j->note, sizeof j->note, "It could not be started: %s.", why && strstr(why, "full") ? "too many files are waiting already" : "the server is not there any more");
    over(j, YC_SRVLOG_FAILED, why);
}

static void start(yc_sshjob *j) {
    jobio *io = j->io;
    if (!record(j, YC_SRVLOG_RUNNING)) {
        yb_snprintf(j->note, sizeof j->note, "It was not run: YCode could not write its record of it first (or the server is gone).");
        over(j, YC_SRVLOG_FAILED, NULL);
        return;
    }
    j->state = YC_JOB_RUNNING;
    j->began = j->awake = yb_now();
    if (j->kind >= YC_SRVLOG_UPLOAD && j->kind <= YC_SRVLOG_LIST) { file_start(j); return; }
    char *script = NULL;
    if (j->sudo) {
        random_mark(io->ask, sizeof io->ask, "a");
        random_mark(io->begun, sizeof io->begun, "b");
        script = yc_ssh_sudo(j->text, j->ntext, io->ask, io->begun, j->cwd);
        ticking();
    }
    const char *why = NULL;
    yc_sshrun_opts o = { .server = j->server, .command = script ? script : j->text, .ncommand = script ? strlen(script) : j->ntext, .cwd = script ? NULL : j->cwd,
                         .seconds = j->seconds, .thread = j->thread, .about = j->text, .out = job_out, .err = job_err, .done = job_done, .u = j };
    io->run = yc_sshrun_start(&o, &why);
    free(script);
    if (!io->run) {
        yb_snprintf(j->note, sizeof j->note, "It could not be started: %s.", why && strstr(why, "busy") ? "too many connections to servers are open" : "the server cannot be reached as it is set up in YCode");
        over(j, YC_SRVLOG_FAILED, why);
    }
}

static void pump(void) {
    if (CORE.quitting) return;
    int all = 0;
    for (yc_sshjob *j = jobs; j; j = j->next) all += j->state == YC_JOB_RUNNING;
    for (yc_sshjob *j = jobs, *n; j && all < YC_JOB_MAX; j = n) {
        n = j->next;
        if (j->state != YC_JOB_QUEUED) continue;
        int here = 0;
        for (yc_sshjob *x = jobs; x; x = x->next) here += x->state == YC_JOB_RUNNING && !strcmp(x->server, j->server);
        if (here >= YC_JOB_SERVER_MAX) continue;
        start(j);
        all += j->state == YC_JOB_RUNNING;
    }
}

void yc_sshjob_go(yc_sshjob *j, int by) {
    if (j->state >= YC_JOB_QUEUED) return;
    j->by = by;
    if (j->kind == YC_SRVLOG_INPUT) {   /* at once: what it is for waits for it */
        yc_sshjob *to = yc_sshjob_get(j->target);
        if (!to || to->state != YC_JOB_RUNNING || !to->io->run) { yc_sshjob_refuse(j, YC_SRVLOG_FAILED, by, "That job is not running any more.", NULL); return; }
        if (!record(j, YC_SRVLOG_RUNNING)) { yb_snprintf(j->note, sizeof j->note, "It was not sent: YCode could not write its record of it first."); over(j, YC_SRVLOG_FAILED, NULL); return; }
        j->began = yb_now();
        bool ok = !j->ntext || yc_sshrun_write(to->io->run, j->text, j->ntext);
        if (ok && j->eof) yc_sshrun_eof(to->io->run);
        if (!ok) yb_snprintf(j->note, sizeof j->note, "Its input is closed.");
        over(j, ok ? YC_SRVLOG_DONE : YC_SRVLOG_FAILED, NULL);
        return;
    }
    j->state = YC_JOB_QUEUED;
    pump();
}

void yc_sshjob_stop(yc_sshjob *j) {
    if (j->state == YC_JOB_DONE) return;
    j->stopping = true;
    if (j->state == YC_JOB_RUNNING && j->xfer) yc_xfer_stop(j->xfer);
    else if (j->state == YC_JOB_RUNNING && j->kind == YC_SRVLOG_LIST) { yc_sfop_drop(j->fop); j->fop = NULL; yb_snprintf(j->note, sizeof j->note, "Stopped."); over(j, YC_SRVLOG_STOPPED, NULL); pump(); }
    else if (j->state == YC_JOB_RUNNING) { if (j->io->run) yc_sshrun_stop(j->io->run); }
    else yc_sshjob_refuse(j, YC_SRVLOG_STOPPED, j->by, "Stopped before it ran.", NULL);
}

void yc_sshjob_turn_ended(yc_thread *t, bool stopped) {
    for (yc_sshjob *j = jobs, *n; j; j = n) {
        n = j->next;
        if (j->thread != t->id) continue;
        if (j->state == YC_JOB_ASKED) yc_sshjob_refuse(j, YC_SRVLOG_REFUSED, YC_SRVLOG_BY_NOBODY, "The turn ended before the person answered.", YB_T("core-srv-turn-over"));
        else if (stopped) yc_sshjob_stop(j);
    }
}

void yc_sshjob_thread_gone(int64_t thread) {
    for (int i = 0; i < SUDO_KEPT; i++) if (kept[i].pw && kept[i].thread == thread) kept_drop(i);
    for (yc_sshjob *j = jobs, *n; j; j = n) {
        n = j->next;
        if (j->thread != thread) continue;
        if (j->state != YC_JOB_DONE) yc_sshjob_stop(j);
        j->thread = 0;
        if (j->state == YC_JOB_DONE && !j->io->writing) job_free(j);
    }
}

void yc_sshjob_server_changed(const char *id) {
    yc_sshjob_sudo_forget(id);
    for (yc_sshjob *j = jobs, *n; j; j = n) {
        n = j->next;
        if (!strcmp(j->server, id) && j->state != YC_JOB_DONE) {
            if (j->state == YC_JOB_RUNNING) j->stopping = true;   /* (its connection is being ended) */
            else yc_sshjob_refuse(j, YC_SRVLOG_REFUSED, YC_SRVLOG_BY_NOBODY, "The server was changed or removed in YCode meanwhile, so it was not run.", YB_T("core-srv-changed"));
        }
    }
}

void yc_sshjob_shutdown(void) {
    yc_sshjob_sudo_forget(NULL);
    for (yc_sshjob *j = jobs; j; j = j->next) if (j->state == YC_JOB_RUNNING) j->stopping = true;
    if (tick_made && !uv_is_closing((uv_handle_t *)&tick)) uv_close((uv_handle_t *)&tick, NULL);
}
