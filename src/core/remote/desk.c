/* The remote desktop's host side (docs/design/remote/desktop.md, plan 19 D3): <data>/desk/desk.json (0600: allowed,
 * the direct port, its key), the desk agent (`<this program> --desk-agent`, src/desk/agent.c) started and watched while
 * it is allowed, and the grants it makes for the clients that ask (CMD_DESK_OPEN -> EV_DESK).
 *
 * The core runs no engine and no libnpf of the desk: the agent has its own node and the screen. Between them the
 * agent's standard input and output, one libyremote proto/grant.h message a line (ask in; give, viewers out), each at
 * most YR_GRANT_MSG_MAX bytes. An agent that ends is started again in a second, unless it ended DESK_RESTARTS times
 * within DESK_WINDOW seconds: then not, and why is in RK_DESK. Loop thread only.
 *
 * The agent's node on the platform joins the account this computer is in (its relays are billed there and it makes share
 * codes): the agent says its number and account ("node"), the core asks the host's helper for a claim code for that
 * number (remote/host.c "claim_desk") and hands it to the agent ("claim"), which logs in with it. */
#include "core/core_internal.h"
#include "core/lanes.h"
#include "core/res.h"
#include "base/sha256.h"
#include "os/daemon.h"
#include "os/fs.h"
#include "proto/route.h"
#include "proto/platform.h"
#include "os/net.h"
#include "core/remote/hostcfg.h"
#include "yremote/proto/grant.h"
#include "yremote/os/admin.h"
#include "yremote/os/spawn.h"
#include "yremote/os/svc.h"
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <signal.h>
#endif

#define DESK_PORT 47392           /* the agent's direct port when none is set (the remote host's + 1) */
#define DESK_RESTARTS 3
#define DESK_WINDOW 60.0
#define DESK_ASKS 8               /* grants asked and not answered yet; one more: refused at once (core-desk-busy) */
#define DESK_ASK_S 20.0           /* an ask the agent did not answer in this time: refused (core-desk-timeout) */
#define DESK_LINE_MAX (YR_GRANT_MSG_MAX + 1)
#define DESK_CFG_MAX 4096
#define DESK_CLAIM_SETTLE 3.0     /* s after the node said it is online without an account: it may be about to say one */
#define DESK_CLAIM_S 60.0         /* a claim not taken: again after this, doubled each time to DESK_CLAIM_MAX_S */
#define DESK_CLAIM_MAX_S 600.0
#define DESK_CLAIM_OLD_S 3600.0   /* a platform that does not know claim_new (before 2026-12-23) */
#define DESK_OFFER_MS 10000       /* the service's answer about a platform's config: none in this time, asked again later */
#define DESK_OLD_LOOKS 3          /* looks that found no pipe for the platform's config, one after another: the service is an older version's (ol_*) */
#define DESK_OLD_EVERY_MS 1000    /* between them */
#define DESK_PERMS_VIEW 1u        /* libyremote's YR_PERM_VIEW (proto/caps.h; not included: the core needs only this) */
#define DESK_PERMS_ALL 63u        /* YR_PERM_ALL: what an ask that names nothing gets */
#define DESK_PERMS_FILES 64u      /* YR_PERM_FS: browse the disks and move files; given only when the ask names it */
#define DESK_PERMS_PORTS 256u     /* YR_PERM_FWD: ports forwarded to this computer itself (not on into its network); the same */
#define DESK_PERMS_MORE (DESK_PERMS_FILES | DESK_PERMS_PORTS)   /* everything of that sort (libyremote's YR_PERM_GRANTABLE less ALL) */

static struct {
    bool allowed_here;           /* a core of its own process (yc_desk_init); an in-process one runs no agent */
    bool allow;                  /* desk.json */
    int port;
    uint8_t psk[32];
    bool have_cfg;
    uv_process_t proc;
    uv_pipe_t in, out;           /* the agent's standard input (we write) and output (we read) */
    bool running, wanted, stopping, in_open, out_open;
    double starts[DESK_RESTARTS];
    int nstarts;
    char why[160];
    uv_timer_t again, tick;
    bool timer, tick_on;
    char line[DESK_LINE_MAX];
    size_t nline;
    bool skipping;
    struct { uint32_t id, client, seq; double at; yr_gask a; } asks[DESK_ASKS];
    int nasks;
    uint32_t next_id;
    char viewers[YR_GRANT_MSG_MAX + 1];   /* the agent's last "viewers" line ("" none) */
    uint64_t gives, refusals;    /* counts (the self test's) */
    bool host_on;                /* remote on (the agent runs only then)*/
    /* Windows' service mode (D6): the service's session process asked instead, on its pipe */
    bool service;                /* installed (yr_svc_installed), as last looked */
    uv_pipe_t sp;
    uv_connect_t sc;
    bool sp_open, sp_up, sp_connecting;
    uv_timer_t sp_timer;
    bool sp_timer_on;
    bool svc_old;                /* it is an older version's, without the platform's pipe (ol_*): to be installed again once */
    bool more_old;               /* the service is an older version's that does not know DESK_PERMS_MORE (seen by its give) */
    bool rekey_due;              /* a device revoked while the service was not reached: its key changed when it is */
    bool admin_busy;             /* an install or uninstall running (elevated) */
} D;

/* the agent's node on the platform and its way into this computer's account */
static struct {
    yr_gnode node;               /* as the agent last said (zeros: none) */
    bool owned;                  /* this computer is in an account, online (hostrun.c) */
    bool busy;                   /* the helper asked for a code */
    int tries;
    double next;                 /* not before */
    char why[64];                /* why the last claim was not taken: an error key ("" none) */
    uint64_t claims;             /* codes handed to the agent (the self test's) */
} N;

static bool desk_can(void) {
#if defined(__APPLE__) || defined(_WIN32)
    return true;
#else
    return getenv("YCODE_DESK_TEST_SOURCE") != NULL;   /* (no screen capture here: docs/design/remote/desktop.md "不做"; a test's computer) */
#endif
}

/* ---- desk.json ---- */

static char *cfg_path(void) { return yb_printf("%s/desk/desk.json", CORE.data_dir); }

typedef struct { bool allow, have; int port; uint8_t psk[32]; } desk_cfg;

static desk_cfg cfg_read(void) {   /* desk.json (any thread) */
    desk_cfg c = { .port = DESK_PORT };
    char *p = cfg_path();
    size_t n = 0;
    char *t = yb_fs_read(p, DESK_CFG_MAX, &n);   /* (a small file, at start and when it changed: as host.json) */
    free(p);
    yyjson_doc *d = t ? yyjson_read(t, n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    if (yyjson_is_obj(o)) {
        c.allow = yyjson_get_bool(yyjson_obj_get(o, "allow"));
        int port = (int)yyjson_get_int(yyjson_obj_get(o, "port"));
        if (port > 0 && port < 65536) c.port = port;
        const char *k = yyjson_get_str(yyjson_obj_get(o, "psk"));
        if (k && strlen(k) == 64) {
            c.have = true;
            for (int i = 0; i < 32; i++) {
                unsigned v;
                if (sscanf(k + 2 * i, "%2x", &v) != 1) { c.have = false; break; }
                c.psk[i] = (uint8_t)v;
            }
        }
    }
    yyjson_doc_free(d);
    if (t) { memset(t, 0, n); free(t); }
    return c;
}

static void cfg_load(void) {
    desk_cfg c = cfg_read();
    D.allow = c.allow;
    D.have_cfg = c.have;
    D.port = c.port;
    memcpy(D.psk, c.psk, 32);
    memset(&c, 0, sizeof c);
    if (getenv("YCODE_DESK_PORT")) { int p2 = atoi(getenv("YCODE_DESK_PORT")); if (p2 > 0 && p2 < 65536) D.port = p2; }   /* (tests) */
}

/* desk.json changed: read, one thing of it changed, written (one at a time: the serial "deskcfg") */
typedef struct { int allow; /* -1 as it is */ bool rekey; } save_job;
static void save_work(void *u) {
    save_job *j = u;
    desk_cfg c = cfg_read();
    if (j->rekey && !c.have) return;   /* (never allowed: no key to change) */
    if (j->allow >= 0) c.allow = j->allow != 0;
    if ((j->rekey || !c.have) && uv_random(NULL, NULL, c.psk, sizeof c.psk, 0, NULL) != 0) abort();
    char hex[65];
    for (int i = 0; i < 32; i++) yb_snprintf(hex + 2 * i, 3, "%02x", c.psk[i]);
    char *dir = yb_printf("%s/desk", CORE.data_dir), *p = cfg_path();
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    char *json = yb_printf("{\"allow\":%s,\"port\":%d,\"psk\":\"%s\"}\n", c.allow ? "true" : "false", c.port, hex);
    yb_fs_write_atomic(p, json, strlen(json), YB_FS_FILE_PRIVATE, NULL);
    memset(json, 0, strlen(json));
    memset(hex, 0, sizeof hex);
    memset(&c, 0, sizeof c);
    free(json); free(dir); free(p);
}
static void desk_apply(void);
static void restart_agent(void);
static void save_after(void *u, bool ran) {
    (void)ran;
    bool rekey = ((save_job *)u)->rekey;
    free(u);
    desk_apply();
    if (rekey && !D.service) restart_agent();   /* (it reads its key at its start) */
}
static void cfg_save(int allow, bool rekey) {
    save_job *j = yb_calloc(1, sizeof *j);
    j->allow = allow;
    j->rekey = rekey;
    yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "deskcfg" };
    yb_sched(&o, save_work, save_after, j);
}

/* ---- the agent ---- */

static void start(void);
static void on_closed(uv_handle_t *h) { (void)h; D.running = false; }
static void pipe_closed(uv_handle_t *h) { (void)h; }

static void pipes_close(void) {
    if (D.in_open) { D.in_open = false; uv_close((uv_handle_t *)&D.in, pipe_closed); }
    if (D.out_open) { D.out_open = false; uv_close((uv_handle_t *)&D.out, pipe_closed); }
}

static void answer(uint32_t client, uint32_t seq, const char *give, const char *why) {
    yc_msg *m = yc_msg_new(EV_DESK);
    m->i1 = give ? 1 : 0;
    m->seq = seq;
    if (give) m->s1 = yb_strdup(give);
    else m->s2 = yb_strdup(why);
    m->to = yc_client_bit(client);
    yc_emit(m);
    if (give) D.gives++; else D.refusals++;
}

static void fail_asks(const char *why) {
    for (int i = 0; i < D.nasks; i++) answer(D.asks[i].client, D.asks[i].seq, NULL, why);
    D.nasks = 0;
}

int yc_desk_viewers(void);
static bool tell_agent(const char *line, size_t n);

/* ---- the desk node's account ---- */

static void node_gone(void) { memset(&N.node, 0, sizeof N.node); }   /* (the agent ended) */

static void on_node(const yr_gnode *n) {
    bool fresh = n->number != N.node.number || n->online != N.node.online || n->account != N.node.account;
    N.node = *n;
    if (n->account) { N.tries = 0; N.why[0] = 0; }
    else if (n->error[0]) yb_snprintf(N.why, sizeof N.why, "%s", n->error);
    if (fresh && !n->account && !N.tries) N.next = yb_now() + DESK_CLAIM_SETTLE;
    yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL });
}

typedef struct { char number[24]; char out[128]; bool ok; } claim_job;
static void claim_work(void *u) {   /* NET: the helper's round trip to the platform */
    claim_job *j = u;
    char json[96];
    yb_snprintf(json, sizeof json, "{\"op\":\"claim_desk\",\"number\":\"%s\"}", j->number);
    j->ok = yc_remote_host_ask("desk", json, "code", j->out, sizeof j->out);
}
static void claim_after(void *u, bool ran) {
    claim_job *j = u;
    N.busy = false;
    double wait = DESK_CLAIM_S * (double)(1 << (N.tries < 4 ? N.tries : 4));
    if (wait > DESK_CLAIM_MAX_S) wait = DESK_CLAIM_MAX_S;
    N.tries++;
    if (ran && j->ok) {
        yr_gclaim c;
        memset(&c, 0, sizeof c);
        yb_snprintf(c.code, sizeof c.code, "%s", j->out);
        char line[128];
        size_t n = yr_gclaim_json(&c, line, sizeof line);
        N.why[0] = 0;
        if (n && tell_agent(line, n)) N.claims++;
        memset(&c, 0, sizeof c);
        memset(line, 0, sizeof line);
    } else {
        yb_snprintf(N.why, sizeof N.why, "%s", ran ? j->out : "cancelled");
        if (!strcmp(N.why, "unsupported_type")) wait = DESK_CLAIM_OLD_S;
        fprintf(stderr, "ycode core: the desk node is not in this computer's account: %s (again in %.0f s)\n", N.why, wait);
    }
    N.next = yb_now() + wait;
    memset(j, 0, sizeof *j);
    free(j);
    yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL });
}

static void claim_check(void) {   /* each second */
    if (N.busy || !N.owned || !N.node.number || !N.node.online || N.node.account || !D.running || CORE.quitting || yb_now() < N.next) return;
    N.busy = true;
    claim_job *j = yb_calloc(1, sizeof *j);
    yb_snprintf(j->number, sizeof j->number, "%llu", (unsigned long long)N.node.number);
    yb_task_opts o = { .lane = YC_LANE_NET, .prio = YC_PRIO_BACKGROUND, .key = "desk-claim" };
    yb_sched(&o, claim_work, claim_after, j);
}

void yc_desk_host_owned(bool owned) {
    if (owned == N.owned) return;
    N.owned = owned;
    N.tries = 0;
    N.why[0] = 0;
    N.next = yb_now() + DESK_CLAIM_SETTLE;
    yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL });
}

/* the tray's mark (EV_DESK_VIEWED to the in-process client: the tray; none, nothing) */
static void tell_tray(void) {
    if (!yc_clients_inproc()) return;
    static int told = -1;
    int n = yc_desk_viewers();
    if (n == told) return;
    told = n;
    yc_msg *m = yc_msg_new(EV_DESK_VIEWED);
    m->i1 = n;
    m->to = yc_client_bit(1);   /* (clients.c's INPROC_ID) */
    yc_emit(m);
}

static bool ask_agent(uint32_t client, uint32_t seq, yr_gask *a);
/* An ask an older service cannot give what it is for: nothing but looking would be left of it. NULL: go on with the rest */
static const char *old_why(unsigned perms) {
    if (perms & DESK_PERMS_ALL & ~DESK_PERMS_VIEW) return NULL;
    return perms & DESK_PERMS_FILES ? "core-desk-files-old" : "core-desk-ports-old";
}

static void on_line(const char *s, size_t n) {
    yr_ggive g;
    yr_gviewers v;
    int k = yr_gmsg_parse(s, n, NULL, &g, &v);
    if (k == YR_GMSG_VIEWERS) {
        if (n < sizeof D.viewers && (strlen(D.viewers) != n || memcmp(D.viewers, s, n))) {
            memcpy(D.viewers, s, n);
            D.viewers[n] = 0;
            yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL });
            tell_tray();
        }
        return;
    }
    if (k == YR_GMSG_NODE) { yr_gnode nd; if (yr_gnode_parse(s, n, &nd)) on_node(&nd); return; }
    if (k != YR_GMSG_GIVE) return;
    for (int i = 0; i < D.nasks; i++) {
        if (D.asks[i].id != g.id) continue;
        uint32_t client = D.asks[i].client, seq = D.asks[i].seq;
        yr_gask a = D.asks[i].a;
        memmove(&D.asks[i], &D.asks[i + 1], sizeof D.asks[0] * (size_t)(D.nasks - i - 1));
        D.nasks--;
        if (g.ok && (a.perms & DESK_PERMS_MORE & ~g.perms)) {
            /* a service installed by an older version (libyremote before 0.2.0) lets one asked for more than
             * DESK_PERMS_ALL only look: asked again without. This give is used by nobody and is over in a minute */
            if (!D.more_old) { D.more_old = true; yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL }); }
            const char *old = old_why(a.perms);
            a.perms &= DESK_PERMS_ALL;
            if (old) answer(client, seq, NULL, old);
            else if (!ask_agent(client, seq, &a)) answer(client, seq, NULL, "core-desk-refused");
        } else if (g.ok) {
            char *t = yb_strndup(s, n);
            answer(client, seq, t, NULL);
            memset(t, 0, n);
            free(t);
        } else {
            const char *why = !strcmp(g.why, "screen") ? "core-desk-screen" : !strcmp(g.why, "platform") || !strcmp(g.why, "account")
                            ? "core-desk-platform" : !strcmp(g.why, "busy") ? "core-desk-busy" : "core-desk-refused";
            answer(client, seq, NULL, why);
        }
        break;
    }
    memset(&g, 0, sizeof g);
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    static char buf[4096];
    b->base = buf;
    b->len = sizeof buf;
}

static void on_read(uv_stream_t *st, ssize_t n, const uv_buf_t *b) {
    (void)st;
    if (n < 0) { if (D.out_open) { D.out_open = false; uv_close((uv_handle_t *)&D.out, pipe_closed); } return; }
    for (ssize_t i = 0; i < n; i++) {
        char c = b->base[i];
        if (c == '\n') {
            if (!D.skipping && D.nline) on_line(D.line, D.nline);
            D.nline = 0;
            D.skipping = false;
        } else if (!D.skipping) {
            if (D.nline == sizeof D.line - 1) { D.skipping = true; D.nline = 0; continue; }   /* (too long: dropped whole) */
            D.line[D.nline++] = c;
        }
    }
    memset(b->base, 0, (size_t)n);   /* (a grant's token went through it) */
}

static void exited(uv_process_t *p, int64_t status, int sig) {
    (void)p;
    pipes_close();
    node_gone();
    fail_asks("core-desk-refused");
    D.viewers[0] = 0;
    yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL });
    tell_tray();
    fprintf(stderr, "ycode core: the desk agent ended (status %lld, signal %d)\n", (long long)status, sig);
    uv_close((uv_handle_t *)&D.proc, on_closed);
    if (!D.wanted || D.stopping || CORE.quitting) return;
    double now = yb_now();
    int recent = 0;
    for (int i = 0; i < D.nstarts; i++) recent += now - D.starts[i] < DESK_WINDOW;
    if (recent >= DESK_RESTARTS) {
        yb_snprintf(D.why, sizeof D.why, "ended %d times within %.0f s (last: status %lld, signal %d)", recent, DESK_WINDOW, (long long)status, sig);
        fprintf(stderr, "ycode core: the desk agent is not started again: %s\n", D.why);
        D.wanted = false;
        return;
    }
    if (!D.timer) { uv_timer_init(&CORE.loop, &D.again); D.timer = true; }
    uv_timer_start(&D.again, (uv_timer_cb)start, 1000, 0);
}

static void start(void) {
    if (D.running || !D.wanted || CORE.quitting) return;
    char *exe = yb_self_exe(), *log = yb_printf("%s/desk/desk-agent.log", CORE.data_dir);
    if (!exe) { free(log); return; }
    uv_fs_t req;
    uv_file fd = uv_fs_open(NULL, &req, log, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_APPEND, 0600, NULL);   /* (once a start) */
    uv_fs_req_cleanup(&req);
    char *args[] = { exe, "--desk-agent", NULL };
    uv_pipe_init(&CORE.loop, &D.in, 0);
    uv_pipe_init(&CORE.loop, &D.out, 0);
    uv_stdio_container_t io[3] = { { .flags = UV_CREATE_PIPE | UV_READABLE_PIPE, .data.stream = (uv_stream_t *)&D.in },
                                   { .flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE, .data.stream = (uv_stream_t *)&D.out },
                                   { .flags = fd >= 0 ? UV_INHERIT_FD : UV_IGNORE, .data.fd = fd } };
    uv_process_options_t o = { .exit_cb = exited, .file = exe, .args = args, .stdio = io, .stdio_count = 3, .flags = UV_PROCESS_WINDOWS_HIDE };
    int rc = uv_spawn(&CORE.loop, &D.proc, &o);
    if (fd >= 0) { uv_fs_close(NULL, &req, fd, NULL); uv_fs_req_cleanup(&req); }
    free(exe);
    free(log);
    if (rc != 0) {
        uv_close((uv_handle_t *)&D.in, NULL);
        uv_close((uv_handle_t *)&D.out, NULL);
        yb_snprintf(D.why, sizeof D.why, "not started: %s", uv_strerror(rc));
        D.wanted = false;
        return;
    }
    D.in_open = D.out_open = true;
    D.nline = 0;
    D.skipping = false;
    uv_read_start((uv_stream_t *)&D.out, on_alloc, on_read);
    D.running = true;
    if (D.nstarts == DESK_RESTARTS) { memmove(D.starts, D.starts + 1, sizeof D.starts[0] * (DESK_RESTARTS - 1)); D.nstarts--; }
    D.starts[D.nstarts++] = yb_now();
    fprintf(stderr, "ycode core: the desk agent started (pid %d)\n", D.proc.pid);
}

static void agent_stop(void) {   /* its standard input closed: it ends its sessions, then itself (it reads EOF) */
    if (!D.running || uv_is_closing((uv_handle_t *)&D.proc)) return;
    if (D.in_open) { D.in_open = false; uv_close((uv_handle_t *)&D.in, pipe_closed); }
    else uv_process_kill(&D.proc, SIGTERM);
}

/* ---- the platform's config for the desk node (desktop.md "进程": a "yremote" model device on the platform this
 * machine is on) ----
 * remote/platform.json (the remote host's: the "ycode" model) names the platform; its "yremote" model's config is
 * https://<its web address>/.well-known/ycode-platform.json?model=yremote (the platform's CONTRACT.md 4b), kept as
 * desk/platform.json for the agent. Fetched when the desk is wanted and there is none, or the platform is another;
 * the agent started again when it changed. Without a platform the agent is direct only.
 * Not fetched (no answer, a platform too old to have the model): asked again later, further and further apart
 * (yc_desk_platform_wait), so a platform upgraded is found without anybody switching anything.
 * The service mode: its node reads the service's own folder, which only the system and administrators may write. The
 * same file is offered to its session process (YC_DESK_PLATFORM_PIPE), once each time this core has another one: who
 * asks and what it is are checked there. Taken: the service is asked to start again ("rekey": the viewers come back). */
typedef struct {   /* one offer on its way */
    uv_pipe_t p;
    uv_connect_t c;
    uv_write_t w;
    uv_timer_t t;
    uint8_t head[4];
    char *config; size_t n;
    unsigned char sha[32];
    bool ended;
    int open;                    /* handles not closed yet */
} pf_offer;
static struct {
    uint64_t req;
    bool busy;                   /* one look, fetch or offer at a time */
    bool again;                  /* asked for meanwhile: looked at once more after it */
    int tries;                   /* fetches and offers that came to nothing, one after another */
    double next;                 /* looked at again then (0: only when something changes) */
    bool told;                   /* the service answered about the config with this hash */
    unsigned char told_sha[32];
    pf_offer *offer;
} PF;

typedef struct { char url[400]; char id[17]; bool have; bool same; bool ok; char *config; size_t n; } pf_job;

static void pf_check(void);
static void pf_free(pf_job *j) { free(j->config); free(j); }
static void pf_end(void) {   /* the look (fetch, offer) over */
    PF.busy = false;
    bool again = PF.again;
    PF.again = false;
    if (again && D.wanted && !CORE.quitting) pf_check();
}
static void pf_settled(void) { PF.tries = 0; PF.next = 0; pf_end(); }
static void pf_later(bool answered) {
    double w = yc_desk_platform_wait(PF.tries++, answered);
    const char *t = getenv("YCODE_DESK_PLATFORM_S");   /* (tests: seconds between two tries) */
    if (t && atof(t) > 0) w = atof(t);
    PF.next = yb_now() + w;
    fprintf(stderr, "ycode core: the desk node's platform config: again in %.0f s\n", w);
    pf_end();
}

static void pf_look(void *u) {   /* IO: which platform this machine is on, and whether the desk's copy is of it */
    pf_job *j = u;
    char *rp = yb_printf("%s/remote/platform.json", CORE.data_dir), *dp = yb_printf("%s/desk/platform.json", CORE.data_dir);
    size_t n = 0;
    char *t = yb_fs_read(rp, YC_PLATFORM_MAX, &n);
    yc_platform p;
    const char *why = NULL;
    if (t && yc_platform_parse(t, n, &p, &why)) {
        char web[300];
        yc_link_web_base(p.server_url, web, sizeof web);
        if (web[0]) {
            j->have = true;
            yb_snprintf(j->id, sizeof j->id, "%s", p.id);
            yb_snprintf(j->url, sizeof j->url, "%s/.well-known/ycode-platform.json?model=yremote", web);
        }
        yc_platform_free(&p);
    }
    free(t);
    n = 0;
    t = yb_fs_read(dp, YC_PLATFORM_MAX, &n);
    if (t && j->have && yc_platform_parse_desk(t, n, &p, &why)) { j->same = !strcmp(p.id, j->id); yc_platform_free(&p); }
    if (j->same) { j->config = t; j->n = n; }   /* (for the service) */
    else free(t);
    free(rp); free(dp);
}

static void pf_write(void *u) {
    pf_job *j = u;
    char *dir = yb_printf("%s/desk", CORE.data_dir), *dp = yb_printf("%s/platform.json", dir);
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    j->ok = yb_fs_write_atomic(dp, j->config, j->n, YB_FS_FILE_PRIVATE, NULL);
    free(dir); free(dp);
}
static void pf_written(void *u, bool ran) {
    pf_job *j = u;
    bool ok = ran && j->ok;
    fprintf(stderr, "ycode core: the desk node's platform config (%s) %s\n", j->id, ok ? "kept" : "not written");
    pf_free(j);
    if (!ok) { pf_later(false); return; }
    if (D.service) PF.again = true;   /* (looked at again: it is this machine's now, the service offered it) */
    else restart_agent();
    pf_settled();
}

static void pf_done(void *u, uint64_t id, const yb_net_result *r) {
    pf_job *j = u;
    (void)id;
    PF.req = 0;
    yc_platform p;
    const char *why = NULL;
    bool answered = r->err == YB_NET_OK && (r->status == 200 || r->status == 404);   /* (its own word: it has none; else it may be down) */
    if (r->err == YB_NET_OK && r->status == 200 && r->body && yc_platform_parse_desk(r->body, r->nbody, &p, &why)) {
        bool ok = !strcmp(p.id, j->id);
        yc_platform_free(&p);
        if (ok) {
            j->config = yb_strndup(r->body, r->nbody);
            j->n = r->nbody;
            yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP, .serial = "deskcfg" };
            yb_sched(&o, pf_write, pf_written, j);
            return;
        }
        why = "another platform's";
    }
    if (answered) fprintf(stderr, "ycode core: the platform has no \"yremote\" model config (status %d%s%s): the desk is direct only for now\n", r->status, why ? ", " : "", why ? why : "");
    else fprintf(stderr, "ycode core: the desk node's platform config not fetched (status %d err %d): direct only for now\n", r->status, r->err);
    pf_free(j);
    pf_later(answered);
}

/* where the service's pipe of this name is */
static void svc_pipe(const char *name, char *out, size_t cap) {
#ifdef _WIN32
    yb_snprintf(out, cap, "\\\\.\\pipe\\%s", name);
#else
    const char *d = getenv("YCODE_DESK_TEST_SERVICE");   /* (no service there: tests/desk-service-check.sh's folder) */
    yb_snprintf(out, cap, "%s/%s", d ? d : "/tmp", name);
#endif
}

static void of_closed(uv_handle_t *h) {
    pf_offer *f = h->data;
    if (--f->open) return;
    free(f->config);
    free(f);
}
static void of_end(pf_offer *f, int got) {   /* got: the service's byte; 0 none */
    if (f->ended) return;
    f->ended = true;
    PF.offer = NULL;
    uv_close((uv_handle_t *)&f->p, of_closed);
    uv_close((uv_handle_t *)&f->t, of_closed);
    if (CORE.quitting) { PF.busy = false; return; }
    if (got != YC_DESK_PF_SAME && got != YC_DESK_PF_TAKEN && got != YC_DESK_PF_REFUSED) {
        fprintf(stderr, "ycode core: the desk service did not take the platform's config (%s)\n", got ? "it could not write it" : "no answer");
        pf_later(false);
        return;
    }
    PF.told = true;
    memcpy(PF.told_sha, f->sha, sizeof PF.told_sha);
    fprintf(stderr, "ycode core: the desk service %s\n", got == YC_DESK_PF_SAME ? "is on this platform" : got == YC_DESK_PF_TAKEN ? "took the platform's config: it starts again" : "refused the platform's config");
    if (got == YC_DESK_PF_TAKEN) {
        static const char rekey[] = "{\"msg\":\"rekey\"}";
        D.rekey_due = !(D.sp_up && tell_agent(rekey, sizeof rekey - 1));   /* (else when it is reached) */
    }
    pf_settled();
}
static void of_late(uv_timer_t *t) { of_end(t->data, 0); }
static void of_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    static char buf[16];
    b->base = buf;
    b->len = sizeof buf;
}
static void of_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) { if (n) of_end(s->data, n > 0 ? (unsigned char)b->base[0] : 0); }
static void of_wrote(uv_write_t *w, int st) { if (st) of_end(w->data, 0); }
static void of_connected(uv_connect_t *c, int st) {
    pf_offer *f = c->data;
    if (f->ended) return;
    uv_buf_t b[2] = { uv_buf_init((char *)f->head, 4), uv_buf_init(f->config, (unsigned)f->n) };
    if (st || uv_write(&f->w, (uv_stream_t *)&f->p, b, 2, of_wrote) || uv_read_start((uv_stream_t *)&f->p, of_alloc, of_read)) of_end(f, 0);
}
static void pf_offer_start(char *config, size_t n, const unsigned char sha[32]) {   /* (config: its own from now on) */
    pf_offer *f = yb_calloc(1, sizeof *f);
    f->config = config;
    f->n = n;
    memcpy(f->sha, sha, 32);
    for (int i = 0; i < 4; i++) f->head[i] = (uint8_t)(n >> (8 * i));
    uv_pipe_init(&CORE.loop, &f->p, 0);
    uv_timer_init(&CORE.loop, &f->t);
    f->open = 2;
    f->p.data = f->t.data = f->c.data = f->w.data = f;
    PF.offer = f;
    uv_timer_start(&f->t, of_late, DESK_OFFER_MS, 0);
    char name[1100];
    svc_pipe(YC_DESK_PLATFORM_PIPE, name, sizeof name);
    uv_pipe_connect(&f->c, &f->p, name, of_connected);
}

static void pf_looked(void *u, bool ran) {
    pf_job *j = u;
    if (!ran || !j->have || !D.wanted) { pf_free(j); pf_settled(); return; }
    if (j->same) {
        unsigned char sha[32];
        yb_sha256_of(j->config, j->n, sha);
        if (!D.service || !D.sp_up || D.svc_old || (PF.told && !memcmp(sha, PF.told_sha, 32))) { pf_free(j); pf_settled(); return; }   /* (not reached: sp_connected looks again; an older version's: ol_set) */
        pf_offer_start(j->config, j->n, sha);
        free(j);
        return;
    }
    yb_net_req q = { .url = j->url, .total_ms = 20000, .idle_ms = 15000, .max_body = YC_PLATFORM_MAX, .collect = true };
    yb_net_cb cb = { .on_done = pf_done };
    PF.req = yb_net_start(&q, &cb, j);
    if (!PF.req) { pf_free(j); pf_later(false); }
}

static void pf_check(void) {
    if (PF.busy) { PF.again = true; return; }
    PF.busy = true;
    yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .key = "desk-platform" };
    yb_sched(&o, pf_look, pf_looked, yb_calloc(1, sizeof(pf_job)));
}
static void pf_changed(void) { PF.tries = 0; PF.next = 0; pf_check(); }   /* (something was switched or set: now) */

/* ---- a service installed by an older version ----
 * It runs its own copy of the program (%ProgramFiles%\YCode), which the app's updates do not touch; one from before the
 * platform's pipe never gets a platform's config. RK_DESK's "service_old": the settings say to install it again once.
 * The pipes tell: the session process makes the platform's before the grants' and keeps both, so the grants' connected
 * and the platform's missing, DESK_OLD_LOOKS times in a row on that one connection, is an older version. (Once is not:
 * on Windows a pipe is missing for a moment between two callers, and while the session process ends.) A service that is
 * down or starting has no grants' pipe: nothing is looked at, and what was found before stays until it is reached again. */
typedef struct { uv_pipe_t p; uv_connect_t c; unsigned conn; } ol_try;
static struct {
    uv_timer_t t;
    bool timer;
    unsigned conn;               /* counts the grants' connections: a look made on one before says nothing */
    int missing;                 /* in a row */
} OL;

static void ol_set(bool old) {
    if (D.svc_old == old) return;
    D.svc_old = old;
    fprintf(stderr, "ycode core: the desk service %s\n", old ? "was installed by an older version: it has to be installed again once" : "takes a platform's config now: not an older version's any more");
    if (!old && D.wanted) pf_changed();   /* (the platform's config: now) */
    yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL });
}
static void ol_closed(uv_handle_t *h) { free(h->data); }
static void ol_connected(uv_connect_t *c, int st) {
    ol_try *o = c->data;
    bool now = o->conn == OL.conn && D.sp_up && !CORE.quitting;
    if (!uv_is_closing((uv_handle_t *)&o->p)) uv_close((uv_handle_t *)&o->p, ol_closed);   /* (nothing is said on it) */
    if (!now) return;
    if (st != UV_ENOENT && st != UV_ECONNREFUSED) {   /* (refused: a socket nobody listens on, not Windows') */
        uv_timer_stop(&OL.t);
        if (!st) ol_set(false);
    } else if (++OL.missing >= DESK_OLD_LOOKS) {
        uv_timer_stop(&OL.t);
        ol_set(true);
    }
}
static void ol_look(uv_timer_t *t) {
    (void)t;
    if (!D.sp_up || CORE.quitting) { uv_timer_stop(&OL.t); return; }
    ol_try *o = yb_calloc(1, sizeof *o);
    o->conn = OL.conn;
    o->p.data = o->c.data = o;
    uv_pipe_init(&CORE.loop, &o->p, 0);
    char name[1100];
    svc_pipe(YC_DESK_PLATFORM_PIPE, name, sizeof name);
    uv_pipe_connect(&o->c, &o->p, name, ol_connected);
}
static void ol_start(void) {   /* the grants' pipe connected, or the service installed again */
    if (!OL.timer) { uv_timer_init(&CORE.loop, &OL.t); uv_unref((uv_handle_t *)&OL.t); OL.timer = true; }
    OL.conn++;
    OL.missing = 0;
    uv_timer_start(&OL.t, ol_look, DESK_OLD_EVERY_MS, DESK_OLD_EVERY_MS);
}

/* ---- Windows' service mode: the session process's pipe (connected while the desk is wanted; again every 2 s) ---- */

static void sp_closed(uv_handle_t *h) { (void)h; D.sp_open = false; }
static void sp_down(void) {
    if (D.sp_open && !uv_is_closing((uv_handle_t *)&D.sp)) uv_close((uv_handle_t *)&D.sp, sp_closed);
    if (D.sp_up) { D.sp_up = false; D.running = false; node_gone(); fail_asks("core-desk-refused"); D.viewers[0] = 0; yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL }); }
    D.sp_connecting = false;
}
static void sp_read(uv_stream_t *st, ssize_t n, const uv_buf_t *b) { if (n < 0) { sp_down(); return; } on_read(st, n, b); }
static void sp_connected(uv_connect_t *c, int status) {
    (void)c;
    D.sp_connecting = false;
    if (status != 0) { sp_down(); return; }
    D.sp_up = true;
    D.running = true;
    D.nline = 0;
    D.skipping = false;
    uv_read_start((uv_stream_t *)&D.sp, on_alloc, sp_read);
    static const char hello[] = "{\"msg\":\"hello\"}";   /* (it knows who this is only once something is read: Windows' pipes) */
    tell_agent(hello, sizeof hello - 1);
    static const char rekey[] = "{\"msg\":\"rekey\"}";
    if (D.rekey_due && tell_agent(rekey, sizeof rekey - 1)) D.rekey_due = false;
    fprintf(stderr, "ycode core: the desk service's session process reached\n");
    ol_start();
    if (!PF.next) pf_check();   /* (the platform's config, when it was not offered yet; one that failed waits its time) */
    yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL });
}
static void sp_try(uv_timer_t *t) {
    (void)t;
    if (!D.service || !D.wanted || D.sp_up || D.sp_connecting || D.sp_open || CORE.quitting) return;
    char name[1100];
    svc_pipe(YC_DESK_GRANTS_PIPE, name, sizeof name);
    uv_pipe_init(&CORE.loop, &D.sp, 0);
    D.sp_open = true;
    D.sp_connecting = true;
    uv_pipe_connect(&D.sc, &D.sp, name, sp_connected);
}

static void restart_agent(void) {   /* (its config changed: ended, started again by exited()) */
    if (!D.running || !D.wanted || D.service) return;
    static const char rekey[] = "{\"msg\":\"rekey\"}";   /* (its viewers told it comes back, not that it is over: they ask for a new grant) */
    tell_agent(rekey, sizeof rekey - 1);
    D.nstarts = 0;
    agent_stop();
}

static void desk_apply(void) {
    cfg_load();
    D.host_on = yc_remote_host_enabled();   /* remote on: nobody could ask for a grant otherwise */
#ifdef _WIN32
    D.service = yr_svc_installed(YC_DESK_SERVICE);   /* (the service mode: its session process, not an agent of ours) */
#else
    D.service = getenv("YCODE_DESK_TEST_SERVICE") != NULL;
#endif
    if (!D.service) PF.told = D.svc_old = D.more_old = false;   /* (one installed later is told anew) */
    bool want = D.allowed_here && D.allow && D.have_cfg && desk_can() && D.host_on;
    if (D.service) {
        D.wanted = want;
        if (D.running && !D.sp_up) { D.stopping = true; agent_stop(); D.stopping = false; }   /* (an agent of ours before: ended) */
        if (want) {
            if (!D.sp_timer_on) { uv_timer_init(&CORE.loop, &D.sp_timer); uv_unref((uv_handle_t *)&D.sp_timer); D.sp_timer_on = true; }
            uv_timer_start(&D.sp_timer, sp_try, 0, 2000);
            pf_changed();
        } else sp_down();
        yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL });
        return;
    }
    if (D.sp_up || D.sp_open) sp_down();
    D.wanted = want;
    if (want && !D.running) { D.why[0] = 0; D.nstarts = 0; start(); }
    if (want) pf_changed();
    else if (!want && D.running) { D.stopping = true; agent_stop(); D.stopping = false; }
    yc_res_invalidate((yc_rkey){ RK_DESK, 0, 0, NULL });
}

static void on_tick(uv_timer_t *t) {   /* asks the agent left unanswered */
    (void)t;
    double now = yb_now();
    for (int i = D.nasks - 1; i >= 0; i--)
        if (now - D.asks[i].at > DESK_ASK_S) {
            answer(D.asks[i].client, D.asks[i].seq, NULL, "core-desk-timeout");
            memmove(&D.asks[i], &D.asks[i + 1], sizeof D.asks[0] * (size_t)(D.nasks - i - 1));
            D.nasks--;
        }
    claim_check();
    if (PF.next && now >= PF.next && D.wanted && !PF.busy && !CORE.quitting) { PF.next = 0; pf_check(); }
}

void yc_desk_init(void) {
    D.allowed_here = true;
    uv_timer_init(&CORE.loop, &D.tick);
    uv_timer_start(&D.tick, on_tick, 1000, 1000);
    uv_unref((uv_handle_t *)&D.tick);
    D.tick_on = true;
    desk_apply();
}

void yc_desk_host_changed(void) { if (D.allowed_here) desk_apply(); }   /* (hostrun.c: remote switched on or off) */

void yc_desk_stop(void) {
    D.wanted = false;
    fail_asks("core-desk-off");
    if (D.tick_on) { uv_timer_stop(&D.tick); uv_close((uv_handle_t *)&D.tick, NULL); D.tick_on = false; }
    if (D.sp_timer_on) { uv_timer_stop(&D.sp_timer); uv_close((uv_handle_t *)&D.sp_timer, NULL); D.sp_timer_on = false; }
    if (OL.timer) { uv_timer_stop(&OL.t); uv_close((uv_handle_t *)&OL.t, NULL); OL.timer = false; }
    sp_down();
    if (D.timer) { uv_timer_stop(&D.again); uv_close((uv_handle_t *)&D.again, NULL); D.timer = false; }
    agent_stop();
    if (PF.req) { yb_net_cancel(PF.req); PF.req = 0; }
    if (PF.offer) of_end(PF.offer, 0);
}

bool yc_desk_running(void) { return D.running; }
void yc_desk_counts(uint64_t *gives, uint64_t *refusals) { *gives = D.gives; *refusals = D.refusals; }

/* ---- the commands ---- */

typedef struct { uv_write_t w; char *text; size_t n; } wjob;
static void on_written(uv_write_t *w, int st) {
    (void)st;
    wjob *j = (wjob *)w;
    memset(j->text, 0, j->n);
    free(j->text);
    free(j);
}

static bool tell_agent(const char *line, size_t n) {
    uv_stream_t *to = D.sp_up ? (uv_stream_t *)&D.sp : D.in_open ? (uv_stream_t *)&D.in : NULL;
    if (!D.running || !to) return false;
    wjob *j = yb_calloc(1, sizeof *j);
    j->text = yb_malloc(n + 1);
    memcpy(j->text, line, n);
    j->text[n] = '\n';
    j->n = n + 1;
    uv_buf_t b = uv_buf_init(j->text, (unsigned)j->n);
    if (uv_write(&j->w, to, &b, 1, on_written) != 0) { free(j->text); free(j); return false; }
    return true;
}

static bool ask_agent(uint32_t client, uint32_t seq, yr_gask *a) {
    if (D.nasks == DESK_ASKS) return false;
    a->id = ++D.next_id;
    char line[YR_GRANT_MSG_MAX + 1];
    size_t n = yr_gask_json(a, line, sizeof line);
    if (!n || !tell_agent(line, n)) return false;
    D.asks[D.nasks].id = a->id;
    D.asks[D.nasks].client = client;
    D.asks[D.nasks].seq = seq;
    D.asks[D.nasks].at = yb_now();
    D.asks[D.nasks].a = *a;
    D.nasks++;
    return true;
}

void yc_desk_open(uint32_t client, uint32_t seq, const char *key_hex, unsigned want, const char *who) {
    if (!desk_can()) { answer(client, seq, NULL, "core-desk-os"); return; }
    if (!D.allow || !D.host_on) { answer(client, seq, NULL, "core-desk-off"); return; }
    if (!D.running) { answer(client, seq, NULL, D.why[0] ? "core-desk-failed" : "core-desk-starting"); return; }
    if (D.nasks == DESK_ASKS) { answer(client, seq, NULL, "core-desk-busy"); return; }
    yr_gask a;
    memset(&a, 0, sizeof a);
    if (key_hex && *key_hex) {
        if (strlen(key_hex) != 64) { answer(client, seq, NULL, "core-desk-refused"); return; }
        for (int i = 0; i < 32; i++) {
            unsigned v;
            if (sscanf(key_hex + 2 * i, "%2x", &v) != 1) { answer(client, seq, NULL, "core-desk-refused"); return; }
            a.key[i] = (uint8_t)v;
        }
    }
    /* the grade caps it (desktop.md "凭据"): VIEW sees only; FULL and this machine's own windows everything, the files
     * and the ports when they are named */
    unsigned cap = yc_client_scope(client) == YC_SCOPE_VIEW ? DESK_PERMS_VIEW : DESK_PERMS_ALL | DESK_PERMS_MORE;
    a.perms = (want ? want : DESK_PERMS_ALL) & cap;
    if (D.more_old && (a.perms & DESK_PERMS_MORE)) {
        const char *old = old_why(a.perms);
        if (old) { answer(client, seq, NULL, old); return; }
        a.perms &= DESK_PERMS_ALL;
    }
    yb_snprintf(a.who, sizeof a.who, "%s", who && *who ? who : yc_client_name(client));
    if (!ask_agent(client, seq, &a)) answer(client, seq, NULL, "core-desk-refused");
}

/* the service installed or uninstalled: this program again as an administrator (Windows asks the person: UAC), on the
 * BULK lane (it waits for the person and the installer); the answer a toast to the window that asked */
#ifdef _WIN32
typedef struct { bool install; int rc; char err[200]; uint32_t client; } admin_job;
static void admin_work(void *u) {
    admin_job *j = u;
    char self[1024] = "";
    if (!yr_self_path(self, sizeof self)) { j->rc = -1; yb_snprintf(j->err, sizeof j->err, "no path"); return; }
    const char *args[] = { j->install ? "--desk-service-install" : "--desk-service-uninstall" };
    j->rc = yr_run_admin(self, args, 1, j->err, sizeof j->err);
}
static void admin_after(void *u, bool ran) {
    admin_job *j = u;
    D.admin_busy = false;
    fprintf(stderr, "ycode core: the desk service %s: %d %s\n", j->install ? "install" : "uninstall", ran ? j->rc : -2, j->err);
    yc_msg *m = yc_msg_new(EV_TOAST);
    m->s1 = yb_strdup(ran && j->rc == 0 ? (j->install ? YC_T("core-desk-service-on") : YC_T("core-desk-service-off")) : YC_T("core-desk-service-failed"));
    m->i1 = ran && j->rc == 0 ? 1 : 2;
    m->to = yc_client_bit(j->client);
    yc_emit(m);
    if (ran && j->rc == 0 && j->install) { D.svc_old = D.more_old = false; if (D.sp_up) ol_start(); }   /* (looked at again) */
    free(j);
    desk_apply();
}
#endif

void yc_desk_command(int op, int64_t arg) {
    if (op == YC_DESK_INSTALL || op == YC_DESK_UNINSTALL) {
#ifdef _WIN32
        if (D.admin_busy) return;
        D.admin_busy = true;
        admin_job *j = yb_calloc(1, sizeof *j);
        j->install = op == YC_DESK_INSTALL;
        j->client = yc_requester_now();
        yb_task_opts o = { .lane = YC_LANE_BULK, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "desk-admin" };
        yb_sched(&o, admin_work, admin_after, j);
#endif
        return;
    }
    if (op == YC_DESK_DROP) { static const char drop[] = "{\"msg\":\"drop\"}"; tell_agent(drop, sizeof drop - 1); return; }
    if (op != YC_DESK_ALLOW) return;
    cfg_save(arg != 0, false);
}

/* A device revoked (remote/devices.c): every grant carried the desk's direct key, so it is made anew; the agent started
 * again with it ends every session, the revoked device's too (the others' windows ask for a new grant by themselves,
 * deskui.c again_check). The service's key is its own: asked of its session process, now or when it is next reached */
void yc_desk_rekey(void) {
    if (!D.allowed_here) return;
    fprintf(stderr, "ycode core: the desk's direct key changed (a device revoked)\n");
    cfg_save(-1, true);
    static const char rekey[] = "{\"msg\":\"rekey\"}";
    D.rekey_due = D.service && !(D.sp_up && tell_agent(rekey, sizeof rekey - 1));
}

/* ---- RK_DESK ---- */

char *yc_res_desk_now(yc_rkey key, size_t *n, char **err) {
    (void)key; (void)err;
    yr_gviewers v;
    memset(&v, 0, sizeof v);
    if (D.viewers[0]) yr_gmsg_parse(D.viewers, strlen(D.viewers), NULL, NULL, &v);
    yb_buf b = { 0 };
    char why[200];
    yb_snprintf(why, sizeof why, "%s", D.why);
    for (char *c = why; *c; c++) if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) *c = '_';
    char claim[64];
    yb_snprintf(claim, sizeof claim, "%s", N.why);
    for (char *c = claim; *c; c++) if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) *c = '_';
#ifdef _WIN32
    bool service_can = true;
#else
    bool service_can = getenv("YCODE_DESK_TEST_SERVICE") != NULL;   /* (tests/desk-old-service-check.sh) */
#endif
    char *head = yb_printf("{\"allow\":%s,\"can\":%s,\"host\":%s,\"running\":%s,\"service\":%s,\"service_can\":%s,\"service_old\":%s,\"admin_busy\":%s,\"why\":\"%s\",\"number\":\"%llu\",\"online\":%s,\"in_account\":%s,\"owned\":%s,\"claim_why\":\"%s\",\"perms\":%u,\"viewers\":[",
                           D.allow ? "true" : "false", desk_can() ? "true" : "false", D.host_on ? "true" : "false", D.running ? "true" : "false",
                           D.service ? "true" : "false", service_can ? "true" : "false", D.svc_old ? "true" : "false", D.admin_busy ? "true" : "false", why,
                           (unsigned long long)N.node.number, N.node.online ? "true" : "false", N.node.account ? "true" : "false", N.owned ? "true" : "false", claim,
                           D.more_old ? DESK_PERMS_ALL : DESK_PERMS_ALL | DESK_PERMS_MORE);
    yb_buf_puts(&b, head);
    free(head);
    for (int i = 0; i < v.n; i++) {
        char name[128];
        yb_snprintf(name, sizeof name, "%s", v.v[i].name);
        for (char *c = name; *c; c++) if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) *c = '_';
        char *e = yb_printf("%s{\"name\":\"%s\",\"grant\":%u}", i ? "," : "", name, v.v[i].grant);
        yb_buf_puts(&b, e);
        free(e);
    }
    yb_buf_puts(&b, "]}");
    *n = b.len;
    return b.p;
}

int yc_desk_viewers(void) {   /* (the summary's: how many view this machine's screen now) */
    yr_gviewers v;
    memset(&v, 0, sizeof v);
    if (D.viewers[0]) yr_gmsg_parse(D.viewers, strlen(D.viewers), NULL, NULL, &v);
    return v.n;
}
