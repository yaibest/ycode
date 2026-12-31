/* toolflow.h */
#include "proto/toolflow.h"
#include "proto/msg.h"
#include <string.h>

#define QUARTER 0.25
#define OVER_MS 150                  /* over the round trip: what a turn of either side's loop takes, and the rate's own steps */

void yc_tflow_init(yc_tflow *f, int channel) {
    memset(f, 0, sizeof *f);
    f->grows = channel == YC_TOOLCH_FILES;
    f->win = f->grows ? YC_TFLOW_MIN : channel == YC_TOOLCH_FWD ? YC_TFLOW_FWD : YC_TFLOW_FS;
}

bool yc_tflow_room(yc_tflow *f, size_t n) {
    uint64_t way = f->sent - f->taken;
    if (!way || way + n <= f->win) return true;
    f->full = true;
    return false;
}

void yc_tflow_sent(yc_tflow *f, size_t n) { f->sent += n; }

void yc_tflow_rtt(yc_tflow *f, int ms) { if (ms > 0) f->rtt = ms > 10000 ? 10000 : ms; }

bool yc_tflow_taken(yc_tflow *f, uint64_t all, double now) {
    if (all > f->sent || all < f->taken) return false;
    f->taken = all;
    if (!f->grows) return true;
    if (f->at <= 0 || now - f->at > 4 * QUARTER) { f->at = now; f->at_taken = all; f->full = false; return true; }   /* (the first, or after a rest) */
    if (now - f->at < QUARTER) return true;
    if (f->full) {                   /* (held back: this is what the way carries, not what there was to send) */
        f->bw[f->nbw++ % 4] = (double)(all - f->at_taken) / (now - f->at);
        double best = 0;
        for (int i = 0; i < 4 && i < f->nbw; i++) if (f->bw[i] > best) best = f->bw[i];
        double w = best * ((f->rtt ? f->rtt : 50) + OVER_MS) / 1000.0;
        f->win = w < YC_TFLOW_MIN ? YC_TFLOW_MIN : w > YC_TFLOW_MAX ? YC_TFLOW_MAX : (uint32_t)w;
    }
    f->at = now;
    f->at_taken = all;
    f->full = false;
    return true;
}
