/* The remote desktop's service mode (plan 19 D6, docs/design/remote/desktop.md "服务模式"): on Windows, a SYSTEM service
 * (libyremote's service/service.h, named "ycode-desk", its folder %ProgramData%\ycode\desk) keeps the desk node and
 * starts a session process in the console's session, which can see the lock screen, UAC's prompts and an
 * administrator's windows. That session process is libyremote's granted host over the service's pipe; the core asks it
 * for grants on a pipe of its own (YC_DESK_GRANTS_PIPE, administrators and the system only) instead of starting its
 * own agent.
 *
 *   ycode --service                    the service (the service manager starts it)
 *   ycode --agent --dir D --pipe P     its session process (the service starts it)
 *   ycode --desk-service-install       as an administrator: the folder locked to the system, the platform's
 *                                      "yremote" config and the desk's port copied there, the program copied to
 *                                      %ProgramFiles%\YCode when anyone may change it where it is, the service
 *                                      and its firewall rule
 *   ycode --desk-service-uninstall     as an administrator: both gone (the folder kept: the same identity again) */
#include "desk/desk.h"
#include "desk/platcfg.h"
#include "base/util.h"
#include "proto/link.h"
#include "os/daemon.h"
#include "os/fs.h"
#include "yremote/base/ident.h"
#include "yremote/host/source.h"
#include "yremote/os/files.h"
#include "yremote/os/progdir.h"
#include "yremote/os/spawn.h"
#include "yremote/os/svc.h"
#include "yremote/service/conf.h"
#include "yremote/service/granted.h"
#include "yremote/service/service.h"
#include "yremote/session/node.h"
#include <yyjson.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DESK_SVC_PORT 47392   /* the service's direct port when the user's desk.json says none */

static int svc_port(const char *dir) {   /* <dir>/port: the desk's port, written at install */
    char *p = yb_printf("%s/port", dir);
    size_t n = 0;
    char *t = yb_fs_read(p, 32, &n);
    int port = t ? atoi(t) : 0;
    free(t);
    free(p);
    return port > 0 && port < 65536 ? port : DESK_SVC_PORT;
}

static char svc_dir_buf[1100];
static int svc_run(void) {
    yr_service_opts o;
    memset(&o, 0, sizeof o);
    o.dir = svc_dir_buf;
    o.spawn_agent = true;
    o.console_session = true;
    o.system_only = true;
    o.port = (uint16_t)svc_port(svc_dir_buf);
    o.verbose = true;
    /* (a platform's config it just took and cannot start with: the one before put back, once) */
    int rc;
    while ((rc = yr_service_run(&o)) != 0 && !yr_service_stopping() && yc_desk_platform_back(svc_dir_buf))
        fprintf(stderr, "ycode desk service: not started with the new platform's config: the one before it again\n");
    return rc;
}

/* a pipe of the session process's: Windows' by its name; elsewhere (tests/desk-service-check.sh) a socket in the folder */
static char *session_pipe(const char *dir, const char *name) {
#ifdef _WIN32
    (void)dir;
    return yb_strdup(name);
#else
    return yb_printf("%s/%s", dir, name);
#endif
}
static void on_signal(int sig) { (void)sig; yr_service_stop_signal(); }

/* standard error into <dir>/<name>.log (a service's and its session process's have no console): started afresh past 1 MB */
static void stderr_to(const char *dir, const char *name) {
    char *p = yb_printf("%s/%s.log", dir, name);
    FILE *f = fopen(p, "rb");
    long size = 0;
    if (f) { fseek(f, 0, SEEK_END); size = ftell(f); fclose(f); }
    if (!freopen(p, size > (1L << 20) ? "wb" : "ab", stderr)) { free(p); return; }
    setvbuf(stderr, NULL, _IONBF, 0);
    free(p);
}

static const char *arg_after(int argc, char **argv, const char *name) {
    for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], name)) return argv[i + 1];
    return NULL;
}

#ifdef _WIN32
/* the user's desk folder (<data>/desk): its port, and the platform's yremote config the core fetched */
static void copy_user(const char *dir) {
    char *data = yb_data_dir(), *dj = yb_printf("%s/desk/desk.json", data), *pj = yb_printf("%s/desk/platform.json", data);
    size_t n = 0;
    char *t = yb_fs_read(dj, 4096, &n);
    yyjson_doc *d = t ? yyjson_read(t, n, 0) : NULL;
    int port = (int)yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "port"));
    yyjson_doc_free(d);
    if (t) { memset(t, 0, n); free(t); }
    char num[16], *pp = yb_printf("%s/port", dir);
    yb_snprintf(num, sizeof num, "%d\n", port > 0 ? port : DESK_SVC_PORT);
    yb_fs_write_atomic(pp, num, strlen(num), YB_FS_FILE_PRIVATE, NULL);
    n = 0;
    t = yb_fs_read(pj, 64u << 10, &n);   /* (the service's platform.json: the node on the same platform, as a yremote model device) */
    if (t && !yc_desk_platform_install(dir, t, n)) fprintf(stderr, "ycode: %s not used: not the platform's yremote config\n", pj);
    free(t);
    free(pp); free(data); free(dj); free(pj);
}
#endif

int yc_desk_service_main(int argc, char **argv) {
    yc_desk_ident_set();
    yr_conf_service_dir(svc_dir_buf, sizeof svc_dir_buf);
    const char *cmd = argv[1];
    char err[256] = "", self[1024] = "", prog[1100] = "";
    if (!strcmp(cmd, "--service")) {
        signal(SIGINT, on_signal);
        signal(SIGTERM, on_signal);
        yb_fs_mkdirs(svc_dir_buf, 0, NULL);
        stderr_to(svc_dir_buf, "service");
        if (yr_svc_dispatch(YC_DESK_SERVICE, svc_run, yr_service_stop)) return 0;   /* (Windows: run by the service manager) */
        return svc_run();
    }
    if (!strcmp(cmd, "--agent")) {   /* the service's session process: the granted host over its pipe */
        const char *d = arg_after(argc, argv, "--dir"), *p = arg_after(argc, argv, "--pipe");
        if (!d) d = svc_dir_buf;
        char pipe[1100];
        if (!p) { yr_conf_agent_pipe(d, pipe, sizeof pipe); p = pipe; }
        signal(SIGINT, on_signal);
        signal(SIGTERM, on_signal);
        stderr_to(d, "session");
        yr_conf c;
        if (!yr_conf_load(d, &c)) { fprintf(stderr, "ycode desk session: cannot use %s\n", d); return 1; }
        uint8_t psk[32];
        yr_node_psk_from(c.key, psk);
        char *logs = yb_printf("%s/session", d), *grants = session_pipe(d, YC_DESK_GRANTS_PIPE), *plat = session_pipe(d, YC_DESK_PLATFORM_PIPE);
        yb_fs_mkdirs(logs, YB_FS_PRIVATE, NULL);
        yr_granted_opts go;
        memset(&go, 0, sizeof go);
        go.dir = logs;
        go.pipe = p;
        go.grants_pipe = grants;
        go.direct_port = (uint16_t)svc_port(d);
        go.psk = psk;
        go.rekey_dir = d;
        go.in_fd = go.out_fd = -1;
        go.app_name = "ycode";
        fprintf(stderr, "ycode desk session: the service's pipe %s, grants on %s\n", p, YC_DESK_GRANTS_PIPE);
#ifndef _WIN32
        if (getenv("YCODE_DESK_TEST_SOURCE")) { go.source = yr_source_test(); go.inject = yc_desk_test_input; }   /* (as agent.c: no screen in a test) */
#endif
        yc_desk_platform_kept(d);   /* (started by the service: it came up with the config there) */
        yc_desk_platform_pipe_start(plat, d, c.platform, c.platform_len);
        int rc = yr_granted_run(&go);
        yc_desk_platform_pipe_stop();
        if (go.source) yr_source_free(go.source);
        free(grants); free(plat);
        memset(psk, 0, sizeof psk);
        yr_conf_free(&c);
        free(logs);
        return rc;
    }
    if (!strcmp(cmd, "--desk-service-install")) {
#ifndef _WIN32
        fprintf(stderr, "ycode: the remote desktop's service is Windows' only\n");
        return 1;
#else
        if (yr_exists(svc_dir_buf) && !yr_svc_installed(YC_DESK_SERVICE) && !yr_dir_is_system_locked(svc_dir_buf)) {
            /* (a folder there with no service: anyone may have made it, ProgramData lets users: set aside, never read) */
            char aside[1200];
            yb_snprintf(aside, sizeof aside, "%s.old-%d", svc_dir_buf, (int)yb_self_pid());
            if (yr_rename(svc_dir_buf, aside) != 0) { fprintf(stderr, "ycode: %s is there and cannot be set aside\n", svc_dir_buf); return 1; }
        }
        {   /* (its parent first: %ProgramData%\ycode, two levels; the lock is the desk folder's, made below) */
            char parent[1100];
            yb_snprintf(parent, sizeof parent, "%s", svc_dir_buf);
            char *sl = strrchr(parent, '\\');
            if (!sl) sl = strrchr(parent, '/');
            if (sl) { *sl = 0; yb_fs_mkdirs(parent, 0, NULL); }
        }
        if (yr_dir_lock_system(svc_dir_buf) != 0) { fprintf(stderr, "ycode: cannot make %s for the system only\n", svc_dir_buf); return 1; }
        copy_user(svc_dir_buf);
        /* (it runs as SYSTEM: from where only an administrator can change the program. Installed for one person, ycode is
         * in their own folder: a copy of it in %ProgramFiles%\YCode, refreshed when this is run again) */
        bool again = yr_svc_installed(YC_DESK_SERVICE);
        if (!yr_self_path(self, sizeof self) || !yr_prog_install(self, prog, sizeof prog, err, sizeof err) ||
            !yr_svc_install(YC_DESK_SERVICE, "YCode remote desktop", prog, self, err, sizeof err)) {
            fprintf(stderr, "ycode: cannot install the service: %s\n", err);
            return 1;
        }
        if (again && !yr_svc_restart(YC_DESK_SERVICE, err, sizeof err)) fprintf(stderr, "ycode: restart the service: %s\n", err);   /* (the new program) */
        if (!yr_firewall_allow("YCode remote desktop", prog, err, sizeof err)) fprintf(stderr, "ycode: the firewall rule: %s\n", err);
        printf("ycode: the remote desktop's service is installed (%s)\n", svc_dir_buf);
        return 0;
#endif
    }
    if (!strcmp(cmd, "--desk-service-uninstall")) {
        if (!yr_svc_uninstall(YC_DESK_SERVICE, err, sizeof err)) { fprintf(stderr, "ycode: cannot uninstall the service: %s\n", err); return 1; }
        if (yr_self_path(self, sizeof self)) {
            yr_firewall_remove("YCode remote desktop", self);   /* (installed before the copy was: this program's own) */
            if (yr_prog_copy_path(self, prog, sizeof prog)) yr_firewall_remove("YCode remote desktop", prog);
        }
        yr_prog_uninstall();   /* (the copy, when there is one) */
        printf("ycode: the remote desktop's service is uninstalled (its folder %s kept)\n", svc_dir_buf);
        return 0;
    }
    return -1;
}
