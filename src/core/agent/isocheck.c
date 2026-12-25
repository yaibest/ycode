/* Whether a CLI keeps accounts apart (isocheck.h). One at a time, in a folder of the data directory made for it and taken
 * away after (one left by a core that went is taken away first). Two things are tried in it, the two ways accounts are
 * used: its ACP server (initialize, session/new: refused for want of a login), and its command for the login's state. */
#include "core/agent/isocheck.h"
#include "core/agent/isolate.h"
#include "core/agent/logintext.h"
#include "core/lanes.h"
#include "os/env.h"
#include "os/fs.h"
#include "rpc/acp.h"
#include <stdlib.h>
#include <string.h>

#define CHECKS 8               /* programs whose answer is kept; past it the oldest goes, asked again when needed */
#define CHECK_SECONDS 20.0     /* each answer owed within this */
#define CHECK_AGAIN 5.0        /* one that failed, or found them not apart, is asked again for a use later than this */
#define CHECK_OUT (16u << 10)  /* a command's output read at most */
#define CHECK_DEPTH 24         /* what a CLI makes in an empty folder is no deeper */

enum { NONE, RUNNING, APART, NOT_APART, FAILED };
typedef struct waiter { void (*then)(void *u); void *u; struct waiter *next; } waiter;
typedef struct { char *key, *agent, *why; int state; double at; waiter *waiting; } check;

static check C[CHECKS];
static bool stopping;

/* the one under way */
static struct {
    check *c;
    char *dir;
    ya_rpc *rpc;
    int64_t init_id, new_id;
    int found;                 /* NONE until it is known */
    bool commands;             /* the second part: its command */
    yb_buf out;
} R;

/* the program it is: another one has another key */
static char *key_of(const yc_agent *a) {
    char **argv = yc_agent_argv(a, NULL);
    if (!argv) return NULL;
    uv_fs_t rp, st;
    bool real = uv_fs_realpath(NULL, &rp, argv[0], NULL) == 0 && rp.ptr;
    const char *exe = real ? (const char *)rp.ptr : argv[0];
    long long size = 0, sec = 0;
    if (uv_fs_stat(NULL, &st, exe, NULL) == 0) { size = (long long)st.statbuf.st_size; sec = (long long)st.statbuf.st_mtim.tv_sec; }
    uv_fs_req_cleanup(&st);
    yb_buf b = { 0 };
    char head[64];
    yb_snprintf(head, sizeof head, "%s %lld %lld ", a->iso->cli, size, sec);
    yb_buf_puts(&b, head);
    yb_buf_puts(&b, exe);
    int serve = yc_isolate_serve_at(a->iso, argv);
    for (int i = 1; i < serve; i++) { yb_buf_puts(&b, "\n"); yb_buf_puts(&b, argv[i]); }   /* (a script its program runs) */
    uv_fs_req_cleanup(&rp);
    yc_argv_free(argv);
    return yb_buf_take(&b);
}

static check *find(const char *key) {
    for (int i = 0; i < CHECKS; i++) if (C[i].key && !strcmp(C[i].key, key)) return &C[i];
    return NULL;
}

static bool settled(const check *c) {   /* its answer stands */
    return c->state == APART || ((c->state == NOT_APART || c->state == FAILED) && yb_now() - c->at < CHECK_AGAIN);
}

static void start(check *c);

static void next_one(void) {
    for (int i = 0; i < CHECKS && !R.c && !stopping; i++) if (C[i].state == RUNNING) start(&C[i]);
}

/* ---- its end ---- */

static void swept_work(void *u) { yb_fs_rmtree(u, CHECK_DEPTH, NULL); }
static void swept(void *u, bool ran) { (void)ran; free(u); }

static void finish(int found, char *why) {
    check *c = R.c;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .flags = YB_TASK_KEEP, .serial = "isocheck" }, swept_work, swept, R.dir);
    yb_buf_free(&R.out);
    memset(&R, 0, sizeof R);
    c->state = found;
    c->at = yb_now();
    free(c->why);
    c->why = why;
    waiter *w = c->waiting;
    c->waiting = NULL;
    for (waiter *n; w; w = n) { n = w->next; w->then(w->u); free(w); }   /* (c may be another's after one of them) */
    next_one();
}

static void failed(const char *why) { finish(FAILED, yb_strdup(why)); }

/* ---- the second part: its command for the login's state ---- */

static void cmd_raw(ya_rpc *r, const char *data, size_t n, void *u) {
    (void)r; (void)u;
    if (R.out.len + n <= CHECK_OUT) yb_buf_append(&R.out, data, n);
}

static void cmd_exit(ya_rpc *r, int64_t status, const char *tail, void *u) {
    (void)r; (void)u; (void)tail;
    R.rpc = NULL;
    if (stopping) return;
    const yc_agent *a = yc_agent_find(R.c->agent);
    char *email = NULL;
    int in = a && a->iso ? yc_login_state(a->iso->cli, status, R.out.p ? R.out.p : "", R.out.len, &email) : -1;
    free(email);
    if (in < 0) { char *why = yc_login_why(R.out.p ? R.out.p : "", R.out.len); finish(FAILED, why); }
    else finish(in ? NOT_APART : APART, NULL);
}

static const ya_rpc_handlers CMD = { NULL, cmd_exit, cmd_raw };

static ya_rpc *spawn(bool command, const ya_rpc_handlers *h, char **err) {
    const yc_agent *a = yc_agent_find(R.c->agent);
    if (!a || !a->iso) { *err = NULL; return NULL; }
    char **argv = command ? yc_agent_command(a, a->iso->status, err) : yc_agent_argv_at(a, R.dir, err);
    char **env = argv ? yc_agent_env_at(a, R.dir, command, NULL, err) : NULL;
    ya_rpc *r = env ? ya_rpc_spawn(&CORE.loop, argv, R.dir, env, h, &R, err) : NULL;
    yb_env_free_list(env);
    yc_argv_free(argv);
    return r;
}

/* ---- the first: its ACP server ---- */

static void on_message(ya_rpc *r, yyjson_val *msg, void *u) {
    (void)u;
    yyjson_val *id = yyjson_obj_get(msg, "id"), *err = yyjson_obj_get(msg, "error");
    if (R.found || !yyjson_is_int(id) || ya_jstr(msg, "method")) return;
    int64_t n = yyjson_get_sint(id);
    if (n == R.init_id && !err) {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *p = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, p, "cwd", R.dir);
        yyjson_mut_obj_add_val(d, p, "mcpServers", yyjson_mut_arr(d));
        R.new_id = ya_rpc_request_by(r, "session/new", d, p, CHECK_SECONDS);
        return;
    }
    if (n != R.init_id && n != R.new_id) return;
    const char *said = ya_jstr(err, "message");
    if (!err) R.found = NOT_APART;   /* a session in an empty folder: somebody is logged in */
    else if (yyjson_get_sint(yyjson_obj_get(err, "code")) == -32000 || (said && strstr(said, "uthenticat"))) R.found = APART;
    else { R.found = FAILED; yb_buf_puts(&R.out, said ? said : "?"); }
    ya_rpc_kill(r);
}

static void on_exit_cb(ya_rpc *r, int64_t status, const char *tail, void *u) {
    (void)r; (void)u; (void)status;
    R.rpc = NULL;
    if (stopping) return;
    const yc_agent *a = yc_agent_find(R.c->agent);
    if (R.found == NOT_APART) { finish(NOT_APART, NULL); return; }
    if (R.found != APART) {
        char *why = yc_login_why(R.out.len ? R.out.p : tail ? tail : "", R.out.len ? R.out.len : tail ? strlen(tail) : 0);
        finish(FAILED, why);
        return;
    }
    if (!a || !a->iso || !a->iso->status) { finish(APART, NULL); return; }
    char *err = NULL;
    R.rpc = spawn(true, &CMD, &err);
    if (R.rpc) ya_rpc_expect(R.rpc, a->iso->status[0], CHECK_SECONDS);
    else failed(err);
    free(err);
}

static const ya_rpc_handlers ACP = { on_message, on_exit_cb, NULL };

static void dir_work(void *u) {
    yb_fs_rmtree(u, CHECK_DEPTH, NULL);
    yb_fs_mkdirs(u, YB_FS_PRIVATE, NULL);
}

static void dir_after(void *u, bool ran) {
    (void)u;
    if (stopping) return;
    char *err = NULL;
    R.rpc = ran ? spawn(false, &ACP, &err) : NULL;
    if (!R.rpc) { failed(err); free(err); return; }
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, p, "protocolVersion", 1);
    yyjson_mut_obj_add_val(d, p, "clientCapabilities", yyjson_mut_obj(d));
    R.init_id = ya_rpc_request_by(R.rpc, "initialize", d, p, CHECK_SECONDS);
}

static void start(check *c) {
    R.c = c;
    R.dir = yb_printf("%s/isocheck", CORE.data_dir);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .flags = YB_TASK_KEEP, .serial = "isocheck" }, dir_work, dir_after, R.dir);
}

/* ---- what is asked of it ---- */

bool yc_isocheck_hold(const yc_agent *a, void (*then)(void *u), void *u) {
    if (!a || !a->iso || !a->iso->check || stopping) return false;
    char *key = key_of(a);
    if (!key) return false;   /* not installed: its start says so */
    check *c = find(key);
    if (c && settled(c)) { free(key); return false; }
    if (!c) {
        for (int i = 0; i < CHECKS && !c; i++) if (!C[i].key) c = &C[i];
        for (int i = 0; i < CHECKS; i++) if (C[i].key && C[i].state != RUNNING && (!c || (c->key && C[i].at < c->at))) c = &C[i];
        if (!c || c->state == RUNNING) { free(key); return false; }   /* (all of them under way: refused by yc_isocheck_ok) */
        free(c->key); free(c->agent); free(c->why);
        memset(c, 0, sizeof *c);
        c->key = key;
    } else free(key);
    waiter *w = calloc(1, sizeof *w), **end = &c->waiting;
    if (!w) abort();
    w->then = then;
    w->u = u;
    while (*end) end = &(*end)->next;
    *end = w;
    if (c->state != RUNNING) {
        c->state = RUNNING;
        yb_replace(&c->agent, a->id);
        next_one();
    }
    return true;
}

bool yc_isocheck_ok(const yc_agent *a, char **err) {
    if (!a || !a->iso || !a->iso->check) return true;
    char *key = key_of(a);
    const check *c = key ? find(key) : NULL;
    free(key);
    if (c && c->state == APART) return true;
    const yc_agent *cli = a->base ? yc_agent_find(a->base) : NULL;
    const char *name = cli ? cli->name : a->name;
    if (err) *err = c && c->state == NOT_APART ? yc_t("core-account-not-apart", name, NULL) : yc_t("core-account-check-failed", name, c && c->why ? c->why : "");
    return false;
}

void yc_isocheck_stop(void) {
    stopping = true;
    if (R.rpc) ya_rpc_kill(R.rpc);
}
