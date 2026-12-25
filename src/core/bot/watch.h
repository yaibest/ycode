/* Commands kept running for a bot's automations (docs/design/bot/reach.md BR3): what one prints wakes its bot. watch.c runs
 * them; auto.c says each second which are to run and takes what they said. The loop's. */
#ifndef YC_WATCH_H
#define YC_WATCH_H

#include <stdbool.h>
#include <stdint.h>

#define YC_WATCH_PER_BOT 8           /* kept running for a bot, and in all; past them refused */
#define YC_WATCH_MAX 16
#define YC_WATCH_SHORT 60.0          /* one that ends sooner than this has not run */
#define YC_WATCH_SHORTS 5            /* so many in a row: given up */
#define YC_WATCH_FIRST 3.0           /* its first look: how it stands after so long (yc_watch_look) */

/* each second: begin, a want for each that is to run, end (the others are stopped) */
void yc_watch_begin(void);
void yc_watch_want(int64_t id, int64_t bot, const char *cmd, const char *match, bool once);   /* started, or again when cmd or match is another */
void yc_watch_end(void);
/* what it said is due (its bot is free to be woken): malloc'd, NULL not yet. now_: whatever waits, at once ("" nothing) */
char *yc_watch_take(int64_t id, bool now_);
/* once, and its command ended, however: that is what was waited for (it is not started again). *said: the last it printed, malloc'd,
 * "" nothing; with match, when no such line came, the last of the others */
bool yc_watch_came(int64_t id, int *status, char **said);
bool yc_watch_gave_up(int64_t id, char **why);   /* YC_WATCH_SHORTS reached: why malloc'd; it is not started again until begun anew */
bool yc_watch_look(int64_t id);                  /* auto.c is told how it stands in YC_WATCH_FIRST s (yc_auto_watch_looked), or when it ends */
int yc_watch_running(void);                      /* processes there now (the metrics; the self tests) */
void yc_watch_stop_all(void);                    /* the core goes: their whole groups ended at once */

#endif
