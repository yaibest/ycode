/* `ycode remote …` (docs/design/remote/remote.md "主机": a server has no window): this machine as a remote host.
 *
 *   ycode remote status              on or off, the direct listener, whether a core runs here
 *   ycode remote enable [--port N] [--host ADDR]   on (a key made the first time); the core told, or started
 *   ycode remote disable             off; the core told (its helper ends)
 *   ycode remote key                 the direct connection's key, for a device's "direct" environment (a secret)
 *
 * The file is remote/host.json (core/remote/hostcfg.h); the core is told by a frame of its own (CMD_REMOTE), as a
 * client: a hello with its token, the command, a goodbye. Platform pairing comes with plan 09 step 3. */
#include "base/util.h"
#include "core/remote/hostcfg.h"
#include "os/daemon.h"
#include "proto/wire.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

static struct { uv_pipe_t pipe; uv_connect_t conn; uv_write_t w; char *bytes; size_t n; int rc; } T;

static void on_written(uv_write_t *w, int status) { (void)w; T.rc = status < 0 ? 1 : 0; uv_close((uv_handle_t *)&T.pipe, NULL); }

static void on_connect(uv_connect_t *c, int status) {
    (void)c;
    if (status < 0) { T.rc = 2; uv_close((uv_handle_t *)&T.pipe, NULL); return; }
    uv_buf_t b = uv_buf_init(T.bytes, (unsigned)T.n);
    uv_write(&T.w, (uv_stream_t *)&T.pipe, &b, 1, on_written);
}

/* hello, CMD_REMOTE, goodbye, to this machine's core: 0 told, 2 none runs */
static int tell_core(const char *dir) {
    char *token = yc_core_token(dir), *endpoint = yc_core_endpoint(dir);
    if (!token) { free(endpoint); return 2; }
    yc_msg *seq[3] = { yc_msg_new(CMD_HELLO), yc_msg_new(CMD_REMOTE), yc_msg_new(CMD_BYE) };
    seq[0]->i1 = YC_PROTO_VERSION;
    seq[0]->s1 = token;
    seq[0]->s2 = yc_strdup("remote-cli");
    yc_buf all = { 0 };
    for (int i = 0; i < 3; i++) {
        size_t n = 0;
        char *f = yc_wire_encode(seq[i], &n);
        yc_buf_append(&all, f, n);
        free(f);
        yc_msg_free(seq[i]);
    }
    T.bytes = all.p;
    T.n = all.len;
    T.rc = 2;
    uv_loop_t *loop = uv_default_loop();
    uv_pipe_init(loop, &T.pipe, 0);
    uv_pipe_connect(&T.conn, &T.pipe, endpoint, on_connect);
    uv_run(loop, UV_RUN_DEFAULT);
    yc_buf_free(&all);
    free(endpoint);
    return T.rc;
}

int yc_remote_cli(int argc, char **argv) {
    const char *what = argc > 2 ? argv[2] : "status";
    char *dir = yc_data_dir();
    yc_host_cfg c;
    char why[200];
    bool have = yc_host_cfg_load(dir, &c, why, sizeof why);
    int rc = 0;
    if (!strcmp(what, "status")) {
        printf("remote: %s\n", have && c.enabled ? "on" : "off");
        if (have) printf("direct: %s:%d\n", c.direct_host[0] ? c.direct_host : "*", c.direct_port);
        printf("core: %s\n", yc_core_token(dir) && yc_pid_alive(yc_core_pid(dir)) ? "running" : "not running");
    } else if (!strcmp(what, "enable")) {
        if (!have) { memset(&c, 0, sizeof c); c.direct_port = YC_HOST_PORT; yc_host_cfg_new_key(&c); }
        for (int i = 3; i + 1 < argc; i++) {
            if (!strcmp(argv[i], "--port") && atoi(argv[i + 1]) > 0 && atoi(argv[i + 1]) < 65536) c.direct_port = atoi(argv[++i]);
            else if (!strcmp(argv[i], "--host") && strlen(argv[i + 1]) < sizeof c.direct_host && !strpbrk(argv[i + 1], "\"\\ ")) yc_snprintf(c.direct_host, sizeof c.direct_host, "%s", argv[++i]);
        }
        c.enabled = true;
        if (!yc_host_cfg_save(dir, &c)) { fprintf(stderr, "ycode remote: %s/remote/host.json not written\n", dir); rc = 1; }
        else if (tell_core(dir) == 2) {   /* no core: one started, which starts its helper */
            char *exe = yc_self_exe(), *log = yc_printf("%s/core.log", dir), *err = NULL;
            if (!exe || !yc_spawn_core(exe, dir, log, &err)) { fprintf(stderr, "ycode remote: the core could not be started: %s\n", err ? err : "?"); rc = 1; }
            free(exe); free(log); free(err);
        }
        if (!rc) printf("remote: on (direct %s:%d)\n", c.direct_host[0] ? c.direct_host : "*", c.direct_port);
    } else if (!strcmp(what, "disable")) {
        if (have) { c.enabled = false; yc_host_cfg_save(dir, &c); tell_core(dir); }
        printf("remote: off\n");
    } else if (!strcmp(what, "key")) {
        if (!have) { fprintf(stderr, "ycode remote: %s\n", why); rc = 1; }
        else { char hex[65]; yc_psk_hex(c.psk, hex); printf("%s\n", hex); memset(hex, 0, sizeof hex); }
    } else {
        fprintf(stderr, "usage: ycode remote [status | enable [--port N] [--host ADDR] | disable | key]\n");
        rc = 2;
    }
    memset(&c, 0, sizeof c);
    free(dir);
    return rc;
}
