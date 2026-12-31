/* The files and the ports of a remote environment (docs/remote.md "文件和端口"): libyremote's engines for them (yremote/viewer/tools.h:
 * the tasks that go on after a break, the folders there, the ports listened on here), joined to CMD_TOOLS and EV_TOOLS of
 * the environment's connection, whatever it is (SSH, direct, through a platform). The other end: core/remote/tools.c.
 *
 * One of these an environment; it outlives the connection (link: a new one, or none), so what was under way goes on with
 * the next. The program carries the messages: `send` any way it can, in order; the connection's thread hands the events in.
 * Threads: any, except where it says. */
#ifndef YC_RTOOLS_H
#define YC_RTOOLS_H
#include "proto/msg.h"
#include "yremote/viewer/tools.h"

typedef struct {
    /* a CMD_TOOLS for the core, taken over; false: there is no connection. In the order called; any thread, a lock of
     * this one's held: only queued, nothing here called back. YC_TOOLCH_FILES' BYTES are for the bulk channel */
    bool (*send)(void *u, yc_msg *m);
    void (*fs)(void *u, const yr_fs_reply *r);   /* these three: yremote/viewer/tools.h yr_tools_cfg's */
    void (*tasks)(void *u);
    void (*fwd)(void *u);
    void *u;
} yc_rtools_cfg;

typedef struct yc_rtools yc_rtools;
yc_rtools *yc_rtools_open(const yc_rtools_cfg *c);
void yc_rtools_close(yc_rtools *t);          /* no hook after it; no event may be in yc_rtools_event */

/* the connection: there (its hello's answer chose YC_CAP_TOOLS or not; scope YC_SCOPE_*), or gone */
void yc_rtools_link(yc_rtools *t, bool live, bool can, int scope);
void yc_rtools_event(yc_rtools *t, const yc_msg *m);   /* an EV_TOOLS; one thread at a time, in order */
yr_tools *yc_rtools_engine(yc_rtools *t);              /* what the pages drive (yr_tools_put, yr_tools_fwd_set ...) */

typedef struct { unsigned long opened, refused, pings; uint64_t in, out; int rtt; uint32_t win; } yc_rtools_stats;
void yc_rtools_get_stats(yc_rtools *t, yc_rtools_stats *s);

#endif
