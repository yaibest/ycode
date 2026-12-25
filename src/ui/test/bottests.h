/* What the bots' self tests share (bottests.c, bottests_chan.c) */
#ifndef YCODE_BOTTESTS_H
#define YCODE_BOTTESTS_H
#include "ui/ui_internal.h"

const ui_bot *bot_named(const char *name);
ui_thread *titled(int64_t project, const char *part);   /* the latest of a project whose title has part */
bool says(const ui_thread *t, int kind, const char *s); /* an item of that kind (0 any) has s in its text */
void look_at(const ui_thread *t);                       /* shown: only then are its items here */
void ask_home(int64_t project, const char *agent, const char *text, bool home);
void data_file(const char *name, const char *text);     /* written in the data folder */

/* bottests_chan.c: the one asked for goes a step (true), false none */
bool selftest_bot_channels(void);
/* bottests_move.c: BOTMOVE */
bool selftest_bot_move(void);
/* bottests_look.c: BOTLOOK, BOTLOOKREAL */
bool selftest_bot_look(void);
#endif
