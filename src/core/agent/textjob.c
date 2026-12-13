/* Text jobs: an installed agent's CLI asked once, its answer streamed, nothing kept by the CLI
 * (docs/design/agent/translation.md TR2). No thread, no driver, no items: a prompt in, text out.
 *
 *   Claude Code  -p, stream-json both ways, --no-session-persistence, no tools (--tools=), no MCP, no settings (no hooks,
 *                no CLAUDE.md), its system prompt replaced: one user message, text_delta events, then result
 *   Codex        app-server: initialize, thread/start {ephemeral, baseInstructions, read-only, never asks}, turn/start;
 *                item/agentMessage/delta, then turn/completed. Its shell cannot be taken away: the sandbox is read-only,
 *                it is never asked to approve (every request of the server's is declined) and its folder is empty
 *   "api:<id>"   no CLI (api-client.md AP8): the endpoint asked directly through core/llm (a provider profile's, or one of
 *                the direct list): Chat Completions or Messages, streamed, reasoning off; its usage into usage.db
 *
 * Every job runs in <data dir>/agents/<folder> (an empty folder of ycode's). Children on the loop (acp.c's transport) with
 * a deadline each; at most YC_TEXTJOB_RUNNING CLI ones and YC_TEXTJOB_RUNNING_HTTP direct ones at once (each its own count:
 * a direct one never waits behind a CLI one), YC_TEXTJOB_QUEUE waiting; a cancel ends its process group and its
 * callback is not called again. Loop thread only. */
#include "core/core_internal.h"
#include "core/agent/acp.h"
#include "core/llm/llm.h"
#include "core/usage/usage.h"
#include "os/env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

typedef struct tjob {
    uint64_t id;
    char *agent, *model, *effort, *system, *prompt, *folder;
    size_t max_out;
    yc_textjob_fn fn;
    void *u;
    int cli;                     /* TJ_CLAUDE, TJ_CODEX, TJ_HTTP */
    bool urgent;                 /* yc_textjob_req's: waits ahead of the ones that are not */
    uint64_t llm;                /* TJ_HTTP: its request (core/llm) */
    yc_rpc *rpc;
    int64_t init_id, thread_id_req, turn_id_req;
    char *thread;                /* Codex: its thread's id */
    yc_buf text;                 /* what came so far (deltas) */
    uint64_t usage_in, usage_out;   /* Codex: its turn's last request's tokens (each update replaces them) */
    bool ended;                  /* fn told it ended (or it was cancelled): nothing more goes to fn */
    bool cut;                    /* past max_out: the rest not taken */
    bool timing;
    uv_timer_t timer;
    struct tjob *next;
} tjob;

enum { TJ_CLAUDE, TJ_CODEX, TJ_HTTP };

static tjob *running, *waiting;
static int nrunning, nrunning_http, nwaiting;   /* nrunning: all running; nrunning_http: of them TJ_HTTP */
static uint64_t next_id;
static bool stopping;
static yc_textjob_stats ST;

void yc_textjob_get_stats(yc_textjob_stats *out) { *out = ST; out->running = nrunning; out->running_http = nrunning_http; out->waiting = nwaiting; }

static void job_free_now(tjob *j) {
    free(j->agent); free(j->model); free(j->effort); free(j->system); free(j->prompt); free(j->folder); free(j->thread);
    yc_buf_free(&j->text);
    free(j);
}

static void timer_closed(uv_handle_t *h) { job_free_now(h->data); }

static void start_next(void);

/* off the running list; freed now, or once its timer has closed. The next waiting one starts */
static void job_release(tjob *j) {
    for (tjob **p = &running; *p; p = &(*p)->next) if (*p == j) { *p = j->next; nrunning--; if (j->cli == TJ_HTTP) nrunning_http--; break; }
    if (j->timing) { j->timing = false; uv_timer_stop(&j->timer); uv_close((uv_handle_t *)&j->timer, timer_closed); }
    else job_free_now(j);
    start_next();
}

static void finish(tjob *j, int what, const char *text, size_t n) {
    if (j->ended) return;
    j->ended = true;
    if (what == YC_TEXTJOB_DONE) ST.done++;
    else ST.failed++;
    j->fn(j->u, what, text, n, j->cut);
}

static void fail_with(tjob *j, const char *why) { finish(j, YC_TEXTJOB_FAILED, why, why ? strlen(why) : 0); }

static void take_delta(tjob *j, const char *s, size_t n) {
    if (j->ended || !n) return;
    if (j->text.len + n > j->max_out) {   /* past the limit: what fits (at a character), then ended as it is */
        n = yc_utf8_cut(s, n, j->max_out > j->text.len ? j->max_out - j->text.len : 0);
        j->cut = true;
    }
    if (n) {
        yc_buf_append(&j->text, s, n);
        ST.bytes_out += n;
        j->fn(j->u, YC_TEXTJOB_DELTA, s, n, false);
    }
    if (j->cut) {
        finish(j, YC_TEXTJOB_DONE, j->text.p ? j->text.p : "", j->text.len);
        if (j->rpc) yc_rpc_kill(j->rpc);
    }
}

/* the end: the text that streamed, else the one the result carries (a CLI that sent no deltas) */
static void take_end(tjob *j, const char *result, size_t n) {
    if (j->ended) return;
    if (!j->text.len && result && n) take_delta(j, result, n);
    if (j->ended) return;
    if (!j->text.len) { fail_with(j, YC_T("core-text-empty")); return; }
    finish(j, YC_TEXTJOB_DONE, j->text.p, j->text.len);
}

/* ---- on the loop ---- */

static void codex_turn(tjob *j) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d), *input = yyjson_mut_arr(d), *part = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, p, "threadId", j->thread);
    if (j->effort && *j->effort) yyjson_mut_obj_add_str(d, p, "effort", j->effort);
    yyjson_mut_obj_add_str(d, part, "type", "text");
    yyjson_mut_obj_add_str(d, part, "text", j->prompt);
    yyjson_mut_arr_append(input, part);
    yyjson_mut_obj_add_val(d, p, "input", input);
    j->turn_id_req = yc_rpc_request_by(j->rpc, "turn/start", d, p, YC_TEXTJOB_SECONDS);
}

static void codex_thread(tjob *j) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *p = yyjson_mut_obj(d), *cfg = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, p, "cwd", j->folder);
    yyjson_mut_obj_add_bool(d, p, "ephemeral", true);
    if (j->model && *j->model) yyjson_mut_obj_add_str(d, p, "model", j->model);
    yyjson_mut_obj_add_str(d, p, "sandbox", "read-only");
    yyjson_mut_obj_add_str(d, p, "approvalPolicy", "never");
    yyjson_mut_obj_add_str(d, p, "baseInstructions", j->system);
    yyjson_mut_obj_add_str(d, p, "developerInstructions", "");
    /* what the session reads besides: no AGENTS.md, no web search (the keys codex 0.172's config has; unknown ones it
     * ignores with a warning) */
    yyjson_mut_obj_add_int(d, cfg, "project_doc_max_bytes", 0);
    yyjson_mut_obj_add_str(d, cfg, "web_search", "disabled");
    yyjson_mut_obj_add_val(d, p, "config", cfg);
    j->thread_id_req = yc_rpc_request_by(j->rpc, "thread/start", d, p, YC_TEXTJOB_SECONDS);
}

static void on_message(yc_rpc *r, yyjson_val *msg, void *u) {
    tjob *j = u;
    if (!j || j->ended) return;
    const char *text = NULL;
    size_t n = 0;
    if (j->cli == TJ_CLAUDE) {
        int k = yc_textjob_claude_msg(msg, &text, &n);
        if (k == YC_TJ_DELTA) take_delta(j, text, n);
        else if (k == YC_TJ_RESULT || k == YC_TJ_ERROR) {
            yyjson_val *us = yyjson_obj_get(msg, "usage");
            ST.tokens_in += (uint64_t)yyjson_get_uint(yyjson_obj_get(us, "input_tokens")) + (uint64_t)yyjson_get_uint(yyjson_obj_get(us, "cache_creation_input_tokens"))
                            + (uint64_t)yyjson_get_uint(yyjson_obj_get(us, "cache_read_input_tokens"));
            ST.tokens_out += (uint64_t)yyjson_get_uint(yyjson_obj_get(us, "output_tokens"));
            if (k == YC_TJ_RESULT) take_end(j, text, n);
            else { char *why = yc_strndup(text, yc_utf8_cut(text, n, 400)); fail_with(j, why); free(why); }
            yc_rpc_kill(r);
        }
        return;
    }
    /* Codex: answers to ours, the server's requests (all declined), notifications */
    yyjson_val *id = yyjson_obj_get(msg, "id");
    const char *method = yc_jstr(msg, "method");
    if (id && method) {   /* a request of the server's: an approval, a question; never wanted here */
        char *idj = yyjson_val_write(id, 0, NULL);
        yc_rpc_respond_error(r, idj ? idj : "0", -32601, "not supported");
        free(idj);
        return;
    }
    if (yyjson_is_int(id)) {
        int64_t rid = yyjson_get_sint(id);
        yyjson_val *err = yyjson_obj_get(msg, "error");
        if (err) {
            const char *m = yc_jstr(err, "message");
            fail_with(j, m ? m : "request failed");
            yc_rpc_kill(r);
            return;
        }
        if (rid == j->init_id) {
            yc_rpc_notify(r, "initialized", yyjson_mut_doc_new(NULL), NULL);
            codex_thread(j);
        } else if (rid == j->thread_id_req) {
            const char *tid = yc_jstr(yyjson_obj_get(yyjson_obj_get(msg, "result"), "thread"), "id");
            if (!tid) { fail_with(j, "thread/start gave no thread"); yc_rpc_kill(r); return; }
            j->thread = yc_strdup(tid);
            codex_turn(j);
        }
        return;
    }
    if (!method) return;
    if (!strcmp(method, "thread/tokenUsage/updated")) {
        yyjson_val *last = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(msg, "params"), "tokenUsage"), "last");
        if (last) {   /* (each update is the turn's last request: summed once, at the end) */
            j->usage_in = (uint64_t)yyjson_get_uint(yyjson_obj_get(last, "inputTokens"));
            j->usage_out = (uint64_t)yyjson_get_uint(yyjson_obj_get(last, "outputTokens"));
        }
        return;
    }
    int k = yc_textjob_codex_msg(msg, &text, &n);
    if (k == YC_TJ_DELTA) take_delta(j, text, n);
    else if (k == YC_TJ_RESULT) { if (!j->text.len) take_delta(j, text, n); }
    else if (k == YC_TJ_END || k == YC_TJ_ERROR) {
        ST.tokens_in += j->usage_in; ST.tokens_out += j->usage_out;
        if (k == YC_TJ_END) take_end(j, NULL, 0);
        else { char *why = yc_strndup(text, yc_utf8_cut(text, n, 400)); fail_with(j, why); free(why); }
        yc_rpc_kill(r);
    }
}

static void on_exit_cb(yc_rpc *r, int64_t status, const char *tail, void *u) {
    (void)r;
    tjob *j = u;
    if (!j) return;
    j->rpc = NULL;
    if (!j->ended) {   /* ended before it answered: its last words say why */
        size_t tn = tail ? strlen(tail) : 0;
        while (tn && (tail[tn - 1] == '\n' || tail[tn - 1] == '\r' || tail[tn - 1] == ' ')) tn--;
        size_t from = tn > 300 ? yc_utf8_ceil(tail, tn, tn - 300) : 0;
        char *why = tn ? yc_printf("%.*s", (int)(tn - from), tail + from) : yc_t("core-text-ended", NULL, NULL);
        (void)status;
        fail_with(j, why);
        free(why);
    }
    job_release(j);
}

static const yc_rpc_handlers HANDLERS = { on_message, on_exit_cb, NULL };

static void on_deadline(uv_timer_t *t) {
    tjob *j = t->data;
    ST.timeouts++;
    char *why = yc_t("core-text-timeout", NULL, NULL);
    fail_with(j, why);
    free(why);
    if (j->rpc) yc_rpc_kill(j->rpc);
}

/* ---- TJ_HTTP: asked directly (core/llm) ---- */

void yc_textjob_usage_direct(const char *agent, const char *model, uint64_t in, uint64_t out) {
    const yc_agent *a = yc_direct_resolve(agent);
    const char *id = a ? a->id : agent && !strncmp(agent, "api:", 4) ? agent + 4 : agent;
    yc_usage_add_direct(id, a ? a->provider : NULL, model, (int64_t)in, (int64_t)out);
}

static void on_llm(void *u, const yc_llm_event *e) {
    tjob *j = u;
    if (e->kind == YC_LLM_TEXT) take_delta(j, e->text, e->n);
    else if (e->kind == YC_LLM_USAGE) {
        if (e->in) j->usage_in = (uint64_t)e->in;
        if (e->out) j->usage_out = (uint64_t)e->out;
    } else if (e->kind == YC_LLM_DONE || e->kind == YC_LLM_ERROR) {
        j->llm = 0;
        if (e->kind == YC_LLM_DONE) take_end(j, NULL, 0);
        else {
            char *why = e->n ? yc_strndup(e->text, e->n) : NULL;
            fail_with(j, why ? why : YC_T("core-direct-failed"));
            free(why);
        }
        ST.tokens_in += j->usage_in;
        ST.tokens_out += j->usage_out;
        yc_textjob_usage_direct(j->agent, j->model, j->usage_in, j->usage_out);
        job_release(j);
    }
}

static void ask_direct(tjob *j) {
    const yc_agent *a = yc_direct_resolve(j->agent);
    char *missing = NULL;
    char *url = a ? yc_agent_expand(a->url, &missing) : NULL, *key = a && a->key && *a->key ? yc_agent_expand(a->key, &missing) : NULL;
    if (!a || !url || (a->key && *a->key && !key) || !j->model || !*j->model) {
        fail_with(j, !a ? YC_T("core-direct-cannot") : !j->model || !*j->model ? YC_T("core-direct-no-model") : YC_T("core-direct-no-key"));
        free(url); free(key); free(missing);
        job_release(j);
        return;
    }
    yc_llm_msg m[] = { { "user", j->prompt } };
    size_t tokens = j->max_out / 2 + 256;   /* (room for the answer: a token is at least about two bytes) */
    yc_llm_req r = { .api = yc_direct_api(a), .base_url = url, .key = key, .model = j->model, .system = j->system, .msgs = m, .nmsgs = 1,
                     .max_tokens = tokens > 32000 ? 32000 : (int)tokens, .think = YC_LLM_THINK_OFF, .temperature = -1,
                     .total_ms = (int)(YC_TEXTJOB_SECONDS * 1000), .idle_ms = 60000, .max_text = j->max_out + 1, .allow_lan = a->allow_lan };
    j->llm = yc_llm_start(&r, on_llm, j);
    if (key) memset(key, 0, strlen(key));
    free(url); free(key); free(missing);
}

static void spawn(tjob *j) {
    if (j->cli == TJ_HTTP) { ask_direct(j); return; }
    const yc_agent *a = yc_agent_find(j->agent);
    char *err = NULL;
    char **base = a ? yc_agent_argv(a, &err) : NULL;
    if (!base) {
        char *why = err ? err : yc_t("core-text-no-agent", NULL, NULL);
        fail_with(j, why);
        free(why);
        job_release(j);
        return;
    }
    char *argv[48], *own[12];
    int n = 0, nown = 0;
    for (int i = 0; base[i] && n < 8; i++) argv[n++] = base[i];
    char *a_model = NULL, *a_effort = NULL;
    if (j->cli == TJ_CLAUDE) {
        argv[n++] = "-p";
        argv[n++] = "--no-session-persistence";
        argv[n++] = "--output-format=stream-json";
        argv[n++] = "--input-format=stream-json";
        argv[n++] = "--verbose";
        argv[n++] = "--include-partial-messages";
        argv[n++] = "--tools=";
        argv[n++] = "--strict-mcp-config";
        argv[n++] = "--setting-sources=";
        argv[n++] = "--system-prompt";
        argv[n++] = j->system;
        if (j->model && *j->model) { a_model = yc_printf("--model=%s", j->model); argv[n++] = a_model; }
        if (j->effort && *j->effort) { a_effort = yc_printf("--effort=%s", j->effort); argv[n++] = a_effort; }
    } else {
        nown = yc_agent_codex_args(a, own, 12);   /* a provider's API as a model provider of its own */
        for (int i = 0; i < nown && n < 44; i++) argv[n++] = own[i];
    }
    argv[n] = NULL;
    char *extra[] = { "CLAUDE_CODE_ENTRYPOINT=ycode", "YCODE_TEXT_RUN=1", NULL };   /* (the tests' mocks tell it from a session) */
    char **env = yc_agent_env(a, extra, &err);
    j->rpc = env ? yc_rpc_spawn(&CORE.loop, argv, j->folder, env, &HANDLERS, j, &err) : NULL;
    yc_env_free_list(env);
    yc_argv_free(base);
    for (int i = 0; i < nown; i++) free(own[i]);
    free(a_model); free(a_effort);
    if (!j->rpc) {
        char *why = err ? err : yc_t("core-text-no-agent", NULL, NULL);
        fail_with(j, why);
        free(why);
        job_release(j);
        return;
    }
    free(err);
    uv_timer_init(&CORE.loop, &j->timer);
    j->timer.data = j;
    j->timing = true;
    uv_timer_start(&j->timer, on_deadline, (uint64_t)(YC_TEXTJOB_SECONDS * 1000), 0);
    if (j->cli == TJ_CLAUDE) {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *root = yyjson_mut_obj(d), *m = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, root, "type", "user");
        yyjson_mut_obj_add_str(d, m, "role", "user");
        yyjson_mut_obj_add_str(d, m, "content", j->prompt);
        yyjson_mut_obj_add_val(d, root, "message", m);
        yyjson_mut_doc_set_root(d, root);
        yc_rpc_send(j->rpc, d);
    } else {
        yc_rpc_set_bare(j->rpc, true);
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *p = yyjson_mut_obj(d), *info = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, info, "name", "ycode");
        yyjson_mut_obj_add_str(d, info, "title", "YCode");   /* (the name stays ycode: an identifier) */
        yyjson_mut_obj_add_str(d, info, "version", "0.2.0");
        yyjson_mut_obj_add_val(d, p, "clientInfo", info);
        j->init_id = yc_rpc_request_by(j->rpc, "initialize", d, p, YC_TEXTJOB_SECONDS);
    }
}

static void start_next(void) {
    /* the first waiting one whose kind has room, in the order they came (a direct one passes CLI ones that wait) */
    while (!stopping) {
        tjob **p = &waiting;
        while (*p && ((*p)->cli == TJ_HTTP ? nrunning_http >= YC_TEXTJOB_RUNNING_HTTP
                                           : nrunning - nrunning_http >= YC_TEXTJOB_RUNNING)) p = &(*p)->next;
        if (!*p) return;
        tjob *j = *p;
        *p = j->next;
        nwaiting--;
        j->next = running;
        running = j;
        nrunning++;
        if (j->cli == TJ_HTTP) nrunning_http++;
        ST.started++;
        spawn(j);   /* (may end it at once: job_release calls here again) */
    }
}

/* ---- choosing the agent, its model and level ---- */

static bool is_text_agent(const yc_agent *a) {
    return a && !a->disabled && (a->driver == &YC_DRIVER_CLAUDE || a->driver == &YC_DRIVER_CODEX);
}

static bool installed(const yc_agent *a) {
    char **argv = yc_agent_argv(a, NULL);
    bool ok = argv != NULL;
    yc_argv_free(argv);
    return ok;
}

const yc_agent *yc_textjob_agent(const char *want) {
    if (want && !strncmp(want, "api:", 4)) return yc_direct_resolve(want);   /* asked directly (AP8): its own, or none */
    if (want && *want) {
        const yc_agent *a = yc_agent_find(want);
        return is_text_agent(a) ? a : NULL;   /* the one chosen, or none (not another behind the person's back) */
    }
    /* the self tests never pick the person's own CLIs on their own: only agents.json's (the mocks) */
    const char *st = getenv("YCODE_SELFTEST");
    bool mocks_only = st && *st && !getenv("YCODE_TEXT_REAL");
    const yc_agent *a = mocks_only ? NULL : yc_agent_find("claude-code");
    if (is_text_agent(a) && installed(a)) return a;
    for (int i = 0; (a = yc_agent_nth(i)); i++)
        if (is_text_agent(a) && (a->user || !mocks_only) && a->driver == &YC_DRIVER_CLAUDE && installed(a)) return a;
    for (int i = 0; (a = yc_agent_nth(i)); i++)
        if (is_text_agent(a) && (a->user || !mocks_only) && installed(a)) return a;
    return NULL;
}

static bool cheap_name(const char *v) {
    static const char *const CHEAP[] = { "haiku", "luna", "mini", "flash", "lite", "nano", "small" };
    char low[128];
    size_t k = 0;
    for (; v[k] && k + 1 < sizeof low; k++) low[k] = (char)(v[k] >= 'A' && v[k] <= 'Z' ? v[k] + 32 : v[k]);
    low[k] = 0;
    for (size_t i = 0; i < sizeof CHEAP / sizeof CHEAP[0]; i++) if (strstr(low, CHEAP[i])) return true;
    return false;
}

/* the first choice of the option of this category in the catalog's options (configOptions JSON); cheap: the first whose name
 * says it is a small model, when one does */
static char *first_choice(const char *json, const char *category, bool cheap) {
    if (!json) return NULL;
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    char *out = NULL;
    size_t i, n, k, m;
    yyjson_val *opt, *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, opt) {
        const char *cat = yc_jstr(opt, "category");
        if (!cat || strcmp(cat, category)) continue;
        yyjson_arr_foreach(yyjson_obj_get(opt, "options"), k, m, x) {
            const char *v = yc_jstr(x, "value");
            if (!v) continue;
            if (!out && !cheap) out = yc_strdup(v);
            if (cheap && !out && cheap_name(v)) out = yc_strdup(v);
        }
        break;
    }
    yyjson_doc_free(d);
    return out;
}

/* AP5: an endpoint asked directly: the first of its models whose name says it is a small one, else its first */
char *yc_textjob_direct_model(const yc_agent *a) {
    if (!a || !a->models) return NULL;
    yyjson_doc *d = yyjson_read(a->models, strlen(a->models), 0);
    char *cheap = NULL, *first = NULL;
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) {
        const char *v = yc_jstr(x, "value");
        if (!v || !*v) continue;
        if (!first) first = yc_strdup(v);
        if (!cheap && cheap_name(v)) cheap = yc_strdup(v);
    }
    yyjson_doc_free(d);
    if (cheap) { free(first); return cheap; }
    return first;
}

char *yc_textjob_default_model(const yc_agent *a) {
    char *opts = yc_catalog_options(a->id, NULL, NULL);
    char *m = first_choice(opts, "model", true);
    free(opts);
    if (m) return m;
    if (a->models) {   /* a profile's own list ([{value, name}]): its first small one */
        yyjson_doc *d = yyjson_read(a->models, strlen(a->models), 0);
        size_t i, n;
        yyjson_val *x;
        yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) {
            const char *v = yc_jstr(x, "value");
            if (v && !m && cheap_name(v)) m = yc_strdup(v);
        }
        yyjson_doc_free(d);
        if (m) return m;
    }
    if (a->driver == &YC_DRIVER_CLAUDE) return yc_strdup("haiku");
    return yc_agent_start_model(a, NULL);   /* a provider's own; NULL: the CLI's default */
}

char *yc_textjob_default_effort(const yc_agent *a, const char *model) {
    char *opts = yc_catalog_options(a->id, model, NULL);
    char *e = first_choice(opts, "thought_level", false);   /* (lowest first, as the CLIs list them) */
    free(opts);
    return e ? e : yc_strdup("low");
}

/* ---- the interface ---- */

uint64_t yc_textjob_start(const yc_textjob_req *r, yc_textjob_fn fn, void *u) {
    bool direct = r->agent && !strncmp(r->agent, "api:", 4);
    const yc_agent *a = direct ? yc_direct_resolve(r->agent) : yc_agent_find(r->agent);
    if (stopping || (direct ? !a : !is_text_agent(a))) return 0;
    if (nwaiting >= YC_TEXTJOB_QUEUE) { ST.refused++; return 0; }
    char *dd = yc_data_dir();
    char *folder = yc_printf("%s/agents/%s", dd, r->folder ? r->folder : "text");
    free(dd);
    if (!yc_fs_mkdirs(folder, YC_FS_SHARED, NULL)) { free(folder); return 0; }
    tjob *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->id = ++next_id;
    j->agent = direct ? yc_strdup(r->agent) : yc_strdup(a->id);   /* ("api:<id>" kept: it is asked so) */
    j->model = yc_strdup(r->model);
    j->effort = yc_strdup(r->effort);
    j->system = yc_strdup(r->system ? r->system : "");
    j->prompt = yc_strdup(r->prompt ? r->prompt : "");
    j->folder = folder;
    j->max_out = r->max_out ? r->max_out : YC_TEXTJOB_OUT;
    j->fn = fn;
    j->u = u;
    j->urgent = r->urgent;
    j->cli = direct ? TJ_HTTP : a->driver == &YC_DRIVER_CLAUDE ? TJ_CLAUDE : TJ_CODEX;
    ST.bytes_in += strlen(j->prompt);
    tjob **p = &waiting;   /* at the end; an urgent one before the first that is not */
    while (*p && (!r->urgent || (*p)->urgent)) p = &(*p)->next;
    j->next = *p;
    *p = j;
    nwaiting++;
    if (nwaiting > ST.waiting_peak) ST.waiting_peak = nwaiting;
    start_next();
    return j->id;
}

void yc_textjob_cancel(uint64_t id) {
    for (tjob **p = &waiting; *p; p = &(*p)->next)
        if ((*p)->id == id) {
            tjob *j = *p;
            *p = j->next;
            nwaiting--;
            ST.cancelled++;
            job_free_now(j);
            return;
        }
    for (tjob *j = running; j; j = j->next)
        if (j->id == id) {
            if (!j->ended) ST.cancelled++;
            j->ended = true;   /* fn is not called again */
            if (j->rpc) yc_rpc_kill(j->rpc);   /* its exit releases it */
            if (j->llm) { yc_llm_cancel(j->llm); j->llm = 0; job_release(j); }   /* (a direct one: no exit to wait for) */
            return;
        }
}

void yc_textjob_shutdown(void) {
    stopping = true;
    while (waiting) { tjob *j = waiting; waiting = j->next; job_free_now(j); }
    nwaiting = 0;
    for (tjob *j = running, *nx; j; j = nx) {
        nx = j->next;
        j->ended = true;
        if (j->rpc) yc_rpc_kill(j->rpc);
        if (j->llm) { yc_llm_cancel(j->llm); j->llm = 0; job_release(j); }
    }
}
