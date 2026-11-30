/* A schedule as 5 fields of cron (docs/design/bot/bot.md, "定时"): minute hour day-of-month month day-of-week, each "*",
 * a number, a name (jan..dec, sun..sat; 7 is Sunday too), a range "a-b", a list "a,b", and a step "x/n". Day of month and
 * day of week both restricted: either one matches (cron's own rule). No RRULE, no seconds, no "L" / "W" / "#".
 * Pure: the local time comes through the two functions given (the core: localtime_r, mktime; the tests: UTC). */
#ifndef YC_CRON_H
#define YC_CRON_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>

#define YC_CRON_MAX 256          /* a longer text: not a schedule */
#define YC_CRON_YEARS 5          /* no time in this many years (30 February): never */

typedef struct yc_cron {
    uint64_t minute;             /* bits 0-59 */
    uint32_t hour;               /* 0-23 */
    uint32_t mday;               /* 1-31 */
    uint16_t month;              /* 1-12 */
    uint8_t wday;                /* 0-6, Sunday 0 */
    bool mday_any, wday_any;     /* "*" (or "*" with a step: not "restricted" for the rule above) */
} yc_cron;

typedef struct yc_cron_clock {
    void (*to_local)(int64_t t, struct tm *out);   /* a time in seconds as the local broken-down time */
    int64_t (*from_local)(struct tm *tm);           /* back: normalized (31 April is 1 May; a time DST skips, moved) */
} yc_cron_clock;

bool yc_cron_parse(const char *text, size_t n, yc_cron *out);   /* false: not one; out cleared */
/* the first time after `after` (seconds, exclusive) it fires, on a whole minute; 0 never (within YC_CRON_YEARS) */
int64_t yc_cron_next(const yc_cron *c, int64_t after, const yc_cron_clock *clock);

#endif
