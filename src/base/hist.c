/* Durations by powers of two (hist.h), and the slow-path trace. */
#include "base/hist.h"
#include "base/app.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

void yb_hist_add(yb_hist *h, double seconds) {
    double ms = seconds * 1000;
    int b = 0;
    for (double edge = 1; b < YB_HIST_BUCKETS - 1 && ms >= edge; edge *= 2) b++;
    h->n[b]++;
    h->count++;
    if (seconds > h->max) h->max = seconds;
}

double yb_hist_ms(const yb_hist *h, double q) {
    if (!h->count) return 0;
    double want = q * h->count, seen = 0, edge = 1;
    for (int b = 0; b < YB_HIST_BUCKETS; b++, edge *= 2) {
        seen += h->n[b];
        if (seen >= want && h->n[b]) return b < YB_HIST_BUCKETS - 1 && edge < h->max * 1000 ? edge : h->max * 1000;   /* (the last has no top) */
    }
    return h->max * 1000;
}

bool yb_trace_on(void) {
    const char *v = yb_app_env("TRACE_RES");
    return v && *v && !(v[0] == '0' && !v[1]);
}

void yb_trace_line(int *left, const char *fmt, ...) {
    if (*left <= 0) return;
    if (--*left == 0) { fprintf(stderr, "%s trace: %d lines, the rest left out\n", YB_APP.id, YB_TRACE_LINES); return; }
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s trace: ", YB_APP.id);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}
