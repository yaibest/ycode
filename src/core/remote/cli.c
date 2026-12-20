/* `ycode remote …` (docs/design/remote/remote.md "主机": a server has no window): this machine as a remote host.
 *
 *   ycode remote status              on or off, the direct listener, whether a core runs here
 *   ycode remote enable [--port N] [--host ADDR]   on (a key made the first time); the core told, or started
 *   ycode remote disable             off; the core told (its helper ends)
 *   ycode remote key                 the direct connection's key, for a device's "direct" environment (a secret)
 *   ycode remote platform import <file | ycode://platform/...>   this machine on that platform (its helper started again)
 *   ycode remote platform set <address | ycode://platform/... | file | official> [--yes]   the same by its address: the core
 *                                    fetches https://<address>/.well-known/ycode-platform.json; its name and fingerprint are
 *                                    printed; one that address gave another root before is refused without --yes
 *   ycode remote platform show | clear
 *   ycode remote login <account> <password>    the account that owns this machine on the platform (share codes need it)
 *   ycode remote link                the same by the browser: a page of the platform's printed, allowed there by a logged-in user
 *   ycode remote relay <node id | auto>   the account's relay node (every computer of it follows)
 *   ycode remote claim <code>        the same by a claim code from the platform's "add a computer" page (XXXX-XXXX-XXXX)
 *   ycode remote pair [--uses N] [--hours H] [--label TEXT]   a share code: "ycode://pair/<platform>/<number>/<code>"
 *   ycode remote password <text>     the pairing password (8 to 127 bytes): a device pairs with the number and it
 *
 * The file is remote/host.json (core/remote/hostcfg.h); the core is told by a frame of its own (CMD_REMOTE), as a
 * client: a hello with its token, the command, a goodbye. Platform pairing comes with plan 09 step 3. */
#include "base/util.h"
#include "core/remote/hostcfg.h"
#include "os/daemon.h"
#include "proto/wire.h"
#include "proto/platform.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include <yyjson.h>

static struct { uv_pipe_t pipe; uv_connect_t conn; uv_write_t w; uv_timer_t limit; char *bytes; size_t n; int rc; bool closed; yc_wire_reader rd; } T;

/* the connection closed once (the core's pong, a failure, the time up) */
static void end_conn(void) {
    if (T.closed) return;
    T.closed = true;
    uv_timer_stop(&T.limit);
    uv_close((uv_handle_t *)&T.limit, NULL);
    uv_close((uv_handle_t *)&T.pipe, NULL);
}

static void on_reply(void *u, yc_msg *m) { (void)u; if (m->kind == EV_PONG) end_conn(); yc_msg_free(m); }

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) { (void)h; (void)want; static char buf[65536]; *b = uv_buf_init(buf, sizeof buf); }

static void on_read(uv_stream_t *s, ssize_t n, const uv_buf_t *b) {
    (void)s;
    if (n < 0) { end_conn(); return; }
    if (n > 0 && !yc_wire_read(&T.rd, b->base, (size_t)n, on_reply, NULL)) end_conn();
}

static void on_limit(uv_timer_t *t) { (void)t; end_conn(); }

/* written: the core's pong awaited before the connection closes (TELL_WAIT_MS at most). Its messages are handled in
 * order, so the pong says the command before it was taken: a Windows pipe closed at once loses what the core had not
 * read yet (the command and the goodbye never came there, 2026-12-15) */
#define TELL_WAIT_MS 3000
static void on_written(uv_write_t *w, int status) {
    (void)w;
    T.rc = status < 0 ? 1 : 0;
    if (status < 0) { end_conn(); return; }
    uv_read_start((uv_stream_t *)&T.pipe, on_alloc, on_read);
    uv_timer_start(&T.limit, on_limit, TELL_WAIT_MS, 0);
}

static void on_connect(uv_connect_t *c, int status) {
    (void)c;
    if (status < 0) { T.rc = 2; end_conn(); return; }
    uv_buf_t b = uv_buf_init(T.bytes, (unsigned)T.n);
    uv_write(&T.w, (uv_stream_t *)&T.pipe, &b, 1, on_written);
}

/* hello, CMD_REMOTE (its i1 op, s1), goodbye, to this machine's core: 0 told, 2 none runs */
static int tell_core_s(const char *dir, int op, const char *s1) {
    char *token = yb_core_token(dir), *endpoint = yb_core_endpoint(dir);
    if (!token) { free(endpoint); return 2; }
    yc_msg *seq[4] = { yc_msg_new(CMD_HELLO), yc_msg_new(CMD_REMOTE), yc_msg_new(CMD_PING), yc_msg_new(CMD_BYE) };   /* (the pong: on_written) */
    seq[0]->i1 = YC_PROTO_VERSION;
    seq[0]->s1 = token;
    seq[0]->s2 = yb_strdup("remote-cli");
    seq[1]->i1 = op;
    seq[1]->s1 = s1 ? yb_strdup(s1) : NULL;
    yb_buf all = { 0 };
    for (int i = 0; i < 4; i++) {
        size_t n = 0;
        char *f = yc_wire_encode(seq[i], &n);
        yb_buf_append(&all, f, n);
        free(f);
        yc_msg_free(seq[i]);
    }
    T.bytes = all.p;
    T.n = all.len;
    T.rc = 2;
    T.closed = false;
    memset(&T.rd, 0, sizeof T.rd);
    uv_loop_t *loop = uv_default_loop();
    uv_timer_init(loop, &T.limit);
    uv_pipe_init(loop, &T.pipe, 0);
    uv_pipe_connect(&T.conn, &T.pipe, endpoint, on_connect);
    uv_run(loop, UV_RUN_DEFAULT);
    yc_wire_reader_free(&T.rd);
    yb_buf_free(&all);
    free(endpoint);
    return T.rc;
}

static int tell_core_op(const char *dir, int op) { return tell_core_s(dir, op, NULL); }
static int tell_core(const char *dir) { return tell_core_op(dir, YC_REMOTE_APPLY); }

/* `ycode remote link`: the core asks the platform for a browser login (core/remote/hostlink.c), which it writes to
 * remote/link.json; this prints the page and the code and waits for the answer (15 minutes at most) */
static int link_cli(const char *dir) {
    char *path = yb_printf("%s/remote/link.json", dir);
    yb_fs_remove(path, NULL);
    if (tell_core_op(dir, YC_REMOTE_LINK) != 0) { fprintf(stderr, "ycode remote: no core runs here: ycode remote enable first\n"); free(path); return 1; }
    int rc = 1;
    bool shown = false;
    for (int i = 0; i < 15 * 60 * 5; i++) {   /* every 200 ms */
        size_t n = 0;
        char *text = yb_fs_read(path, 8192, &n);
        yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
        yyjson_val *o = yyjson_doc_get_root(d);
        const char *st = yyjson_get_str(yyjson_obj_get(o, "state")), *url = yyjson_get_str(yyjson_obj_get(o, "url"));
        const char *code = yyjson_get_str(yyjson_obj_get(o, "code")), *login = yyjson_get_str(yyjson_obj_get(o, "login"));
        const char *why = yyjson_get_str(yyjson_obj_get(o, "why"));
        bool done = false;
        if (st && !strcmp(st, "waiting") && !shown && url) {
            printf("Open this page in a browser (on any device), log in, and allow this computer:\n\n  %s\n\nThe page shows the code %s.\n", url, code ? code : "?");
            fflush(stdout);
            shown = true;
        } else if (st && !strcmp(st, "approved")) { printf("remote: this computer joins %s's account (see ycode remote status)\n", login && *login ? login : "the"); rc = 0; done = true; }
        else if (st && strcmp(st, "waiting") && strcmp(st, "starting")) {
            const char *say = !strcmp(st, "denied") ? "denied on the platform's page" : !strcmp(st, "expired") ? "expired (10 minutes): run it again"
                            : why && !strcmp(why, "core-link-no-platform") ? "no platform: ycode remote platform import first"
                            : why && !strcmp(why, "core-link-rate") ? "too many from here: wait a few minutes" : "the platform did not answer";
            fprintf(stderr, "ycode remote: the browser login: %s\n", say);
            done = true;
        }
        yyjson_doc_free(d);
        free(text);
        if (done) break;
        uv_sleep(200);
    }
    free(path);
    return rc;
}

/* a file of remote/ only its owner reads, from a format (strings with no quote or backslash: refused) */
static int write_private(const char *dir, const char *rel, const char *fmt, const char *a, const char *b) {
    if (strpbrk(a, "\"\\\n") || strpbrk(b, "\"\\\n")) { fprintf(stderr, "ycode remote: no quotes or backslashes, please\n"); return 2; }
    char *path = yb_printf("%s/%s", dir, rel), *text = yb_printf(fmt, a, b), *d = yb_printf("%s/remote", dir);
    yb_fs_mkdirs(d, YB_FS_PRIVATE, NULL);
    bool ok = yb_fs_write_atomic(path, text, strlen(text), YB_FS_FILE_PRIVATE, NULL);
    memset(text, 0, strlen(text));
    free(path); free(text); free(d);
    return ok ? 0 : 1;
}

/* a request to the helper (core/remote/host.c): written, its answer waited for (20 s); its "link" or "code" in out */
static int request(const char *dir, char *json, char *out) {
    char id[32];
    yb_snprintf(id, sizeof id, "r%lld", (long long)yb_self_pid());
    char *rd = yb_printf("%s/remote/requests", dir), *req = yb_printf("%s/%s.tmp", rd, id), *ready = yb_printf("%s/%s.req", rd, id), *ans = yb_printf("%s/%s.out", rd, id);
    yb_fs_mkdirs(rd, YB_FS_PRIVATE, NULL);
    yb_fs_remove(ans, NULL);
    bool ok = yb_fs_write_atomic(ready, json, strlen(json), YB_FS_FILE_PRIVATE, NULL);
    memset(json, 0, strlen(json));
    free(json);
    int rc = 1;
    for (int i = 0; ok && i < 200; i++) {   /* (the helper looks each second) */
        size_t n = 0;
        char *text = yb_fs_read(ans, 4096, &n);
        if (text) {
            yb_fs_remove(ans, NULL);
            bool good = strstr(text, "\"ok\":true") != NULL;
            const char *v = good ? strstr(text, "\"link\":\"") : strstr(text, "\"error\":\"");
            if (v) { v = strchr(v + 3, ':') + 2; const char *e = strchr(v, '"'); if (out && e) yb_snprintf(out, 512, "%.*s", (int)(e - v), v); if (!good && e) fprintf(stderr, "ycode remote: %.*s\n", (int)(e - v), v); }
            rc = good ? 0 : 1;
            free(text);
            break;
        }
        uv_sleep(100);
    }
    if (ok && rc && !out) fprintf(stderr, "ycode remote: no answer (is remote on, with a platform?)\n");
    yb_fs_remove(ready, NULL);
    free(rd); free(req); free(ready); free(ans);
    return rc;
}

/* `platform set <address>`: the core fetches it (core/remote/platfetch.c), its answer read from remote/platform-fetch.json
 * (25 s at most; a core started when none runs); the config malloc'd, NULL when not (said why) */
static char *fetch_by_address(const char *dir, const char *addr, bool yes, size_t *n) {
    char url[300];
    if (!yc_platform_address(addr, url, sizeof url)) { fprintf(stderr, "ycode remote: not a platform's address, link or file: %s\n", addr); return NULL; }
    char *path = yb_printf("%s/remote/platform-fetch.json", dir);
    yb_fs_remove(path, NULL);
    int told = tell_core_s(dir, YC_REMOTE_FETCH, addr);
    if (told == 2) {   /* no core: one started (as enable does), then told */
        char *exe = yb_self_exe(), *log = yb_printf("%s/core.log", dir), *err = NULL;
        if (exe && yb_spawn_core(exe, dir, log, &err))
            for (int i = 0; i < 50 && (told = tell_core_s(dir, YC_REMOTE_FETCH, addr)) == 2; i++) uv_sleep(200);
        free(exe); free(log); free(err);
    }
    if (told) { fprintf(stderr, "ycode remote: no core runs here and none could be started\n"); free(path); return NULL; }
    printf("looking up %s ...\n", url);
    fflush(stdout);
    char *out = NULL;
    for (int i = 0; i < 125; i++, uv_sleep(200)) {
        size_t len = 0;
        char *text = yb_fs_read(path, YC_PLATFORM_MAX * 2, &len);
        yyjson_doc *d = text ? yyjson_read(text, len, 0) : NULL;
        free(text);
        yyjson_val *o = yyjson_doc_get_root(d);
        if (!yyjson_is_obj(o)) { yyjson_doc_free(d); continue; }
        const char *why = yyjson_get_str(yyjson_obj_get(o, "why")), *cfg = yyjson_get_str(yyjson_obj_get(o, "config"));
        const char *name = yyjson_get_str(yyjson_obj_get(o, "name")), *id = yyjson_get_str(yyjson_obj_get(o, "id")), *old = yyjson_get_str(yyjson_obj_get(o, "old"));
        if (why || !cfg) fprintf(stderr, "ycode remote: %s\n", why && !strcmp(why, "core-platform-unreachable") ? "the platform could not be reached at that address"
                                                   : why && !strcmp(why, "core-platform-no-config") ? "nothing at that address says it is a ycode platform"
                                                   : why && !strcmp(why, "core-platform-bad-address") ? "not an address" : "that address gave a config that is not a platform's");
        else {
            printf("platform: %s, fingerprint %s\n", name ? name : "?", id ? id : "?");
            if (yyjson_get_bool(yyjson_obj_get(o, "changed")) && !yes)
                fprintf(stderr, "ycode remote: this address gave another platform before (fingerprint %s): a new key on the platform, or a server that is not it.\n"
                                "ycode remote: not used; run again with --yes if whoever runs the platform said it changed\n", old ? old : "?");
            else { *n = yyjson_get_len(yyjson_obj_get(o, "config")); out = yb_strndup(cfg, *n); }
        }
        yyjson_doc_free(d);
        yb_fs_remove(path, NULL);
        free(path);
        return out;
    }
    fprintf(stderr, "ycode remote: no answer from the core\n");
    free(path);
    return NULL;
}

static int platform_cli(const char *dir, int argc, char **argv) {
    const char *op = argc > 3 ? argv[3] : "show";
    char *path = yb_printf("%s/remote/platform.json", dir);
    int rc = 0;
    bool set = !strcmp(op, "set");
    if ((!strcmp(op, "import") || set) && argc > 4) {
        size_t n = 0;
        bool yes = argc > 5 && !strcmp(argv[5], "--yes");
        uv_fs_t st;
        bool file = uv_fs_stat(NULL, &st, argv[4], NULL) == 0;
        uv_fs_req_cleanup(&st);
        char *text = NULL;
        if (!strncmp(argv[4], "ycode://platform/", 17)) text = yb_strdup(argv[4]);
        else if (set && !strcmp(argv[4], "official")) {
            const char *c = yc_official_platform(&n);
            if (!c) fprintf(stderr, "ycode remote: this build has no official platform\n");
            else text = yb_strndup(c, n);
        } else if (file || !set) text = yb_fs_read(argv[4], YC_PLATFORM_MAX, &n);
        else text = fetch_by_address(dir, argv[4], yes, &n);
        if (set && !text) { free(path); return 2; }
        if (text && !n) n = strlen(text);
        yc_platform p;
        const char *why = NULL;
        if (!text || !yc_platform_parse(text, n, &p, &why)) { fprintf(stderr, "ycode remote: not a platform config: %s\n", why ? why : "not readable"); rc = 2; }
        else {
            char *d = yb_printf("%s/remote", dir);
            yb_fs_mkdirs(d, YB_FS_PRIVATE, NULL);
            free(d);
            rc = yb_fs_write_atomic(path, text, n, YB_FS_FILE_PRIVATE, NULL) ? 0 : 1;
            if (!rc) { printf("platform: %s (%s)%s\n", p.name, p.id, p.model_cred[0] ? "" : " (no model credential: a device's copy, not a host's)"); tell_core(dir); }
            yc_platform_free(&p);
        }
        free(text);
    } else if (!strcmp(op, "clear")) {
        yb_fs_remove(path, NULL);
        tell_core(dir);
        printf("platform: none\n");
    } else {
        size_t n = 0;
        char *text = yb_fs_read(path, YC_PLATFORM_MAX, &n);
        yc_platform p;
        const char *why = NULL;
        if (text && yc_platform_parse(text, n, &p, &why)) { printf("platform: %s (%s), %s\n", p.name, p.id, p.server_url); yc_platform_free(&p); }
        else printf("platform: none\n");
        free(text);
    }
    free(path);
    return rc;
}

int yc_remote_cli(int argc, char **argv) {
    const char *what = argc > 2 ? argv[2] : "status";
    char *dir = yb_data_dir();
    yc_host_cfg c;
    char why[200];
    bool have = yc_host_cfg_load(dir, &c, why, sizeof why);
    int rc = 0;
    if (!strcmp(what, "status")) {
        printf("remote: %s\n", have && c.enabled ? "on" : "off");
        if (have) printf("direct: %s:%d\n", c.direct_host[0] ? c.direct_host : "*", c.direct_port);
        printf("core: %s\n", yb_core_token(dir) && yb_pid_alive(yb_core_pid(dir)) ? "running" : "not running");
        char *sp = yb_printf("%s/remote/host-status.json", dir);
        size_t sn = 0;
        char *st = yb_fs_read(sp, 4096, &sn);
        if (st) printf("platform: %s", st);
        free(st); free(sp);
    } else if (!strcmp(what, "enable")) {
        if (!have) { memset(&c, 0, sizeof c); c.direct_port = YC_HOST_PORT; yc_host_cfg_new_key(&c); }
        for (int i = 3; i + 1 < argc; i++) {
            if (!strcmp(argv[i], "--port") && atoi(argv[i + 1]) > 0 && atoi(argv[i + 1]) < 65536) c.direct_port = atoi(argv[++i]);
            else if (!strcmp(argv[i], "--host") && strlen(argv[i + 1]) < sizeof c.direct_host && !strpbrk(argv[i + 1], "\"\\ ")) yb_snprintf(c.direct_host, sizeof c.direct_host, "%s", argv[++i]);
        }
        c.enabled = true;
        if (!yc_host_cfg_save(dir, &c)) { fprintf(stderr, "ycode remote: %s/remote/host.json not written\n", dir); rc = 1; }
        else if (tell_core(dir) == 2) {   /* no core: one started, which starts its helper */
            char *exe = yb_self_exe(), *log = yb_printf("%s/core.log", dir), *err = NULL;
            if (!exe || !yb_spawn_core(exe, dir, log, &err)) { fprintf(stderr, "ycode remote: the core could not be started: %s\n", err ? err : "?"); rc = 1; }
            free(exe); free(log); free(err);
        }
        if (!rc) printf("remote: on (direct %s:%d)\n", c.direct_host[0] ? c.direct_host : "*", c.direct_port);
    } else if (!strcmp(what, "disable")) {
        if (have) { c.enabled = false; yc_host_cfg_save(dir, &c); tell_core(dir); }
        printf("remote: off\n");
    } else if (!strcmp(what, "platform")) {
        rc = platform_cli(dir, argc, argv);
    } else if (!strcmp(what, "login") && argc >= 5) {
        rc = write_private(dir, "remote/host-account.json", "{\"login\":\"%s\",\"password\":\"%s\"}", argv[3], argv[4]);
        if (!rc) printf("remote: logging in as %s (see ycode remote status)\n", argv[3]);
    } else if (!strcmp(what, "relay") && argc >= 4) {   /* the account's relay node choice ("auto" automatic): to the helper */
        const char *node = strcmp(argv[3], "auto") ? argv[3] : "";
        if (strlen(node) > 40 || strpbrk(node, "\"\\ ")) { fprintf(stderr, "ycode remote: not a node id\n"); rc = 2; }
        else {
            char *rd = yb_printf("%s/remote/requests", dir), *tmp = yb_printf("%s/relay-cli.tmp", rd), *req = yb_printf("%s/relay-cli.req", rd);
            char *json = yb_printf("{\"op\":\"relay_pref\",\"node\":\"%s\"}", node);
            yb_fs_mkdirs(rd, YB_FS_PRIVATE, NULL);
            rc = yb_fs_write_atomic(tmp, json, strlen(json), YB_FS_FILE_PRIVATE, NULL) && yb_fs_rename(tmp, req, NULL) ? 0 : 1;
            if (!rc) printf("remote: relay node %s for the account (see the settings page or %s/remote/nodes.json)\n", *node ? node : "automatic", dir);
            free(rd); free(tmp); free(req); free(json);
        }
    } else if (!strcmp(what, "link")) {
        rc = link_cli(dir);
    } else if (!strcmp(what, "claim") && argc >= 4) {
        char code[15];
        if (!yc_claim_code(argv[3], code)) { fprintf(stderr, "ycode remote: not a claim code (XXXX-XXXX-XXXX, from the platform's page)\n"); rc = 2; }
        else if (!yc_host_claim_write(dir, code)) { fprintf(stderr, "ycode remote: %s/remote/host-account.json not written\n", dir); rc = 1; }
        else printf("remote: claiming with %s (see ycode remote status)\n", code);
    } else if (!strcmp(what, "password") && argc >= 4) {
        rc = request(dir, yb_printf("{\"op\":\"password\",\"value\":\"%s\"}", argv[3]), NULL);
        if (!rc) printf("remote: pairing password set\n");
    } else if (!strcmp(what, "pair")) {
        int uses = 1, hours = 24;
        const char *label = "";
        for (int i = 3; i + 1 < argc; i++) {
            if (!strcmp(argv[i], "--uses")) uses = atoi(argv[++i]);
            else if (!strcmp(argv[i], "--hours")) hours = atoi(argv[++i]);
            else if (!strcmp(argv[i], "--label")) label = argv[++i];
        }
        char out[512] = "";
        rc = request(dir, yb_printf("{\"op\":\"share\",\"uses\":%d,\"ttl\":%d,\"label\":\"%s\"}", uses, hours * 3600, label), out);
        if (!rc) printf("%s\n", out);
    } else if (!strcmp(what, "key")) {
        if (!have) { fprintf(stderr, "ycode remote: %s\n", why); rc = 1; }
        else { char hex[65]; yc_psk_hex(c.psk, hex); printf("%s\n", hex); memset(hex, 0, sizeof hex); }
    } else {
        fprintf(stderr, "usage: ycode remote [status | enable [--port N] [--host ADDR] | disable | key | platform import|set|show|clear |\n"
                        "                     login ACCOUNT PASSWORD | link | claim CODE | relay NODE|auto | pair [--uses N] [--hours H] [--label T] | password TEXT]\n");
        rc = 2;
    }
    memset(&c, 0, sizeof c);
    free(dir);
    return rc;
}
