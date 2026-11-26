/* Windows: a posted WM_NULL ends CUI's MsgWaitForMultipleObjectsEx (it waits
 * with QS_POSTMESSAGE), and CUI then runs a frame. PostMessageW may be called
 * from any thread. */
#include "os/wake.h"
#include <windows.h>

static HWND g_hwnd;

void yc_wake_init(void *native_window) { g_hwnd = (HWND)native_window; }

void yc_wake_ui(void) { if (g_hwnd) PostMessageW(g_hwnd, WM_NULL, 0, 0); }

void yc_attention(int badge, int bounce) {
    (void)badge;   /* a taskbar overlay icon would need an icon resource */
    if (!g_hwnd || !bounce) return;
    FLASHWINFO f = { sizeof f, g_hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0 };
    FlashWindowEx(&f);
}
