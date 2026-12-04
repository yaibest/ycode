/* Starting the resident process at login (docs/design/product/tray-resident.md): `ycode --core`, the core with its
 * tray; no window, no agent. macOS: a LaunchAgent (~/Library/LaunchAgents/dev.ycode.tray.plist, RunAtLoad; it shows in
 * System Settings > General > Login Items); Linux: ~/.config/autostart/ycode-tray.desktop (XDG); Windows:
 * HKCU\...\Run "ycode-tray". (The names are those of before batch 11, when the tray was a program of its own.)
 * The system's state is the truth: read it each time, never a copy of our own (the person may turn it off there).
 * autostart_posix.c (macOS, Linux), autostart_win.c. */
#ifndef YC_AUTOSTART_H
#define YC_AUTOSTART_H
#include <stdbool.h>
#include <stddef.h>

/* on: true when it is set; *exe (may be NULL) the program it starts, malloc'd */
bool yc_autostart_get(char **exe);
/* set to start `exe --core` at login (with YCODE_DATA_DIR when that is set), or not; false on an error */
bool yc_autostart_set(bool on, const char *exe);
/* at the tray's start: set, but for another path (the app was moved, or an entry of before batch 11 starting
 * ycode-tray): written again for exe */
void yc_autostart_follow(const char *exe);

#endif
