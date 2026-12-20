#include "os/wake.h"

/* No cross-thread wake here: the UI polls with cui_request_wakeup while an agent is busy. */
void yb_wake_init(void *native_window) { (void)native_window; }
void yb_wake_ui(void) {}
void yb_attention(int badge, int bounce) { (void)badge; (void)bounce; }
