/* A CLI's own account asked for its plan's windows (docs/design/product/usage.md Q7, batch 13 step 4), the CLI's own way,
 * never with its credentials (CLAUDE.md: ycode does not touch the CLIs' logins):
 *   Claude Code  stream-json, initialize then the control request get_usage (skip_behaviors): answered with no turn
 *   Codex        app-server, initialize then account/rateLimits/read
 *   agy          `agy -p /usage --output-format json`: a slash command run by the CLI itself, no turn. An account of it:
 *                `agy usage --json`, the same answer; signed out it says so at once, where -p would start a sign-in
 *   omp          `omp usage --json`: each account omp is logged in to
 * Claude and Codex keep stdin open until they answer: a child on the loop (acp.c's transport, its deadline); agy and omp
 * print and end: a command on the pool. Each is the agent's own command, environment and config folder (yc_agent_argv,
 * yc_agent_env). At most QCLI_RUNNING at once; each ends when answered (its process group with it).
 * The guard: an answer that says it cost something (get_usage's session cost, agy's turns or tokens) is refused with
 * "spent:" and that way is not used again (quota.c). */
#include "core/core_internal.h"
#include "core/usage/usage.h"
#include "core/usage/qparse.h"
#include "core/usage/qcli.h"
#include "rpc/acp.h"
#include "core/lanes.h"
#include "core/agent/isocheck.h"
#include "core/agent/isolate.h"
#include "os/proc.h"
#include "os/env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define QCLI_RUNNING 2        /* CLIs asked at once */
#define QCLI_SECONDS 30.0     /* each one's answer owed within this */
#define QCLI_OUT_MAX (1u << 20)

typedef struct qjob {
    char *agent;
    int cli;
    yc_qcli_done done;
    ya_rpc *rpc;
    int64_t init_id, read_id;
    bool answered;
    bool timing;          /* its deadline's timer is open (a child's): freed when that has closed */
    uv_timer_t timer;
    struct qjob *next;
} qjob;

static qjob *running;
static int nrunning;
static bool stopping;

static const char *base_name(const char *cmd) {
    const char *s = cmd ? strrchr(cmd, '/') : NULL;
    const char *b = s ? s + 1 : cmd;
    const char *w = b ? strrchr(b, '\\') : NULL;
    return w ? w + 1 : b;
}

int yc_qcli_kind(const yc_agent *a) {
    if (!a || a->url) return YC_QCLI_NONE;   /* a provider: its API (quota.c) */
    if (a->quota) {   /* agents.json can say which (a CLI at a path of its own, the tests' mocks) */
        yyjson_doc *d = yyjson_read(a->quota, strlen(a->quota), 0);
        const char *c = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "cli"));
        int k = !c ? -1 : !strcmp(c, "claude") ? YC_QCLI_CLAUDE : !strcmp(c, "codex") ? YC_QCLI_CODEX : !strcmp(c, "agy") ? YC_QCLI_AGY
              : !strcmp(c, "omp") ? YC_QCLI_OMP : YC_QCLI_NONE;
        yyjson_doc_free(d);
        if (k >= 0) return k;
    }
    const char *st = getenv("YCODE_SELFTEST");   /* the self tests never ask the person's own CLIs: only the mocks that say so */
    if (st && *st && !getenv("YCODE_QUOTA_REAL")) return YC_QCLI_NONE;   /* (YCODE_QUOTA_REAL: by hand, docs/testing.md) */
    const char *cli = a->iso ? a->iso->cli : "";
    if (!strcmp(cli, "claude")) return YC_QCLI_CLAUDE;
    if (!strcmp(cli, "codex")) return YC_QCLI_CODEX;
    if (!strcmp(cli, "agy")) return YC_QCLI_AGY;
    const char *b = base_name(a->cmd);
    if (b && (!strcmp(b, "omp") || !strcmp(b, "omp.exe"))) return YC_QCLI_OMP;
    return YC_QCLI_NONE;
}

static void finish(qjob *j, char *body, const char *kind, char *text) {
    if (j->answered) { free(body); free(text); return; }
    j->answered = true;
    j->done(j->agent, body, kind, text);
}

static void job_free_now(qjob *j) {
    free(j->agent);
    free(j);
}

static void timer_closed(uv_handle_t *h) { job_free_now(h->data); }

static void job_free(qjob *j) {   /* off the running list; freed now, or when its timer has closed */
    for (qjob **p = &running; *p; p = &(*p)->next) if (*p == j) { *p = j->next; break; }
    nrunning--;
    if (j->timing) { uv_timer_stop(&j->timer); uv_close((uv_handle_t *)&j->timer, timer_closed); }
    else job_free_now(j);
}

static void on_deadline(uv_timer_t *t) {   /* no answer in QCLI_SECONDS: ended (its exit frees the job) */
    qjob *j = t->data;
    finish(j, NULL, "transient", yb_printf("no answer in %.0f s", QCLI_SECONDS));
    if (j->rpc) ya_rpc_kill(j->rpc);
}

/* an answer's text: its shape, or why not ("api:", "spent:": lasting) */
static void take(qjob *j, const char *text, size_t n) {
    char *why = NULL;
    char *body = yc_quota_from_cli(j->cli, text, n, &why);
    if (body) { free(why); finish(j, body, NULL, NULL); return; }
    bool lasting = why && (!strncmp(why, "api:", 4) || !strncmp(why, "spent:", 6));
    finish(j, NULL, lasting ? (!strncmp(why, "api:", 4) ? "api" : "spent") : "shape", why);
}

/* ---- Claude Code, Codex: a child on the loop ---- */

static void control(ya_rpc *r, const char *id, const char *subtype, bool skip) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *req = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, root, "type", "control_request");
    yyjson_mut_obj_add_str(d, root, "request_id", id);
    yyjson_mut_obj_add_str(d, req, "subtype", subtype);
    if (skip) yyjson_mut_obj_add_bool(d, req, "skip_behaviors", true);   /* not the scan of seven days of transcripts */
    yyjson_mut_obj_add_val(d, root, "request", req);
    yyjson_mut_doc_set_root(d, root);
    ya_rpc_send(r, d);
}

static void on_message(ya_rpc *r, yyjson_val *msg, void *u) {
    qjob *j = u;
    if (!j || j->answered) return;
    if (j->cli == YC_QCLI_CLAUDE) {
        const char *type = ya_jstr(msg, "type");
        yyjson_val *resp = yyjson_obj_get(msg, "response");
        const char *id = ya_jstr(resp, "request_id"), *sub = ya_jstr(resp, "subtype");
        if (!type || strcmp(type, "control_response") || !id || strcmp(id, "yq_usage")) return;
        if (sub && !strcmp(sub, "success")) {
            size_t n = 0;
            char *text = yyjson_val_write(yyjson_obj_get(resp, "response"), 0, &n);
            take(j, text, n);
            free(text);
        } else {
            const char *e = ya_jstr(resp, "error");
            finish(j, NULL, "unsupported", yb_strdup(e ? e : "get_usage was refused"));   /* (an older Claude Code) */
        }
        ya_rpc_kill(r);
        return;
    }
    yyjson_val *id = yyjson_obj_get(msg, "id");   /* Codex */
    if (!yyjson_is_int(id)) return;
    int64_t n = yyjson_get_sint(id);
    yyjson_val *err = yyjson_obj_get(msg, "error");
    if (n == j->init_id) {
        if (err) { finish(j, NULL, "transient", yb_strdup(ya_jstr(err, "message") ? ya_jstr(err, "message") : "initialize failed")); ya_rpc_kill(r); return; }
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        ya_rpc_notify(r, "initialized", d, NULL);
        yyjson_mut_doc *d2 = yyjson_mut_doc_new(NULL);
        j->read_id = ya_rpc_request_by(r, "account/rateLimits/read", d2, NULL, QCLI_SECONDS);
    } else if (n == j->read_id) {
        if (err) {   /* an API key's login has no windows ("chatgpt authentication required") */
            const char *m = ya_jstr(err, "message");
            bool api = m && strstr(m, "authentication required");
            finish(j, NULL, api ? "api" : "transient", yb_strdup(m ? m : "account/rateLimits/read failed"));
        } else {
            size_t len = 0;
            char *text = yyjson_val_write(yyjson_obj_get(msg, "result"), 0, &len);
            take(j, text, len);
            free(text);
        }
        ya_rpc_kill(r);
    }
}

static void on_exit_cb(ya_rpc *r, int64_t status, const char *tail, void *u) {
    (void)r;
    qjob *j = u;
    if (!j) return;
    if (!j->answered) {
        char *text = yb_printf("ended (%lld) before it answered%s%.*s", (long long)status, tail && *tail ? ": " : "", tail ? (int)yb_utf8_cut(tail, strlen(tail), 300) : 0, tail ? tail : "");
        finish(j, NULL, "transient", text);
    }
    job_free(j);
}

static const ya_rpc_handlers HANDLERS = { on_message, on_exit_cb, NULL };

static bool spawn_rpc(qjob *j, const yc_agent *a) {
    char *err = NULL;
    char **base = yc_agent_argv(a, &err);
    if (!base) { finish(j, NULL, "unsupported", err ? err : yb_strdup("no command")); return false; }
    char *argv[24];
    int n = 0;
    for (int i = 0; base[i] && n < 16; i++) argv[n++] = base[i];
    if (j->cli == YC_QCLI_CLAUDE) {
        argv[n++] = "--output-format=stream-json";
        argv[n++] = "--input-format=stream-json";
        argv[n++] = "--verbose";
        argv[n++] = "--setting-sources=";   /* (none of the person's hooks run for a question about the plan) */
    }
    argv[n] = NULL;
    char *extra[] = { "CLAUDE_CODE_ENTRYPOINT=ycode", "YCODE_QUOTA_RUN=1", NULL };   /* (the tests' mocks tell it from a session) */
    char **env = yc_agent_env(a, extra, &err);
    j->rpc = env ? ya_rpc_spawn(&CORE.loop, argv, yb_home_dir(), env, &HANDLERS, j, &err) : NULL;
    yb_env_free_list(env);
    yc_argv_free(base);
    if (!j->rpc) { finish(j, NULL, "transient", err ? err : yb_strdup("could not start")); return false; }
    free(err);
    uv_timer_init(&CORE.loop, &j->timer);
    j->timer.data = j;
    j->timing = true;
    uv_timer_start(&j->timer, on_deadline, (uint64_t)(QCLI_SECONDS * 1000), 0);
    if (j->cli == YC_QCLI_CLAUDE) {
        control(j->rpc, "yq_init", "initialize", false);
        control(j->rpc, "yq_usage", "get_usage", true);
    } else {
        ya_rpc_set_bare(j->rpc, true);
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *p = yyjson_mut_obj(d), *info = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, info, "name", "ycode");
        yyjson_mut_obj_add_str(d, info, "title", "YCode");   /* (the name stays ycode: an identifier) */
        yyjson_mut_obj_add_str(d, info, "version", "0.2.0");
        yyjson_mut_obj_add_val(d, p, "clientInfo", info);
        j->init_id = ya_rpc_request_by(j->rpc, "initialize", d, p, QCLI_SECONDS);
    }
    return true;
}

/* ---- agy, omp: a command on the pool ---- */

typedef struct { qjob *j; char **argv; char **env; char *out; int rc; } cmd_job;

static void cmd_work(void *u) {
    cmd_job *c = u;
    c->rc = yb_run(yb_home_dir(), c->argv, c->env, &c->out, QCLI_OUT_MAX);
}

static void cmd_after(void *u, bool ran) {
    cmd_job *c = u;
    if (!ran) finish(c->j, NULL, "transient", yb_strdup("stopped"));
    else if (c->out && *c->out) take(c->j, c->out, strlen(c->out));
    else finish(c->j, NULL, "transient", yb_printf("no answer (%d)", c->rc));
    job_free(c->j);
    yc_argv_free(c->argv);
    yb_env_free_list(c->env);
    free(c->out);
    free(c);
}

static bool run_cmd(qjob *j, const yc_agent *a) {
    char *err = NULL;
    static const char *const AGY_ACCOUNT[] = { "usage", "--json", NULL };
    static const char *const AGY[] = { "-p", "/usage", "--output-format", "json", "--print-timeout", "30s", NULL };
    static const char *const OMP[] = { "usage", "--json", NULL };
    char **argv = yc_agent_command(a, j->cli == YC_QCLI_AGY ? a->home ? AGY_ACCOUNT : AGY : OMP, &err);
    if (!argv) { finish(j, NULL, "unsupported", err ? err : yb_strdup("no command")); return false; }
    char **env = yc_agent_command_env(a, true, &err);   /* (yb_run adds it over the login shell's) */
    if (!env) { yc_argv_free(argv); finish(j, NULL, "transient", err ? err : yb_strdup("no environment")); return false; }
    cmd_job *c = calloc(1, sizeof *c);
    if (!c) abort();
    c->j = j;
    c->argv = argv;
    c->env = env;
    free(err);
    char key[160];
    yb_snprintf(key, sizeof key, "qcli:%s", j->agent);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_NET, .prio = YC_PRIO_BACKGROUND, .key = key, .seconds = QCLI_SECONDS + 5 }, cmd_work, cmd_after, c);
    return true;
}

static void ask_now(void *u) {   /* (AC4: once it is known whether its CLI keeps accounts apart) */
    qjob *j = u;
    const yc_agent *a = yc_agent_find(j->agent);
    if (!a) finish(j, NULL, "transient", yb_strdup("gone"));
    bool ok = a && (j->cli == YC_QCLI_CLAUDE || j->cli == YC_QCLI_CODEX ? spawn_rpc(j, a) : run_cmd(j, a));
    if (!ok) job_free(j);   /* (done was called) */
}

bool yc_qcli_ask(const yc_agent *a, yc_qcli_done done) {
    int cli = yc_qcli_kind(a);
    if (cli == YC_QCLI_NONE || stopping || nrunning >= QCLI_RUNNING) return false;
    qjob *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->agent = yb_strdup(a->id);
    j->cli = cli;
    j->done = done;
    j->next = running;
    running = j;
    nrunning++;
    if (!a->home || !yc_isocheck_hold(a, ask_now, j)) ask_now(j);
    return true;
}

void yc_qcli_stop(void) {
    stopping = true;
    for (qjob *j = running; j; j = j->next) if (j->rpc) ya_rpc_kill(j->rpc);
}
