/* X11: a ClientMessage sent to our window over a second display connection
 * arrives on CUI's connection and ends its select(); CUI then runs a frame.
 * The second connection is shared by the core thread and the thread pool,
 * so sends are serialized. */
#include "os/wake.h"
#include "base/app.h"
#include "base/util.h"
#include <X11/Xlib.h>
#include <uv.h>

static Display *g_dpy;
static Window g_win;
static uv_mutex_t g_lock;

void yc_wake_init(void *native_window) {
    g_win = (Window)(uintptr_t)native_window;
    g_dpy = XOpenDisplay(NULL);
    uv_mutex_init(&g_lock);
}

static Atom wake_atom(void) {   /* "<APP ENV>WAKE": YCODE_WAKE */
    char name[64];
    yc_snprintf(name, sizeof name, "%sWAKE", YC_APP.env);
    return XInternAtom(g_dpy, name, False);
}

void yc_wake_ui(void) {
    if (!g_dpy || !g_win) return;
    XEvent e = { 0 };
    e.xclient.type = ClientMessage;
    e.xclient.window = g_win;
    e.xclient.format = 32;
    e.xclient.message_type = wake_atom();
    uv_mutex_lock(&g_lock);
    XSendEvent(g_dpy, g_win, False, NoEventMask, &e);
    XFlush(g_dpy);
    uv_mutex_unlock(&g_lock);
}

void yc_attention(int badge, int bounce) { (void)badge; (void)bounce; }
