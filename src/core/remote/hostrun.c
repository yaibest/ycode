/* The remote host's helper, watched by the core (docs/design/remote/remote.md "主机"): remote on (remote/host.json
 * "enabled", core/remote/hostcfg.h), a core of its own process starts `<this program> --remote-host` and keeps it
 * running: one that ends is started again, unless it ended HOST_RESTARTS times within HOST_WINDOW seconds -- then not,
 * and why is kept for the status (`ycode remote status`, later the settings page). While it runs the core does not end
 * when idle: remote clients come through it. Remote off: it is ended. Loop thread only. */
#include "core/core_internal.h"
#include "core/remote/hostcfg.h"
#include "os/daemon.h"
#include "core/lanes.h"
#include "core/res.h"
#include "os/fs.h"
#include "proto/route.h"
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HOST_RESTARTS 3
#define HOST_WINDOW 60.0

#define YC_NODES_JSON_MAX (16u << 10)   /* remote/nodes.json read at most (64 nodes); a longer one is left out */
static struct {
    bool allowed;                /* a core of its own process (yc_remote_host_init): an in-process one runs no helper */
    uv_process_t proc;
    bool running, wanted, stopping, restart;   /* restart: ended to be started again (its config changed), not a crash */
    double starts[HOST_RESTARTS];
    int nstarts;
    char why[160];               /* given up: the last exit */
    char status[1024];
    char nodes[YC_NODES_JSON_MAX];   /* the helper's remote/nodes.json (hostprobe.c), "" none */
    yc_host_cfg cfg;             /* host.json as read at the last apply, or as since changed here (SC21): what is asked is
                                  * answered from it. Zeros with !have_cfg: none, or not usable */
    bool have_cfg, cfg_read;     /* cfg_read: looked for once (an in-process core is never applied) */
    uv_timer_t status_timer;
    bool status_timer_on;
    uv_timer_t again;
    bool timer;
    /* the helper's standard input, ended to make it stop (helper_stop): it ends its sessions with a word to each peer
     * (npf_stop). A kill alone on Windows is TerminateProcess: the peers heard nothing and found the host gone only
     * after 45 s of unanswered pings (102windev, 2026-12-17). Killed when it has not ended HELPER_STOP_MS after */
    uv_pipe_t ctl;
    bool ctl_open;
    uv_timer_t kill_t;
    bool kill_t_on;
} R;
#define HELPER_STOP_MS 3000

static void start(void);
static void on_status_timer(uv_timer_t *t);

static void on_closed(uv_handle_t *h) { (void)h; R.running = false; }

static void ctl_close(void) { if (R.ctl_open) { R.ctl_open = false; uv_close((uv_handle_t *)&R.ctl, NULL); } }

static void on_kill_t(uv_timer_t *t) {
    (void)t;
    if (R.running && !uv_is_closing((uv_handle_t *)&R.proc)) {
        fprintf(stderr, "ycode core: the remote host's helper did not end within %d ms: killed\n", HELPER_STOP_MS);
        uv_process_kill(&R.proc, SIGTERM);
    }
}

/* the helper asked to end: its standard input closed (it ends its sessions, then itself), killed if it does not */
static void helper_stop(void) {
    if (!R.running || uv_is_closing((uv_handle_t *)&R.proc)) return;
    if (!R.ctl_open) { uv_process_kill(&R.proc, SIGTERM); return; }
    ctl_close();
    if (!R.kill_t_on) { uv_timer_init(&CORE.loop, &R.kill_t); R.kill_t_on = true; }
    uv_timer_start(&R.kill_t, on_kill_t, HELPER_STOP_MS, 0);
}

static void helper_exited(uv_process_t *p, int64_t status, int sig) {
    (void)p;
    ctl_close();
    if (R.kill_t_on) uv_timer_stop(&R.kill_t);
    fprintf(stderr, "ycode core: the remote host's helper ended (status %lld, signal %d)\n", (long long)status, sig);
    uv_close((uv_handle_t *)&R.proc, on_closed);
    if (!R.wanted || R.stopping || CORE.quitting) return;
    if (R.restart) { R.restart = false; if (!R.timer) { uv_timer_init(&CORE.loop, &R.again); R.timer = true; } uv_timer_start(&R.again, (uv_timer_cb)start, 300, 0); return; }
    double now = yb_now();
    int recent = 0;
    for (int i = 0; i < R.nstarts; i++) recent += now - R.starts[i] < HOST_WINDOW;
    if (recent >= HOST_RESTARTS) {   /* crashing again and again: not started again, said why */
        yb_snprintf(R.why, sizeof R.why, "ended %d times within %.0f s (last: status %lld, signal %d)", recent, HOST_WINDOW, (long long)status, sig);
        fprintf(stderr, "ycode core: the remote host's helper is not started again: %s\n", R.why);
        R.wanted = false;
        return;
    }
    if (!R.timer) { uv_timer_init(&CORE.loop, &R.again); R.timer = true; }
    uv_timer_start(&R.again, (uv_timer_cb)start, 1000, 0);   /* (in a second: a port still held, a file still written) */
}

static void start(void) {
    if (R.running || !R.wanted || CORE.quitting) return;
    char *exe = yb_self_exe(), *log = yb_printf("%s/remote-host.log", CORE.data_dir);
    if (!exe) { free(log); return; }
    uv_fs_t req;
    uv_file fd = uv_fs_open(NULL, &req, log, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_APPEND, 0600, NULL);   /* (once a start) */
    uv_fs_req_cleanup(&req);
    char *args[] = { exe, "--remote-host", NULL };
    /* its core's pid: it ends when that one has gone (a core killed leaves no helper holding the port) */
    extern char **environ;
    int ne = 0;
    while (environ[ne]) ne++;
    char **env = calloc((size_t)ne + 2, sizeof *env);
    if (!env) abort();
    int k = 0;
    for (int i = 0; i < ne; i++) if (strncmp(environ[i], "YCODE_HOST_PARENT=", 18)) env[k++] = environ[i];
    char *parent = yb_printf("YCODE_HOST_PARENT=%lld", (long long)yb_self_pid());
    env[k++] = parent;
    env[k] = NULL;
    uv_pipe_init(&CORE.loop, &R.ctl, 0);
    uv_stdio_container_t io[3] = { { .flags = UV_CREATE_PIPE | UV_READABLE_PIPE, .data.stream = (uv_stream_t *)&R.ctl },
                                   { .flags = fd >= 0 ? UV_INHERIT_FD : UV_IGNORE, .data.fd = fd },
                                   { .flags = fd >= 0 ? UV_INHERIT_FD : UV_IGNORE, .data.fd = fd } };
    uv_process_options_t o = { .exit_cb = helper_exited, .file = exe, .args = args, .env = env, .stdio = io, .stdio_count = 3, .flags = UV_PROCESS_WINDOWS_HIDE };
    int rc = uv_spawn(&CORE.loop, &R.proc, &o);
    free(env);
    free(parent);
    if (fd >= 0) { uv_fs_close(NULL, &req, fd, NULL); uv_fs_req_cleanup(&req); }
    free(exe);
    free(log);
    if (rc != 0) { uv_close((uv_handle_t *)&R.ctl, NULL); yb_snprintf(R.why, sizeof R.why, "not started: %s", uv_strerror(rc)); R.wanted = false; return; }
    R.ctl_open = true;
    R.running = true;
    if (R.nstarts == HOST_RESTARTS) { memmove(R.starts, R.starts + 1, sizeof R.starts[0] * (HOST_RESTARTS - 1)); R.nstarts--; }
    R.starts[R.nstarts++] = yb_now();
    fprintf(stderr, "ycode core: the remote host's helper started (pid %d)\n", R.proc.pid);
}

static void cfg_read(void) {
    char why[200];
    R.have_cfg = yc_host_cfg_load(CORE.data_dir, &R.cfg, why, sizeof why);
    if (!R.have_cfg) memset(&R.cfg, 0, sizeof R.cfg);
    R.cfg_read = true;
}
/* the configuration, in memory */
static const yc_host_cfg *cfg(void) { if (!R.cfg_read) cfg_read(); return R.have_cfg ? &R.cfg : NULL; }

/* host.json read again (at start, and CMD_REMOTE): the helper started or ended to match. A small file, once */
void yc_remote_host_apply(void) {
    cfg_read();
    if (!R.allowed) return;
    bool want = R.have_cfg && R.cfg.enabled;
    R.wanted = want;
    if (want && R.running) { R.why[0] = 0; R.nstarts = 0; R.restart = true; helper_stop(); }   /* its config read again */
    else if (want) { R.why[0] = 0; R.nstarts = 0; start(); }
    else if (R.running) { R.stopping = true; helper_stop(); }
    R.stopping = false;
#ifdef YC_HAVE_DESK
    yc_desk_host_changed();   /* (plan 19: the desk agent runs only while remote is on) */
#endif
}

void yc_remote_host_init(void) {
    R.allowed = true;
    uv_timer_init(&CORE.loop, &R.status_timer);
    uv_timer_start(&R.status_timer, on_status_timer, 500, 2000);
    uv_unref((uv_handle_t *)&R.status_timer);
    R.status_timer_on = true;
    yc_remote_host_apply();
}

void yc_remote_host_stop(void) {
    R.wanted = false;
    if (R.status_timer_on) { uv_timer_stop(&R.status_timer); uv_close((uv_handle_t *)&R.status_timer, NULL); R.status_timer_on = false; }
    if (R.timer) { uv_timer_stop(&R.again); uv_close((uv_handle_t *)&R.again, NULL); R.timer = false; }
    /* the core ending: its standard input closed, it ends its sessions itself (it ends anyway once its core has gone:
     * YCODE_HOST_PARENT). Killed only when it was started without that pipe */
    if (R.running && !uv_is_closing((uv_handle_t *)&R.proc)) { if (R.ctl_open) ctl_close(); else uv_process_kill(&R.proc, SIGTERM); }
    if (R.kill_t_on) { uv_timer_stop(&R.kill_t); uv_close((uv_handle_t *)&R.kill_t, NULL); R.kill_t_on = false; }
}

bool yc_remote_host_enabled(void) { const yc_host_cfg *c = cfg(); return c && c->enabled; }
bool yc_remote_host_running(void) { return R.running || R.wanted; }
const char *yc_remote_host_why(void) { return R.why; }

/* ---- RK_REMOTE, CMD_REMOTE (the settings page's "Devices & remote") ---- */

/* the helper's status, read on the IO lane (the loop reads no file) */
typedef struct { char text[1024]; char nodes[YC_NODES_JSON_MAX]; } status_job;
static void status_work(void *u) {
    status_job *j = u;
    char *path = yb_printf("%s/remote/host-status.json", CORE.data_dir), *np = yb_printf("%s/remote/nodes.json", CORE.data_dir);
    size_t n = 0;
    char *t = yb_fs_read(path, sizeof j->text - 1, &n);
    yb_snprintf(j->text, sizeof j->text, "%.*s", t ? (int)n : 0, t ? t : "");
    free(t);
    n = 0;
    t = yb_fs_read(np, sizeof j->nodes - 1, &n);
    if (t && n < sizeof j->nodes) { memcpy(j->nodes, t, n); j->nodes[n] = 0; }
    free(t);
    free(path); free(np);
}
/* the desk (remote/desk.c) told whether this computer is in an account, online: its own node may join it then */
static void status_told(void) {
#ifdef YC_HAVE_DESK
    yyjson_doc *d = R.running && R.status[0] ? yyjson_read(R.status, strlen(R.status), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *owner = yyjson_get_str(yyjson_obj_get(o, "owner"));
    yc_desk_host_owned(yyjson_get_bool(yyjson_obj_get(o, "online")) && owner && strtoull(owner, NULL, 10) != 0);
    yyjson_doc_free(d);
#endif
}
static void status_after(void *u, bool ran) {
    status_job *j = u;
    bool changed = false;
    if (ran && strcmp(j->text, R.status)) { yb_snprintf(R.status, sizeof R.status, "%s", j->text); changed = true; }
    if (ran && strcmp(j->nodes, R.nodes)) { memcpy(R.nodes, j->nodes, sizeof R.nodes); changed = true; }
    if (changed) yc_res_invalidate((yc_rkey){ RK_REMOTE, 0, 0, NULL });
    free(j);
    status_told();
}
static void on_status_timer(uv_timer_t *t) {
    (void)t;
    if (!R.running) return;
    yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .key = "host-status" };
    yb_sched(&o, status_work, status_after, calloc(1, sizeof(status_job)));
}

char *yc_res_remote_now(yc_rkey key, size_t *n, char **err) {
    (void)key; (void)err;
    const yc_host_cfg *c = cfg();
    char *st = R.status;
    while (*st == ' ' || *st == '\n') st++;
    size_t sl = strlen(st);
    while (sl && (st[sl - 1] == '\n' || st[sl - 1] == ' ')) sl--;
    bool obj = sl > 1 && st[0] == '{' && st[sl - 1] == '}';
    /* the nodes as the helper wrote them, when they read as JSON (the window parses it) */
    yyjson_doc *nd = R.nodes[0] ? yyjson_read(R.nodes, strlen(R.nodes), 0) : NULL;
    bool nodes = yyjson_is_obj(yyjson_doc_get_root(nd));
    yyjson_doc_free(nd);
    char sys[256];
    yc_computer_name(sys, sizeof sys, true);
    for (char *p = sys; *p; p++) if (*p == '"' || *p == '\\' || (unsigned char)*p < 0x20) *p = '_';
    char *json = yb_printf("{\"system_name\":\"%s\",\"enabled\":%s,\"port\":%d,\"host\":\"%s\",\"running\":%s,\"why\":\"%s\",\"remote\":%d,\"process\":%s,\"nodes\":%s,\"platform\":%.*s}",
                           sys, c && c->enabled ? "true" : "false", c ? c->direct_port : YC_HOST_PORT, c ? c->direct_host : "",
                           R.running ? "true" : "false", R.why, yc_clients_remote_count(), R.allowed ? "true" : "false",
                           nodes ? R.nodes : "null", obj ? (int)sl : 4, obj ? st : "null");
    *n = strlen(json);
    return json;
}

typedef struct { yc_host_cfg c; } save_job;
static void save_work(void *u) { save_job *j = u; yc_host_cfg_save(CORE.data_dir, &j->c); }
static void save_after(void *u, bool ran) {
    (void)ran;
    memset(u, 0, sizeof(save_job));
    free(u);
    yc_remote_host_apply();
    yc_res_invalidate((yc_rkey){ RK_REMOTE, 0, 0, NULL });
}

/* something asked of the helper (its request file, core/remote/host.c), waited for on the pool (20 s at most): the answer's
 * field in out, or false and why. A share code (share_work), the desk node's claim code (remote/desk.c) */
bool yc_remote_host_ask(const char *id, const char *json, const char *field, char *out, size_t cap) {
    char *rd = yb_printf("%s/remote/requests", CORE.data_dir), *req = yb_printf("%s/%s.req", rd, id), *ans = yb_printf("%s/%s.out", rd, id);
    yb_fs_mkdirs(rd, YB_FS_PRIVATE, NULL);
    yb_fs_remove(ans, NULL);
    bool ok = yb_fs_write_atomic(req, json, strlen(json), YB_FS_FILE_PRIVATE, NULL), yes = false;
    yb_snprintf(out, cap, "%s", ok ? "no answer from the remote host's helper" : "not written");
    for (int i = 0; ok && i < 200; i++) {
        size_t n = 0;
        char *text = yb_fs_read(ans, 4096, &n);
        if (text) {
            yb_fs_remove(ans, NULL);
            yyjson_doc *d = yyjson_read(text, n, 0);
            yyjson_val *o = yyjson_doc_get_root(d);
            yes = yyjson_get_bool(yyjson_obj_get(o, "ok"));
            const char *v = yyjson_get_str(yyjson_obj_get(o, yes ? field : "error"));
            if (v) yb_snprintf(out, cap, "%s", v);
            yes = yes && v;
            yyjson_doc_free(d);
            memset(text, 0, n);
            free(text);
            break;
        }
        uv_sleep(100);
    }
    yb_fs_remove(req, NULL);
    free(rd); free(req); free(ans);
    return yes;
}

typedef struct { char label[96]; char out[512]; bool ok; uint32_t client; } share_job;
static void share_work(void *u) {
    share_job *j = u;
    char id[32], *json = yb_printf("{\"op\":\"share\",\"uses\":1,\"ttl\":86400,\"label\":\"%s\"}", j->label);
    yb_snprintf(id, sizeof id, "core%u", j->client);
    j->ok = yc_remote_host_ask(id, json, "link", j->out, sizeof j->out);
    free(json);
}
static void share_after(void *u, bool ran) {
    share_job *j = u;
    yc_msg *m = yc_msg_new(EV_REMOTE_KEY);
    m->i1 = 1;
    if (ran && j->ok) m->s1 = yb_strdup(j->out); else m->s2 = yb_strdup(ran ? j->out : "cancelled");
    m->to = yc_client_bit(j->client);
    yc_emit(m);
    free(j);
}

typedef struct { char *text; } platform_job;
static void platform_work(void *u) {
    platform_job *j = u;
    char *dir = yb_printf("%s/remote", CORE.data_dir), *path = yb_printf("%s/platform.json", dir);
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    if (j->text) yb_fs_write_atomic(path, j->text, strlen(j->text), YB_FS_FILE_PRIVATE, NULL);
    else yb_fs_remove(path, NULL);
    free(dir); free(path);
}
static void platform_after(void *u, bool ran) { (void)ran; platform_job *j = u; free(j->text); free(j); R.status[0] = 0; yc_remote_host_apply(); yc_res_invalidate((yc_rkey){ RK_REMOTE, 0, 0, NULL }); }

static void claim_work(void *u) { platform_job *j = u; if (!yc_host_claim_write(CORE.data_dir, j->text)) j->text[0] = 0; }
static void claim_after(void *u, bool ran) {
    platform_job *j = u;
    if (!ran || !j->text[0]) yc_toast(YC_T("core-claim-bad"), 2);
    else yc_toast(YC_T("core-claim-sent"), 0);
    free(j->text); free(j);
    yc_res_invalidate((yc_rkey){ RK_REMOTE, 0, 0, NULL });
}

void yc_remote_host_text(int op, const char *s1) {
    if (op == YC_REMOTE_CLAIM) {   /* the helper logs in with it within a second (host.c on_requests) */
        platform_job *j = calloc(1, sizeof *j);
        if (!j) abort();
        j->text = yb_strdup(s1 ? s1 : "");
        yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "hostcfg" };
        yb_sched(&o, claim_work, claim_after, j);
        return;
    }
    if (op == YC_REMOTE_SHARE) {
        share_job *j = calloc(1, sizeof *j);
        if (!j) abort();
        yb_snprintf(j->label, sizeof j->label, "%s", s1 && !strpbrk(s1, "\"\\") ? s1 : "");
        j->client = yc_requester_now();
        yb_task_opts o = { .lane = YC_LANE_NET, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP };
        yb_sched(&o, share_work, share_after, j);
    } else if (op == YC_REMOTE_PLATFORM) {
        platform_job *j = calloc(1, sizeof *j);
        if (!j) abort();
        j->text = s1 && *s1 ? yb_strdup(s1) : NULL;
        yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "hostcfg" };
        yb_sched(&o, platform_work, platform_after, j);
    }
}

/* the settings page's relay node choice: a request to the helper (host.c on_requests), the node as JSON */
typedef struct { char *json; } relay_job;
static void relay_work(void *u) {
    relay_job *j = u;
    char *dir = yb_printf("%s/remote/requests", CORE.data_dir), *tmp = yb_printf("%s/relay.tmp", dir), *req = yb_printf("%s/relay.req", dir);
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    if (yb_fs_write_atomic(tmp, j->json, strlen(j->json), YB_FS_FILE_PRIVATE, NULL)) yb_fs_rename(tmp, req, NULL);
    free(dir); free(tmp); free(req);
}
static void relay_after(void *u, bool ran) { (void)ran; relay_job *j = u; free(j->json); free(j); }
void yc_remote_host_relay(const char *node) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "op", "relay_pref");
    yyjson_mut_obj_add_strncpy(d, o, "node", node ? node : "", node ? yb_utf8_cut(node, strlen(node), 40) : 0);
    relay_job *j = malloc(sizeof *j);
    if (!j) abort();
    j->json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (!j->json) abort();
    yb_task_opts o2 = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "hostcfg" };
    yb_sched(&o2, relay_work, relay_after, j);
}

/* the settings page's "measure again": a request to the helper (host.c on_requests) */
static void probe_work(void *u) {
    (void)u;
    char *dir = yb_printf("%s/remote/requests", CORE.data_dir), *tmp = yb_printf("%s/probe.tmp", dir), *req = yb_printf("%s/probe.req", dir);
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    if (yb_fs_write_atomic(tmp, "{\"op\":\"probe\"}\n", 15, YB_FS_FILE_PRIVATE, NULL)) yb_fs_rename(tmp, req, NULL);
    free(dir); free(tmp); free(req);
}
static void probe_after(void *u, bool ran) { (void)u; (void)ran; }

void yc_remote_host_command(int op, int port) {
    if (op == YC_REMOTE_PROBE) {
        yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .key = "host-probe" };
        yb_sched(&o, probe_work, probe_after, NULL);
        return;
    }
    if (op == YC_REMOTE_APPLY) { yc_remote_host_apply(); yc_res_invalidate((yc_rkey){ RK_REMOTE, 0, 0, NULL }); return; }
    bool have = cfg() != NULL;
    yc_host_cfg c = R.cfg;
    if (op == YC_REMOTE_KEY) {   /* to the window that asked: CMD_REMOTE is this machine's windows' only (proto/route.c) */
        if (!have) return;
        yc_msg *m = yc_msg_new(EV_REMOTE_KEY);
        m->s1 = malloc(65);
        if (!m->s1) abort();
        yc_psk_hex(c.psk, m->s1);
        yc_emit(m);
        memset(&c, 0, sizeof c);
        return;
    }
    if (!have) { memset(&c, 0, sizeof c); c.direct_port = YC_HOST_PORT; yc_host_cfg_new_key(&c); }
    c.enabled = op == YC_REMOTE_ENABLE;
    if (port > 0 && port < 65536) c.direct_port = port;
    save_job *j = malloc(sizeof *j);
    if (!j) abort();
    j->c = R.cfg = c;   /* (what is asked before it is written starts from this) */
    R.have_cfg = true;
    memset(&c, 0, sizeof c);
    yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "hostcfg" };
    yb_sched(&o, save_work, save_after, j);
}

/* offline direct (remote.md): a "full" device that came through the platform gets the direct key, the port and this
 * machine's LAN addresses, to keep with its environment for when the platform cannot be reached */
void yc_remote_direct_key_to(uint32_t client) {
    if (!R.have_cfg || !R.running) return;
    uv_interface_address_t *ifs = NULL;
    int nif = 0;
    yb_buf addrs = { 0 };
    if (uv_interface_addresses(&ifs, &nif) == 0) {
        for (int i = 0; i < nif && addrs.len < 400; i++) {
            if (ifs[i].is_internal || ifs[i].address.address4.sin_family != AF_INET) continue;
            char ip[64];
            uv_ip4_name(&ifs[i].address.address4, ip, sizeof ip);
            if (addrs.len) yb_buf_append(&addrs, ",", 1);
            yb_buf_puts(&addrs, ip);
        }
        uv_free_interface_addresses(ifs, nif);
    }
    yc_msg *m = yc_msg_new(EV_DIRECT_KEY);
    m->s1 = malloc(65);
    if (!m->s1) abort();
    yc_psk_hex(R.cfg.psk, m->s1);
    m->i1 = R.cfg.direct_port;
    m->s2 = addrs.p ? addrs.p : yb_strdup("");
    m->to = yc_client_bit(client);
    yc_emit(m);
}

/* a device of the direct key revoked: the key changed (the others get the new one when they next come) */
void yc_remote_rotate_key(void) {
    if (!cfg()) return;
    yc_host_cfg c = R.cfg;
    yc_host_cfg_new_key(&c);
    save_job *j = malloc(sizeof *j);
    if (!j) abort();
    j->c = R.cfg = c;   /* (what is asked before it is written starts from this) */
    R.have_cfg = true;
    memset(&c, 0, sizeof c);
    yb_task_opts o = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "hostcfg" };
    yb_sched(&o, save_work, save_after, j);   /* (then applied: the helper started again with the new key) */
    fprintf(stderr, "ycode core: the direct key changed (a device revoked)\n");
}
