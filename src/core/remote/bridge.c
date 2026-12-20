/* `ycode --bridge` (docs/design/remote/remote.md "SSH"): what an SSH client runs on the host, `ssh -T host --
 * ~/.ycode/bin/<build>/ycode --bridge`. It reaches the host's core on the data folder's endpoint (starting one when
 * there is none), says one line on its standard output, then moves bytes both ways unread:
 *
 *   "\0ycode-bridge 1 <lowest protocol> <newest protocol> <build number> <machine id> <token>\n"
 *
 * The leading NUL and the words let the client find it after whatever the host's shell start-up printed (it drops at
 * most YC_BRIDGE_JUNK_MAX bytes before it: proto/bridgeline.h). Before the client's own frames it writes CMD_BRIDGE to
 * the core (the token, the route "ssh", the grade "full": SSH has let the person in as this machine's user), so the
 * core counts the connection as a remote client's (core/clients.c). The client's CMD_HELLO carries the token from the
 * line, as a local window's does from run/core.token.
 *
 * Each direction is a pipe with a bound: past BRIDGE_PENDING bytes written and not yet taken, the other side is not
 * read until it is under half (the core's own budget for a remote client, core/clients.c, is what shapes the flow; this
 * only keeps the bridge's memory bounded). Ends when either side ends. */
#include "base/util.h"
#include "os/daemon.h"
#include "os/fs.h"
#include "proto/bridgeline.h"
#include "proto/link.h"
#include "proto/route.h"
#include "proto/wire.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#ifndef _WIN32
#include <signal.h>
#endif

#define BRIDGE_PENDING (8u << 20)   /* bytes written to one side and not yet taken, before the other side is read no more */
#define BRIDGE_CONNECT_WAIT 15.0    /* seconds for a core this bridge started to answer */

const char *yc_build_number(void);   /* core/clients.c */

/* a direction: what is read from `from` is written to `to`; past BRIDGE_PENDING bytes not yet taken `from` is read no more */
typedef struct {
    uv_stream_t *from, *to;
    size_t pending;
    bool reading;
} dir;

static struct {
    uv_loop_t *loop;
    uv_pipe_t core, in, out;
    uv_connect_t connect;
    uv_timer_t retry;
    dir up, down;   /* up: stdin to the core; down: the core to stdout */
    char *endpoint, *dir, *token;
    double began;
    bool spawned;
    int rc;
} B;

typedef struct { uv_write_t w; dir *d; size_t n; char data[]; } wreq;

static void stop_all(int rc) {
    B.rc = rc;
    uv_stop(B.loop);
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    b->base = malloc(65536);
    if (!b->base) abort();
    b->len = 65536;
}

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b);

static void on_written(uv_write_t *w, int status) {
    wreq *r = (wreq *)w;
    dir *d = r->d;
    d->pending -= r->n;
    free(r);
    if (status < 0) { stop_all(0); return; }
    if (!d->reading && d->pending < BRIDGE_PENDING / 2) { d->reading = true; uv_read_start(d->from, on_alloc, on_read); }
}

static void put(dir *d, const char *p, size_t n) {
    wreq *r = malloc(sizeof *r + n);
    if (!r) abort();
    r->d = d;
    r->n = n;
    memcpy(r->data, p, n);
    d->pending += n;
    uv_buf_t b = uv_buf_init(r->data, (unsigned)n);
    if (uv_write(&r->w, d->to, &b, 1, on_written) != 0) { free(r); stop_all(0); }
}

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    dir *d = s == B.up.from ? &B.up : &B.down;
    if (n < 0) { free(b->base); stop_all(0); return; }   /* either side ended: the bridge ends */
    if (n > 0) put(d, b->base, (size_t)n);
    free(b->base);
    if (d->pending >= BRIDGE_PENDING && d->reading) { d->reading = false; uv_read_stop(s); }
}

static void start_pumping(void) {
    B.up = (dir){ (uv_stream_t *)&B.in, (uv_stream_t *)&B.core, 0, true };
    B.down = (dir){ (uv_stream_t *)&B.core, (uv_stream_t *)&B.out, 0, true };
    size_t n = 0;
    char *line = yc_bridge_line(yc_build_number(), yb_machine_id(), B.token, &n);   /* (it starts with a NUL) */
    put(&B.down, line, n);
    free(line);
    yc_msg *m = yc_msg_new(CMD_BRIDGE);   /* the core counts this connection as a remote client's */
    m->s1 = yb_strdup(B.token);
    m->s2 = yb_strdup("ssh");
    m->i1 = YC_SCOPE_FULL;
    char *f = yc_wire_encode(m, &n);
    yc_msg_free(m);
    put(&B.up, f, n);
    free(f);
    uv_read_start(B.up.from, on_alloc, on_read);
    uv_read_start(B.down.from, on_alloc, on_read);
}

static void try_connect(void);

#if !defined(_WIN32) && !defined(__APPLE__)
/* Linux (remote.md "衔接"): some distributions' logind ends a user's processes when the SSH session goes
 * (KillUserProcesses=yes), the core and its agents with it. Started by `systemd-run --user` the core is a unit of the
 * user's manager, outside the session's scope. False: no systemd-run, no user manager, or it failed: started as before */
static bool systemd_spawn(const char *exe) {
    if (!getenv("XDG_RUNTIME_DIR") || getenv("YCODE_NO_SYSTEMD_RUN")) return false;
    char *setenv_arg = yb_printf("--setenv=YCODE_DATA_DIR=%s", B.dir);
    char *args[] = { "systemd-run", "--user", "--quiet", "--collect", setenv_arg, (char *)exe, "--core", NULL };
    uv_process_t p;
    uv_process_options_t o = { .file = "systemd-run", .args = args, .flags = UV_PROCESS_DETACHED };
    int rc = uv_spawn(B.loop, &p, &o);
    free(setenv_arg);
    if (rc != 0) return false;
    uv_unref((uv_handle_t *)&p);   /* (it returns once the unit started: not waited for, the connect retries are) */
    uv_close((uv_handle_t *)&p, NULL);
    return true;
}
#endif

static void on_connected(uv_connect_t *c, int status) {
    (void)c;
    if (status == 0) {
        free(B.token);
        B.token = yb_core_token(B.dir);
        if (B.token) { start_pumping(); return; }
    }
    uv_close((uv_handle_t *)&B.core, NULL);
    if (!B.spawned) {   /* no core: one started (it keeps running after this bridge, as a window's does) */
        char *exe = yb_self_exe(), *log = yb_printf("%s/core.log", B.dir), *err = NULL;
        B.spawned = true;
#if !defined(_WIN32) && !defined(__APPLE__)
        if (exe && systemd_spawn(exe)) { free(exe); free(log); uv_timer_start(&B.retry, (uv_timer_cb)try_connect, 100, 0); return; }
#endif
        if (!exe || !yb_spawn_core(exe, B.dir, log, &err)) {
            fprintf(stderr, "ycode bridge: cannot start the core: %s\n", err ? err : "?");
            free(exe); free(log); free(err);
            stop_all(2);
            return;
        }
        free(exe); free(log);
    }
    if ((double)uv_hrtime() / 1e9 - B.began > BRIDGE_CONNECT_WAIT) {
        fprintf(stderr, "ycode bridge: the core did not answer on %s\n", B.endpoint);
        stop_all(2);
        return;
    }
    uv_timer_start(&B.retry, (uv_timer_cb)try_connect, 50, 0);
}

static void try_connect(void) {
    uv_pipe_init(B.loop, &B.core, 0);
    uv_pipe_connect(&B.connect, &B.core, B.endpoint, on_connected);
}

int yc_bridge_main(void) {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    memset(&B, 0, sizeof B);
    B.loop = uv_default_loop();
    B.dir = yb_data_dir();
    yb_fs_mkdirs(B.dir, YB_FS_SHARED, NULL);
    B.endpoint = yb_core_endpoint(B.dir);
    B.began = (double)uv_hrtime() / 1e9;
    if (uv_pipe_init(B.loop, &B.in, 0) || uv_pipe_open(&B.in, 0) || uv_pipe_init(B.loop, &B.out, 0) || uv_pipe_open(&B.out, 1)) {
        fprintf(stderr, "ycode bridge: its standard input and output must be pipes (ssh -T)\n");
        return 2;
    }
    uv_timer_init(B.loop, &B.retry);
    try_connect();
    uv_run(B.loop, UV_RUN_DEFAULT);
    free(B.endpoint); free(B.dir); free(B.token);
    return B.rc;
}
