#include "os/wake.h"

/* No cross-thread wake here: the UI polls with cui_request_wakeup while an agent is busy. */
void yc_wake_init(void *native_window) { (void)native_window; }
void yc_wake_ui(void) {}
void yc_attention(int badge, int bounce) { (void)badge; (void)bounce; }
