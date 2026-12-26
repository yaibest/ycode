/* Errands (plan 26, docs/design/group/errand.md): an agent sent to read a lot and bring back a little. A conversation asks
 * several questions at once (core/mcp/errandtool.c's look_into); each is looked into by an agent of its own that can only
 * read (YAgent's ya_limits), and what comes back is each one's last message.
 *
 * An errand is a child of the thread that sent it, as a CLI's own sub-agent's conversation is (state.c yc_sub_thread): its
 * items, its page, its deletion are those; what it has more is a process of its own and this record, which goes when it ends.
 * Those sent together are a batch, answered together. Loop thread only. */
#ifndef YC_ERRAND_H
#define YC_ERRAND_H
#include "drv/driver.h"
#include <stdbool.h>
#include <stdint.h>

struct ya_conv;

#define YC_ERRANDS_CALL 8               /* in one call; past it refused */
#define YC_ERRANDS_TURN 16              /* in one turn of a conversation; past it refused: it has what it has */
#define YC_ERRANDS_RUNNING 4            /* at once, in the whole core (a process each); more wait */
#define YC_ERRANDS_QUEUE 32             /* waiting; past it a call is refused */
#define YC_ERRAND_SECONDS 600.0         /* one's own time from its start; past it ended, what it has said till then brought back */
#define YC_ERRANDS_SECONDS 1200.0       /* a batch's, its waiting too; past it those left are ended */
#define YC_ERRAND_BACK (8u << 10)       /* bytes of an answer brought back; past it cut, and said so (read_thread has it whole) */
#define YC_ERRAND_QUESTION (8u << 10)   /* a question's bytes; past it refused */

enum { YC_ERRAND_CODE, YC_ERRAND_WEB, YC_ERRAND_LOOK /* yc_errand_look's */ };
enum { YC_ERRAND_FOUND, YC_ERRAND_FAILED, YC_ERRAND_LATE, YC_ERRAND_STOPPED, YC_ERRAND_GONE };   /* how one ended; GONE: the core did */

typedef struct {
    int kind;                 /* YC_ERRAND_* */
    int64_t project;          /* whose code; 0: the sender's own, in the folder it works in */
    const char *question;
    const char *start_at;     /* files to begin with, as the sender wrote them; NULL none. In a worktree of another of the project's conversations: it looks there */
} yc_errand_ask;

/* n of them sent by a conversation (own: its call, owncall.h): the batch's number; 0: refused, *no why (malloc'd, for the agent) */
int64_t yc_errands_send(struct ya_conv *from, const yc_errand_ask *ask, int n, unsigned own, char **no);
bool yc_errands_back(int64_t batch);      /* all of it is (or the batch is gone) */
bool yc_errands_of(const struct ya_conv *from);   /* it sent some out that are not answered yet */
char *yc_errands_take(int64_t batch, bool *error);   /* what they found, for the agent; the batch is over. error: none found anything */
/* nobody can wait for it any longer: its answer goes to the conversation as a message, once all are back */
void yc_errands_later(int64_t batch);
void yc_errands_drop(int64_t batch);      /* nobody wants it: those still out are ended */
void yc_errands_drop_of(const struct ya_conv *from);   /* a conversation stopped, or going: all of its */
void yc_errands_quit(void);               /* the core ends: a batch answered later is answered now, with what there is */

/* a bot having a look (plan 29 BR7, bot/look.c): one errand nobody's call waits for, a child of the bot's main conversation. It is
 * told prompt as it is, reads in folder, has its own time and tokens (past them ended: YC_ERRAND_LATE); back is called once on the
 * loop, said what it said last (NULL nothing), why a failure's own words. false: not sent (no agent for it, or the queue is full) */
typedef void (*yc_errand_look_back)(int64_t bot, int how, const char *said, const char *why, int64_t thread, int64_t tokens);
bool yc_errand_look(struct ya_conv *home, int64_t bot, const char *title, const char *prompt, const char *folder, double seconds, int64_t tokens, yc_errand_look_back back);

/* the conversation whose worktree start_at's files are in, when all that are in one are in the same: what it made and is not merged yet is nowhere else.
 * Of project's; of any member's when a project group's own conversation asks and names none. *begin: those files as they are seen from there, malloc'd.
 * NULL: none, or files of two. (yc_errands_send's; the unit test's) */
const struct ya_conv *yc_errand_tree(const struct ya_conv *from, int64_t project, const char *start_at, char **begin);

bool yc_errand_can(void);                 /* an agent for it is installed (Claude Code or Codex) */
/* the settings' agent, model and level (errands.agent, .model, .effort; "" each: as text jobs choose); all malloc'd, *model may be
 * NULL (the CLI's own). false: none */
bool yc_errand_pick(char **agent, char **model, char **effort);

/* a thread that is one */
const ya_limits *yc_errand_limits(const struct ya_conv *t);   /* NULL: it is none, or has ended */
const char *yc_errand_cwd(const struct ya_conv *t);           /* the folder it looks in; NULL as above */
bool yc_errand_out(const struct ya_conv *t);                  /* waiting or running */
void yc_errand_stop(struct ya_conv *t);                       /* the person stopped it */
void yc_errand_ended(struct ya_conv *t, const char *stop, const char *error);   /* its driver: its turn is over */
void yc_errand_model(struct ya_conv *t, const char *model);   /* its driver: the model it runs on, its full name */
void yc_errand_forget(struct ya_conv *t);                     /* its record let go: it has ended, or the thread goes */
/* its line for the sender's EV_SUMMARY (msg.h): how it does. false: it is none still out */
bool yc_errand_line(const struct ya_conv *t, int *status, int64_t *started, int *steps, int64_t *tokens, const char **last);

typedef struct { unsigned long sent, done, failed, late, stopped, refused, cut, batches, later; int running, running_peak, waiting, batches_open; } yc_errand_stats;
void yc_errand_get_stats(yc_errand_stats *out);
#endif
