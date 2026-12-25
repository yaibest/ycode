/* A bot having a look by itself (docs/design/bot/reach.md BR7; look.c): on work days, some hours apart, what lies there (results nobody
 * looked at, work not merged, runs that failed ...) is put together, and when it is not what it was last time an agent that can only
 * read (agent/errand.h) says what is worth doing: a few suggestions, on the bot's page. Nothing is done by itself. Loop thread. */
#ifndef YC_LOOK_H
#define YC_LOOK_H
#include <stdbool.h>
#include <stdint.h>

#define YC_LOOK_SECONDS 300.0        /* its time; past it ended, nothing suggested */
#define YC_LOOK_TOKENS 200000        /* its tokens, the same */
#define YC_LOOK_TEXT (32u << 10)     /* bytes of what it is given; past them cut, said so */
#define YC_LOOK_PROJECTS 8           /* projects looked at, those worked in last; past it left out */

void yc_look_tick(void);                             /* auto.c's: those whose time it is */
void yc_look_command(int64_t bot, int op, int64_t id);   /* CMD_BOT_LOOK */
bool yc_look_going(int64_t bot);                     /* one is */
void yc_look_forget_bot(int64_t bot);                /* the bot is deleted */
#endif
