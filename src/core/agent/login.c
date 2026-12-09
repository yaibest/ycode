/* Logging the CLIs in from the window (research/ycode-多账号与多供应商设计.html 8): each subscription agent (Claude Code,
 * Codex, and each account of theirs with a folder of its own) has a state here, sent to every window as EV_AGENT_AUTH,
 * changed by CMD_AGENT_AUTH. The CLIs do the logging in themselves; ycode only drives their own interfaces:
 *
 *   Claude Code  `claude auth status --json` (on the pool); `claude auth login [--claudeai|--console|--sso]` as a child
 *                in the agent's environment: it opens the browser itself (a localhost callback finishes it) and prints
 *                a link to use when that does not work, then waits for a code pasted on its stdin; the window shows the
 *                link and a field for the code. It ends 0 when logged in. `claude auth logout`.
 *   Codex        `codex app-server`, started for the while: account/read; account/login/start with chatgpt (an authUrl
 *                the person opens from the window), chatgptDeviceCode (a code to enter at a URL) or apiKey; account/login/completed when
 *                done; account/logout; account/login/cancel.
 *
 * No credential passes through ycode but a Codex API key typed for apiKey login, handed to codex and not kept. */
#include "core/core_internal.h"
#include "core/sched.h"
#include "core/agent/acp.h"
#include "os/env.h"
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AUTHS 24                  /* agents whose state is kept; past it, the oldest not logging in goes */
#define LOGIN_OUT_MAX (16u << 10) /* a login's output kept to find its link in; more is not read */
#define LOGIN_SECONDS (15 * 60)   /* a login not finished by then is ended */
#define STATUS_SECONDS 20         /* claude auth status / logout */

enum { OP_STATUS, OP_LOGIN, OP_CODE, OP_CANCEL, OP_LOGOUT };   /* CMD_AGENT_AUTH's i1 */
enum { CX_READ, CX_LOGIN, CX_LOGOUT };                          /* what a Codex app-server was started for */

typedef struct {
    char *agent;
    int state;                    /* YC_AUTH_* */
    char *email, *plan, *method, *expires, *url, *user_code, *error;
    bool needs_code;              /* Claude asked for a code to be pasted */
    yc_rpc *rpc;                  /* a login under way (Claude) or the app-server (Codex) */
    bool codex;
    int cx_op;                    /* CX_*: what the app-server is for */
    char *cx_method, *cx_key;     /* its login's kind ("chatgpt", "chatgptDeviceCode", "apiKey") and key */
    int64_t init_id, read_id, login_id, logout_id;
    char *login_ref;              /* Codex's loginId (to cancel it) */
    yc_buf out;                   /* Claude's login output so far */
    double started;               /* the login's start (yc_now), 0 none */
} auth;

static auth A[AUTHS];
static uv_timer_t deadline_timer;
static bool timer_on;

static void clear_fields(auth *a) {
    free(a->email); free(a->plan); free(a->method); free(a->expires); free(a->url); free(a->user_code); free(a->error);
    a->email = a->plan = a->method = a->expires = a->url = a->user_code = a->error = NULL;
    a->needs_code = false;
}

static auth *find(const char *agent, bool make) {
    for (int i = 0; i < AUTHS; i++) if (A[i].agent && !strcmp(A[i].agent, agent)) return &A[i];
    if (!make) return NULL;
    for (int i = 0; i < AUTHS; i++) if (!A[i].agent) { A[i].agent = yc_strdup(agent); return &A[i]; }
    for (int i = 0; i < AUTHS; i++)   /* full: one not logging in makes room */
        if (!A[i].rpc) { free(A[i].agent); clear_fields(&A[i]); yc_buf_free(&A[i].out); memset(&A[i], 0, sizeof A[i]); A[i].agent = yc_strdup(agent); return &A[i]; }
    return NULL;
}

static void emit(auth *a) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    const char *f[][2] = { { "email", a->email }, { "plan", a->plan }, { "method", a->method }, { "expires", a->expires }, { "url", a->url },
                           { "user_code", a->user_code }, { "error", a->error } };
    for (size_t k = 0; k < sizeof f / sizeof f[0]; k++) if (f[k][1]) yyjson_mut_obj_add_strcpy(d, o, f[k][0], f[k][1]);
    if (a->needs_code) yyjson_mut_obj_add_bool(d, o, "needs_code", true);
    if (a->codex) yyjson_mut_obj_add_bool(d, o, "codex", true);
    yyjson_mut_doc_set_root(d, o);
    yc_msg *m = yc_msg_new(EV_AGENT_AUTH);
    m->s1 = yc_strdup(a->agent);
    m->i1 = a->state;
    m->s2 = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_emit(m);
}

static void fail(auth *a, const char *why) {
    a->state = YC_AUTH_ERROR;
    free(a->url); a->url = NULL;
    free(a->user_code); a->user_code = NULL;
    a->needs_code = false;
    yc_replace(&a->error, why);
    a->started = 0;
    emit(a);
}

/* ---- Claude Code: auth status / logout on the pool, auth login as a child ---- */

typedef struct { char *agent; char **argv; char *home; char *out; int rc; bool logout; } run_job;

static void run_work(void *u) {
    run_job *j = u;
    char *env[2] = { j->home ? yc_printf("CLAUDE_CONFIG_DIR=%s", j->home) : NULL, NULL };
    j->rc = yc_run(NULL, j->argv, env[0] ? env : NULL, &j->out, 1u << 20);
    free(env[0]);
}

static void claude_status(const yc_agent *ag);

static void run_after(void *u, bool ran) {
    run_job *j = u;
    auth *a = find(j->agent, false);
    const yc_agent *ag = yc_agent_find(j->agent);
    if (a && ran && j->logout && ag) claude_status(ag);   /* logged out: what it says now */
    else if (a && ran) {
        yyjson_doc *d = j->out ? yyjson_read(j->out, strlen(j->out), 0) : NULL;
        yyjson_val *r = yyjson_doc_get_root(d);
        if (!yyjson_is_obj(r)) fail(a, j->out && *j->out ? j->out : YC_T("core-auth-no-status"));
        else {
            if (!a->rpc) clear_fields(a);   /* a login under way keeps its link */
            bool in = yyjson_get_bool(yyjson_obj_get(r, "loggedIn"));
            a->state = a->rpc ? YC_AUTH_WAITING : in ? YC_AUTH_IN : YC_AUTH_OUT;
            yc_replace(&a->email, yc_jstr(r, "email"));
            yc_replace(&a->plan, yc_jstr(r, "subscriptionType") ? yc_jstr(r, "subscriptionType") : yc_jstr(r, "planTier"));
            yc_replace(&a->method, yc_jstr(r, "authMethod"));
            yc_replace(&a->expires, yc_jstr(r, "loginExpiresAt"));
            emit(a);
        }
        yyjson_doc_free(d);
    }
    yc_argv_free(j->argv);
    free(j->agent); free(j->home); free(j->out);
    free(j);
}

static void claude_run(const yc_agent *ag, const char *const *more, bool logout) {
    char *err = NULL;
    char **base = yc_agent_argv(ag, &err);
    auth *a = find(ag->id, true);
    if (!base) { if (a) fail(a, err); free(err); return; }
    int n = 0;
    while (base[n]) n++;
    char **argv = calloc((size_t)n + 6, sizeof(char *));
    if (!argv) abort();
    for (int i = 0; i < n; i++) argv[i] = base[i];
    free(base);
    for (int k = 0; more[k]; k++) argv[n++] = yc_strdup(more[k]);
    run_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->agent = yc_strdup(ag->id);
    j->argv = argv;
    j->home = yc_strdup(ag->home);
    j->logout = logout;
    char key[160];
    yc_snprintf(key, sizeof key, "auth:%s", ag->id);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .key = logout ? NULL : key, .seconds = STATUS_SECONDS }, run_work, run_after, j);
}

static void claude_status(const yc_agent *ag) {
    static const char *const more[] = { "auth", "status", "--json", NULL };
    claude_run(ag, more, false);
}

/* its output: the link it prints for when the browser did not open ("visit: <url>"), and whether it asks for a code */
static void claude_raw(yc_rpc *r, const char *data, size_t n, void *u) {
    (void)r;
    auth *a = u;
    if (!a) return;   /* let go of (cancelled) */
    if (a->out.len + n > LOGIN_OUT_MAX) return;
    yc_buf_append(&a->out, data, n);
    const char *text = a->out.p;
    const char *v = strstr(text, "visit: ");
    bool changed = false;
    if (v) {
        v += 7;
        size_t len = strcspn(v, " \r\n\t");
        if (len && (v[len] || len > 20) && (!a->url || strncmp(a->url, v, len) || a->url[len])) {
            free(a->url);
            a->url = yc_strndup(v, len);
            changed = true;
        }
    }
    if (!a->needs_code && strstr(text, "Paste code")) { a->needs_code = true; changed = true; }
    if (changed) { a->state = YC_AUTH_WAITING; emit(a); }
}

static bool has(const char *s, size_t n, const char *what) {   /* what in s[0..n) (memmem is not everywhere) */
    size_t w = strlen(what);
    for (size_t i = 0; i + w <= n; i++) if (!memcmp(s + i, what, w)) return true;
    return false;
}

static void claude_exit(yc_rpc *r, int64_t status, const char *tail, void *u) {
    (void)r;
    auth *a = u;
    if (!a) return;   /* let go of: a new login or a cancel took its place */
    a->rpc = NULL;
    a->started = 0;
    const yc_agent *ag = yc_agent_find(a->agent);
    if (status == 0 && ag) { free(a->url); a->url = NULL; a->needs_code = false; claude_status(ag); }
    else {
        /* why: its last line that is not the link or the prompt, else stderr's */
        char why[400] = "";
        for (const char *line = a->out.p ? a->out.p : ""; *line;) {
            size_t len = strcspn(line, "\n");
            if (len && !has(line, len, "visit:") && !has(line, len, "Paste code") && !has(line, len, "Opening browser"))
                yc_snprintf(why, sizeof why, "%.*s", (int)(len > 380 ? 380 : len), line);
            line += len + (line[len] == '\n');
        }
        fail(a, why[0] ? why : tail && *tail ? tail : YC_T("core-auth-ended"));
    }
    yc_buf_free(&a->out);
}

static const yc_rpc_handlers CLAUDE_LOGIN = { NULL, claude_exit, claude_raw };

static void claude_login(auth *a, const yc_agent *ag, const char *method) {
    char *err = NULL;
    char **base = yc_agent_argv(ag, &err);
    char **env = base ? yc_agent_env(ag, NULL, &err) : NULL;
    if (!base || !env) { fail(a, err ? err : "?"); free(err); yc_argv_free(base); yc_env_free_list(env); return; }
    int n = 0;
    while (base[n]) n++;
    char *argv[16];
    int k = 0;
    for (int i = 0; i < n && k < 10; i++) argv[k++] = base[i];
    argv[k++] = "auth";
    argv[k++] = "login";
    if (method && !strcmp(method, "console")) argv[k++] = "--console";
    else if (method && !strcmp(method, "sso")) argv[k++] = "--sso";
    else argv[k++] = "--claudeai";
    argv[k] = NULL;
    clear_fields(a);
    yc_buf_free(&a->out);
    a->rpc = yc_rpc_spawn(&CORE.loop, argv, NULL, env, &CLAUDE_LOGIN, a, &err);
    yc_env_free_list(env);
    yc_argv_free(base);
    if (!a->rpc) { fail(a, err ? err : "?"); free(err); return; }
    a->state = YC_AUTH_WAITING;
    a->started = yc_now();
    emit(a);
}

/* ---- Codex: its app-server for the while ---- */

static void cx_request(auth *a, int64_t *id, const char *method, const char *const *kv) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d);
    for (int k = 0; kv && kv[k]; k += 2) yyjson_mut_obj_add_strcpy(d, p, kv[k], kv[k + 1]);
    *id = yc_rpc_request(a->rpc, method, d, p);
}

static void cx_read(auth *a) { cx_request(a, &a->read_id, "account/read", NULL); }

static void cx_message(yc_rpc *r, yyjson_val *msg, void *u) {
    (void)r;
    auth *a = u;
    if (!a) return;
    const char *method = yc_jstr(msg, "method");
    if (method && !strcmp(method, "account/login/completed")) {   /* the browser's part done */
        yyjson_val *p = yyjson_obj_get(msg, "params");
        if (yyjson_get_bool(yyjson_obj_get(p, "success"))) cx_read(a);
        else fail(a, yc_jstr(p, "error") ? yc_jstr(p, "error") : YC_T("core-auth-ended"));
        return;
    }
    yyjson_val *idv = yyjson_obj_get(msg, "id");
    if (!idv || method) return;   /* a request or another notification: not ours */
    int64_t id = yyjson_get_sint(idv);
    yyjson_val *res = yyjson_obj_get(msg, "result"), *err = yyjson_obj_get(msg, "error");
    if (err) {
        fail(a, yc_jstr(err, "message") ? yc_jstr(err, "message") : "?");
        if (a->rpc) yc_rpc_kill(a->rpc);
        return;
    }
    if (id == a->init_id) {
        yc_rpc_notify(a->rpc, "initialized", yyjson_mut_doc_new(NULL), NULL);
        if (a->cx_op == CX_LOGIN) {
            const char *kv[] = { "type", a->cx_method, a->cx_key ? "apiKey" : NULL, a->cx_key, NULL };
            cx_request(a, &a->login_id, "account/login/start", kv);
        } else if (a->cx_op == CX_LOGOUT) cx_request(a, &a->logout_id, "account/logout", NULL);
        else cx_read(a);
    } else if (id == a->login_id) {
        free(a->cx_key); a->cx_key = NULL;   /* handed over: not kept */
        const char *type = yc_jstr(res, "type");
        yc_replace(&a->login_ref, yc_jstr(res, "loginId"));
        if (type && !strcmp(type, "chatgpt")) { yc_replace(&a->url, yc_jstr(res, "authUrl")); a->state = YC_AUTH_WAITING; emit(a); }
        else if (type && !strcmp(type, "chatgptDeviceCode")) {
            yc_replace(&a->url, yc_jstr(res, "verificationUrl"));
            yc_replace(&a->user_code, yc_jstr(res, "userCode"));
            a->state = YC_AUTH_WAITING;
            emit(a);
        } else cx_read(a);   /* an API key: done at once */
    } else if (id == a->logout_id) cx_read(a);
    else if (id == a->read_id) {
        yyjson_val *acc = yyjson_obj_get(res, "account");
        clear_fields(a);
        a->started = 0;
        a->state = yyjson_is_obj(acc) ? YC_AUTH_IN : YC_AUTH_OUT;
        yc_replace(&a->method, yc_jstr(acc, "type"));
        yc_replace(&a->email, yc_jstr(acc, "email"));
        yc_replace(&a->plan, yc_jstr(acc, "planType"));
        emit(a);
        if (a->rpc) yc_rpc_kill(a->rpc);   /* done with it */
    }
}

static void cx_exit(yc_rpc *r, int64_t status, const char *tail, void *u) {
    (void)r; (void)status;
    auth *a = u;
    if (!a) return;
    a->rpc = NULL;
    free(a->cx_key); a->cx_key = NULL;
    if (a->state == YC_AUTH_WAITING || a->state == YC_AUTH_CHECKING) fail(a, tail && *tail ? tail : YC_T("core-auth-ended"));
}

static const yc_rpc_handlers CODEX_AUTH = { cx_message, cx_exit, NULL };

static void codex_start(auth *a, const yc_agent *ag, int op, const char *method, const char *key) {
    if (a->rpc) { yc_rpc_set_user(a->rpc, NULL); yc_rpc_kill(a->rpc); a->rpc = NULL; }   /* one at a time: the last asked */
    char *err = NULL;
    char **argv = yc_agent_argv(ag, &err);
    char **env = argv ? yc_agent_env(ag, NULL, &err) : NULL;
    if (!argv || !env) { fail(a, err ? err : "?"); free(err); yc_argv_free(argv); yc_env_free_list(env); return; }
    a->cx_op = op;
    yc_replace(&a->cx_method, method ? method : "chatgpt");
    free(a->cx_key);
    a->cx_key = yc_strdup(key);
    a->rpc = yc_rpc_spawn(&CORE.loop, argv, NULL, env, &CODEX_AUTH, a, &err);
    yc_env_free_list(env);
    yc_argv_free(argv);
    if (!a->rpc) { fail(a, err ? err : "?"); free(err); return; }
    yc_rpc_set_bare(a->rpc, true);
    if (op == CX_LOGIN) a->started = yc_now();
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d), *info = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, info, "name", "ycode");
    yyjson_mut_obj_add_str(d, info, "title", "YCode");   /* (the name stays ycode: an identifier) */
    yyjson_mut_obj_add_str(d, info, "version", "0.2.0");
    yyjson_mut_obj_add_val(d, p, "clientInfo", info);
    a->init_id = yc_rpc_request(a->rpc, "initialize", d, p);
    a->state = op == CX_LOGIN ? YC_AUTH_WAITING : YC_AUTH_CHECKING;
    if (op == CX_LOGIN) clear_fields(a);
    emit(a);
}

/* ---- Codex: the address a ChatGPT sign-in ended on, when the browser could not reach codex's local server (another
 * machine's browser, a page that did not load): fetched here, on this machine, it finishes the login as the redirect
 * would have (account/login/completed comes as usual). Only this computer's addresses, with a code in them. ---- */

typedef struct { char *agent, *url, *cfg, *err; int code; } callback_job;

static bool local_callback(const char *url) {
    static const char *const OK[] = { "http://localhost:", "http://127.0.0.1:", "http://[::1]:" };
    bool local = false;
    for (size_t i = 0; i < sizeof OK / sizeof OK[0]; i++) local |= !strncmp(url, OK[i], strlen(OK[i]));
    return local && strstr(url, "code=") && strlen(url) < 4096 && !strpbrk(url, " \t\r\n\"");
}

static void callback_work(void *u) {
    callback_job *j = u;
    char *out = NULL;
    size_t body = 0;
    j->code = yc_curl_get(j->cfg, j->url, NULL, &out, &body, &j->err);
    free(out);
}

static void callback_after(void *u, bool ran) {
    callback_job *j = u;
    auth *a = find(j->agent, false);
    if (a && ran && (j->code < 200 || j->code >= 400) && a->state == YC_AUTH_WAITING) {   /* still waiting: why, under it */
        char *why = j->err ? yc_strdup(j->err) : yc_printf("HTTP %d", j->code);
        yc_replace(&a->error, why);
        free(why);
        emit(a);
    }
    free(j->agent); free(j->url); free(j->cfg); free(j->err);
    free(j);
}

static void codex_callback(auth *a, const char *url) {
    if (!local_callback(url)) { yc_replace(&a->error, YC_T("core-auth-callback-bad")); emit(a); return; }
    free(a->error); a->error = NULL;
    callback_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    static unsigned n;
    j->agent = yc_strdup(a->agent);
    j->url = yc_strdup(url);
    j->cfg = yc_printf("%s/curl-%u-cb%u.cfg", CORE.data_dir, (unsigned)uv_os_getpid(), ++n);   /* swept at start (providers.c) */
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .seconds = 20 }, callback_work, callback_after, j);
}

/* ---- the deadline, the command ---- */

static void on_deadline(uv_timer_t *t) {
    (void)t;
    double now = yc_now();
    for (int i = 0; i < AUTHS; i++)
        if (A[i].rpc && A[i].started && now - A[i].started > LOGIN_SECONDS) { yc_rpc_kill(A[i].rpc); }   /* its exit says it ended */
}

void yc_agent_auth(const char *agent, int op, const char *arg, const char *key) {
    const yc_agent *ag = agent ? yc_agent_find(agent) : NULL;
    if (!ag || ag->url || (ag->driver != &YC_DRIVER_CLAUDE && ag->driver != &YC_DRIVER_CODEX)) return;   /* a subscription's CLI only */
    auth *a = find(ag->id, true);
    if (!a) return;
    a->codex = ag->driver == &YC_DRIVER_CODEX;
    if (!timer_on) { uv_timer_init(&CORE.loop, &deadline_timer); uv_timer_start(&deadline_timer, on_deadline, 30000, 30000); uv_unref((uv_handle_t *)&deadline_timer); timer_on = true; }
    switch (op) {
    case OP_STATUS:
        if (a->rpc) { emit(a); return; }   /* a login under way: its state as it is */
        if (a->state == YC_AUTH_UNKNOWN) { a->state = YC_AUTH_CHECKING; emit(a); }
        if (a->codex) codex_start(a, ag, CX_READ, NULL, NULL); else claude_status(ag);
        break;
    case OP_LOGIN:
        if (a->codex) codex_start(a, ag, CX_LOGIN, arg && *arg ? arg : "chatgpt", key);
        else {
            if (a->rpc) { yc_rpc_set_user(a->rpc, NULL); yc_rpc_kill(a->rpc); a->rpc = NULL; }   /* the new one in its place */
            claude_login(a, ag, arg);
        }
        break;
    case OP_CODE:   /* what the sign-in page gave: Claude's code (for its prompt), the address a Codex sign-in ended on */
        if (!a->rpc || !arg || !*arg) break;
        if (a->codex) codex_callback(a, arg);
        else { char *line = yc_printf("%s\n", arg); yc_rpc_write_raw(a->rpc, line); free(line); }
        break;
    case OP_CANCEL:
        if (a->rpc && a->codex && a->login_ref) { const char *kv[] = { "loginId", a->login_ref, NULL }; int64_t id; cx_request(a, &id, "account/login/cancel", kv); }
        if (a->rpc) { yc_rpc_set_user(a->rpc, NULL); yc_rpc_kill(a->rpc); a->rpc = NULL; }
        a->started = 0;
        clear_fields(a);
        a->state = YC_AUTH_UNKNOWN;
        if (a->codex) codex_start(a, ag, CX_READ, NULL, NULL); else claude_status(ag);
        break;
    case OP_LOGOUT:
        if (a->codex) codex_start(a, ag, CX_LOGOUT, NULL, NULL);
        else { static const char *const more[] = { "auth", "logout", NULL }; a->state = YC_AUTH_CHECKING; emit(a); claude_run(ag, more, true); }
        break;
    }
}
