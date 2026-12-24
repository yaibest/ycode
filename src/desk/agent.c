/* `ycode --desk-agent` (docs/design/remote/desktop.md, plan 19 D3): the remote desktop's host, started and watched by
 * the core (core/remote/desk.c) while "allow the remote desktop" is on. libyremote's granted host (service/granted.h):
 * the screen, its own libnpf node (direct: <data>/desk/desk.json's port and key; the platform: desk/platform.json, the
 * "yremote" model's config the core fetched), and only the one-time grants the core
 * asks it for over this process's standard input and output let a viewer in. It ends when its input does (the core
 * closed it or went away). Its log is <data>/desk/desk-agent.log (the core's redirection of standard error). */
#include "desk/desk.h"
#include "base/util.h"
#include "os/daemon.h"
#include "os/fs.h"
#include "yremote/base/ident.h"
#include "yremote/host/source.h"
#include "yremote/service/granted.h"
#include "yremote/service/user_host.h"
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <signal.h>
#endif

/* ycode as libyremote names a program (yremote/base/ident.h): the service's name and folder (the Windows service mode,
 * plan 19 D6), launchd's labels, the system dialogs' title; user_host: `ycode --user-host` (ui/main.c), the process with
 * the person's own rights that the engine starts for the files and the clipboard's images and files */
static const yr_ident ycode_desk_ident = { "ycode-desk", "YCode", "dev.ycode.desk", "ycode\\desk", 1 };

void yc_desk_ident_set(void) { yr_ident_set(&ycode_desk_ident); }

int yc_desk_user_host_main(int argc, char **argv) {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    yc_desk_ident_set();
    return yr_user_host_main(argc, argv);
}

int yc_desk_agent_main(void) {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);   /* (the core gone: a write fails, the read ends, it ends) */
#endif
    yc_desk_ident_set();
    char *data = yb_data_dir();
    char *cfgp = yb_printf("%s/desk/desk.json", data), *dir = yb_printf("%s/desk/node", data);
    size_t n = 0;
    char *t = yb_fs_read(cfgp, 4096, &n);
    yyjson_doc *d = t ? yyjson_read(t, n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    uint8_t psk[32];
    bool have = false;
    int port = 0;
    if (yyjson_is_obj(o)) {
        port = (int)yyjson_get_int(yyjson_obj_get(o, "port"));
        const char *k = yyjson_get_str(yyjson_obj_get(o, "psk"));
        if (k && strlen(k) == 64) {
            have = true;
            for (int i = 0; i < 32 && have; i++) { unsigned v; have = sscanf(k + 2 * i, "%2x", &v) == 1; psk[i] = (uint8_t)v; }
        }
    }
    yyjson_doc_free(d);
    if (t) { memset(t, 0, n); free(t); }
    if (getenv("YCODE_DESK_PORT")) port = atoi(getenv("YCODE_DESK_PORT"));   /* (tests: the core's the same) */
    if (!have || port <= 0 || port > 65535) {
        fprintf(stderr, "ycode desk agent: %s has no usable port and key\n", cfgp);
        free(cfgp); free(dir); free(data);
        return 2;
    }
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    yr_granted_opts go;
    memset(&go, 0, sizeof go);
    go.dir = dir;
    go.direct_port = (uint16_t)port;
    go.psk = psk;
    go.in_fd = go.out_fd = -1;
    go.app_name = "ycode";
    /* the self tests' and the lab's: a moving picture, no screen (no Screen Recording permission asked) */
    if (getenv("YCODE_DESK_TEST_SOURCE")) go.source = yr_source_test();
    /* the platform's "yremote" model config, when the core fetched it (core/remote/desk.c): a number there too */
    char *pp = yb_printf("%s/desk/platform.json", data);
    size_t pn = 0;
    char *plat = getenv("YCODE_DESK_NO_PLATFORM") ? NULL : yb_fs_read(pp, 64u << 10, &pn);
    free(pp);
    if (plat) { go.platform_json = plat; go.platform_len = pn; }
    fprintf(stderr, "ycode desk agent: direct port %d%s%s\n", port, plat ? ", on the platform" : "", go.source ? " (the test source)" : "");
    int rc = yr_granted_run(&go);
    if (go.source) yr_source_free(go.source);
    free(plat);
    memset(psk, 0, sizeof psk);
    free(cfgp); free(dir); free(data);
    return rc;
}
