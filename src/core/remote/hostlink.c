/* Adding this host to an account by the browser (docs/remote.md "在浏览器里登录"; ycode-platform's links.go): the core
 * asks the platform for a link (POST <web>/api/link/start: no session, it is not a browser), the window that asked
 * opens the page it is given, where the user, logged in, compares the code and allows it; meanwhile the core polls
 * (POST /api/link/poll every few seconds) and, allowed, is handed a claim code it writes for the helper as
 * `ycode remote claim` does (hostcfg.c yc_host_claim_write). One link at a time: a new one drops the old.
 *
 * The platform's web address is its server URL's (wss://host:port/sig -> https://host:port; ws -> http): the pages
 * are served by the same listener. The state is also written to remote/link.json ({state, url, code, login, why}),
 * which `ycode remote link` (no window) waits on. Requests go through core/net (its limits and proxies); the poll's
 * timer and requests live on the loop, the file reads and writes on the IO lane. */
#include "core/core_internal.h"
#include "core/remote/hostcfg.h"
#include "core/net/net.h"
#include "core/sched.h"
#include "core/res.h"
#include "proto/platform.h"
#include "proto/route.h"
#include "os/fs.h"
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINK_BODY_MAX (16u << 10)   /* an answer's most bytes: past it, the request fails (TOO_LARGE) */
#define LINK_FAILS_MAX 10           /* polls failing in a row (network) before giving up; a pending poll resets it */
#define LINK_LIFE_S 900             /* the most a link is polled, whatever the platform says (it says 600) */

static struct {
    uint64_t gen;                   /* this link's; a request's answer for an older one is dropped */
    uint64_t req;                   /* the request in flight (yc_net id), 0 none */
    uint32_t client;                /* the window that asked (its toasts and the page go there); 0 the CLI */
    char base[300], dev[96], code[16];
    int interval_s, fails;
    double until;
    uv_timer_t timer;
    bool timer_init;
} L;

/* ---- the state for `ycode remote link` ---- */
typedef struct { char *json; } file_job;
static void file_work(void *u) {
    file_job *j = u;
    char *dir = yc_printf("%s/remote", CORE.data_dir), *path = yc_printf("%s/link.json", dir);
    yc_fs_mkdirs(dir, YC_FS_PRIVATE, NULL);
    yc_fs_write_atomic(path, j->json, strlen(j->json), YC_FS_FILE_PRIVATE, NULL);
    free(dir); free(path);
}
static void file_after(void *u, bool ran) { (void)ran; file_job *j = u; free(j->json); free(j); }

/* state: starting, waiting (url, code), approved (login), denied, expired, failed (why) */
static void state(const char *st, const char *url, const char *login, const char *why) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "state", st);
    yyjson_mut_obj_add_uint(d, o, "gen", L.gen);
    if (url) yyjson_mut_obj_add_str(d, o, "url", url);
    if (L.code[0]) yyjson_mut_obj_add_str(d, o, "code", L.code);
    if (login) yyjson_mut_obj_add_str(d, o, "login", login);
    if (why) yyjson_mut_obj_add_str(d, o, "why", why);
    file_job *j = malloc(sizeof *j);
    if (!j) abort();
    j->json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (!j->json) abort();
    yc_task_opts t = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = "hostlink" };
    yc_sched(&t, file_work, file_after, j);
}

/* to the window that asked: i1 2 the page to open (s1) and the code (s3); i1 3 over (s1 the login, or s2 why) */
static void to_window(int what, const char *s1, const char *s2) {
    yc_msg *m = yc_msg_new(EV_REMOTE_KEY);
    m->i1 = what;
    if (s1) m->s1 = yc_strdup(s1);
    if (s2) m->s2 = yc_strdup(s2);
    if (what == 2 && L.code[0]) m->s3 = yc_strdup(L.code);
    if (L.client) m->to = yc_client_bit(L.client);
    yc_emit(m);
}

static void stop(void) {
    if (L.req) { yc_net_cancel(L.req); L.req = 0; }
    if (L.timer_init) uv_timer_stop(&L.timer);
}

/* the link over: why_id a core-* id (the file has it bare, for the CLI; the window its marked text) */
static void over(const char *st, const char *login, const char *why_id, int tone) {
    stop();
    state(st, NULL, login, why_id);
    char *why = why_id ? yc_t(why_id, NULL, NULL) : NULL;
    to_window(3, login, why);
    if (why) yc_toast(why, tone);
    free(why);
    L.code[0] = 0;
}

/* ---- the claim code written (IO lane), then the helper logs in with it ---- */
typedef struct { char claim[32], login[128]; uint64_t gen; bool ok; } claim_job;
static void claim_work(void *u) { claim_job *j = u; j->ok = yc_host_claim_write(CORE.data_dir, j->claim); }
static void claim_after(void *u, bool ran) {
    claim_job *j = u;
    if (j->gen == L.gen) {
        if (ran && j->ok) { over("approved", j->login, NULL, 0); yc_toast(YC_T("core-link-done"), 1); }
        else over("failed", NULL, "core-link-failed", 2);
    }
    memset(j->claim, 0, sizeof j->claim);
    free(j);
    yc_res_invalidate((yc_rkey){ RK_REMOTE, 0, 0, NULL });
}

/* ---- requests ---- */
static void post(const char *path, const char *body, void (*done)(void *, uint64_t, const yc_net_result *));

static void on_poll(void *u, uint64_t id, const yc_net_result *r);
static void poll_now(uv_timer_t *t) {
    (void)t;
    if (yc_now() > L.until) { over("expired", NULL, "core-link-expired", 2); return; }
    char body[160];
    yc_snprintf(body, sizeof body, "{\"device_code\":\"%s\"}", L.dev);
    post("/api/link/poll", body, on_poll);
}
static void again(void) { uv_timer_start(&L.timer, poll_now, (uint64_t)L.interval_s * 1000, 0); }

static void on_poll(void *u, uint64_t id, const yc_net_result *r) {
    if ((uint64_t)(uintptr_t)u != L.gen || id != L.req) return;
    L.req = 0;
    yyjson_doc *d = r->err == YC_NET_OK && r->status == 200 && r->body ? yyjson_read(r->body, r->nbody, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *st = yyjson_get_str(yyjson_obj_get(o, "status"));
    if (!st) {   /* the network, the platform restarting: again, a few times */
        if (++L.fails >= LINK_FAILS_MAX) over("failed", NULL, "core-link-failed", 2);
        else again();
    } else if (!strcmp(st, "pending") || !strcmp(st, "slow_down")) {
        L.fails = 0;
        if (!strcmp(st, "slow_down") && L.interval_s < 30) L.interval_s += 2;
        again();
    } else if (!strcmp(st, "approved")) {
        const char *claim = yyjson_get_str(yyjson_obj_get(o, "claim")), *login = yyjson_get_str(yyjson_obj_get(o, "login"));
        char norm[15];
        if (!claim || !yc_claim_code(claim, norm)) over("failed", NULL, "core-link-failed", 2);
        else {
            claim_job *j = calloc(1, sizeof *j);
            if (!j) abort();
            memcpy(j->claim, norm, sizeof norm);
            yc_snprintf(j->login, sizeof j->login, "%s", login ? login : "");
            j->gen = L.gen;
            yc_task_opts t = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = "hostcfg" };
            yc_sched(&t, claim_work, claim_after, j);
        }
    } else if (!strcmp(st, "denied")) over("denied", NULL, "core-link-denied", 2);
    else over("expired", NULL, "core-link-expired", 2);
    yyjson_doc_free(d);
}

static void on_start(void *u, uint64_t id, const yc_net_result *r) {
    if ((uint64_t)(uintptr_t)u != L.gen || id != L.req) return;
    L.req = 0;
    yyjson_doc *d = r->err == YC_NET_OK && r->status == 200 && r->body ? yyjson_read(r->body, r->nbody, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *dev = yyjson_get_str(yyjson_obj_get(o, "device_code")), *code = yyjson_get_str(yyjson_obj_get(o, "user_code"));
    const char *url = yyjson_get_str(yyjson_obj_get(o, "url"));
    int interval = (int)yyjson_get_int(yyjson_obj_get(o, "interval")), life = (int)yyjson_get_int(yyjson_obj_get(o, "expires_in"));
    /* the page must be the platform's own (an answer naming another site is not opened) */
    bool same = url && !strncmp(url, L.base, strlen(L.base)) && url[strlen(L.base)] == '/';
    if (!dev || strlen(dev) >= sizeof L.dev || strpbrk(dev, "\"\\") || !code || strlen(code) >= sizeof L.code || !same || strpbrk(url, "\"\\ ")) {
        const char *why = r->status == 429 ? "core-link-rate" : "core-link-failed";
        over("failed", NULL, why, 2);
        if (r->err != YC_NET_OK || r->status != 200) fprintf(stderr, "ycode core: link start: status %d err %d\n", r->status, r->err);
    } else {
        yc_snprintf(L.dev, sizeof L.dev, "%s", dev);
        yc_snprintf(L.code, sizeof L.code, "%s", code);
        L.interval_s = interval >= 1 && interval <= 30 ? interval : 3;
        L.until = yc_now() + (life > 0 && life < LINK_LIFE_S ? life : LINK_LIFE_S);
        L.fails = 0;
        state("waiting", url, NULL, NULL);
        to_window(2, url, NULL);
        again();
    }
    yyjson_doc_free(d);
}

static void post(const char *path, const char *body, void (*done)(void *, uint64_t, const yc_net_result *)) {
    char *url = yc_printf("%s%s", L.base, path);
    yc_http_header h[] = { { "Content-Type", "application/json", false } };
    yc_net_req q = { .method = "POST", .url = url, .headers = h, .nheaders = 1, .body = body, .nbody = strlen(body),
                     .total_ms = 30000, .idle_ms = 20000, .max_body = LINK_BODY_MAX, .collect = true, .no_redirect = true };
    yc_net_cb cb = { .on_done = done };
    L.req = yc_net_start(&q, &cb, (void *)(uintptr_t)L.gen);
    free(url);
}

/* ---- the platform's address read (IO lane), then the link asked for ---- */
typedef struct { char base[300], host[128]; uint64_t gen; } read_job;
static void read_work(void *u) {
    read_job *j = u;
    char *path = yc_printf("%s/remote/platform.json", CORE.data_dir);
    size_t n = 0;
    char *text = yc_fs_read(path, YC_PLATFORM_MAX, &n);
    free(path);
    yc_platform p;
    const char *why = NULL;
    if (text && yc_platform_parse(text, n, &p, &why)) {
        yc_link_web_base(p.server_url, j->base, sizeof j->base);
        yc_platform_free(&p);
    }
    free(text);
    size_t hn = sizeof j->host;
    if (uv_os_gethostname(j->host, &hn) != 0) j->host[0] = 0;
}
static void read_after(void *u, bool ran) {
    read_job *j = u;
    if (j->gen == L.gen) {
        if (!ran || !j->base[0]) over("failed", NULL, "core-link-no-platform", 2);
        else {
            yc_snprintf(L.base, sizeof L.base, "%s", j->base);
            for (char *c = j->host; *c; c++) if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) *c = '_';
            char *body = yc_printf("{\"name\":\"%s\",\"host\":\"%s\"}", j->host, j->host);
            post("/api/link/start", body, on_start);
            free(body);
        }
    }
    free(j);
}

void yc_remote_host_link(void) {
    stop();
    L.gen++;
    L.code[0] = L.dev[0] = 0;
    L.client = yc_requester_now();
    if (!L.timer_init) {
        uv_timer_init(yc_net_loop(), &L.timer);
        uv_unref((uv_handle_t *)&L.timer);   /* (never what keeps the loop from ending) */
        L.timer_init = true;
    }
    state("starting", NULL, NULL, NULL);
    read_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->gen = L.gen;
    yc_task_opts t = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = "hostlink" };
    yc_sched(&t, read_work, read_after, j);
}
