/* os/menubar.h where the window has no system menu bar (Windows and Linux: ycode's own title bar and palette): none. */
#ifndef __APPLE__
#include "os/menubar.h"
#include <stddef.h>

void yc_menubar_set(const yc_menubar_item *items, int n, void (*picked)(int id)) { (void)items; (void)n; (void)picked; }
int yc_menubar_test(char *out, int cap) { if (cap > 0) out[0] = 0; return -1; }
bool yc_menubar_test_pick(const char *menu, const char *label) { (void)menu; (void)label; return false; }
#endif
