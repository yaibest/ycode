/* rtools.c's for deskui.c: the remote desktop's "Files" and "Ports" tabs show the environment's own (yremote/ui/desk.h's
 * tools hook), so that they work whatever the picture's session was granted. YC_HAVE_TOOLS builds. */
#ifndef YC_UI_RTOOLS_DESK_H
#define YC_UI_RTOOLS_DESK_H
#include "yremote/ui/desk.h"
#include "yremote/proto/lists.h"
bool ui_rtools_desk(yr_desk_tools *t);
void ui_rtools_desk_ports(const yr_ports_kept *k);   /* the ports changed in that tab: kept */
#endif
