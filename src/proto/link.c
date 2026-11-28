/* link.h: the calls go to the link picked. */
#include "proto/link.h"
#include <stddef.h>

static const yc_link_impl *impl;

void yc_link_use(const yc_link_impl *i) { impl = i; }
const yc_link_impl *yc_link_current(void) { return impl ? impl : &YC_LINK_INPROC; }

void yc_core_start(yc_wake_fn wake) {
    if (!yc_link_current()->start(wake)) {   /* the socket's core not reached: in process, as before (research 9.4) */
        impl = &YC_LINK_INPROC;
        impl->start(wake);
    }
}
void yc_core_stop(void) { yc_link_current()->stop(); }
void yc_core_send(yc_msg *cmd) { yc_link_current()->send(cmd); }
yc_msg *yc_core_take_events(void) { return yc_link_current()->take_events(); }
void yc_core_queue_stats(yc_queue_stats *events, yc_queue_stats *commands) { yc_link_current()->queue_stats(events, commands); }
void yc_link_end_core(void) { if (yc_link_current()->end_core) yc_link_current()->end_core(); }
int yc_link_state(void) { return yc_link_current()->state ? yc_link_current()->state() : YC_LINK_LOCAL; }
