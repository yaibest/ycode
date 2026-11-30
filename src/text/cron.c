/* cron.h: a 5 field schedule parsed into bit sets, and the next time it fires found by skipping, a month, a day, an hour
 * or a minute at a time, never minute by minute over years. */
#include "text/cron.h"
#include <string.h>

static const char *const MONTHS[] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
static const char *const DAYS[] = { "sun", "mon", "tue", "wed", "thu", "fri", "sat" };

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* a value at s[*i]: a number, or a three letter name of names (base its first value); -1 none */
static int value(const char *s, size_t n, size_t *i, const char *const *names, int nnames, int base) {
    if (*i < n && s[*i] >= '0' && s[*i] <= '9') {
        int v = 0, digits = 0;
        while (*i < n && s[*i] >= '0' && s[*i] <= '9') { v = v * 10 + (s[*i] - '0'); (*i)++; if (++digits > 3) return -1; }
        return v;
    }
    if (!names || *i + 3 > n) return -1;
    for (int k = 0; k < nnames; k++)
        if (lower(s[*i]) == names[k][0] && lower(s[*i + 1]) == names[k][1] && lower(s[*i + 2]) == names[k][2]) { *i += 3; return base + k; }
    return -1;
}

/* one field [s, s+n): its values into *bits (lo..hi); *any when it is "*" alone or with a step */
static bool field(const char *s, size_t n, int lo, int hi, const char *const *names, int nnames, int base, uint64_t *bits, bool *any) {
    *bits = 0;
    *any = false;
    size_t i = 0;
    while (i < n) {
        int a, b, step = 1;
        bool star = false;
        if (s[i] == '*') { star = true; a = lo; b = hi; i++; }
        else {
            if ((a = value(s, n, &i, names, nnames, base)) < 0) return false;
            b = a;
            if (i < n && s[i] == '-') { i++; if ((b = value(s, n, &i, names, nnames, base)) < 0) return false; }
        }
        if (i < n && s[i] == '/') {
            i++;
            size_t at = i;
            if ((step = value(s, n, &i, NULL, 0, 0)) <= 0 || i == at) return false;
            if (!star && b == a) b = hi;   /* "5/15": from 5 on */
        }
        if (a < lo || b > hi || a > b) return false;
        for (int v = a; v <= b; v += step) *bits |= 1ull << v;
        if (star) *any = true;   /* (a star with a step counts as a star, as Vixie cron has it) */
        if (i < n) { if (s[i] != ',') return false; i++; if (i == n) return false; }
    }
    return *bits != 0;
}

bool yc_cron_parse(const char *text, size_t n, yc_cron *out) {
    memset(out, 0, sizeof *out);
    if (!text || !n || n > YC_CRON_MAX) return false;
    size_t at[5], len[5], k = 0, i = 0;
    while (i < n && k < 5) {
        while (i < n && (text[i] == ' ' || text[i] == '\t')) i++;
        if (i == n) break;
        at[k] = i;
        while (i < n && text[i] != ' ' && text[i] != '\t') { if (!text[i] || text[i] == '\n' || text[i] == '\r') return false; i++; }
        len[k] = i - at[k];
        k++;
    }
    while (i < n && (text[i] == ' ' || text[i] == '\t')) i++;
    if (k != 5 || i != n) return false;
    uint64_t b;
    bool any;
    if (!field(text + at[0], len[0], 0, 59, NULL, 0, 0, &b, &any)) goto bad;
    out->minute = b;
    if (!field(text + at[1], len[1], 0, 23, NULL, 0, 0, &b, &any)) goto bad;
    out->hour = (uint32_t)b;
    if (!field(text + at[2], len[2], 1, 31, NULL, 0, 0, &b, &any)) goto bad;
    out->mday = (uint32_t)b;
    out->mday_any = any;
    if (!field(text + at[3], len[3], 1, 12, MONTHS, 12, 1, &b, &any)) goto bad;
    out->month = (uint16_t)b;
    if (!field(text + at[4], len[4], 0, 7, DAYS, 7, 0, &b, &any)) goto bad;
    if (b & (1ull << 7)) b = (b | 1) & 0x7F;   /* 7: Sunday */
    out->wday = (uint8_t)b;
    out->wday_any = any;
    return true;
bad:
    memset(out, 0, sizeof *out);
    return false;
}

static bool day_ok(const yc_cron *c, const struct tm *tm) {
    bool md = (c->mday >> tm->tm_mday) & 1, wd = (c->wday >> tm->tm_wday) & 1;
    if (c->mday_any && c->wday_any) return true;
    if (c->mday_any) return wd;
    if (c->wday_any) return md;
    return md || wd;
}

int64_t yc_cron_next(const yc_cron *c, int64_t after, const yc_cron_clock *clock) {
    if (!c->minute || !c->hour || !c->mday || !c->month || !c->wday) return 0;
    int64_t t = after - (after % 60 + 60) % 60 + 60;   /* the next whole minute */
    struct tm tm;
    clock->to_local(t, &tm);
    int end_year = tm.tm_year + YC_CRON_YEARS;
    for (int guard = 0; guard < 200000; guard++) {
        if (tm.tm_year > end_year) return 0;
        if (!((c->month >> (tm.tm_mon + 1)) & 1)) {   /* the next month's first minute */
            tm.tm_mon++; tm.tm_mday = 1; tm.tm_hour = 0; tm.tm_min = 0;
        } else if (!day_ok(c, &tm)) {
            tm.tm_mday++; tm.tm_hour = 0; tm.tm_min = 0;
        } else if (!((c->hour >> tm.tm_hour) & 1)) {
            tm.tm_hour++; tm.tm_min = 0;
        } else if (!((c->minute >> tm.tm_min) & 1)) {
            tm.tm_min++;
        } else {
            return t;
        }
        tm.tm_sec = 0;
        tm.tm_isdst = -1;
        int64_t nt = clock->from_local(&tm);
        if (nt <= t) nt = t + 60;   /* (a clock that goes back, DST's hour: always forward) */
        t = nt - (nt % 60 + 60) % 60;
        clock->to_local(t, &tm);
    }
    return 0;
}
