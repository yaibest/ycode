/* What a bot says to its own tools (docs/design/bot/assistant.md BT5, BT7), read before anything is done with it. Pure: no
 * clock (now and the local time's two ways are given), no record. A wrong argument is answered with a sentence it can act
 * on: which one, what it should be, an example. */
#ifndef YC_TOOLARGS_H
#define YC_TOOLARGS_H

#include <stdbool.h>
#include <stdint.h>
#include <yyjson.h>
#include "text/cron.h"

#define YC_ASK_QUESTION_MAX 500      /* a question's characters; more: refused, the rest is for detail */
#define YC_ASK_DETAIL_MAX 4000       /* its detail's bytes; more: refused */
#define YC_ASK_OPTIONS_MAX 4         /* choices a question may have (2 at least, or none) */
#define YC_ASK_OPTION_MAX 80         /* a choice's characters */

#define YC_PURPOSE_MAX 1500          /* who it is, as it writes it: characters; more: refused */

/* a time as a bot writes one: "2026-12-24 18:00" (local; "T" between, seconds, a "Z" or "+08:00" after it), "18:00" (the
 * next one), "+30m", "+2h", "+3d" from now; 0 none of these (or no such day) */
int64_t yc_when_parse(const char *s, int64_t now, const yb_cron_clock *clock);

/* create_automation's (update: update_automation's, its id aside) arguments as the JSON yc_auto_put takes, malloc'd; NULL:
 * *err says what to put right, malloc'd */
char *yc_auto_args(yyjson_val *args, bool update, int64_t now, const yb_cron_clock *clock, char **err);

/* ask_owner's: {question, detail (none: left out), options [..] (none: left out)}, malloc'd; NULL: *err, malloc'd */
char *yc_ask_args(yyjson_val *args, char **err);

/* set_purpose's: who it is, malloc'd, its ends' blanks off; NULL: *err, malloc'd */
char *yc_purpose_arg(yyjson_val *args, char **err);

/* the command that wakes a hook (hook.h) whose files are under dir; its address is in one, and only there. malloc'd */
char *yc_hook_command_in(const char *dir, size_t ndir, int64_t id);

int64_t yc_arg_id(yyjson_val *args, const char *key);   /* a whole number, or one in quotes; 0 none */

#endif
