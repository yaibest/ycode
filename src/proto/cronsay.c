/* A schedule's shape, for its words (proto/cronsay.h). */
#include "proto/cronsay.h"
#include <stdio.h>
#include <string.h>

static bool whole(const char *s, int *v) { int used = 0; return s[0] >= '0' && s[0] <= '9' && sscanf(s, "%9d%n", v, &used) == 1 && !s[used]; }

yc_cron_say yc_cron_words(const char *cron) {
    yc_cron_say w = { YC_SAY_RAW, YC_SAY_DAILY, -1, -1, 0, 0 };
    char mi[24], ho[24], dom[24], mon[24], dow[24], past;
    if (!cron || sscanf(cron, "%23s %23s %23s %23s %23s %c", mi, ho, dom, mon, dow, &past) != 5 || strcmp(dom, "*") || strcmp(mon, "*")) return w;
    if (!strcmp(dow, "1-5")) w.day = YC_SAY_WORKDAYS;
    else if (dow[0] >= '0' && dow[0] <= '6' && !dow[1]) w.day = dow[0] - '0';
    else if (strcmp(dow, "*")) return w;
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
