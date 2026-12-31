/* `ycode --tools-host`, `ycoded --tools-host` (docs/remote.md "文件和端口"): the files and the ports of this computer for
 * the clients that come over ycode's own connection. libyremote's process for them (service/user_host.h), started by the
 * core (core/remote/tools.c), its parent on its standard input and output; it ends when the core does, and a minute
 * after the last client went. With nobody at the screen too, and while it is locked: who is let in has terminals here. */
#include "desk/desk.h"
#include "yremote/base/ident.h"
#include "yremote/service/user_host.h"
#ifndef _WIN32
#include <signal.h>
#endif

/* ycode as libyremote names a program (yremote/base/ident.h): the service's name and folder (the Windows service mode,
 * plan 19 D6), launchd's labels, the system dialogs' title; user_host: `ycode --user-host` (ui/main.c), the process with
 * the person's own rights that the desktop's engine starts for the files and the clipboard's images and files */
static const yr_ident ycode_desk_ident = { "ycode-desk", "YCode", "dev.ycode.desk", "ycode\\desk", 1 };

void yc_desk_ident_set(void) { yr_ident_set(&ycode_desk_ident); }

int yc_tools_host_main(void) {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);   /* (the core gone: a write fails, the read ends, it ends) */
#endif
    yc_desk_ident_set();
    yr_user_host_opts o = { .any_time = true };
    return yr_user_host_run(&o);
}
