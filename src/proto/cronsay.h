/* An automation's schedule for a person (docs/design/bot/assistant.md BT8): five fields of cron read into the few shapes
 * there are words for; the words are each client's (the window's ui_bot_when_words, the phone apps from client/views.c's
 * "when"). One of none of them is shown as it is written. Pure. */
#ifndef YC_PROTO_CRONSAY_H
#define YC_PROTO_CRONSAY_H
#include <stdbool.h>

enum { YC_SAY_RAW,      /* no words for it */
       YC_SAY_AT,       /* day at h:m */
       YC_SAY_EACH };   /* each `every` minutes (60 an hour) on day, from hour h to h2 (h -1: all day) */
enum { YC_SAY_DAILY = -1, YC_SAY_WORKDAYS = 7, YC_SAY_DAYS = 8 };   /* day; else 0 (Sunday) - 6. DAYS: those of `days` */

typedef struct { int how, day, h, h2, m, every; unsigned days /* bit 0 Sunday ... 6: every one it is on */; } yc_cron_say;

yc_cron_say yc_cron_words(const char *cron);

#endif
