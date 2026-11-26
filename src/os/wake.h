/* Small platform services for the UI thread. wake_mac.m, wake_win.c and
 * wake_x11.c implement them; wake_other.c is the fallback (SDL2, GLFW). */
#ifndef YC_WAKE_H
#define YC_WAKE_H

/* Once, on the UI thread, with cui_app_native_window() (HWND, X11 Window...). */
void yc_wake_init(void *native_window);

/* Wakes the UI thread's event loop; may be called from any thread. */
void yc_wake_ui(void);

/* Draws the user's eye while the window is in the background: the Dock icon
 * bounces (macOS) or the taskbar button flashes (Windows). `badge` is the
 * number of approvals waiting, shown on the app icon; 0 clears it. UI thread only. */
void yc_attention(int badge, int bounce);

#endif
