/* `ycoded`: the core with no window (plan 09 step 0; docs/design/remote/remote.md "SSH": a build that does not link
 * CUI, what an SSH host runs). The same core as the app's `ycode --core`, its bridge, and nothing of the interface:
 *
 *   ycoded [--core]    the core as a process of its own on the data folder's endpoint (the default)
 *   ycoded --bridge    an SSH client's way to it (core/remote/bridge.c)
 *   ycoded remote …    this machine as a remote host (core/remote/cli.c)
 *   ycoded service …   the core kept running here, from the machine's start (core/remote/service.c)
 *   ycoded --remote-host   the remote host's helper (core/remote/host.c; the core starts it)
 *   ycoded --tools-host    a remote client's files and ports (src/desk/tools.c; the core starts it)
 *   ycoded --version   the build number (yc_build_number), what an SSH client checks before it uses this one
 *
 * The app itself (ui/main.c) has the same modes; this is the build of them that has no window. */
#include "base/util.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *yc_build_number(void);   /* core/clients.c */

int main(int argc, char **argv) {
    if (yc_sshpty_wanted()) return yc_sshpty_main();   /* a server's terminal (core/ssh/askpass.c) */
    const char *ask = getenv("YCODE_ASKPASS");
    if (ask && *ask && (argc < 2 || strncmp(argv[1], "--", 2))) return yc_askpass_main(ask, argc > 1 ? argv[1] : "");   /* ssh asks (core/ssh/askpass.c) */
    const char *mode = argc > 1 ? argv[1] : "--core";
    if (!strcmp(mode, "--version")) { printf("%s\n", yc_build_number()); return 0; }
#ifdef YC_HAVE_TOOLS
    if (!strcmp(mode, "--tools-host")) return yc_tools_host_main();
#endif
    if (!strcmp(mode, "--bridge")) return yc_bridge_main();
    if (!strcmp(mode, "remote")) return yc_remote_cli(argc, argv);
    if (!strcmp(mode, "service")) return yc_service_cli(argc, argv);
#ifdef YCODE_NPF
    if (!strcmp(mode, "--remote-host")) return yc_remote_host_main();
#endif
#ifdef YC_HAVE_DESK   /* (YCODE_HEADLESS_DESK: a build for the phone's tests in CI) */
    if (!strcmp(mode, "--desk-agent")) return yc_desk_agent_main();
    if (!strcmp(mode, "--user-host")) return yc_desk_user_host_main(argc, argv);
#endif
    if (!strcmp(mode, "--core")) return yc_core_serve();
    fprintf(stderr, "usage: ycoded [--core | --bridge | remote … | service … | --version]\n");
    return 2;
}
