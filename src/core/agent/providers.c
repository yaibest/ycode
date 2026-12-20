/* A provider's models, as its API lists them (research/ycode-多账号与多供应商设计.html 7): the settings window's provider
 * dialog asks (CMD_PROVIDER_MODELS) with the URL and key typed in it, or an existing profile's key; the core asks the
 * API on the NET lane and answers the client that asked (EV_PROVIDER_MODELS) with the models, or why there are none.
 *
 * The request goes through core/net (docs/design/os/network.md): the system's way on macOS and Windows, curl on Linux;
 * the key never in a command line or a file. Both kinds of auth header are sent
 * (Bearer for OpenAI's style, x-api-key for Anthropic's), so one request suits either; where the list is is guessed
 * from the base URL (Cindy's model discovery), unless the profile says (models_url). */
#include "core/core_internal.h"
#include "core/lanes.h"
#include "core/net/net.h"
#include "os/env.h"
#include "os/proc.h"
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MODELS_BODY_MAX (8u << 20)   /* a list's bytes read at most: past it, an error */
#define MODELS_SECONDS 20            /* each request's whole time (core/net's deadline; the job's a little more) */
#define CANDIDATES 5                 /* URLs tried, in order, until one lists models */

typedef struct {
    int64_t seq;
    char *urls[CANDIDATES];
    int nurls;
    char *key;           /* expanded */
    char *models, *err;  /* the answer */
} fetch_job;

/* On the pool (core/net's bridge, docs/design/os/network.md N10): a request to a provider's API. headers: NULL, or a
 * NULL ended list of "Name: value" sent instead of the key's two (a profile's own mapping: its header, its key in it);
 * method NULL: GET; data: a body, NULL none. Returns the HTTP status (0: no answer), *out the body (NUL-ended, *body
 * its bytes; NULL when there was no answer, *err then why: the outside words, or a class's message id). Redirects are
 * followed (the headers stay behind when the host changes). */
int yc_api_req(const char *url, const char *key, const char *method, const char *const *headers, const char *data,
               char **out, size_t *body, char **err) {
    *out = NULL;
    *body = 0;
    yc_http_header hs[12];
    char *made[12];
    int n = 0, nm = 0;
    for (int i = 0; headers && headers[i] && n < 10; i++) {
        const char *c = strchr(headers[i], ':');
        if (!c) continue;
        char *name = yc_strndup(headers[i], (size_t)(c - headers[i]));
        c++;
        while (*c == ' ') c++;
        made[nm++] = name;
        hs[n++] = (yc_http_header){ name, c, true };
    }
    if (!headers && key && *key) {
        char *bearer = yc_printf("Bearer %s", key);
        made[nm++] = bearer;
        hs[n++] = (yc_http_header){ "Authorization", bearer, true };
        hs[n++] = (yc_http_header){ "x-api-key", key, true };
    }
    hs[n++] = (yc_http_header){ "anthropic-version", "2023-06-01", false };
    if (data) hs[n++] = (yc_http_header){ "Content-Type", "application/json", false };
    yc_net_req q = { .method = method, .url = url, .headers = hs, .nheaders = n, .body = data, .nbody = data ? strlen(data) : 0,
                     .total_ms = MODELS_SECONDS * 1000, .idle_ms = MODELS_SECONDS * 1000, .max_body = MODELS_BODY_MAX };
    yc_net_reply r;
    yc_net_fetch(&q, &r);
    for (int i = 0; i < nm; i++) { memset(made[i], 0, strlen(made[i])); free(made[i]); }
    int code = 0;
    if (r.err == YC_NET_OK) {
        code = r.status;
        *out = r.body ? r.body : yc_strdup("");
        *body = r.nbody;
        r.body = NULL;
    } else yc_replace(err, yc_net_reply_why(&r));
    yc_net_reply_free(&r);
    return code;
}

int yc_api_get(const char *url, const char *key, char **out, size_t *body, char **err) {
    return yc_api_req(url, key, NULL, NULL, NULL, out, body, err);
}

/* on the pool: each URL until one lists models */
static void fetch_work(void *u) {
    fetch_job *j = u;
    for (int i = 0; i < j->nurls && !j->models; i++) {
        char *out = NULL;
        size_t body = 0;
        char *why = NULL;
        int code = yc_api_get(j->urls[i], j->key, &out, &body, &why);
        if (!out && why) { free(j->err); j->err = why; break; }
        free(why);
        char *models = code == 200 ? yc_models_parse(out, body) : NULL;
        if (models && strcmp(models, "[]")) j->models = models;
        else {
            free(models);
            char *e = code ? yc_printf("%s: HTTP %d %.*s", j->urls[i], code, (int)(out ? yc_utf8_cut(out, body, 200) : 0), out ? out : "")
                           : yc_printf("%s: %.*s", j->urls[i], out ? (int)yc_utf8_cut(out, strlen(out), 200) : 9, out ? out : "no answer");
            free(j->err);
            j->err = e;   /* the last one's reason, if none answers */
            if (code == 401 || code == 403) { free(out); break; }   /* the key: other URLs will not do better */
        }
        free(out);
    }
}

static void fetch_after(void *u, bool ran) {
    fetch_job *j = u;
    yc_msg *m = yc_msg_new(EV_PROVIDER_MODELS);
    m->seq = j->seq;
    m->i1 = ran && j->models;
    m->s1 = yc_strdup(j->models ? NULL : j->err ? j->err : YC_T("core-provider-no-models"));
    m->s2 = yc_strdup(j->models);
    yc_emit(m);   /* to the client that asked (route.c) */
    for (int i = 0; i < j->nurls; i++) free(j->urls[i]);
    free(j->key); free(j->models); free(j->err);
    free(j);
}

/* CMD_PROVIDER_MODELS: url, key (empty: the stored one of agent), models_url (empty: guessed), seq the client's */
void yc_provider_models(int64_t seq, const char *url, const char *key, const char *agent, const char *models_url) {
    fetch_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->seq = seq;
    j->nurls = yc_models_urls(url, models_url, j->urls, CANDIDATES);
    const yc_agent *a = agent && *agent ? yc_agent_find(agent) : NULL;
    const char *raw = key && *key ? key : a ? a->key : NULL;
    char *missing = NULL;
    j->key = raw ? yc_agent_expand(raw, &missing) : NULL;
    if (raw && !j->key) j->err = yc_t("core-agent-env-missing", url ? url : "?", missing ? missing : "?");
    free(missing);
    if (!j->nurls || j->err) {
        if (!j->err) j->err = yc_strdup(YC_T("core-provider-no-url"));
        fetch_after(j, true);
        return;
    }
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .key = "provider-models", .seconds = MODELS_SECONDS + 5 }, fetch_work, fetch_after, j);
}

/* at start: a curl config file left by a core of an older build that ended mid-request (it holds a key; requests no
 * longer write one: core/net hands curl its configuration on stdin) */
static void sweep_work(void *u) {
    char *dir = u;
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t e;
    int seen = 0;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF && seen++ < 100000) {   /* bounded, whatever is there */
        size_t len = strlen(e.name);
        if (e.type != UV_DIRENT_FILE || strncmp(e.name, "curl-", 5) || len < 9 || strcmp(e.name + len - 4, ".cfg")) continue;
        char *path = yc_printf("%s/%s", dir, e.name);
        yc_fs_remove(path, NULL);
        free(path);
    }
    uv_fs_req_cleanup(&req);
}

static void sweep_done(void *u, bool ran) { (void)ran; free(u); }

void yc_provider_sweep(void) {
    if (!CORE.data_dir) return;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .key = "provider-sweep" }, sweep_work, sweep_done, yc_strdup(CORE.data_dir));
}
