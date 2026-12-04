/* Durations counted into buckets by powers of two of a millisecond, without allocating (CLAUDE.md 度量;
 * docs/design/performance/resource-layer.md V3): a lane's waits and runs, a resource's time to its first data.
 * Bucket 0 is under 1 ms, bucket b (1..14) from 2^(b-1) to 2^b ms, the last everything from 8 s on.
 * Not thread-safe: one owner's thread only. */
#ifndef YC_HIST_H
#define YC_HIST_H

#include <stdbool.h>
#include <stdint.h>

#define YC_HIST_BUCKETS 16

typedef struct { uint32_t n[YC_HIST_BUCKETS]; uint32_t count; double max; } yc_hist;   /* max: seconds */

void yc_hist_add(yc_hist *h, double seconds);
/* the q-quantile (0..1) in ms: its bucket's upper bound, never above the longest seen; 0 when empty */
double yc_hist_ms(const yc_hist *h, double q);

/* YCODE_TRACE_RES set (not "0"): slow things said on stderr, which is core.log for a core of its own */
bool yc_trace_on(void);
/* one line of a trace, while *left lines are left (each caller its own count, each on its own thread); the last one
 * says the rest is left out: core.log is appended to, never cut */
void yc_trace_line(int *left, const char *fmt, ...);
#define YC_TRACE_LINES 2000   /* a trace's lines a process at most, each counter */

#endif
