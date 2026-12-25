/* The core's events wake the window (SC18): at once while it is in front. Without the focus at most every BESIDE_WAKE
 * while it can be seen (text still flows), every AWAY_WAKE when nobody sees it (cui_window_visible): an
 * agent streaming into the conversation in view sent 33 pieces a second, two frames each. The events wait in the link's
 * queue as they are (nothing is dropped or put in another order), so this only sets how often they are looked at.
 *
 * ui_waker is called on the link's thread, ui_waker_frame on the UI thread; what they share is under `lock`. A wake that
 * has to wait is given to a thread of its own, asleep otherwise: the links have loops of different kinds, and the UI
 * thread sleeps in the system's event loop. */
#include "base/util.h"
#include "os/wake.h"
#include "ui/ui_internal.h"
#include <uv.h>

#define BESIDE_WAKE 0.1 /* seconds between two wakes of a window seen beside the one with the focus */
#define AWAY_WAKE 0.2   /* ... of one nobody sees */

static struct {
    uv_mutex_t lock;
    uv_cond_t due;          /* `waiting` set, or `quit` */
    uv_thread_t thread;
    bool on, quit;
    double gap;             /* seconds between two wakes: 0 in front (the UI thread's, each frame) */
    bool waiting;           /* a wake is owed at last + gap */
    double last;            /* the last one given */
    int held;               /* self test: wakes put off or joined to one put off */
} W;

static void waker(void *u) {
    (void)u;
    uv_mutex_lock(&W.lock);
    while (!W.quit) {
        if (!W.waiting) { uv_cond_wait(&W.due, &W.lock); continue; }
        double left = W.last + W.gap - yb_now();
        if (left > 0) { uv_cond_timedwait(&W.due, &W.lock, (uint64_t)(left * 1e9)); continue; }
        W.waiting = false;
        W.last = yb_now();
        uv_mutex_unlock(&W.lock);   /* (the system's call outside the lock) */
        yb_wake_ui();
        uv_mutex_lock(&W.lock);
    }
    uv_mutex_unlock(&W.lock);
}

void ui_waker_start(void) {
    if (W.on || uv_mutex_init(&W.lock)) return;
    if (uv_cond_init(&W.due)) { uv_mutex_destroy(&W.lock); return; }
    if (uv_thread_create(&W.thread, waker, NULL)) { uv_cond_destroy(&W.due); uv_mutex_destroy(&W.lock); return; }
    W.on = true;   /* (not: every wake goes at once, as without it) */
}

void ui_waker(void) {
    if (W.on) {
        uv_mutex_lock(&W.lock);
        double now = yb_now();
        bool later = now - W.last < W.gap;
        if (later) {
            W.held++;
            if (!W.waiting) { W.waiting = true; uv_cond_signal(&W.due); }
        } else W.last = now;
        uv_mutex_unlock(&W.lock);
        if (later) return;
    }
    yb_wake_ui();
}

void ui_waker_frame(bool in_front, bool seen) {
    double gap = in_front ? 0 : seen ? BESIDE_WAKE : AWAY_WAKE;
    if (!W.on) return;
    uv_mutex_lock(&W.lock);
    if (gap < W.gap && W.waiting) uv_cond_signal(&W.due);   /* what waits: now, or sooner */
    W.gap = gap;
    uv_mutex_unlock(&W.lock);
}

int ui_waker_test_held(void) {
    if (!W.on) return 0;
    uv_mutex_lock(&W.lock);
    int n = W.held;
    uv_mutex_unlock(&W.lock);
    return n;
}

void ui_waker_stop(void) {   /* after yc_core_stop: no link calls ui_waker any more */
    if (!W.on) return;
    uv_mutex_lock(&W.lock);
    W.quit = true;
    uv_cond_signal(&W.due);
    uv_mutex_unlock(&W.lock);
    uv_thread_join(&W.thread);
    uv_cond_destroy(&W.due);
    uv_mutex_destroy(&W.lock);
    W.on = false;
}
