/* A bot's hooks (hook.h): one listener on 127.0.0.1 for all of them, there while one is on; POST /hook/<64 hex> only. Not the MCP
 * service's: that one's port and tokens change at each start, these are kept. <data>/hooks/<automation> has a hook's whole
 * address (0600), <data>/hooks/port the port asked for again at the next start; one taken meanwhile: another, and the files
 * written anew, so a command that reads its file goes on working. A web page cannot post to one: whatever has an Origin is
 * refused, and it cannot know the address. What is answered: 202 taken (the bot is woken later), 403, 404, 405, 413, 429.
 * What came and waits when the core ends is gone. */
#include "core/core_internal.h"
#include "core/bot/hook.h"
#include "core/bot/toolargs.h"
#include "core/bot/wakebuf.h"
#include "core/lanes.h"
#include "core/mcp/http.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONNS 16                 /* connections at once; more: closed at once */
#define CONN_SECONDS 10.0        /* one that has not sent its request by then: closed */
#define KEY 64                   /* 32 random bytes, in hex */
#define FILES 1024               /* read from the folder at most */

typedef struct hook {
    int64_t id;
    char key[KEY + 1];           /* "" not yet (the files not read) */
    int port;                    /* the one in its file, 0 none written */
    bool wanted;
    yc_wake w;
    double hits[YC_HOOK_MINUTE]; /* the last ones' times, a ring */
    int at;
    struct hook *next;
} hook;

typedef struct conn {
    uv_tcp_t tcp;
    uv_write_t write;
    yc_http_conn http;
    char *answer;
    double until;
    bool closing;
    struct conn *next;
} conn;

static hook *hooks;
static conn *conns;
static int nconns;
static uv_tcp_t *server;         /* NULL: not listening */
static int port, port_kept;
static enum { NOT_READ, READING, READ } files;
static double again;             /* listening failed: not before */

static hook *get(int64_t id) { for (hook *h = hooks; h; h = h->next) if (h->id == id) return h; return NULL; }
static char *path_of(int64_t id) { return yb_printf("%s/hooks/%lld", CORE.data_dir, (long long)id); }

/* ---- the files, on the IO lane, one after another ---- */
typedef struct { int64_t id; char key[KEY + 1]; int port; } kept;
typedef struct { enum { LOAD, WRITE, GO } op; char *dir, *path, *text; kept *got; int ngot, port; } job;

static bool address(const char *s, kept *k) {   /* "http://127.0.0.1:<port>/hook/<key>" */
    int n = 0;
    if (sscanf(s, "http://127.0.0.1:%5d/hook/%n", &k->port, &n) != 1 || !n || strspn(s + n, "0123456789abcdef") != KEY) return false;
    memcpy(k->key, s + n, KEY);
    k->key[KEY] = 0;
    return k->port > 0 && k->port < 65536;
}

static void work(void *u) {
    job *j = u;
    if (j->op == GO) { yb_fs_remove(j->path, NULL); return; }
    if (j->op == WRITE) {
        yb_fs_mkdir(j->dir, 0700, NULL);
        yb_fs_write_atomic(j->path, j->text, strlen(j->text), YB_FS_FILE_PRIVATE, NULL);
        return;
    }
    uv_fs_t r;
    j->got = yb_calloc(FILES, sizeof *j->got);
    if (uv_fs_scandir(NULL, &r, j->dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&r, &e) != UV_EOF && j->ngot < FILES) {
            bool is_port = !strcmp(e.name, "port");
            if (!is_port && (!*e.name || strspn(e.name, "0123456789") != strlen(e.name) || strlen(e.name) > 18)) continue;
            char *p = yb_printf("%s/%s", j->dir, e.name);
            size_t n = 0;
            char *s = yb_fs_read(p, 256, &n);
            if (s && is_port) j->port = atoi(s);
            else if (!is_port) {
                kept *k = &j->got[j->ngot++];
                if (!s || !address(s, k)) k->port = 0;
                k->id = strtoll(e.name, NULL, 10);
            }
            free(s); free(p);
        }
    }
    uv_fs_req_cleanup(&r);
}

static void run(job *j);

static void after(void *u, bool ran) {
    job *j = u;
    if (j->op == LOAD) {
        port_kept = ran && j->port > 1023 && j->port < 65536 ? j->port : 0;
        for (int i = 0; ran && i < j->ngot; i++) {
            kept *k = &j->got[i];
            hook *h = get(k->id);
            if (!yc_auto_hooked(k->id)) { job *g = yb_calloc(1, sizeof *g); g->op = GO; g->path = path_of(k->id); run(g); continue; }   /* (its automation went while the core was not there) */
            if (!k->port) continue;
            if (!h) { h = yb_calloc(1, sizeof *h); h->id = k->id; h->next = hooks; hooks = h; }
            if (h->key[0]) continue;   /* (made anew meanwhile) */
            memcpy(h->key, k->key, sizeof h->key);
            h->port = k->port;
        }
        files = READ;
    }
    free(j->dir); free(j->path); free(j->text); free(j->got); free(j);
}

static void run(job *j) {
    if (!j->dir) j->dir = yb_printf("%s/hooks", CORE.data_dir);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "hooks" }, work, after, j);
}

static void write_file(char *path, char *text) {   /* both taken */
    job *j = yb_calloc(1, sizeof *j);
    j->op = WRITE; j->path = path; j->text = text;
    run(j);
}

/* ---- requests ---- */
static void on_closed(uv_handle_t *t) { conn *c = t->data; yc_http_free(&c->http); free(c->answer); free(c); }

static void close_conn(conn *c) {
    if (c->closing) return;
    c->closing = true;
    for (conn **p = &conns; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; }
    nconns--;
    uv_close((uv_handle_t *)&c->tcp, on_closed);
}

static void on_written(uv_write_t *w, int status) { (void)status; close_conn(w->data); }

static void answer(conn *c, int status) {   /* one request a connection: closed after it */
    size_t n;
    uv_read_stop((uv_stream_t *)&c->tcp);
    c->answer = yc_http_response(status, NULL, NULL, 0, &n);
    c->write.data = c;
    uv_buf_t b = uv_buf_init(c->answer, (unsigned)n);
    if (uv_write(&c->write, (uv_stream_t *)&c->tcp, &b, 1, on_written) != 0) close_conn(c);
}

static hook *hook_at(const char *path) {
    if (strncmp(path, "/hook/", 6) || strlen(path) != 6 + KEY) return NULL;
    hook *found = NULL;
    for (hook *h = hooks; h; h = h->next) {
        if (!h->wanted || !h->key[0]) continue;
        unsigned diff = 0;   /* compared whole, not stopping at the first difference */
        for (int k = 0; k < KEY; k++) diff |= (unsigned)(h->key[k] ^ path[6 + k]);
        if (!diff) found = h;
    }
    return found;
}

static int take(const yc_http_req *r) {
    if (r->origin) return 403;
    hook *h = hook_at(r->path);
    if (!h) return 404;
    if (strcmp(r->method, "POST")) return 405;
    double now = yb_now();
    if (h->hits[h->at] && now - h->hits[h->at] < 60) return 429;
    h->hits[h->at] = now;
    h->at = (h->at + 1) % YC_HOOK_MINUTE;
    struct tm tm;
    yb_localtime(yc_bot_now(), &tm);
    char head[64];
    yb_snprintf(head, sizeof head, "[request, %02d:%02d:%02d, %zu bytes]", tm.tm_hour, tm.tm_min, tm.tm_sec, r->nbody);
    yc_wake_add(&h->w, now, head, r->body, r->nbody);
    return 202;
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) { (void)h; (void)want; static char buf[16384]; *b = uv_buf_init(buf, sizeof buf); }

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    conn *c = s->data;
    if (n < 0) { close_conn(c); return; }
    yc_http_req r;
    int got = yc_http_feed(&c->http, b->base, (size_t)n, &r);
    if (got) answer(c, got == 1 ? take(&r) : got == -2 ? 413 : 400);
}

static void on_connection(uv_stream_t *srv, int status) {
    if (status < 0) return;
    conn *c = yb_calloc(1, sizeof *c);
    uv_tcp_init(&CORE.loop, &c->tcp);
    c->tcp.data = c;
    c->http.body_max = YC_HOOK_BODY_MAX;
    c->until = yb_now() + CONN_SECONDS;
    c->next = conns;
    conns = c;
    nconns++;
    if (uv_accept(srv, (uv_stream_t *)&c->tcp) != 0 || nconns > CONNS || uv_read_start((uv_stream_t *)&c->tcp, on_alloc, on_read) != 0) close_conn(c);
}

/* ---- the listener ---- */
static void server_closed(uv_handle_t *h) { free(h); }

static void unlisten(void) {
    while (conns) close_conn(conns);
    if (server) uv_close((uv_handle_t *)server, server_closed);
    server = NULL;
    port = 0;
}

static bool listen_on(int p) {
    uv_tcp_t *s = yb_calloc(1, sizeof *s);
    struct sockaddr_in a, got;
    int len = sizeof got;
    if (uv_tcp_init(&CORE.loop, s) != 0) { free(s); return false; }
    uv_ip4_addr("127.0.0.1", p, &a);   /* this computer only */
    if (uv_tcp_bind(s, (const struct sockaddr *)&a, 0) != 0 || uv_listen((uv_stream_t *)s, 16, on_connection) != 0 ||
        uv_tcp_getsockname(s, (struct sockaddr *)&got, &len) != 0) { uv_close((uv_handle_t *)s, server_closed); return false; }
    uv_unref((uv_handle_t *)s);
    server = s;
    port = ntohs(got.sin_port);
    return true;
}

static bool new_key(hook *h) {
    unsigned char r[KEY / 2];
    if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) return false;   /* no randomness: no address rather than a guessable one */
    for (int i = 0; i < KEY / 2; i++) yb_snprintf(h->key + i * 2, 3, "%02x", r[i]);
    h->port = 0;
    return true;
}

void yc_hook_begin(void) { for (hook *h = hooks; h; h = h->next) h->wanted = false; }

void yc_hook_want(int64_t id) {
    hook *h = get(id);
    if (!h) { h = yb_calloc(1, sizeof *h); h->id = id; h->next = hooks; hooks = h; }
    h->wanted = true;
}

void yc_hook_end(void) {
    bool any = false;
    double now = yb_now();
    for (hook *h = hooks; h; h = h->next) { any |= h->wanted; if (!h->wanted) yc_wake_free(&h->w); }
    for (conn *c = conns, *next; c; c = next) { next = c->next; if (now > c->until) close_conn(c); }
    if (!any) { if (server) unlisten(); return; }
    if (files == NOT_READ) { files = READING; run(yb_calloc(1, sizeof(job))); }   /* (LOAD) */
    if (files != READ) return;
    if (!server) {
        if (now < again) return;
        if (!(port_kept && listen_on(port_kept)) && !listen_on(0)) { again = now + 30; fprintf(stderr, "ycode bot: no port for the hooks\n"); return; }
        if (port != port_kept) { port_kept = port; write_file(yb_printf("%s/hooks/port", CORE.data_dir), yb_printf("%d\n", port)); }
    }
    for (hook *h = hooks; h; h = h->next) {
        if (!h->wanted || (!h->key[0] && !new_key(h)) || h->port == port) continue;
        h->port = port;
        write_file(path_of(h->id), yb_printf("http://127.0.0.1:%d/hook/%s\n", port, h->key));
    }
}

char *yc_hook_take(int64_t id, bool now_) {
    hook *h = get(id);
    double now = yb_now();
    if (!h) return now_ ? yb_strdup("") : NULL;
    return now_ || yc_wake_due(&h->w, now) ? yc_wake_take(&h->w, now) : NULL;
}

void yc_hook_forget(int64_t id) {
    for (hook **p = &hooks; *p; p = &(*p)->next)
        if ((*p)->id == id) { hook *h = *p; *p = h->next; yc_wake_free(&h->w); free(h); break; }
    job *j = yb_calloc(1, sizeof *j);
    j->op = GO; j->path = path_of(id);
    run(j);
}

void yc_hook_renew(int64_t id) {   /* (off: its file is written when it is on; the old one goes now) */
    hook *h = get(id);
    if (h && h->wanted && new_key(h)) return;   /* (its file: at the next second's end) */
    yc_hook_forget(id);
}

char *yc_hook_command(int64_t id) { return yc_hook_command_in(CORE.data_dir, strlen(CORE.data_dir), id); }
int yc_hook_port(void) { return port; }

void yc_hooks_stop(void) {
    unlisten();
    while (hooks) { hook *h = hooks; hooks = h->next; yc_wake_free(&h->w); free(h); }
}
