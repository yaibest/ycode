/* What a conversation's agent was told of itself, beside the messages: its part (its role's background; of a bot, who it is), a bot's rules, skills and
 * memory, who is in its project group.
 *
 * A session that begins has all of it as its instructions (roles.c: yc_session_instructions; an ACP agent's stand before its first message). One that goes on
 * does not take the instructions a later start gives: it has those it began with and, once compacted, those its process was started with (Claude Code from
 * 2.1.267 on, Codex 0.178, both tried on 2026-12-27; pi takes them at once). So what is other than its session was told last goes in front of the next message.
 * What it was told is kept in the database (`told`), over the end of its process and of the app. The loop's thread only. */
#ifndef YC_KNOWS_H
#define YC_KNOWS_H
#include <stdbool.h>

struct ya_conv;

/* its agent starts, and is given what is so now. fresh: into a session that begins for sure (else: when it has none yet) */
void yc_knows_began(struct ya_conv *t, bool fresh);
/* before a message: what its session was not told yet, or was told otherwise; it counts as told from now on. NULL nothing; malloc'd. A driver that instructs
 * (drv/driver.h: Codex) is not given it with the message: it asks for it (yc_knows_instructed, once), and it goes among the agent's instructions */
char *yc_knows_news(struct ya_conv *t);
char *yc_knows_instructed(struct ya_conv *t);
void yc_knows_unheard(struct ya_conv *t);       /* its turn ended with nothing from the agent: it may never have got what the last message brought */
void yc_knows_compacted(struct ya_conv *t);     /* what was said is gone: it has what its process was started with */
void yc_knows_session(struct ya_conv *t, bool other);   /* its process says which session it is in; other: not the one it was (gone back in a copy, as it starts; later: Claude Code's /clear) */
void yc_knows_back(struct ya_conv *t);          /* the conversation went back: what was told since then is gone */
void yc_knows_lost(struct ya_conv *t);          /* another session: not known what that has. It is told all of it, as it is now */
void yc_knows_memory(struct ya_conv *t, const char *view);   /* a bot's: what its own turn left of it */
void yc_knows_group(struct ya_conv *t);         /* it was told of its group in another way (lead/keeper.c) */
void yc_knows_free(struct ya_conv *t);          /* from memory; its row stays */

typedef struct { unsigned long told, whole, lost; } yc_knows_stats;   /* messages with news before them; of those, kinds told whole though nothing had changed that was known of; sessions of which it was not known any more */
extern yc_knows_stats yc_knows_count;
#endif
