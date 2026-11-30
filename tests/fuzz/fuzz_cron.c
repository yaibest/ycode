/* A bot's schedule (text/cron.c): any bytes as the text; one that parses gives a next time after the start, on a whole
 * minute, or never; quick either way. */
#include "text/cron.h"
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

static void utc(int64_t t, struct tm *out) { time_t x = (time_t)t; gmtime_r(&x, out); }
static int64_t from_utc(struct tm *tm) { return (int64_t)timegm(tm); }

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    yc_cron c;
    if (!yc_cron_parse((const char *)data, size, &c)) return 0;
    const yc_cron_clock clock = { utc, from_utc };
    int64_t start = 1796000000 + (size ? data[0] * 7919 : 0);
    int64_t t = yc_cron_next(&c, start, &clock);
    if (t && (t <= start || t % 60)) abort();
    return 0;
}
