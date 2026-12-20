/* Durations by powers of two (hist.h), and the slow-path trace. */
#include "base/hist.h"
#include "base/app.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

void yc_hist_add(yc_hist *h, double seconds) {
    double ms = seconds * 1000;
    int b = 0;
    for (double edge = 1; b < YC_HIST_BUCKETS - 1 && ms >= edge; edge *= 2) b++;
    h->n[b]++;
    h->count++;
    if (seconds > h->max) h->max = seconds;
}

double yc_hist_ms(const yc_hist *h, double q) {
    if (!h->count) return 0;
    double want = q * h->count, seen = 0, edge = 1;
    for (int b = 0; b < YC_HIST_BUCKETS; b++, edge *= 2) {
        seen += h->n[b];
        if (seen >= want && h->n[b]) return b < YC_HIST_BUCKETS - 1 && edge < h->max * 1000 ? edge : h->max * 1000;   /* (the last has no top) */
    }
    return h->max * 1000;
}

bool yc_trace_on(void) {
    const char *v = yc_app_env("TRACE_RES");
    return v && *v && !(v[0] == '0' && !v[1]);
}

void yc_trace_line(int *left, const char *fmt, ...) {
    if (*left <= 0) return;
    if (--*left == 0) { fprintf(stderr, "%s trace: %d lines, the rest left out\n", YC_APP.id, YC_TRACE_LINES); return; }
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s trace: ", YC_APP.id);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}
