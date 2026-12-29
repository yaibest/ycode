/* A schedule's shape, for its words (proto/cronsay.h). */
#include "proto/cronsay.h"
#include <stdio.h>
#include <string.h>

static bool whole(const char *s, int *v) { int used = 0; return s[0] >= '0' && s[0] <= '9' && sscanf(s, "%9d%n", v, &used) == 1 && !s[used]; }

/* "1,3,5", "1-5", "0,2-4", "7": the days as bits, Sunday bit 0; 0 not such a text */
static unsigned days_of(const char *s) {
    unsigned days = 0;
    while (*s) {
        if (s[0] < '0' || s[0] > '7') return 0;
        int a = s[0] - '0', b = a;
        s++;
        if (*s == '-') { if (s[1] < '0' || s[1] > '7') return 0; b = s[1] - '0'; s += 2; if (b < a) return 0; }
        for (int d = a; d <= b; d++) days |= 1u << (d % 7);
        if (*s == ',') { if (!s[1]) return 0; s++; } else if (*s) return 0;
    }
    return days;
}

yc_cron_say yc_cron_words(const char *cron) {
    yc_cron_say w = { YC_SAY_RAW, YC_SAY_DAILY, -1, -1, 0, 0, 0x7f };
    char mi[24], ho[24], dom[24], mon[24], dow[24], past;
    if (!cron || sscanf(cron, "%23s %23s %23s %23s %23s %c", mi, ho, dom, mon, dow, &past) != 5 || strcmp(dom, "*") || strcmp(mon, "*")) return w;
    if (strcmp(dow, "*")) {
        w.days = days_of(dow);
        if (!w.days) return w;
        w.day = w.days == 0x7f ? YC_SAY_DAILY : w.days == 0x3e ? YC_SAY_WORKDAYS : YC_SAY_DAYS;
        for (int d = 0; d < 7; d++) if (w.days == 1u << d) w.day = d;
    }
    int m = -1, n = 0, h = -1, h2 = -1, used = 0;
    bool minute = whole(mi, &m) && m < 60, all_day = !strcmp(ho, "*");
    if (!strcmp(mi, "*") || !strcmp(mi, "*/1")) w.every = 1;
    else if (!strncmp(mi, "*/", 2) && whole(mi + 2, &n) && n > 1 && n < 60) w.every = n;
    else if (minute && !(all_day && m)) w.every = 60;   /* (past the hour each hour: as it is written) */
    if (minute && whole(ho, &h) && h < 24) { w.how = YC_SAY_AT; w.h = h; w.m = m; w.every = 0; return w; }
    if (!w.every) return w;
    if (all_day) { w.how = YC_SAY_EACH; return w; }
    if (ho[0] >= '0' && ho[0] <= '9' && sscanf(ho, "%9d-%9d%n", &h, &h2, &used) == 2 && !ho[used] && h2 > h && h2 < 24) { w.how = YC_SAY_EACH; w.h = h; w.h2 = h2; }
    return w;
}
