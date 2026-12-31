/* The link to a remote environment's core by SSH (proto/link.h; docs/design/remote/remote.md "SSH", transport.md
 * "会话层"): a transport thread with a libuv loop of its own runs the system's `ssh -T <target> -- <bridge>` (the person's
 * ssh config, agent, jump hosts, known_hosts and keys as they are), finds the bridge's line in what its standard output
 * brings (proto/bridgeline.h: a shell's start-up text before it is dropped, up to YC_BRIDGE_JUNK_MAX), sends the UI's
 * hello with the token the line gave, and from then on speaks frames over ssh's standard input and output, as
 * ui/link_socket.c does over a socket.
 *
 * One owner of retrying (remote.md "重试只有一个主人"): ssh ending or not answering (no frame for SSH_DEAD although
 * pinged each SSH_PING) is a link down; it is started again after a backoff with jitter (0, 0.5, 1, 2, 5, 10, 30 s, back
 * to the start once up for SSH_STEADY). A refused login or protocols that do not meet are not tried again: the link is
 * FAILED with that step's own words (yc_link_ssh_status). While down, commands are dropped and counted (the UI says the
 * thing was not done; the resource registry subscribes again itself), as with a socket.
 *
 * The program is YCODE_SSH (a test's fake ssh) or `ssh`; the bridge on the host is the environment's own command when
 * it has one, else this build's under ~/.ycode/bin/<build number>/, else a ycoded or ycode on the host's PATH. A
 * password or a host key to confirm: ssh asks through SSH_ASKPASS, this program as `--askpass` (core/ssh/askpass.c), whose
 * question the window shows as a dialog.
 *
 * To a server of the list (yc_link_ssh_server; plan 22 SV15) the arguments and the askpass are this computer's core's,
 * asked for again before each connection: the thread waits with no process (login.want) until the window brings them. */
#include "base/util.h"
#include "base/sha256.h"
#include "proto/bridgeline.h"
#include "proto/link.h"
#include "proto/wire.h"
#include "os/daemon.h"
#include "os/fs.h"
#include "media/unxz.h"
#include <yyjson.h>
#include "ui/link_ssh.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define SSH_PING 15000          /* ms between pings to a remote core (transport.md "保活"); YCODE_LINK_PING_MS in tests */
#define SSH_DEAD 45.0           /* seconds with no frame although pinged: the connection is gone (ssh ended, the link down) */
#define SSH_STEADY 30.0         /* seconds up before the backoff starts again from 0 */
#define SSH_SEND_MAX (32u << 20)   /* bytes written to ssh and not yet taken: past it the connection is given up (started again) */
#define SSH_ERR_MAX 2048        /* ssh's standard error kept (its last words), for the step that failed */
#define SSH_HELD_MAX 4096       /* commands sent before the first connection, held for it; past it the oldest goes */
#define SSH_ARGS_MAX 64          /* arguments taken from the core (it gives some 25); more: refused */
static const double BACKOFF[] = { 0, 0.5, 1, 2, 5, 10, 30 };

static struct {
    uv_thread_t thread;
    bool thread_on;
    uv_loop_t loop;
    uv_async_t wake_tx, quit;
    uv_process_t proc;
    uv_pipe_t in, out, err;        /* ssh's standard input (we write), output and error (we read) */
    uv_timer_t retry, ping;
    bool proc_on, quitting, ever_up, found, failed, bye, need_done;
    int open_handles;              /* of proc, in, out, err: started again once all are closed */
    char banner[YC_BRIDGE_JUNK_MAX + YC_BRIDGE_LINE_MAX];
    size_t nbanner;
    yc_bridge_hello hello_line;
    yc_wire_reader rd;
    yc_queue *in_q, *out_q;
    yc_wake_fn wake;
    yc_msg *hello;                 /* the UI's: sent on each connection, with the line's token */
    yc_msg *held, *held_tail;
    int nheld;
    int state;                     /* YC_LINK_* (an int: written by the transport thread, read by the UI's) */
    double last_rx, up_since;
    int tries;                     /* connections tried since the last steady one: the backoff's step */
    size_t queued;
    unsigned long dropped;
    char target[512], command[1024];
    uv_pipe_t ask_server, ask_conn;   /* SSH_ASKPASS's questions (core/ssh/askpass.c): one at a time */
    bool ask_on, ask_busy;
    char ask_path[1024];
    char ask_in[4 + 4096];
    size_t ask_n;
    int ask_seq;
    uv_async_t ask_wake;
    char ask_answer[4096];          /* under lock: the window's answer, to write on the transport thread */
    int ask_answered;               /* under lock: 0 none, 1 answered, -1 cancelled */
    uv_mutex_t lock;               /* guards status, err_tail and the askpass answer (written by the UI thread) */
    char status[256];              /* the step it is at, or the reason it failed */
    int app_ms;                    /* the status bar's: the remote core's answer to a ping (ms), -1 not known (yc_link_ssh_quality) */
    double ping_at;                /* the ping in flight sent then, 0 none (the link's thread) */
    char err_tail[SSH_ERR_MAX];
    size_t nerr;
    /* the host build (remote.md "主机的构建"): inst under lock (the window reads it each frame); the core's answer to an
     * ask (build_attempt, build_path or build_why) under lock, taken on the transport thread (build_wake) */
    yc_ssh_install inst;
    int build_attempt;
    char build_path[1024], build_why[96];
    char build_info[4096];         /* ... the core's info.json of it (hostbuild.c: version, codec, sizes, digests) */
    int host_xz;                   /* the host's xz (major * 100 + minor) its need line said, 0 none */
    uv_async_t build_wake;
    /* a server of the list: login, login_args, login_env and login_no under lock; login_wake: the window brought them */
    char server[24];
    yc_ssh_login login;
    int attempt;                   /* this connection's number (login.want while it waits); numbers are not used again */
    bool waiting;                  /* no process yet: its arguments are asked for */
    int64_t exited;                /* the process's exit status */
    char *login_args, *login_env, login_no[320];
    uv_async_t login_wake;
    char *up_data;                 /* the build's bytes being written (the transport thread's), in UP_CHUNK pieces */
    size_t up_n, up_off;
    char up_head[160];
} S;

static double now_s(void) { return (double)uv_hrtime() / 1e9; }

static void set_status(const char *text) {
    uv_mutex_lock(&S.lock);
    yb_snprintf(S.status, sizeof S.status, "%s", text);
    uv_mutex_unlock(&S.lock);
}

void yc_link_ssh_status(char *out, size_t cap, bool *failed) {
    uv_mutex_lock(&S.lock);
    yb_snprintf(out, cap, "%s", S.status);
    if (failed) *failed = S.failed;
    uv_mutex_unlock(&S.lock);
}

/* the files' and the ports' messages (EV_TOOLS) go to who asked for them here, on this thread, not to the window's queue: as
 * many as a file has pieces (ui/desk/rtools.c). Set before the first start */
static void (*tools)(const yc_msg *m);
void yc_link_ssh_tools(void (*on)(const yc_msg *m)) { tools = on; }

static void push_event(yc_msg *m) { if (yc_queue_push(S.in_q, m) && S.wake) S.wake(); }

static void on_ping(uv_timer_t *t);

/* the status bar's (ui/env.c ui_env_quality): the remote core's answer to a ping, ms; -1 not known yet */
int yc_link_ssh_quality(void) {
    uv_mutex_lock(&S.lock);
    int ms = S.state == YC_LINK_UP || S.state == YC_LINK_STUCK ? S.app_ms : -1;
    uv_mutex_unlock(&S.lock);
    return ms;
}

static void link_event(int state, bool back) {
    S.state = state;
    yc_msg *m = yc_msg_new(EV_LINK);
    m->i1 = state;
    m->i2 = back;
    push_event(m);
}

/* ---- writing ---- */

typedef struct { uv_write_t w; char *data; size_t n; } wreq;

static void stop_proc(void);

static void on_written(uv_write_t *w, int status) {
    wreq *r = (wreq *)w;
    S.queued -= r->n;
    free(r->data);
    free(r);
    (void)status;
}

static void write_msg(yc_msg *m) {
    size_t n = 0;
    char *f = yc_wire_encode(m, &n);
    yc_msg_free(m);
    if (!f) return;
    wreq *r = calloc(1, sizeof *r);
    if (!r) abort();
    r->data = f;
    r->n = n;
    S.queued += n;
    uv_buf_t b = uv_buf_init(f, (unsigned)n);
    if (uv_write(&r->w, (uv_stream_t *)&S.in, &b, 1, on_written) != 0) { S.queued -= n; free(f); free(r); stop_proc(); return; }
    if (S.queued > SSH_SEND_MAX) stop_proc();
}

static void send_hello(void) {
    if (!S.hello) return;
    yc_msg *h = yc_msg_clone(S.hello);
    free(h->s1);
    h->s1 = yb_strdup(S.hello_line.token);
    free(h->s3);
    h->s3 = yb_strdup(S.hello_line.build);
    write_msg(h);
}

static void flush_out(void) {
    for (yc_msg *m = yc_queue_take_all(S.out_q), *n; m; m = n) {
        n = m->next;
        m->next = NULL;
        if (m->kind == CMD_QUIT || m->kind == CMD_RAISE) { yc_msg_free(m); continue; }   /* never to a remote core (remote.md "衔接") */
        if (m->kind == CMD_HELLO) {
            if (S.hello) yc_msg_free(S.hello);
            S.hello = m;
            if (S.state == YC_LINK_UP) send_hello();
            continue;
        }
        if (S.state != YC_LINK_UP && !S.ever_up) {
            if (S.nheld == SSH_HELD_MAX) { yc_msg *old = S.held; S.held = old->next; if (!S.held) S.held_tail = NULL; yc_msg_free(old); S.nheld--; S.dropped++; }
            if (S.held_tail) S.held_tail->next = m; else S.held = m;
            S.held_tail = m;
            S.nheld++;
            continue;
        }
        if (S.state != YC_LINK_UP && S.state != YC_LINK_STUCK) { S.dropped++; yc_msg_free(m); continue; }   /* (STUCK: connected, answering late: still sent) */
        write_msg(m);
    }
}

static void on_wake_tx(uv_async_t *a) { (void)a; flush_out(); }

/* ---- reading ---- */

static void on_frame(void *u, yc_msg *m) {
    (void)u;
    S.last_rx = now_s();
    if (S.state == YC_LINK_STUCK) link_event(YC_LINK_UP, false);
    if (m->kind == EV_PONG) {   /* (the window keeps the core's clock from it; the status bar its response time) */
        if (S.ping_at > 0) {
            int ms = (int)((now_s() - S.ping_at) * 1000 + 0.5);
            S.ping_at = 0;
            uv_mutex_lock(&S.lock);
            S.app_ms = ms;
            uv_mutex_unlock(&S.lock);
        }
        push_event(m);
        return;
    }
    if (m->kind == EV_HELLO && m->i1 == 0) {   /* the protocols do not meet: said, not tried again */
        S.failed = true;
        set_status(m->s1 && strstr(m->s1, "\"revoked\"") ? "revoked" : "incompatible");   /* (revoked: this device let in no more) */
        yc_msg_free(m);
        stop_proc();
        return;
    }
    if (m->kind == EV_TOOLS) { if (tools) tools(m); yc_msg_free(m); return; }
    if (m->kind == EV_BYE) { yc_msg_free(m); return; }   /* the host's complete quit is not this window's */
    push_event(m);
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    static char buf[65536];
    *b = uv_buf_init(buf, sizeof buf);
}

static void up(void) {
    S.state = YC_LINK_UP;
    S.last_rx = S.up_since = now_s();
    set_status("connected");
    send_hello();
    for (yc_msg *m = S.held, *n; m; m = n) { n = m->next; m->next = NULL; write_msg(m); }
    S.held = S.held_tail = NULL;
    S.nheld = 0;
    link_event(YC_LINK_UP, S.ever_up);   /* back after a first time: the UI subscribes again (model.c) */
    uv_mutex_lock(&S.lock);
    S.app_ms = -1;
    uv_mutex_unlock(&S.lock);
    S.ping_at = 0;
    uv_timer_start(&S.ping, on_ping, 300, uv_timer_get_repeat(&S.ping));   /* (the status bar's first response time soon) */
    S.ever_up = true;
    flush_out();
}

/* ---- this build for the host (remote.md "SSH" 安装): its script asked ("\0ycode-need"): the file for that machine, through
 * ssh's standard input, "<size> <sha256>\n" and its bytes; the script checks it, keeps it under ~/.ycode/bin/<build>/ (with
 * the build before it, no more) and runs it. None for that machine: "0 -", the script ends, the link fails saying so ---- */
#define BUILD_MAX (128u << 20)   /* a ycoded's most bytes sent (it is ~8 MB stripped, ~30 MB a debug one) */
#define UP_CHUNK (256u << 10)    /* written to ssh a piece at a time: the next when the last is taken (its progress, no copy held twice) */

#if defined(__APPLE__)
#define SELF_OS "macos"
#elif defined(_WIN32)
#define SELF_OS "windows"
#else
#define SELF_OS "linux"
#endif
#if defined(__aarch64__) || defined(__arm64__) || defined(_M_ARM64)
#define SELF_ARCH "arm64"
#else
#define SELF_ARCH "x64"
#endif

/* where this program keeps the hosts' builds: YCODE_YCODED_DIR, beside it, an older macOS app's Resources (none since 0.8.0: downloaded, env.c); this machine's own
 * kind: the ycoded built beside it (a build folder) */
static char *find_build(const char *os, const char *arch) {
    char *exe = yb_self_exe(), *dir = exe ? yb_strdup(exe) : NULL;
    if (dir) { char *sl = strrchr(dir, '/'); if (!sl) sl = strrchr(dir, '\\'); if (sl) *sl = 0; }
    const char *env = getenv("YCODE_YCODED_DIR");
    char *tries[5] = { 0 };
    int k = 0;
    if (env && *env) tries[k++] = yb_printf("%s/ycoded-%s-%s", env, os, arch);
    if (dir) tries[k++] = yb_printf("%s/ycoded-%s-%s", dir, os, arch);
    if (dir) tries[k++] = yb_printf("%s/../Resources/ycoded-%s-%s", dir, os, arch);
    if (dir && !strcmp(os, SELF_OS) && !strcmp(arch, SELF_ARCH)) tries[k++] = yb_printf("%s/ycoded", dir);
    char *found = NULL;
    for (int i = 0; i < k; i++) {
        uv_fs_t st;
        if (!found && uv_fs_stat(NULL, &st, tries[i], NULL) == 0 && (st.statbuf.st_mode & S_IFMT) == S_IFREG) found = tries[i];
        else free(tries[i]);
        uv_fs_req_cleanup(&st);
    }
    free(exe);
    free(dir);
    return found;
}

void yc_link_ssh_install(yc_ssh_install *out) {
    uv_mutex_lock(&S.lock);
    *out = S.inst;
    uv_mutex_unlock(&S.lock);
}

static void inst_phase(int phase) {
    uv_mutex_lock(&S.lock);
    S.inst.phase = phase;
    uv_mutex_unlock(&S.lock);
}

static void up_free(void) { free(S.up_data); S.up_data = NULL; S.up_n = S.up_off = 0; }

static void up_next(void);
static void up_written(uv_write_t *w, int status) {
    size_t n = (size_t)(uintptr_t)w->data;
    free(w);
    if (status < 0 || !S.up_data) { up_free(); return; }   /* (ssh gone: on_handle_closed starts it again) */
    uv_mutex_lock(&S.lock);
    S.inst.sent += n;
    uv_mutex_unlock(&S.lock);
    up_next();
}

/* the next piece, or the end: the host checks it and runs it (STARTING until its line comes) */
static void up_next(void) {
    if (S.up_off >= S.up_n) { up_free(); inst_phase(YC_SSH_INSTALL_STARTING); set_status("installing"); return; }
    size_t n = S.up_n - S.up_off < UP_CHUNK ? S.up_n - S.up_off : UP_CHUNK;
    uv_write_t *w = calloc(1, sizeof *w);
    if (!w) abort();
    w->data = (void *)(uintptr_t)n;
    uv_buf_t b = uv_buf_init(S.up_data + S.up_off, (unsigned)n);
    S.up_off += n;
    if (uv_write(w, (uv_stream_t *)&S.in, &b, 1, up_written) != 0) { free(w); up_free(); stop_proc(); }
}

static void none_written(uv_write_t *w, int status) { (void)status; free(w); }

static void head_written(uv_write_t *w, int status) {
    free(w);
    if (status < 0) { up_free(); return; }
    up_next();
}

/* "<size> <sha256> <codec>\n" and data's bytes through ssh's standard input (data handed over, n bytes; codec "xz": the
 * script unpacks it after checking; raw sent as it is) */
static void send_bytes(char *data, size_t n, const char *hex, const char *codec, size_t raw) {
    up_free();
    yb_snprintf(S.up_head, sizeof S.up_head, "%zu %s %s\n", n, hex, codec);
    S.up_data = data;
    S.up_n = n;
    uv_mutex_lock(&S.lock);
    S.inst.phase = YC_SSH_INSTALL_SENDING;
    S.inst.sent = 0;
    S.inst.total = n;
    S.inst.raw_total = raw;
    yb_snprintf(S.inst.codec, sizeof S.inst.codec, "%s", codec);
    uv_mutex_unlock(&S.lock);
    set_status("uploading");
    uv_write_t *w = calloc(1, sizeof *w);
    if (!w) abort();
    uv_buf_t b = uv_buf_init(S.up_head, (unsigned)strlen(S.up_head));
    if (uv_write(w, (uv_stream_t *)&S.in, &b, 1, head_written) != 0) { free(w); up_free(); stop_proc(); }
}

/* none for that machine: "0 -", the script ends and the link fails saying why (a YC_T id, or none: no build) */
static void send_none(const char *why_id) {
    up_free();
    yb_snprintf(S.up_head, sizeof S.up_head, "0 -\n");
    char why[200];
    uv_mutex_lock(&S.lock);
    if (why_id) yb_snprintf(why, sizeof why, "hostbuild:%s", why_id);
    else yb_snprintf(why, sizeof why, "no build:%s", S.inst.machine);
    S.inst.phase = YC_SSH_INSTALL_NONE;
    uv_mutex_unlock(&S.lock);
    set_status(why);
    S.failed = true;   /* (the script ends: nothing to try again until a build for that machine is here) */
    uv_write_t *w = calloc(1, sizeof *w);
    if (!w) abort();
    uv_buf_t b = uv_buf_init(S.up_head, (unsigned)strlen(S.up_head));
    if (uv_write(w, (uv_stream_t *)&S.in, &b, 1, none_written) != 0) { free(w); stop_proc(); }
}

static void sha_hex(const char *data, size_t n, char hex[65]) {
    unsigned char sum[32];
    yb_sha256_of(data, n, sum);
    yb_hex(sum, 32, hex);
}

/* a build of this computer's own (a build folder, YCODE_YCODED_DIR, a Linux package's): sent as it is */
static void send_file(const char *path) {
    size_t n = 0;
    char *data = yb_fs_read(path, BUILD_MAX, &n);   /* (the transport thread's: the window's thread is not held) */
    if (!data || !n) { free(data); send_none(NULL); return; }
    char hex[65];
    sha_hex(data, n, hex);
    send_bytes(data, n, hex, "raw", n);
}

/* the core's download (hostbuild.c): its .xz and info.json. To a host whose xz unpacks it (info's xz_min: ARM64's filter
 * needs 5.4) the .xz as it is (its digest the release's, the host checks it); else unpacked here (media/unxz.c) and
 * sent raw. Either is checked against info first: a file changed since it was kept is not sent */
static void send_downloaded(const char *path, const char *info) {
    yyjson_doc *d = yyjson_read(info, strlen(info), 0);
    yyjson_val *o = d ? yyjson_doc_get_root(d) : NULL;
    const char *sha = yyjson_get_str(yyjson_obj_get(o, "sha256")), *rsha = yyjson_get_str(yyjson_obj_get(o, "raw_sha256"));
    const char *min = yyjson_get_str(yyjson_obj_get(o, "xz_min"));
    uint64_t size = yyjson_get_uint(yyjson_obj_get(o, "size")), rsize = yyjson_get_uint(yyjson_obj_get(o, "raw_size"));
    int need = 500;
    if (min) { int ma = 0, mi = 0; if (sscanf(min, "%d.%d", &ma, &mi) >= 1) need = ma * 100 + mi; }
    char want[65] = "", rwant[65] = "";
    if (sha) yb_snprintf(want, sizeof want, "%s", sha);
    if (rsha) yb_snprintf(rwant, sizeof rwant, "%s", rsha);
    yyjson_doc_free(d);
    size_t n = 0;
    char *xz = want[0] && rwant[0] && size ? yb_fs_read(path, BUILD_MAX, &n) : NULL;
    char hex[65] = "";
    if (xz) sha_hex(xz, n, hex);
    if (!xz || n != size || strcmp(hex, want)) { free(xz); send_none("core-hostbuild-bad"); return; }
    if (S.host_xz >= need) { send_bytes(xz, n, want, "xz", (size_t)rsize); return; }
    char *raw = NULL;
    size_t nraw = 0;
    const char *why = NULL;
    bool ok = yb_unxz(xz, n, BUILD_MAX, &raw, &nraw, &why);
    free(xz);
    if (ok) sha_hex(raw, nraw, hex);
    if (!ok || nraw != rsize || strcmp(hex, rwant)) { free(raw); send_none("core-hostbuild-bad"); return; }
    send_bytes(raw, nraw, rwant, "raw", nraw);
}

/* the host asked (its machine as bridgeline.h says it): one here (YCODE_HOSTBUILD_FETCH=1: never, the tests' download),
 * else the window asks its core for it (NEED: yc_link_ssh_build_ready / _failed answer, build_wake) */
static void send_build(const char *os, const char *arch) {
    const char *fetch = getenv("YCODE_HOSTBUILD_FETCH");
    char *path = fetch && !strcmp(fetch, "1") ? NULL : find_build(os, arch);
    uv_mutex_lock(&S.lock);
    yb_snprintf(S.inst.machine, sizeof S.inst.machine, "%s-%s", os, arch);
    S.inst.attempt++;
    S.inst.sent = S.inst.total = S.inst.raw_total = 0;
    S.inst.codec[0] = 0;
    S.inst.fetched = !path;
    S.inst.phase = path ? YC_SSH_INSTALL_SENDING : YC_SSH_INSTALL_NEED;
    S.build_path[0] = S.build_why[0] = S.build_info[0] = 0;
    uv_mutex_unlock(&S.lock);
    if (path) { send_file(path); free(path); return; }
    set_status("hostbuild");
}

static void on_build_wake(uv_async_t *a) {
    (void)a;
    uv_mutex_lock(&S.lock);
    bool mine = S.inst.phase == YC_SSH_INSTALL_NEED && S.build_attempt == S.inst.attempt && (S.build_path[0] || S.build_why[0]);
    char path[1024], why[96], info[sizeof S.build_info];
    yb_snprintf(path, sizeof path, "%s", S.build_path);
    yb_snprintf(why, sizeof why, "%s", S.build_why);
    memcpy(info, S.build_info, sizeof info);
    uv_mutex_unlock(&S.lock);
    if (!mine || !S.proc_on) return;
    if (path[0]) send_downloaded(path, info);
    else send_none(why);
}

void yc_link_ssh_build_ready(int attempt, const char *path, const char *info) {
    uv_mutex_lock(&S.lock);
    S.build_attempt = attempt;
    yb_snprintf(S.build_path, sizeof S.build_path, "%s", path ? path : "");
    S.build_why[0] = 0;
    if (!info || strlen(info) >= sizeof S.build_info) S.build_path[0] = 0;   /* (no info, or one too long: not usable) */
    else memcpy(S.build_info, info, strlen(info) + 1);
    if (!S.build_path[0]) yb_snprintf(S.build_why, sizeof S.build_why, "%s", "core-hostbuild-bad");
    uv_mutex_unlock(&S.lock);
    if (S.thread_on) uv_async_send(&S.build_wake);
}

void yc_link_ssh_build_failed(int attempt, const char *why_id) {
    uv_mutex_lock(&S.lock);
    S.build_attempt = attempt;
    S.build_path[0] = 0;
    yb_snprintf(S.build_why, sizeof S.build_why, "%s", why_id && *why_id ? why_id : "core-hostbuild-none");
    uv_mutex_unlock(&S.lock);
    if (S.thread_on) uv_async_send(&S.build_wake);
}

static void on_out(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    (void)s;
    if (n < 0) { stop_proc(); return; }
    if (n == 0) return;
    if (S.found) {
        if (!yc_wire_read(&S.rd, b->base, (size_t)n, on_frame, NULL)) { set_status("not the core's frames"); stop_proc(); }
        return;
    }
    /* before the line: kept (a shell's start-up text, then the line), looked through each time */
    if (S.server[0] && S.nbanner == 0) {   /* (its own output: ssh let us in) */
        uv_mutex_lock(&S.lock);
        S.login.in = S.attempt;
        uv_mutex_unlock(&S.lock);
    }
    size_t room = sizeof S.banner - S.nbanner, take = (size_t)n < room ? (size_t)n : room;
    memcpy(S.banner + S.nbanner, b->base, take);
    S.nbanner += take;
    if (!S.need_done) {   /* the host's script asks for this build first */
        char os[64], arch[64];
        size_t at = 0, end = 0;
        int k = yc_bridge_find_need(S.banner, S.nbanner, os, sizeof os, arch, sizeof arch, &S.host_xz, &at, &end);
        if (k < 0) { S.failed = true; set_status("no bridge"); stop_proc(); return; }
        if (k == 1) {
            S.need_done = true;
            memmove(S.banner + at, S.banner + end, S.nbanner - end);   /* (its line out of what is looked through) */
            S.nbanner -= end - at;
            send_build(os, arch);
        }
    }
    size_t junk = 0, used = 0;
    int r = yc_bridge_find(S.banner, S.nbanner, &S.hello_line, &junk, &used);
    if (r < 0 || (r == 0 && take < (size_t)n)) { S.failed = true; set_status("no bridge"); stop_proc(); return; }
    if (r == 0) return;
    S.found = true;
    inst_phase(YC_SSH_INSTALL_NONE);
    up();
    /* what came after the line in this read is frames already */
    if (used < S.nbanner && !yc_wire_read(&S.rd, S.banner + used, S.nbanner - used, on_frame, NULL)) { stop_proc(); return; }
    if (take < (size_t)n && !yc_wire_read(&S.rd, b->base + take, (size_t)n - take, on_frame, NULL)) stop_proc();
}

/* ssh's own words (a refused login, an unknown host): its last SSH_ERR_MAX bytes, the last line the status */
static void on_err(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    (void)s;
    if (n <= 0) return;
    uv_mutex_lock(&S.lock);
    for (ssize_t i = 0; i < n; i++) {
        if (S.nerr + 1 >= sizeof S.err_tail) { memmove(S.err_tail, S.err_tail + SSH_ERR_MAX / 2, S.nerr - SSH_ERR_MAX / 2); S.nerr -= SSH_ERR_MAX / 2; }
        S.err_tail[S.nerr++] = b->base[i];
    }
    S.err_tail[S.nerr] = 0;
    uv_mutex_unlock(&S.lock);
}

/* ---- the process ---- */

static void start_proc(void);
static void on_retry(uv_timer_t *t) { (void)t; start_proc(); }

/* a server's: this connection is over (the window tells the core how) */
static void login_ended(int status) {
    if (!S.server[0]) return;
    uv_mutex_lock(&S.lock);
    S.login.ended = S.attempt;
    S.login.status = S.failed && !status ? 255 : status;
    size_t n = S.nerr < sizeof S.login.words - 1 ? S.nerr : sizeof S.login.words - 1;
    memcpy(S.login.words, S.err_tail + S.nerr - n, n);
    S.login.words[n] = 0;
    uv_mutex_unlock(&S.lock);
}

static void on_handle_closed(uv_handle_t *h) {
    (void)h;
    if (--S.open_handles > 0) return;
    S.proc_on = false;
    yc_wire_reader_free(&S.rd);
    if (S.quitting) return;
    if (S.state == YC_LINK_UP || S.state == YC_LINK_STUCK) link_event(YC_LINK_DOWN, false);
    else S.state = YC_LINK_DOWN;
    /* why, in ssh's words: its last line */
    uv_mutex_lock(&S.lock);
    char last[256] = "";
    char *e = S.err_tail + S.nerr;
    while (e > S.err_tail && (e[-1] == '\n' || e[-1] == '\r')) e--;
    char *b = e;
    while (b > S.err_tail && b[-1] != '\n') b--;
    yb_snprintf(last, sizeof last, "%.*s", (int)(e - b), b);
    bool refused = strstr(S.err_tail, "Permission denied") || strstr(S.err_tail, "Host key verification failed")
                || strstr(S.err_tail, "Could not resolve hostname") || strstr(S.err_tail, "REMOTE HOST IDENTIFICATION HAS CHANGED");
    uv_mutex_unlock(&S.lock);
    if (refused) S.failed = true;   /* not tried again: the person has to do something */
    login_ended((int)S.exited);
    if (last[0] && !S.failed) set_status(last);
    else if (last[0] && S.failed && (refused || !S.status[0])) set_status(last);
    if (S.failed) { link_event(YC_LINK_DOWN, false); return; }
    if (S.up_since && now_s() - S.up_since > SSH_STEADY) S.tries = 0;
    int k = S.tries < (int)(sizeof BACKOFF / sizeof *BACKOFF) ? S.tries : (int)(sizeof BACKOFF / sizeof *BACKOFF) - 1;
    S.tries++;
    double wait = BACKOFF[k];
    if (wait > 0) { unsigned char j; uv_random(NULL, NULL, &j, 1, 0, NULL); wait *= 0.75 + (j / 255.0) * 0.5; }   /* jitter: ±25 % */
    S.state = YC_LINK_CONNECTING;
    uv_timer_start(&S.retry, on_retry, (uint64_t)(wait * 1000), 0);
}

static void close_all(void) {
    uv_handle_t *hs[4] = { (uv_handle_t *)&S.proc, (uv_handle_t *)&S.in, (uv_handle_t *)&S.out, (uv_handle_t *)&S.err };
    for (int i = 0; i < 4; i++) if (!uv_is_closing(hs[i])) uv_close(hs[i], on_handle_closed);
}

static void on_exit_cb(uv_process_t *p, int64_t status, int sig) {
    (void)p;
    S.exited = sig ? 255 : status;
    if (status == 255 && !S.found) {   /* ssh's own failure, before the bridge: its words say which */
        uv_mutex_lock(&S.lock);
        bool any = S.nerr > 0;
        uv_mutex_unlock(&S.lock);
        if (!any) set_status("ssh failed");
    }
    close_all();
}

static void stop_proc(void) {
    if (!S.proc_on) return;
    uv_process_kill(&S.proc, SIGTERM);   /* its exit closes the rest (on_exit_cb) */
}

/* the bridge's command on the host (remote.md "SSH"): this build's under ~/.ycode/bin/<build>/; else one on its PATH that is
 * this build (`ycoded --version`); else it asks for it ("\0ycode-need", send_build), checks what comes and keeps it with
 * the build before it (no more), then runs it. POSIX sh, whatever the person's login shell (it runs `sh -c`) */
static void default_command(char *out, size_t cap) {
    extern const char *yc_build_number(void);
    const char *b = yc_build_number();
    yb_snprintf(out, cap,
        "sh -c '"
        "d=\"$HOME/.ycode/bin/%s\"; f=\"$d/ycoded\"; "
        "if [ ! -x \"$f\" ]; then p=$(command -v ycoded 2>/dev/null); "
        "if [ -n \"$p\" ] && [ \"$($p --version 2>/dev/null)\" = \"%s\" ]; then f=$p; else "
        "x=$(xz --version 2>/dev/null | sed -n \"1s/^xz (XZ Utils) //p\"); "
        "printf \"\\000ycode-need %%s %%s xz=%%s\\n\" \"$(uname -s)\" \"$(uname -m)\" \"${x:--}\"; "
        "read -r n s z || exit 3; [ \"$n\" -gt 0 ] 2>/dev/null || exit 3; "
        "mkdir -p \"$d\" && head -c \"$n\" > \"$f.part\" || exit 3; "
        "g=$( (sha256sum \"$f.part\" 2>/dev/null || shasum -a 256 \"$f.part\") | cut -d\" \" -f1); "
        "[ \"$g\" = \"$s\" ] || { rm -f \"$f.part\"; echo \"ycode: the build sent does not check out\" >&2; exit 3; }; "
        "if [ \"$z\" = xz ]; then xz -dc \"$f.part\" > \"$f.raw\" && mv \"$f.raw\" \"$f.part\" || "
        "{ rm -f \"$f.part\" \"$f.raw\"; echo \"ycode: xz could not unpack the build sent\" >&2; exit 3; }; fi; "
        "chmod 755 \"$f.part\" && mv \"$f.part\" \"$f\" || exit 3; "
        "r=$(readlink \"$HOME/.ycode/current\" 2>/dev/null); ls -1t \"$HOME/.ycode/bin\" | tail -n +3 | while read -r o; do [ \"bin/$o\" = \"$r\" ] || rm -rf \"$HOME/.ycode/bin/$o\"; done; fi; fi; "
        "exec \"$f\" --bridge'", b, b);
}

static void spawn_ssh(char **login, char **login_env);

static void start_proc(void) {
    if (S.quitting || S.proc_on || S.failed || S.waiting) return;
    S.found = false;
    S.need_done = false;
    S.host_xz = 0;
    up_free();
    inst_phase(YC_SSH_INSTALL_NONE);
    S.rd.compact = false;
    S.rd.compact_after_hello = true;   /* each connection: plain until the core's hello chose the compact form */
    S.nbanner = 0;
    uv_mutex_lock(&S.lock);
    S.nerr = 0;
    S.err_tail[0] = 0;
    uv_mutex_unlock(&S.lock);
    set_status("starting");
    S.exited = 0;
    if (!S.server[0]) { spawn_ssh(NULL, NULL); return; }
    S.waiting = true;   /* (on_login_wake goes on) */
    uv_mutex_lock(&S.lock);
    S.login.want = ++S.attempt;
    uv_mutex_unlock(&S.lock);
    if (S.wake) S.wake();   /* (a frame: ui/env.c asks the core) */
}

/* the parts of a \x1f list, in place; NULL at the end. More than max - 1: 0 */
static int split_list(char *s, char **out, int max) {
    int n = 0;
    for (char *p = s; p && *p;) {
        if (n == max - 1) return 0;
        char *e = strchr(p, '\x1f');
        if (e) *e = 0;
        out[n++] = p;
        p = e ? e + 1 : NULL;
    }
    out[n] = NULL;
    return n;
}

static void on_login_wake(uv_async_t *a) {
    (void)a;
    uv_mutex_lock(&S.lock);
    char *args = S.login_args, *env = S.login_env, no[sizeof S.login_no];
    yb_snprintf(no, sizeof no, "%s", S.login_no);
    S.login_args = S.login_env = NULL;
    S.login_no[0] = 0;
    uv_mutex_unlock(&S.lock);
    char *list[SSH_ARGS_MAX], *own[16];
    if (S.waiting && !S.quitting && !S.failed && (args || no[0])) {
        S.waiting = false;
        if (args && split_list(args, list, SSH_ARGS_MAX) && (!env || !*env || split_list(env, own, 16))) {
            if (!env || !*env) own[0] = NULL;
            spawn_ssh(list, own);
        } else {   /* (the core said why: ended there, nothing to tell it) */
            set_status(no[0] ? no : "ssh failed");
            S.failed = true;
            link_event(YC_LINK_DOWN, false);
        }
    }
    free(args);
    free(env);
}

void yc_link_ssh_login_now(yc_ssh_login *out) {
    uv_mutex_lock(&S.lock);
    *out = S.login;
    uv_mutex_unlock(&S.lock);
}

static void login_answer(int attempt, const char *args, const char *env, const char *no) {
    if (!S.thread_on) return;
    uv_mutex_lock(&S.lock);
    bool mine = attempt && S.login.want == attempt;
    if (mine) {
        S.login.want = 0;
        free(S.login_args);
        free(S.login_env);
        S.login_args = args ? yb_strdup(args) : NULL;
        S.login_env = env ? yb_strdup(env) : NULL;
        yb_snprintf(S.login_no, sizeof S.login_no, "%s", no ? no : "");
    }
    uv_mutex_unlock(&S.lock);
    if (mine) uv_async_send(&S.login_wake);
}
void yc_link_ssh_login_ready(int attempt, const char *args, const char *env) { login_answer(attempt, args, env, NULL); }
void yc_link_ssh_login_failed(int attempt, const char *status) { login_answer(attempt, NULL, NULL, status); }

/* login: a server's arguments and environment entries, NULL the target as given (the person's own configuration) */
static void spawn_ssh(char **login, char **login_env) {
    const char *prog = getenv("YCODE_SSH") && *getenv("YCODE_SSH") ? getenv("YCODE_SSH") : "ssh";
    char cmd[2048];
    if (S.command[0]) yb_snprintf(cmd, sizeof cmd, "%s", S.command); else default_command(cmd, sizeof cmd);
    char *exe = yb_self_exe();
    char *askpass = !login && exe && S.ask_on ? yb_printf("SSH_ASKPASS=%s", exe) : NULL;
    char *askwhere = !login && S.ask_on ? yb_printf("YCODE_ASKPASS=%s", S.ask_path) : NULL;
    char *plain[] = { (char *)prog, "-T", "-o", "ServerAliveInterval=15", "-o", "ServerAliveCountMax=3", "--", S.target, cmd, NULL };
    char *listed[SSH_ARGS_MAX + 6], **args = plain;
    if (login) {
        int n = 0;
        listed[n++] = (char *)prog;
        listed[n++] = "-T";
        for (; login[0] && login[1]; login++) listed[n++] = *login;
        listed[n++] = "--";
        listed[n++] = *login;
        listed[n++] = cmd;
        listed[n] = NULL;
        args = listed;
    }
    /* the environment as ours, and askpass: this program, which asks the window (core/ssh/askpass.c) */
    extern char **environ;
    int ne = 0;
    while (environ[ne]) ne++;
    char **env = calloc((size_t)ne + 22, sizeof *env);
    if (!env) abort();
    int k = 0;
    for (int i = 0; i < ne; i++) if (strncmp(environ[i], "SSH_ASKPASS", 11) && strncmp(environ[i], "YCODE_ASKPASS", 13)) env[k++] = environ[i];
    if (askpass) env[k++] = askpass;
    if (askpass) env[k++] = "SSH_ASKPASS_REQUIRE=force";
    if (askwhere) env[k++] = askwhere;
    for (int i = 0; login_env && login_env[i]; i++) env[k++] = login_env[i];   /* (at most 15) */
    if (!login && !getenv("DISPLAY")) env[k++] = "DISPLAY=ycode";   /* (an older ssh asks askpass only with a display) */
    env[k] = NULL;
    uv_pipe_init(&S.loop, &S.in, 0);
    uv_pipe_init(&S.loop, &S.out, 0);
    uv_pipe_init(&S.loop, &S.err, 0);
    uv_stdio_container_t io[3] = {   /* (overlapped: Windows' ssh stops at its second write to a pipe that is not, as sshrun.c found) */
        { .flags = UV_CREATE_PIPE | UV_READABLE_PIPE | UV_OVERLAPPED_PIPE, .data.stream = (uv_stream_t *)&S.in },
        { .flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE | UV_OVERLAPPED_PIPE, .data.stream = (uv_stream_t *)&S.out },
        { .flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE | UV_OVERLAPPED_PIPE, .data.stream = (uv_stream_t *)&S.err },
    };
    uv_process_options_t o = { .exit_cb = on_exit_cb, .file = prog, .args = args, .env = env, .stdio = io, .stdio_count = 3,
                               .flags = UV_PROCESS_WINDOWS_HIDE };
    int rc = uv_spawn(&S.loop, &S.proc, &o);
    free(env);
    free(askpass);
    free(askwhere);
    free(exe);
    S.open_handles = 4;
    S.proc_on = true;
    if (rc != 0) {
        char why[200];
        yb_snprintf(why, sizeof why, "%s: %s", prog, uv_strerror(rc));
        set_status(why);
        S.failed = true;   /* no ssh: nothing to try again */
        uv_close((uv_handle_t *)&S.proc, on_handle_closed);
        uv_close((uv_handle_t *)&S.in, on_handle_closed);
        uv_close((uv_handle_t *)&S.out, on_handle_closed);
        uv_close((uv_handle_t *)&S.err, on_handle_closed);
        return;
    }
    set_status("waiting");
    uv_read_start((uv_stream_t *)&S.out, on_alloc, on_out);
    uv_read_start((uv_stream_t *)&S.err, on_alloc, on_err);
}

static uv_async_t *fail_async;
static void on_fail(uv_async_t *a) { (void)a; S.failed = true; stop_proc(); }

/* ---- SSH_ASKPASS's questions: the endpoint the askpass process (core/ssh/askpass.c) reaches ---- */

static void ask_closed(uv_handle_t *h) { (void)h; S.ask_busy = false; S.ask_n = 0; }

static void ask_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    *b = uv_buf_init(S.ask_in + S.ask_n, (unsigned)(sizeof S.ask_in - S.ask_n));
}

static void ask_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    (void)b;
    if (n < 0 || (n == 0 && S.ask_n == sizeof S.ask_in)) { uv_close((uv_handle_t *)s, ask_closed); return; }
    S.ask_n += (size_t)n;
    if (S.ask_n < 4) return;
    uint32_t len = (uint32_t)(unsigned char)S.ask_in[0] | (uint32_t)(unsigned char)S.ask_in[1] << 8;
    if (len > sizeof S.ask_in - 4) { uv_close((uv_handle_t *)s, ask_closed); return; }
    if (S.ask_n < 4 + len) return;
    uv_read_stop(s);
    yc_msg *m = yc_msg_new(EV_ASKPASS);
    m->seq = ++S.ask_seq;
    m->s1 = yb_strndup(S.ask_in + 4, len);
    push_event(m);
}

typedef struct { uv_write_t w; char data[1 + 4 + 4096]; } ask_wreq;
static void ask_written(uv_write_t *w, int status) {
    (void)status;
    memset(((ask_wreq *)w)->data, 0, sizeof ((ask_wreq *)w)->data);   /* (not kept) */
    free(w);
    if (!uv_is_closing((uv_handle_t *)&S.ask_conn)) uv_close((uv_handle_t *)&S.ask_conn, ask_closed);
}

static void on_ask_wake(uv_async_t *a) {
    (void)a;
    uv_mutex_lock(&S.lock);
    int how = S.ask_answered;
    ask_wreq *r = how ? calloc(1, sizeof *r) : NULL;
    size_t len = 0;
    if (r) {
        len = how > 0 ? strlen(S.ask_answer) : 0;
        r->data[0] = how > 0;
        r->data[1] = (char)(len & 0xff); r->data[2] = (char)((len >> 8) & 0xff); r->data[3] = 0; r->data[4] = 0;
        memcpy(r->data + 5, S.ask_answer, len);
    }
    memset(S.ask_answer, 0, sizeof S.ask_answer);
    S.ask_answered = 0;
    uv_mutex_unlock(&S.lock);
    if (!r) return;
    if (!S.ask_busy) { free(r); return; }
    uv_buf_t b = uv_buf_init(r->data, (unsigned)(5 + len));
    if (uv_write(&r->w, (uv_stream_t *)&S.ask_conn, &b, 1, ask_written) != 0) { free(r); uv_close((uv_handle_t *)&S.ask_conn, ask_closed); }
}

static void on_ask_connection(uv_stream_t *srv, int status) {
    if (status < 0) return;
    if (S.ask_busy) {   /* one question at a time: another is refused (its askpass says "cancelled") */
        uv_pipe_t *extra = malloc(sizeof *extra);
        if (!extra) abort();
        uv_pipe_init(&S.loop, extra, 0);
        if (uv_accept(srv, (uv_stream_t *)extra) == 0) uv_close((uv_handle_t *)extra, (uv_close_cb)free);
        else free(extra);
        return;
    }
    uv_pipe_init(&S.loop, &S.ask_conn, 0);
    if (uv_accept(srv, (uv_stream_t *)&S.ask_conn) != 0) { uv_close((uv_handle_t *)&S.ask_conn, NULL); return; }
    S.ask_busy = true;
    S.ask_n = 0;
    uv_read_start((uv_stream_t *)&S.ask_conn, ask_alloc, ask_read);
}

void yc_link_ssh_answer(int seq, const char *answer) {
    if (!S.thread_on || seq != S.ask_seq) return;
    uv_mutex_lock(&S.lock);
    yb_snprintf(S.ask_answer, sizeof S.ask_answer, "%s", answer ? answer : "");
    S.ask_answered = answer ? 1 : -1;
    uv_mutex_unlock(&S.lock);
    uv_async_send(&S.ask_wake);
}

static void ask_start(void) {
#ifdef _WIN32
    yb_snprintf(S.ask_path, sizeof S.ask_path, "\\\\.\\pipe\\ycode-askpass-%lld", (long long)yb_self_pid());
#else
    char *dir = yb_data_dir(), *run = yb_printf("%s/run", dir);
    yb_fs_mkdirs(run, YB_FS_SHARED, NULL);
    yb_snprintf(S.ask_path, sizeof S.ask_path, "%s/askpass-%lld.sock", run, (long long)yb_self_pid());
    free(run);
    free(dir);
    if (strlen(S.ask_path) >= 100) {   /* a Unix socket's path is short: the temporary folder instead */
        const char *t = getenv("TMPDIR");
        yb_snprintf(S.ask_path, sizeof S.ask_path, "%s/ycode-askpass-%lld.sock", t && *t ? t : "/tmp", (long long)yb_self_pid());
    }
    yb_fs_remove(S.ask_path, NULL);
#endif
    uv_pipe_init(&S.loop, &S.ask_server, 0);
    if (uv_pipe_bind(&S.ask_server, S.ask_path) || uv_listen((uv_stream_t *)&S.ask_server, 4, on_ask_connection)) {
        uv_close((uv_handle_t *)&S.ask_server, NULL);
        S.ask_path[0] = 0;
        return;
    }
#ifndef _WIN32
    uv_fs_t req;
    uv_fs_chmod(NULL, &req, S.ask_path, 0600, NULL);   /* only this user's processes ask */
    uv_fs_req_cleanup(&req);
#endif
    S.ask_on = true;
}

static void on_ping(uv_timer_t *t) {
    (void)t;
    if (S.state != YC_LINK_UP && S.state != YC_LINK_STUCK) return;
    double quiet = now_s() - S.last_rx;
    if (quiet > SSH_DEAD) { set_status("no answer"); stop_proc(); return; }   /* gone: started again */
    if (quiet > SSH_DEAD / 3 && S.state == YC_LINK_UP) link_event(YC_LINK_STUCK, false);
    write_msg(yc_msg_new(CMD_PING));
    S.ping_at = now_s();
}

static void on_quit(uv_async_t *a) {
    (void)a;
    S.quitting = true;
    flush_out();
    uv_timer_stop(&S.retry);
    uv_close((uv_handle_t *)&S.retry, NULL);
    uv_timer_stop(&S.ping);
    uv_close((uv_handle_t *)&S.ping, NULL);
    uv_close((uv_handle_t *)&S.wake_tx, NULL);
    uv_close((uv_handle_t *)&S.quit, NULL);
    uv_close((uv_handle_t *)fail_async, NULL);
    uv_close((uv_handle_t *)&S.ask_wake, NULL);
    uv_close((uv_handle_t *)&S.build_wake, NULL);
    uv_close((uv_handle_t *)&S.login_wake, NULL);
    if (S.ask_busy && !uv_is_closing((uv_handle_t *)&S.ask_conn)) uv_close((uv_handle_t *)&S.ask_conn, ask_closed);
    if (S.ask_on) { uv_close((uv_handle_t *)&S.ask_server, NULL); S.ask_on = false;
#ifndef _WIN32
        yb_fs_remove(S.ask_path, NULL);
#endif
    }
    if (S.proc_on) { uv_process_kill(&S.proc, SIGTERM); close_all(); }   /* the ssh ends: its bridge with it */
}

static void transport_main(void *arg) {
    (void)arg;
    start_proc();
    uv_run(&S.loop, UV_RUN_DEFAULT);
    uv_loop_close(&S.loop);
}

void yc_link_ssh_server(const char *id, const char *command) {
    yc_link_ssh_target(NULL, command);
    yb_snprintf(S.server, sizeof S.server, "%s", id ? id : "");
}

void yc_link_ssh_target(const char *target, const char *command) {
    S.server[0] = 0;
    yb_snprintf(S.target, sizeof S.target, "%s", target ? target : "");
    yb_snprintf(S.command, sizeof S.command, "%s", command ? command : "");
}


void yc_link_ssh_fail(const char *why) {
    set_status(why);
    S.failed = true;   /* (read on the transport thread once it is woken: a flag set before the wake) */
    if (S.thread_on && fail_async) uv_async_send(fail_async);
}

static bool ssh_start(yc_wake_fn wake) {
    static bool lock_made;
    if (!lock_made) { uv_mutex_init(&S.lock); lock_made = true; }
    S.wake = wake;
    S.in_q = yc_queue_new();
    S.out_q = yc_queue_new();
    S.state = YC_LINK_CONNECTING;
    S.quitting = S.ever_up = S.failed = S.found = S.proc_on = false;
    S.tries = 0;
    S.up_since = 0;
    S.hello = NULL;
    S.held = S.held_tail = NULL;
    S.nheld = 0;
    S.queued = 0;
    memset(&S.rd, 0, sizeof S.rd);
    S.rd.compact_after_hello = true;   /* (the core's frames are compact after its hello: proto/wire.h) */
    set_status("starting");
    uv_loop_init(&S.loop);
    uv_async_init(&S.loop, &S.wake_tx, on_wake_tx);
    uv_async_init(&S.loop, &S.quit, on_quit);
    uv_timer_init(&S.loop, &S.retry);
    uv_timer_init(&S.loop, &S.ping);
    static uv_async_t fail_handle;
    fail_async = &fail_handle;
    uv_async_init(&S.loop, fail_async, on_fail);
    uv_async_init(&S.loop, &S.ask_wake, on_ask_wake);
    uv_async_init(&S.loop, &S.build_wake, on_build_wake);
    uv_async_init(&S.loop, &S.login_wake, on_login_wake);
    memset(&S.login, 0, sizeof S.login);   /* (S.attempt goes on: an answer for an earlier link is not this one's) */
    S.waiting = false;
    int attempt = S.inst.attempt;   /* (numbers never used again: an answer for an earlier link's ask is not this one's) */
    memset(&S.inst, 0, sizeof S.inst);
    S.inst.attempt = attempt;
    S.ask_busy = false;
    S.ask_seq = 0;
    ask_start();
    const char *pe = getenv("YCODE_LINK_PING_MS");
    uint64_t every = pe && atoi(pe) > 0 ? (uint64_t)atoi(pe) : SSH_PING;
    uv_timer_start(&S.ping, on_ping, every, every);
    uv_thread_create(&S.thread, transport_main, NULL);
    S.thread_on = true;
    return true;
}

static void free_list(yc_msg *m) { for (yc_msg *n; m; m = n) { n = m->next; yc_msg_free(m); } }

static void ssh_stop(void) {
    if (!S.thread_on) return;
    uv_async_send(&S.quit);
    uv_thread_join(&S.thread);
    S.thread_on = false;
    free(S.login_args);
    free(S.login_env);
    S.login_args = S.login_env = NULL;
    S.login_no[0] = 0;
    free_list(yc_queue_take_all(S.in_q));
    free_list(yc_queue_take_all(S.out_q));
    free_list(S.held);
    S.held = S.held_tail = NULL;
    if (S.hello) { yc_msg_free(S.hello); S.hello = NULL; }
    yc_queue_free(S.in_q);
    yc_queue_free(S.out_q);
    S.in_q = S.out_q = NULL;
    S.state = YC_LINK_DOWN;
}

static void ssh_send(yc_msg *m) {
    if (!S.thread_on) { yc_msg_free(m); return; }
    yc_queue_push(S.out_q, m);
    uv_async_send(&S.wake_tx);
}

static yc_msg *ssh_take(void) { return S.in_q ? yc_queue_take_all(S.in_q) : NULL; }

static void ssh_stats(yc_queue_stats *events, yc_queue_stats *commands) {
    if (events) { if (S.in_q) yc_queue_get_stats(S.in_q, events); else memset(events, 0, sizeof *events); }
    if (commands) { if (S.out_q) yc_queue_get_stats(S.out_q, commands); else memset(commands, 0, sizeof *commands); }
}

static int ssh_state(void) { return S.state; }

const yc_link_impl YC_LINK_SSH = { ssh_start, NULL, ssh_stop, ssh_send, ssh_take, ssh_stats, ssh_state, NULL };
