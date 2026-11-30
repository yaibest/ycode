/* A bot's schedule (text/cron.c), in UTC: the fields, names, ranges, lists and steps; the next time across a month's end,
 * a leap day, day-of-month or day-of-week; never for 30 February; not a schedule for what is not one. */
#include "unit.h"
#include "text/cron.h"
#include <string.h>
#include <time.h>

static void utc(int64_t t, struct tm *out) { time_t x = (time_t)t; gmtime_r(&x, out); }
static int64_t from_utc(struct tm *tm) { return (int64_t)timegm(tm); }
static const yc_cron_clock UTC = { utc, from_utc };

static int64_t at(int y, int mo, int d, int h, int mi) {
    struct tm tm = { 0 };
    tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d; tm.tm_hour = h; tm.tm_min = mi;
    return (int64_t)timegm(&tm);
}

static int64_t next(const char *s, int64_t after) {
    yc_cron c;
    if (!yc_cron_parse(s, strlen(s), &c)) return -1;
    return yc_cron_next(&c, after, &UTC);
}

void test_cron(void) {
    int64_t mon = at(2026, 11, 30, 9, 12);   /* a Monday */
    CHECK(next("* * * * *", mon) == at(2026, 11, 30, 9, 13));
    CHECK(next("* * * * *", mon + 30) == at(2026, 11, 30, 9, 13));
    CHECK(next("0 * * * *", mon) == at(2026, 11, 30, 10, 0));
    CHECK(next("0 18 * * *", mon) == at(2026, 11, 30, 18, 0));
    CHECK(next("0 9 * * *", mon) == at(2026, 12, 1, 9, 0));                /* past today's: tomorrow's */
    CHECK(next("30 9 * * 1-5", at(2026, 12, 4, 10, 0)) == at(2026, 12, 7, 9, 30));   /* Friday after: Monday */
    CHECK(next("0 8 * * sat,sun", mon) == at(2026, 12, 5, 8, 0));
    CHECK(next("0 8 * * 7", mon) == at(2026, 12, 6, 8, 0));                /* 7 is Sunday */
    CHECK(next("*/15 * * * *", mon) == at(2026, 11, 30, 9, 15));
    CHECK(next("5/20 * * * *", mon) == at(2026, 11, 30, 9, 25));
    CHECK(next("0 0 1 * *", mon) == at(2026, 12, 1, 0, 0));
    CHECK(next("0 0 1 jan *", mon) == at(2027, 1, 1, 0, 0));
    CHECK(next("0 0 29 2 *", mon) == at(2028, 2, 29, 0, 0));               /* the next leap day */
    CHECK(next("0 0 31 * *", at(2026, 4, 1, 0, 0)) == at(2026, 5, 31, 0, 0));   /* April has none */
    CHECK(next("0 0 13 * 5", mon) == at(2026, 12, 4, 0, 0));               /* both restricted: either (Friday the 4th) */
    CHECK(next("0 0 30 2 *", mon) == 0);                                   /* never */
    CHECK(next("59 23 31 12 *", at(2026, 12, 31, 23, 59)) == at(2027, 12, 31, 23, 59));
    const char *bad[] = { "", "* * * *", "* * * * * *", "60 * * * *", "* 24 * * *", "* * 0 * *", "* * 32 * *", "* * * 13 *",
                          "* * * * 8", "5-1 * * * *", "*/0 * * * *", "1, * * * *", ",1 * * * *", "a * * * *", "* * * foo *",
                          "1-2-3 * * * *", "*/ * * * *", "0 9 * * mon\n", "0000 * * * *" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) { yc_cron c; CHECK(!yc_cron_parse(bad[i], strlen(bad[i]), &c)); }
    yc_cron c;
    CHECK(yc_cron_parse("  0   9 * *  MON-fri ", 21, &c) && c.wday == 0x3E);
    char nul[] = "0 9 * *\0*";
    CHECK(!yc_cron_parse(nul, 9, &c));
}
