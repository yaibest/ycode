/* Plans' quotas and accounts' balances (docs/design/product/usage.md Q8, Q9): RK_QUOTA a profile.
 *
 * A provider profile (a base URL and a key) is asked by its API on the NET lane: the way by its host (qparse.c), a relay's
 * found by trying sub2api's, new-api's and the old billing's in turn (then kept), or its own mapping (agents.json's
 * "quota"). The key goes only to the base URL's own host, in a 0600 curl config (providers.c). A Claude Code or Codex
 * subscription shows what its sessions said (yc_ev_limits), until it can be asked itself (step 4).
 *
 * The answer is kept here (and in usage.db, so a restart shows the last one, marked old) and RK_QUOTA is computed from
 * it at once (on the loop: it is in memory); asking again happens when a view holds the key and the answer is older
 * than QUOTA_TTL (a timer looks every QUOTA_TICK), or a person asks (CMD_QUOTA). A key refused (401, 403) is not asked
 * again until the profile changes; a passing failure waits longer each time (to QUOTA_BACKOFF_MAX), the old answer kept
 * and marked old. Nothing stays "loading": every end of a fetch invalidates its key. */
#include "core/core_internal.h"
#include "core/usage/usage.h"
#include "core/usage/qparse.h"
#include "core/usage/qcli.h"
#include "core/usage/qsign.h"
#include "base/sha256.h"
#include <time.h>
#include "core/sched.h"
#include "core/res.h"
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define QUOTA_TTL 180.0            /* seconds an answer is fresh enough for a view holding it */
#define QUOTA_TICK_MS 30000        /* how often the held keys are looked at */
#define QUOTA_MANUAL 15.0          /* a person's refresh of a profile at most this often */
#define QUOTA_BACKOFF_MAX 1800.0   /* a passing failure's wait grows to this (1, 2, 4 ... minutes) */
#define QUOTA_SECONDS 25           /* a fetch's deadline (its requests are curl's 20 s each) */
#define QUOTA_PROFILES 256         /* profiles kept; past it the oldest asked goes */
#define QUOTA_BODY_MAX (1u << 20)  /* an answer longer than this is not read (yc_run's cap is larger: checked here) */
#define QUOTA_CLI_MIN 60.0         /* a CLI (a child process) asked at most this often a profile, a session's report or not */

typedef struct qent {
    char *agent;
    char *body;          /* the last good answer (qparse's shape), NULL none */
    int64_t at;          /* when it came (Unix s), 0 none */
    int kind;            /* the way found (a relay's after its probe), YC_Q_NONE not yet */
    char *sig;           /* the profile's url and key when the kind was found / refused: a change asks afresh */
    bool busy, again, refused;
    int fails;
    double next_try, last_manual, last_ask;
    double session_at;   /* a session reported its limits (Claude Code, Codex): newer than the CLI's answer, it is shown */
    bool queued;         /* a CLI to ask, waiting for room (QCLI_RUNNING): asked as one ends */
    char *err_kind, *err_text;
    struct qent *next;
} qent;

static struct {
    qent *list;
    int n;
    bool inited, stopping;
    uv_timer_t timer, kick;
    unsigned cfg_seq;
    unsigned long asked, failed;   /* counts (RK_STATS) */
} Q;

static qent *find(const char *agent, bool make) {
    for (qent *e = Q.list; e; e = e->next) if (!strcmp(e->agent, agent)) return e;
    if (!make) return NULL;
    if (Q.n >= QUOTA_PROFILES) {   /* the one asked longest ago, not busy, goes */
        qent **old = NULL;
        for (qent **p = &Q.list; *p; p = &(*p)->next) if (!(*p)->busy && (!old || (*p)->last_ask < (*old)->last_ask)) old = p;
        if (old) {
            qent *x = *old;
            *old = x->next;
            free(x->agent); free(x->body); free(x->sig); free(x->err_kind); free(x->err_text); free(x);
            Q.n--;
        }
    }
    qent *e = calloc(1, sizeof *e);
    if (!e) abort();
    e->agent = yc_strdup(agent);
    e->next = Q.list;
    Q.list = e;
    Q.n++;
    return e;
}

static char *sig_of(const yc_agent *a) { return yc_printf("%s\x1f%s\x1f%s\x1f%s", a->url ? a->url : "", a->key ? a->key : "", a->quota ? a->quota : "", a->quota_cred ? a->quota_cred : ""); }

static bool computing;   /* in RK_QUOTA's computation: what it starts shows in the answer it is making, never invalidated
                          * from inside it (res.c would compute it again, in it: a loop) */
static void invalidate(const char *agent) { if (!computing) yc_res_invalidate((yc_rkey){ RK_QUOTA, 0, 0, (char *)agent }); }

/* the way for a profile: its own mapping, a way found before, else by its URL */
static int kind_for(const yc_agent *a, qent *e, char **mapping) {
    *mapping = NULL;
    if (a->quota) {
        yyjson_doc *d = yyjson_read(a->quota, strlen(a->quota), 0);
        const char *k = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "kind"));
        int kind = k ? yc_quota_kind_named(k) : YC_Q_NONE;
        if (!strcmp(k ? k : "", "off")) kind = YC_Q_UNSUPPORTED;
        yyjson_doc_free(d);
        if (kind == YC_Q_CUSTOM) { *mapping = yc_strdup(a->quota); return kind; }
        if (kind != YC_Q_NONE && kind != YC_Q_PROBE) return kind;
    }
    if (e && e->kind > YC_Q_NONE && e->kind < YC_Q_CUSTOM && e->kind != YC_Q_PROBE) return e->kind;   /* a relay's, found */
    int k = a->url ? yc_quota_kind_of(a->url) : YC_Q_NONE;
    if (k == YC_Q_NEED_CRED && a->quota_cred) return YC_Q_VOLC;   /* Volcengine with its AK/SK given */
    return k;
}

/* ---- the fetch (pool) ---- */

typedef struct {
    char *agent, *url, *key, *cfg, *mapping, *hint, *sig;
    char *method, *header, *data;   /* a mapping's */
    char *ak, *sk, *region;          /* Volcengine's (quota_cred, expanded) */
    char *na_token, *na_user;        /* new-api's access token and user id (quota_cred): the user's wallet too */
    int kind;
    int found;                      /* the kind that answered (a probe's) */
    char *body, *err_kind, *err_text;
} fetch_job;

static void set_err(fetch_job *j, const char *kind, char *text) {
    free(j->err_kind);
    free(j->err_text);
    j->err_kind = yc_strdup(kind);
    j->err_text = text;
}

/* one request; the HTTP status, *out the body (NULL: no answer, err set) */
static int request(fetch_job *j, const char *url, char **out, size_t *n) {
    char *raw = NULL, *err = NULL;
    const char *headers[2] = { NULL, NULL };
    char *h = NULL;
    if (j->header) {   /* a mapping's header: its key in it */
        const char *at = strstr(j->header, "${KEY}");
        h = at ? yc_printf("%.*s%s%s", (int)(at - j->header), j->header, j->key ? j->key : "", at + 6) : yc_strdup(j->header);
        headers[0] = h;
    }
    int code = yc_curl_req(j->cfg, url, j->key, j->method, j->header ? headers : NULL, j->data, &raw, n, &err);
    free(h);
    if (!raw) { set_err(j, "transient", err ? err : yc_strdup("no answer")); *out = NULL; return 0; }
    free(err);
    if (*n > QUOTA_BODY_MAX) { free(raw); set_err(j, "shape", yc_strdup("the answer is too long")); *out = NULL; return 0; }
    *out = raw;
    return code;
}

/* new-api's user (an access token and the user's id, not the key): its wallet's balance added to the key's answer */
static char *with_wallet(fetch_job *j, char *parsed) {
    char *url = yc_quota_url(YC_Q_NEWAPI, j->url, "/api/user/self", 0), *raw = NULL, *err = NULL;
    free(url);
    url = yc_quota_url(YC_Q_CUSTOM, j->url, "/api/user/self", 0);
    if (!url) return parsed;
    char *ha = yc_printf("Authorization: Bearer %s", j->na_token), *hu = yc_printf("New-Api-User: %s", j->na_user);
    const char *headers[] = { ha, hu, NULL };
    size_t n = 0;
    int code = yc_curl_req(j->cfg, url, NULL, NULL, headers, NULL, &raw, &n, &err);
    memset(ha, 0, strlen(ha));
    free(ha); free(hu); free(url); free(err);
    yyjson_doc *d = raw && code >= 200 && code < 300 ? yyjson_read(raw, n, 0) : NULL;
    yyjson_val *data = yyjson_obj_get(yyjson_doc_get_root(d), "data");
    yyjson_val *q = yyjson_obj_get(data, "quota");
    if (yyjson_is_num(q)) {
        yyjson_doc *pd = yyjson_read(parsed, strlen(parsed), 0);
        yyjson_mut_doc *md = yyjson_doc_mut_copy(pd, NULL);
        yyjson_mut_val *bal = yyjson_mut_obj_get(yyjson_mut_doc_get_root(md), "balance");
        if (yyjson_mut_is_arr(bal)) {
            yyjson_mut_val *b = yyjson_mut_obj(md);
            yyjson_mut_obj_add_real(md, b, "amount", yyjson_get_num(q) / 500000.0);   /* (quota units: 500000 a dollar) */
            yyjson_mut_obj_add_str(md, b, "currency", "USD");
            yyjson_mut_obj_add_str(md, b, "kind", "wallet");
            yyjson_mut_arr_append(bal, b);
            char *s = yyjson_mut_write(md, 0, NULL);
            if (s) { free(parsed); parsed = s; }
        }
        yyjson_mut_doc_free(md);
        yyjson_doc_free(pd);
    }
    yyjson_doc_free(d);
    free(raw);
    return parsed;
}

static bool try_kind(fetch_job *j, int kind) {
    char *url = yc_quota_url(kind, j->url, NULL, 0), *path = NULL;
    if (kind == YC_Q_CUSTOM) {
        yyjson_doc *d = yyjson_read(j->mapping, strlen(j->mapping), 0);
        const char *p = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "path"));
        path = p ? yc_strdup(p) : NULL;
        yyjson_doc_free(d);
        free(url);
        url = path ? yc_quota_url(kind, j->url, path, 0) : NULL;
    }
    free(path);
    if (!url) { set_err(j, "shape", yc_strdup("no URL to ask")); return false; }
    size_t n = 0, n2 = 0;
    char *body = NULL, *body2 = NULL;
    int code = request(j, url, &body, &n);
    free(url);
    if (!body) return false;
    if (kind == YC_Q_BILLING && code >= 200 && code < 300) {
        char *u2 = yc_quota_url(kind, j->url, NULL, 1);
        if (u2) { int c2 = request(j, u2, &body2, &n2); if (c2 < 200 || c2 >= 300) { free(body2); body2 = NULL; n2 = 0; } }
        free(u2);
    }
    char *why = NULL;
    char *parsed = yc_quota_parse(kind, body, n, body2, n2, code, kind == YC_Q_CUSTOM ? j->mapping : j->hint, &why);
    free(body);
    free(body2);
    if (parsed && kind == YC_Q_NEWAPI && j->na_token && j->na_user) parsed = with_wallet(j, parsed);
    if (parsed) { free(j->body); j->body = parsed; j->found = kind; free(why); return true; }
    if (code == 401 || code == 403) set_err(j, "auth", why ? why : yc_printf("HTTP %d", code));
    else if (code == 429 || code >= 500 || code == 0) set_err(j, "transient", why ? why : yc_printf("HTTP %d", code));
    else set_err(j, "shape", why ? why : yc_printf("HTTP %d", code));
    return false;
}

/* Volcengine: its control plane, signed with the AK/SK (the only request that leaves the profile's host: that credential is
 * the control plane's own, never the inference key). The Agent Plan's usage, else the Coding Plan's */
#define VOLC_HOST "open.volcengineapi.com"
static bool try_volc(fetch_job *j) {
    static const char *const ACTIONS[] = { "GetAFPUsage", "GetCodingPlanUsage" };
    time_t now = time(NULL);
    struct tm tm;
#ifdef _WIN32
    gmtime_s(&tm, &now);
#else
    gmtime_r(&now, &tm);
#endif
    char when[20];
    strftime(when, sizeof when, "%Y%m%dT%H%M%SZ", &tm);
    const char *body = "{}";
    unsigned char h[32];
    char body_hex[65];
    yc_sha256_of(body, 2, h);
    yc_hex(h, 32, body_hex);
    for (size_t a = 0; a < sizeof ACTIONS / sizeof ACTIONS[0]; a++) {
        char query[128];
        yc_snprintf(query, sizeof query, "Action=%s&Version=2024-01-01", ACTIONS[a]);
        char *hx = yc_printf("x-content-sha256:%s", body_hex), *hd = yc_printf("x-date:%s", when);
        const char *signed_h[] = { "content-type:application/json", "host:" VOLC_HOST, hx, hd };
        char *auth = yc_sigv4(&YC_SIGV4_VOLC, "POST", "/", query, signed_h, 4, body, 2, j->ak, j->sk, when, j->region ? j->region : "cn-beijing", "ark");
        free(hx);
        free(hd);
        if (!auth) { set_err(j, "need_cred", yc_strdup("AK / SK")); return false; }
        char *ha = yc_printf("Authorization: %s", auth), *hdate = yc_printf("X-Date: %s", when), *hsha = yc_printf("X-Content-Sha256: %s", body_hex);
        const char *headers[] = { ha, hdate, hsha, "Content-Type: application/json", NULL };
        const char *test = getenv("YCODE_TEST_VOLC_URL");   /* (the tests: the mock API, signed the same) */
        char *url = test && *test ? yc_printf("%s/?%s", test, query) : yc_printf("https://" VOLC_HOST "/?%s", query), *raw = NULL, *err = NULL;
        size_t n = 0;
        int code = yc_curl_req(j->cfg, url, NULL, "POST", headers, body, &raw, &n, &err);
        memset(ha, 0, strlen(ha));
        free(ha); free(hdate); free(hsha); free(url); free(auth);
        if (!raw) { set_err(j, "transient", err ? err : yc_strdup("no answer")); return false; }
        free(err);
        char *why = NULL;
        char *parsed = yc_quota_parse(YC_Q_VOLC, raw, n, NULL, 0, code, NULL, &why);
        free(raw);
        if (parsed) { free(j->body); j->body = parsed; j->found = YC_Q_VOLC; free(why); return true; }
        bool auth_err = code == 401 || code == 403 || (why && (strstr(why, "Authorization") || strstr(why, "Signature") || strstr(why, "AccessKey")));
        set_err(j, auth_err ? "auth" : "shape", why ? why : yc_printf("HTTP %d", code));
        if (auth_err) return false;   /* (the other action will not do better) */
    }
    return false;
}

static void fetch_work(void *u) {
    fetch_job *j = u;
    if (j->kind == YC_Q_VOLC) { try_volc(j); return; }
    if (j->kind == YC_Q_NEED_CRED) { set_err(j, "need_cred", yc_strdup("{\"ak\", \"sk\"} in quota_cred")); return; }
    if (j->kind != YC_Q_PROBE) { try_kind(j, j->kind); return; }
    static const int RELAYS[] = { YC_Q_SUB2API, YC_Q_NEWAPI, YC_Q_BILLING };   /* a relay: the first whose answer fits */
    for (size_t i = 0; i < sizeof RELAYS / sizeof RELAYS[0]; i++) {
        if (try_kind(j, RELAYS[i])) return;
        if (j->err_kind && !strcmp(j->err_kind, "auth")) return;   /* the key: the others will not do better */
    }
    if (j->err_kind && !strcmp(j->err_kind, "shape")) set_err(j, "unsupported", yc_strdup("no known quota API at this address"));
}

static void save_quota(const char *agent, const char *body, int64_t at);

static void fetch_after_free(fetch_job *j) {
    free(j->agent); free(j->url); free(j->key); free(j->cfg); free(j->mapping); free(j->hint); free(j->sig);
    free(j->method); free(j->header); free(j->data); free(j->body); free(j->err_kind); free(j->err_text);
    if (j->sk) memset(j->sk, 0, strlen(j->sk));
    free(j->ak); free(j->sk); free(j->region);
    if (j->na_token) memset(j->na_token, 0, strlen(j->na_token));
    free(j->na_token); free(j->na_user);
    free(j);
}


static void fetch_after(void *u, bool ran) {
    fetch_job *j = u;
    qent *e = find(j->agent, true);
    e->busy = false;
    if (ran && j->body) {
        free(e->body);
        e->body = j->body;
        j->body = NULL;
        e->at = (int64_t)yc_now();
        e->kind = j->found;
        e->fails = 0;
        e->refused = false;
        free(e->err_kind); free(e->err_text);
        e->err_kind = e->err_text = NULL;
        yc_replace(&e->sig, j->sig);
        save_quota(e->agent, e->body, e->at);
    } else {
        Q.failed++;
        free(e->err_kind); free(e->err_text);
        e->err_kind = yc_strdup(ran ? (j->err_kind ? j->err_kind : "transient") : "transient");
        e->err_text = yc_strdup(ran ? j->err_text : "stopped");
        bool lasting = !strcmp(e->err_kind, "auth") || !strcmp(e->err_kind, "unsupported") || !strcmp(e->err_kind, "need_cred");
        if (lasting) { e->refused = true; yc_replace(&e->sig, j->sig); }
        else {
            e->fails++;
            double wait = 60.0;
            for (int k = 1; k < e->fails && wait < QUOTA_BACKOFF_MAX; k++) wait *= 2;
            e->next_try = yc_now() + (wait > QUOTA_BACKOFF_MAX ? QUOTA_BACKOFF_MAX : wait);
        }
    }
    invalidate(e->agent);
    if (e->again && !Q.stopping) { e->again = false; }
    fetch_after_free(j);
}

/* ---- a CLI's own account (step 4: qcli.c) ---- */

static void ask(const yc_agent *a, bool manual);

static void on_kick(uv_timer_t *t) {
    (void)t;
    for (qent *q = Q.list; q; q = q->next) {
        if (!q->queued) continue;
        const yc_agent *qa = yc_agent_find(q->agent);
        q->queued = false;
        if (qa) ask(qa, false);   /* (no room: queued again, asked at the next end) */
    }
}

static void cli_done(const char *agent, char *body, const char *kind, char *text) {
    qent *e = find(agent, true);
    e->busy = false;
    free(e->err_kind); free(e->err_text);
    e->err_kind = e->err_text = NULL;
    if (body) {
        free(e->body);
        e->body = body;
        e->at = (int64_t)yc_now();
        e->fails = 0;
        save_quota(e->agent, e->body, e->at);
    } else {
        Q.failed++;
        e->err_kind = yc_strdup(kind ? kind : "transient");
        e->err_text = text;
        text = NULL;
        bool lasting = kind && (!strcmp(kind, "api") || !strcmp(kind, "spent") || !strcmp(kind, "unsupported"));
        if (lasting) {
            e->refused = true;
            const yc_agent *a = yc_agent_find(agent);
            if (a) { char *sig = sig_of(a); yc_replace(&e->sig, sig); free(sig); }
        } else {
            e->fails++;
            double wait = 60.0;
            for (int k = 1; k < e->fails && wait < QUOTA_BACKOFF_MAX; k++) wait *= 2;
            e->next_try = yc_now() + (wait > QUOTA_BACKOFF_MAX ? QUOTA_BACKOFF_MAX : wait);
        }
    }
    free(text);
    invalidate(agent);
    if (!Q.stopping) uv_timer_start(&Q.kick, on_kick, 0, 0);   /* room again: the ones waiting, from the loop (not from here:
                                                                 * a CLI that fails to start answers at once, and would recurse) */
}

static void ask_cli(const yc_agent *a, bool manual) {
    if (yc_qcli_kind(a) == YC_QCLI_NONE) return;
    qent *e = find(a->id, true);
    char *sig = sig_of(a);
    bool changed = !e->sig || strcmp(e->sig, sig);
    if (changed && e->sig) { e->refused = false; e->fails = 0; e->next_try = 0; }
    free(sig);
    double now = yc_now();
    if (e->busy || (e->refused && !changed)) return;
    if (!manual && (now < e->next_try || now - e->last_ask < QUOTA_CLI_MIN)) return;
    if (manual && now - e->last_manual < QUOTA_MANUAL) return;
    e->busy = true;
    if (!yc_qcli_ask(a, cli_done)) { e->busy = false; e->queued = true; return; }   /* (no room: asked as one ends. Not invalidated
                                                                                     * here: RK_QUOTA's computation calls this first, then says "asking") */
    e->queued = false;
    e->last_ask = now;
    if (manual) e->last_manual = now;
    Q.asked++;
}

/* a fetch of a's quota (its key expanded, its way, its mapping), on the NET lane: its job, the credentials taken in */
static fetch_job *make_job(const yc_agent *a, int kind, char *mapping, char *key, char *sig) {
    fetch_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->agent = yc_strdup(a->id);
    j->url = yc_strdup(a->url);
    j->key = key;
    j->kind = kind;
    j->mapping = mapping;
    j->sig = sig;   /* (key, mapping, sig: owned by the job now) */
    j->cfg = yc_printf("%s/curl-q%u-%u.cfg", CORE.data_dir, (unsigned)uv_os_getpid(), ++Q.cfg_seq);
    if ((kind == YC_Q_NEWAPI || kind == YC_Q_PROBE) && a->quota_cred) {   /* new-api's {"access_token", "user_id"}: the wallet too */
        char *miss = NULL, *cred = yc_agent_expand(a->quota_cred, &miss);
        yyjson_doc *cd = cred ? yyjson_read(cred, strlen(cred), 0) : NULL;
        yyjson_val *co = yyjson_doc_get_root(cd), *uid = yyjson_obj_get(co, "user_id");
        const char *tok = yyjson_get_str(yyjson_obj_get(co, "access_token"));
        j->na_token = tok && *tok ? yc_strdup(tok) : NULL;
        j->na_user = yyjson_is_str(uid) ? yc_strdup(yyjson_get_str(uid)) : yyjson_is_int(uid) ? yc_printf("%lld", (long long)yyjson_get_sint(uid)) : NULL;
        yyjson_doc_free(cd);
        if (cred) memset(cred, 0, strlen(cred));
        free(cred);
        free(miss);
    }
    if (kind == YC_Q_VOLC) {   /* {"ak", "sk", "region"}, each may be ${NAME} (the login shell's) */
        char *miss = NULL, *cred = yc_agent_expand(a->quota_cred, &miss);
        yyjson_doc *cd = cred ? yyjson_read(cred, strlen(cred), 0) : NULL;
        yyjson_val *co = yyjson_doc_get_root(cd);
        const char *ak = yyjson_get_str(yyjson_obj_get(co, "ak")), *sk = yyjson_get_str(yyjson_obj_get(co, "sk")), *rg = yyjson_get_str(yyjson_obj_get(co, "region"));
        j->ak = ak && *ak ? yc_strdup(ak) : NULL;
        j->sk = sk && *sk ? yc_strdup(sk) : NULL;
        j->region = rg && *rg ? yc_strdup(rg) : NULL;
        yyjson_doc_free(cd);
        if (cred) memset(cred, 0, strlen(cred));
        free(cred);
        free(miss);
        if (!j->ak || !j->sk) j->kind = YC_Q_NEED_CRED;   /* (asked: answered at once with why) */
    }
        if (kind == YC_Q_MOONSHOT) j->hint = yc_strdup(strstr(a->url, ".ai") ? "{\"currency\":\"USD\"}" : "{\"currency\":\"CNY\"}");
    if (mapping) {
        yyjson_doc *d = yyjson_read(mapping, strlen(mapping), 0);
        yyjson_val *m = yyjson_doc_get_root(d);
        const char *method = yyjson_get_str(yyjson_obj_get(m, "method")), *header = yyjson_get_str(yyjson_obj_get(m, "header")), *body = yyjson_get_str(yyjson_obj_get(m, "body"));
        if (method && (!strcmp(method, "GET") || !strcmp(method, "POST"))) j->method = yc_strdup(method);
        if (header && *header && !strchr(header, '\n')) j->header = yc_strdup(header);
        if (body && j->method && !strcmp(j->method, "POST")) j->data = yc_strdup(body);
        yyjson_doc_free(d);
    }
    return j;
}

/* ask a profile's API now (when it has one, it is not being asked, and it is not refused or waiting); a CLI's own
 * account its CLI */
static void ask(const yc_agent *a, bool manual) {
    if (!a || Q.stopping || !CORE.data_dir) return;
    if (!a->url) { ask_cli(a, manual); return; }
    qent *e = find(a->id, true);
    char *sig = sig_of(a);
    bool changed = !e->sig || strcmp(e->sig, sig);
    if (changed && e->sig) { e->refused = false; e->fails = 0; e->next_try = 0; if (e->kind != YC_Q_NONE && e->kind != YC_Q_PROBE) e->kind = YC_Q_NONE; }
    double now = yc_now();
    if (e->busy) { e->again = true; free(sig); return; }
    if (e->refused && !changed) { free(sig); return; }
    if (!manual && now < e->next_try) { free(sig); return; }
    if (manual && now - e->last_manual < QUOTA_MANUAL) { free(sig); return; }
    char *mapping = NULL;
    int kind = kind_for(a, e, &mapping);
    if (kind == YC_Q_UNSUPPORTED || kind == YC_Q_NEED_CRED || kind == YC_Q_NONE) {   /* no way: said so, never asked */
        e->refused = true;
        free(e->err_kind); free(e->err_text);
        e->err_kind = yc_strdup(kind == YC_Q_NEED_CRED ? "need_cred" : "unsupported");
        e->err_text = NULL;
        yc_replace(&e->sig, sig);
        free(sig);
        free(mapping);
        invalidate(a->id);
        return;
    }
    char *missing = NULL;
    char *key = a->key ? yc_agent_expand(a->key, &missing) : NULL;
    if (a->key && !key) {
        free(e->err_kind); free(e->err_text);
        e->err_kind = yc_strdup("need_cred");
        e->err_text = yc_printf("${%s}", missing ? missing : "?");
        e->refused = true;
        yc_replace(&e->sig, sig);
        free(missing); free(sig); free(mapping);
        invalidate(a->id);
        return;
    }
    free(missing);
    fetch_job *j = make_job(a, kind, mapping, key, sig);
    e->busy = true;
    e->last_ask = now;
    if (manual) e->last_manual = now;
    Q.asked++;
    char tkey[160];
    yc_snprintf(tkey, sizeof tkey, "quota:%s", a->id);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .prio = YC_PRIO_BACKGROUND, .key = tkey, .seconds = QUOTA_SECONDS }, fetch_work, fetch_after, j);
}

/* ---- the dialog's "Test" (CMD_QUOTA_TEST): the profile as edited, asked once, nothing kept ---- */

typedef struct { int64_t seq; fetch_job *j; } test_job;

static void test_work(void *u) { fetch_work(((test_job *)u)->j); }

static void test_after(void *u, bool ran) {
    test_job *t = u;
    fetch_job *j = t->j;
    yc_msg *m = yc_msg_new(EV_QUOTA_TEST);
    m->seq = t->seq;
    m->i1 = ran && j->body;
    if (m->i1) m->s1 = yc_strdup(j->body);
    else { m->s1 = yc_strdup(ran ? (j->err_kind ? j->err_kind : "shape") : "transient"); m->s2 = yc_strdup(j->err_text); }
    yc_emit(m);   /* to the client that asked (route.c) */
    j->body = NULL;
    fetch_after_free(j);
    free(t);
}

static void test_answer(int64_t seq, const char *kind, const char *text) {
    yc_msg *m = yc_msg_new(EV_QUOTA_TEST);
    m->seq = seq;
    m->s1 = yc_strdup(kind);
    m->s2 = yc_strdup(text);
    yc_emit(m);
}

void yc_quota_test(int64_t seq, const char *entry_json) {
    yyjson_doc *d = entry_json ? yyjson_read(entry_json, strlen(entry_json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const yc_agent *stored = yc_jstr(o, "id") ? yc_agent_find(yc_jstr(o, "id")) : NULL;
    yc_agent a;
    memset(&a, 0, sizeof a);
    a.id = (char *)"quota-test";
    a.url = (char *)yc_jstr(o, "url");
    const char *key = yc_jstr(o, "key"), *cred = yc_jstr(o, "quota_cred");
    a.key = (char *)(key && *key ? key : stored ? stored->key : NULL);   /* (empty: the stored one) */
    a.quota_cred = (char *)(cred && *cred ? cred : stored ? stored->quota_cred : NULL);
    char *quota = yyjson_is_obj(yyjson_obj_get(o, "quota")) ? yyjson_val_write(yyjson_obj_get(o, "quota"), 0, NULL) : NULL;
    a.quota = quota;
    char *mapping = NULL;
    int kind = a.url ? kind_for(&a, NULL, &mapping) : YC_Q_NONE;
    if (kind == YC_Q_UNSUPPORTED || kind == YC_Q_NEED_CRED || kind == YC_Q_NONE) {
        test_answer(seq, kind == YC_Q_NEED_CRED ? "need_cred" : "unsupported", NULL);
        free(mapping); free(quota); yyjson_doc_free(d);
        return;
    }
    char *missing = NULL, *k = a.key ? yc_agent_expand(a.key, &missing) : NULL;
    if (a.key && !k) {
        char *t = yc_printf("${%s}", missing ? missing : "?");
        test_answer(seq, "need_cred", t);
        free(t); free(missing); free(mapping); free(quota); yyjson_doc_free(d);
        return;
    }
    free(missing);
    test_job *t = calloc(1, sizeof *t);
    if (!t) abort();
    t->seq = seq;
    t->j = make_job(&a, kind, mapping, k, NULL);
    free(quota);
    yyjson_doc_free(d);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .prio = YC_PRIO_VISIBLE, .key = "quota-test", .seconds = QUOTA_SECONDS }, test_work, test_after, t);
}

/* ---- RK_QUOTA ---- */

static void add_error(yyjson_mut_doc *d, yyjson_mut_val *o, const char *kind, const char *text) {
    if (!kind) return;
    yyjson_mut_val *er = yyjson_mut_obj(d);
    yyjson_mut_obj_add_strcpy(d, er, "kind", kind);
    if (text) yyjson_mut_obj_add_strcpy(d, er, "text", text);
    yyjson_mut_obj_add_val(d, o, "error", er);
}

static char *quota_now(yc_rkey key, size_t *n);

char *yc_res_quota_now(yc_rkey key, size_t *n, char **err) {
    (void)err;
    bool was = computing;
    computing = true;
    char *s = quota_now(key, n);
    computing = was;
    return s;
}

static char *quota_now(yc_rkey key, size_t *n) {
    const yc_agent *a = key.path ? yc_agent_find(key.path) : NULL;
    if (!a) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = NULL;
    if (!a->url) {   /* a CLI's own account: what the CLI says when asked (step 4), else what its sessions said */
        int cli = yc_qcli_kind(a);
        bool sessions = a->driver == &YC_DRIVER_CLAUDE || a->driver == &YC_DRIVER_CODEX;
        qent *e = cli != YC_QCLI_NONE ? find(a->id, true) : NULL;
        double now = yc_now();
        if (e && (!e->body || now - (double)e->at > QUOTA_TTL)) ask(a, false);
        const char *said = NULL;
        if (sessions) {
            char *k = yc_printf("limits:%s", a->id);
            said = yc_agent_opts_of(k);
            free(k);
        }
        bool use_cli = e && e->body && (!said || (double)e->at >= e->session_at);
        char *body = use_cli ? yc_strdup(e->body) : said ? yc_quota_from_limits(said) : NULL;
        yyjson_doc *bd = body ? yyjson_read(body, strlen(body), 0) : NULL;
        o = bd ? yyjson_val_mut_copy(d, yyjson_doc_get_root(bd)) : yyjson_mut_obj(d);
        yyjson_doc_free(bd);
        free(body);
        yyjson_mut_obj_add_str(d, o, "source", use_cli ? "cli" : said ? "session" : cli != YC_QCLI_NONE || sessions ? "cli" : "none");
        if (use_cli && e->at) yyjson_mut_obj_add_int(d, o, "at", e->at);
        if (use_cli && e->err_kind) yyjson_mut_obj_add_bool(d, o, "stale", true);
        if (!use_cli && !said) {
            if (e && (e->busy || e->queued)) yyjson_mut_obj_add_bool(d, o, "asking", true);
            else if (!(e && e->err_kind) && sessions) yyjson_mut_obj_add_bool(d, o, "waiting", true);
        }
        if (e && e->err_kind && (!said || use_cli)) add_error(d, o, e->err_kind, e->err_text);
    } else {
        qent *e = find(a->id, true);
        double now = yc_now();
        if (!e->body || now - (double)e->at > QUOTA_TTL) ask(a, false);   /* (old or none: asked; this answer is what there is) */
        yyjson_doc *bd = e->body ? yyjson_read(e->body, strlen(e->body), 0) : NULL;
        o = bd ? yyjson_val_mut_copy(d, yyjson_doc_get_root(bd)) : yyjson_mut_obj(d);
        yyjson_doc_free(bd);
        yyjson_mut_obj_add_str(d, o, "source", "api");
        if (e->at) yyjson_mut_obj_add_int(d, o, "at", e->at);
        bool stale = e->body && (e->err_kind || now - (double)e->at > QUOTA_TTL * 2);
        if (stale) yyjson_mut_obj_add_bool(d, o, "stale", true);
        if (!e->body && e->busy) yyjson_mut_obj_add_bool(d, o, "asking", true);
        add_error(d, o, e->err_kind, e->err_text);
    }
    yyjson_mut_doc_set_root(d, o);
    size_t len = 0;
    char *s = yyjson_mut_write(d, 0, &len);
    yyjson_mut_doc_free(d);
    if (!s) abort();
    *n = len;
    return s;
}

/* a session said its limits (yc_ev_limits): its profile's RK_QUOTA again */
void yc_quota_session_said(const char *agent) {
    if (!agent) return;
    qent *e = find(agent, false);
    if (e) e->session_at = yc_now();
    invalidate(agent);
}

/* CMD_QUOTA: a person asks again (s1 one profile, "" every one a view holds) */
static void ask_held(const char *path, void *u) { (void)u; ask(yc_agent_find(path), true); }
void yc_quota_refresh(const char *agent) {
    if (agent && *agent) { ask(yc_agent_find(agent), true); return; }
    yc_res_watched(RK_QUOTA, ask_held, NULL);
}

static void tick_one(const char *path, void *u) {
    (void)u;
    const yc_agent *a = yc_agent_find(path);
    qent *e = a ? find(a->id, false) : NULL;
    if (a && (a->url || yc_qcli_kind(a) != YC_QCLI_NONE) && (!e || !e->body || yc_now() - (double)e->at > QUOTA_TTL)) ask(a, false);
}
static void on_tick(uv_timer_t *t) { (void)t; yc_res_watched(RK_QUOTA, tick_one, NULL); }

/* ---- kept in usage.db (the quota table): the last answers, for a restart ---- */

typedef struct { char *db, *agent, *body; int64_t at; char **rows; int nrows; } store_job;

static void save_work(void *u) {
    store_job *j = u;
    yc_udb *db = yc_udb_open(j->db, true, NULL);
    sqlite3_stmt *st = NULL;
    if (db && sqlite3_prepare_v2(yc_udb_sql(db), "INSERT OR REPLACE INTO quota(profile, at, body) VALUES(?, ?, ?)", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, j->agent, -1, SQLITE_STATIC);
        sqlite3_bind_int64(st, 2, j->at);
        sqlite3_bind_text(st, 3, j->body, -1, SQLITE_STATIC);
        sqlite3_step(st);
    }
    sqlite3_finalize(st);
    yc_udb_close(db);
}

static void store_free(void *u, bool ran) {
    (void)ran;
    store_job *j = u;
    for (int i = 0; i < j->nrows; i++) free(j->rows[i]);
    free(j->rows); free(j->db); free(j->agent); free(j->body); free(j);
}

static void save_quota(const char *agent, const char *body, int64_t at) {
    store_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->db = yc_usage_db_path(CORE.data_dir);
    j->agent = yc_strdup(agent);
    j->body = yc_strdup(body);
    j->at = at;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .serial = "usage-db" }, save_work, store_free, j);
}

static void load_work(void *u) {   /* rows "agent \x1f at \x1f body" */
    store_job *j = u;
    yc_udb *db = yc_udb_open(j->db, true, NULL);
    sqlite3_stmt *st = NULL;
    if (db && sqlite3_prepare_v2(yc_udb_sql(db), "SELECT profile, at, body FROM quota LIMIT 256", -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW && j->nrows < QUOTA_PROFILES) {
            const char *p = (const char *)sqlite3_column_text(st, 0), *b = (const char *)sqlite3_column_text(st, 2);
            if (!p || !b) continue;
            j->rows = realloc(j->rows, sizeof *j->rows * (size_t)(j->nrows + 1));
            if (!j->rows) abort();
            j->rows[j->nrows++] = yc_printf("%s\x1f%lld\x1f%s", p, (long long)sqlite3_column_int64(st, 1), b);
        }
    }
    sqlite3_finalize(st);
    yc_udb_close(db);
}

static void load_after(void *u, bool ran) {
    store_job *j = u;
    for (int i = 0; ran && i < j->nrows; i++) {
        char *a = j->rows[i], *s1 = strchr(a, '\x1f'), *s2 = s1 ? strchr(s1 + 1, '\x1f') : NULL;
        if (!s1 || !s2) continue;
        *s1 = *s2 = 0;
        qent *e = find(a, true);
        if (e->body) continue;   /* (asked meanwhile: the newer one) */
        e->body = yc_strdup(s2 + 1);
        e->at = atoll(s1 + 1);
        yyjson_doc *d = yyjson_read(e->body, strlen(e->body), 0);
        const char *k = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "kind"));
        e->kind = k ? yc_quota_kind_named(k) : YC_Q_NONE;   /* a relay's way, found before */
        yyjson_doc_free(d);
        invalidate(a);
    }
    store_free(j, ran);
}

void yc_quota_start(void) {
    if (Q.inited || !CORE.data_dir) return;
    Q.inited = true;
    uv_timer_init(&CORE.loop, &Q.timer);
    uv_unref((uv_handle_t *)&Q.timer);
    uv_timer_init(&CORE.loop, &Q.kick);
    uv_unref((uv_handle_t *)&Q.kick);
    uv_timer_start(&Q.timer, on_tick, QUOTA_TICK_MS, QUOTA_TICK_MS);
    store_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->db = yc_usage_db_path(CORE.data_dir);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .serial = "usage-db" }, load_work, load_after, j);
}

void yc_quota_stop(void) {
    if (!Q.inited || Q.stopping) return;
    Q.stopping = true;
    uv_timer_stop(&Q.timer);
    uv_close((uv_handle_t *)&Q.timer, NULL);
    uv_timer_stop(&Q.kick);
    uv_close((uv_handle_t *)&Q.kick, NULL);
    yc_qcli_stop();
}

void yc_quota_get_stats(unsigned long *asked, unsigned long *failed, int *profiles) { *asked = Q.asked; *failed = Q.failed; *profiles = Q.n; }
