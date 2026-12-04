/* The tray of the resident process (tray.c; docs/design/product/tray-resident.md, plan 11): ui/main.c runs it for
 * `ycode --core` when there is a tray. Base, proto, os and ui/lang only, no CUI (tools/check-deps.sh). */
#ifndef YC_UI_TRAY_H
#define YC_UI_TRAY_H
#include <stdbool.h>

/* a tray for this process: the system has one and YCODE_NO_TRAY is not set (YCODE_TRAY_TEST: the self test's, always) */
bool ui_tray_wanted(void);
/* the core and the tray: the core serving the windows on a thread of its own, the tray on this (the main) thread until
 * the core ends; no tray after all (the system refuses one): the core alone, as yc_core_serve. The exit status */
int ui_tray_resident(void);

#endif
