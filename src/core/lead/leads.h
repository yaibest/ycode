/* The lists of work as the core has them (plan 30 step 1b, docs/design/lead/worklist.md; their rules are lead.h's, pure): in memory
 * and in the database (works.c), moved on by the program (push.c), changed by the clients and by the main conversation (lead.c).
 * The loop's thread only. A pointer to an item stands until its list is saved (yc_lead_save): then those that are over are freed. */
#ifndef YC_LEADS_H
#define YC_LEADS_H
#include "core/lead/lead.h"
#include "core/store.h"
#include <uv.h>

#define YC_LEAD_NOTES 64        /* what happened and is not written yet, a list's: past it it is written at once; if that fails the oldest goes, counted */
#define YC_LEAD_LOOK_SECS 60    /* every list is looked at so often though nothing called for it */
#define YC_LEAD_BG_SECS 900     /* what a conversation left running in the background is waited for so long after its turn's end */
#define YC_LEAD_CUT_SECS 120    /* a turn cut off by the end of the app that has not gone on so long after the start: its item is held up */
#define YC_LEAD_JUDGE_SECS 600  /* what is the main conversation's to decide, and that has not worked for so long and said nothing of it: it is told once more; as long after that: the person's */

struct ya_conv;                 /* a conversation (core_internal.h yc_thread) */

struct yc_lead_now {            /* yc_lead.now */
    yc_lead_note notes[YC_LEAD_NOTES];
    int nnotes;
    bool due;                   /* to be looked at before the loop turns again */
    bool find, finding;         /* which of its items are in the main branch, and whether one with nothing committed still has nothing: to be looked for; being
                                 * looked for, on the pool (the first of the two) */
    double since;               /* when it was read from the database (yb_now) */
    int64_t day;                /* today's midnight; from then on: */
    int done;                   /* ... finished */
    int64_t tokens;             /* ... spent */
    int pause;                  /* yc_lead_paused, as the record has it */
    int64_t broke;              /* since when it is stopped by the ones held up in a row (Unix s) */
    struct { bool any; int64_t thread, since, call; int mode, running, asks, asked, left, look, pause, why; bool rests; } sent;   /* EV_LEAD as the clients have it; since, call, why: its s1 */
    uint64_t shown;             /* what RK_LEAD says besides the rows (yc_work_waits of each, today's): it is told when that is another */
};

/* ---- works.c: in memory and in the database, and what the clients see ---- */
void yc_leads_load(int64_t project);            /* a project's (0 every one's), after its conversations: at the start, when it is taken back */
void yc_leads_free(void);
void yc_leads_emit(void);                       /* EV_LEAD of each: a client is greeted */
yc_lead *yc_leads_all(void);                    /* the first; the others are its next */
yc_lead *yc_lead_of(int64_t project);           /* NULL it has none */
yc_lead *yc_lead_by_id(int64_t id);
yc_lead *yc_lead_made(int64_t project);         /* made when it has none; NULL: no such project, a bot's folder, not written */
yc_lead *yc_lead_kept_by(const struct ya_conv *t);              /* the one whose main conversation it is; NULL none */
yc_work *yc_lead_work_of(const struct ya_conv *t, yc_lead **l);   /* the item it does, and whose list that is in; NULL none */
int64_t yc_lead_undone(int64_t item);     /* the project whose list has the item, not over; 0 none has */
bool yc_lead_tells(const struct ya_conv *t);    /* what comes of its turns is its item's to tell of: it does one, and the person did not take it over */
int64_t *yc_works_last(void);                   /* the highest number an item was given (yc_changes_do) */
void yc_lead_log(yc_lead *l, const yc_work *w, int kind, int whose, int64_t n, const char *text);   /* it happened: YC_WL_*, YC_BY_*; w NULL the list itself */
void yc_lead_log_pause(yc_lead *l, int whose);  /* it was stopped, or goes on, since the last time this was looked at: recorded (the program's doing: yc_lead_save does it) */
int yc_lead_waiting(int64_t project, int64_t *keeper);   /* how many of its project's list wait for the person, those apart whose conversation waits for them (it is counted itself); *keeper: its main conversation, 0 none */
/* what changed is written, with what happened, and told to the clients; those that are over are freed: no pointer to one stands after it.
 * Not between yc_store_begin and yc_store_commit */
void yc_lead_save(yc_lead *l);
yc_work *yc_lead_bring_back(yc_lead *l, int64_t id);   /* one that is merged, among the others again for what is said of it now (YC_WE_MORE); the next save puts it away when it did not go on. NULL: none such, no room */
void yc_leads_project_gone(int64_t project);    /* it leaves the list of projects: its list with it (its rows go or stay as the project's do) */
void yc_lead_tell_again(int64_t project);       /* EV_LEAD though nothing changed: the project is a new one to the clients */
char *yc_res_lead_now(yc_rkey key, size_t *n, char **err);   /* RK_LEAD */
char *yc_lead_work_extra(int64_t id);           /* RK_WORK: an unfinished one as it is in memory, JSON, for the pool; NULL: its row has it */

/* ---- push.c: what follows, done by the program ---- */
void yc_leads_init(uv_loop_t *loop);
void yc_leads_close(void);
void yc_leads_start(void);                      /* conversations can be started from now on (the shell's environment is there) */
void yc_leads_tick(void);                       /* each second */
void yc_leads_run(void);                        /* those that are due, now (tests; the loop does it by itself) */
void yc_lead_due(yc_lead *l);
void yc_lead_then(yc_lead *l, yc_work *w);     /* it is merged: what was to follow is told to the main conversation, which wakes it */
/* A turn of it began, or words went into the one that runs. theirs: the person's doing. What waits for them waits on otherwise: a report that woke it, another
 * conversation's message, its agent by itself when what it had left running was done. text: what they said to it themselves, NULL nothing */
void yc_lead_turn_began(struct ya_conv *t, bool theirs, const char *text);
void yc_lead_turn_ended(struct ya_conv *t);
void yc_lead_changed(const struct ya_conv *t);  /* it stops at something only the person can answer, or its account's limit; or not any more */
void yc_lead_planned(struct ya_conv *t, const char *plan);   /* it wrote its plan, or how far it is with that */
void yc_lead_settled(const struct ya_conv *t);  /* its worktree is there, or could not be made */
void yc_lead_thread_gone(const struct ya_conv *t);   /* it is deleted */
bool yc_lead_carries(const struct ya_conv *t);  /* it does an item, or keeps a list: when its connection is lost it is tried again by itself */
bool yc_lead_goes_on(const struct ya_conv *t);  /* its turn was cut off by the end of the app: it is to go on by itself */
void yc_lead_git_moved(int64_t root);           /* the commits of a folder are others now (seen by its watch, or ycode's own git) */
void yc_lead_order(yc_lead *l, yc_work *w, struct ya_conv *t);   /* what it is to do, said to it; one that takes over from a conversation of the person's: once that has been read (handover.c) */
void yc_lead_order_with(yc_lead *l, yc_work *w, struct ya_conv *t, const char *told, const char *left, int nleft);   /* ... with what came of that (yc_order) */
bool yc_lead_still(const struct ya_conv *t);    /* its turn is over, and none of its messages is under way. (One cut off by the end of the app that has not gone on is still) */
unsigned yc_lead_job(yc_work *w);               /* something about it is looked at on the pool from now on, by this number (yc_work.job) */
yyjson_val *yc_lead_option(yyjson_val *options, const char *part);   /* of an agent's options (configOptions) the one for "model" and the like: its category, or its id; NULL none */
void yc_leads_places(void);                      /* agents.startedAtOnce is another number: every list looked at */
void yc_lead_not_begun(struct ya_conv *t);     /* it waited for a place among the agents, and was stopped: its item is held up when its main conversation did it, else the person's to go on with */
void yc_lead_resumed(const struct ya_conv *t); /* the person has what waits in its queue go on: its item, that they had stopped, does */
bool yc_lead_stop(struct ya_conv *t);           /* the main conversation is to stop its turn (the caller does): its item is held up then, not halted by the person. false: it does none */

/* ---- commit.c: what an item's conversation changed, committed for it (WL7); on the pool ---- */
typedef struct {
    const char *tree;               /* its worktree */
    const char *start, *first;      /* how that was when the item was begun there: a tree (yc_work.begun); or the first checkpoint of the conversation that does it (NULL not known) */
    bool whole;                     /* where neither is there: all of it is the item's (the worktree was made for it); false: then nothing is committed */
    const char *index;              /* a file for git's index, in the data folder; gone afterwards */
    const char *message;            /* NULL: only looked at */
    bool settles;                   /* a merge that is left there, with conflicts its conversation was to settle in the files: as those are now they are taken, and it is finished */
    char *began;                    /* (from here on: what was found) that tree's name, NULL not known */
    char *since; size_t nsince;     /* what is otherwise than then, a NUL after each path; NULL not known */
    int took;                       /* files committed */
    int dirty;                      /* of its own, not committed (after that); -1 git did not say */
    int before, nleft;              /* not its own; its own, and not committed for a reason: left (yc_picked) */
    char *left, *why;               /* why: nothing could be committed, git's words */
    bool hooks;                     /* the repository has hooks that look at a commit: they did not run */
} yc_lead_commits;
void yc_lead_commit(yc_lead_commits *c);
void yc_lead_commits_free(yc_lead_commits *c);

bool yc_lead_half(const char *folder);   /* a merge, a rebase, a pick is under way there: what is there is half of each. On the pool */

/* ---- land.c: what passed goes into the main branch (docs/design/lead/merge.md MG0) ---- */
#define YC_LAND_TRIES 3         /* times the main branch is brought into one; when it has moved again then: said, the person's to say */
void yc_lead_land(yc_lead *l, bool anew);   /* those that are to be merged: the one whose turn it is; anew: so are those that something was in the way of that may be over */

/* ---- handover.c: a conversation of the person's becomes an item (LD9) ---- */
bool yc_lead_wrote(const char *detail, const char *folder);   /* a tool's row says that it changed a file in there (a plan its agent keeps elsewhere is none of the work) */
void yc_lead_hand_cmd(const yc_msg *m);         /* CMD_WORK, HAND; its conversation's items are in */
void yc_lead_take_over(yc_lead *l, yc_work *w, struct ya_conv *t);   /* t goes on with what w->was began: that is read, and what is not committed there; then it is told (yc_lead_order_with) */
/* the first checkpoint of a conversation (refs: its checkpoints' names, up to the number): how the folder was before its first turn there. NULL none. On the pool */
char *yc_lead_first_look(const char *folder, const char *refs);
/* where a conversation works: a worktree (its branch, the commit it began from: as ycode has them, NULL not known), NULL its project's own folder */
const char *yc_lead_works_in(const struct ya_conv *t, const char **branch, const char **base);

/* ---- keeper.c: what the main conversation is told, and what the person said in it ---- */
/* What a conversation's agent was told last of keeping the list (ya_conv.part_told). An agent that goes on with its session has the system prompt that
 * session began with, whatever it is started with later (Claude Code from 2.1.267 on, until it is compacted; Codex 0.178; both tried on 2026-12-27): a
 * conversation that has a session is told in front of a message, and what it was told is kept in its row */
enum { YC_PART_NONE,    /* nothing */
       YC_PART_KEEPS,   /* that it keeps it: its part, which it still has */
       YC_PART_OVER,    /* that it keeps it no longer */
       YC_PART_LOST };  /* one or the other, and it may not have that any more: it is told again how it is */
bool yc_lead_keeps(const struct ya_conv *t);    /* it keeps its project's list, and can: it has the tools */
char *yc_lead_brief(const struct ya_conv *t);   /* its part, for its session's start; NULL it keeps none */
yc_lead_view yc_lead_view_for(const struct ya_conv *t, const yc_lead *l);
char *yc_lead_told(struct ya_conv *t, const yc_lead *l);   /* the list as text, for its agent, which has seen it so from now on */
/* before a message to its agent: its part, when its session does not have it, and all of the list; the list when it is other than that has seen it; or
 * that it keeps none any more. NULL nothing; malloc'd */
char *yc_lead_delta(struct ya_conv *t);
/* its part in a line, for right before the words of a message; NULL it keeps no list, or its agent began before it did (it has none of the tools yet) */
const char *yc_lead_reminder(const struct ya_conv *t);
const char *yc_lead_unreminded(const char *text);   /* the words after it, or text as it is */
void yc_lead_unseen(struct ya_conv *t);         /* its agent may have lost sight of both: compacted, gone back, another session, another agent; or it never got its last message */
void yc_lead_restart(struct ya_conv *t);        /* between two turns: its agent begins anew when its part is another than it began with */
bool yc_lead_no_push(const struct ya_conv *t);  /* the main conversation has it do an item: `git push` of its agent goes nowhere and says to ask the person (WL6) */
char **yc_lead_no_push_env(char **env);         /* an environment (malloc'd strings, NULL last; taken) with that in it */
/* what the person said in a conversation, the newest first, then the words the list has already: folded (said.c), a NUL after each */
typedef struct { size_t end; int64_t thread; int seq; } yc_lead_heard_one;
typedef struct { yb_buf all; size_t now, bytes; yc_lead_heard_one *of; int n, cap; } yc_lead_heard;   /* now: of all, what was said since the last message began (it too) */
void yc_lead_hear(yc_lead_heard *h, const yc_lead *l, const struct ya_conv *t);
bool yc_lead_heard_words(const yc_lead_heard *h, const char *words, int64_t *thread, int *seq);   /* they said that: in which message. A few characters only hold for `now` */
void yc_lead_heard_free(yc_lead_heard *h);
bool yc_lead_person_spoke(const struct ya_conv *t);   /* its turn answers the person themselves */
/* what the person said in one they hand over, for the item it becomes: the first of it and the last, the oldest first, long ones cut. How many; malloc'd texts */
#define YC_LEAD_HANDED_SAIDS 4                  /* (of YC_WORK_SAIDS: there is room for what they say of it later) */
int yc_lead_their_words(const struct ya_conv *t, yc_said out[YC_LEAD_HANDED_SAIDS]);
char *yc_lead_held(const struct ya_conv *t, const char *folder);   /* they had it wait, or show a plan first, and it has changed nothing in the folder since: their words (yc_said_held); NULL */

/* ---- woke.c: a turn the list woke the one that keeps it for: on the message that began it (its resolved: proto/items.h yc_woke) ---- */
int yc_lead_woke(const struct ya_conv *t, const char *cards);   /* that message's, as it begins; 0: there is something in it that is not the list's */
void yc_lead_woke_did(struct ya_conv *t, int passed, int back, int off);   /* its agent decided of so many */
void yc_lead_woke_over(struct ya_conv *t);

/* ---- lead.c: what is asked for ---- */
char *yc_lead_stays(const struct ya_conv *t, const struct ya_conv *by);   /* the main conversation (by) would write to t: the item that does goes on when the person says so, and it is not them it answers. A line for its agent; NULL: it may */
void yc_lead_goes(const struct ya_conv *t);     /* ... and does: one that waited for the person's word has it by that */
void yc_lead_answer(int seq, int64_t project, int64_t item, int why, const char *files, int n);   /* EV_LEAD_DONE, to the client that asked; files: of DIRTY, MAYBE, n in all */
void yc_lead_cmd(const yc_msg *m);              /* CMD_LEAD */
void yc_lead_keep(const struct ya_conv *t);     /* it keeps its project's list from now on, where it can (CMD_NEW_THREAD's "keeps") */
void yc_work_cmd(const yc_msg *m);              /* CMD_WORK */
/* what came of a call: how many of each kind there were, and the first of them. The kinds in the order in which a line says what the call was about */
enum { YC_DID_ADD = 0, YC_DID_RETURN, YC_DID_PASS, YC_DID_MERGE, YC_DID_AGAIN /* begun anew, by its conversation or another */, YC_DID_START, YC_DID_CHANGE, YC_DID_DROP, YC_DID_DECIDE, YC_DIDS };
#define YC_DID_NAME 120
typedef struct {
    struct { int n; int64_t item; char name[YC_DID_NAME + 1]; } of[YC_DIDS];   /* name: its title, DECIDE's what was decided; cut */
    int64_t added[YC_WORK_CHANGES];             /* those added, in their order: of[YC_DID_ADD].n of them */
    int run;                                    /* YC_RUN_*, 0: it goes on as it did */
} yc_lead_did;
/* set_work, whoever calls it (whose: YC_BY_*): done, written, and those it is about told; or false, nothing done, and every mistake a line
 * each in *no. *lines (NULL: not asked for): what came of each, a line each, for an agent */
bool yc_lead_change(yc_lead *l, yyjson_val *args, const yc_change_ask *ask, int whose, yc_lead_did *did, yb_buf *no, yb_buf *lines);
int64_t yc_lead_where(const yc_lead *l, yyjson_val *item, char **no);   /* yc_change_ask's where: the project an item is done in; 0 and why not */
char *yc_lead_who(const char *name, char **no);                         /* ... and who: a role (not a bot) or an agent, by its id or name; NULL and why not */
/* the person takes over the conversation that does an item (CMD_TAKEOVER), gives it back (CMD_HANDBACK); false: it does none */
bool yc_lead_taken(struct ya_conv *t);
bool yc_lead_given(struct ya_conv *t);

typedef struct {
    unsigned long passes, looks, acted;         /* lists looked at; of them because of the time alone, and of those the ones where something had been missed */
    unsigned long opened, back, stuck, merged, lost;
    unsigned long landed, brought, unmerged;    /* merged by ycode; main branch brought into one first; times one could not be */
    unsigned long unwritten, notes_lost;        /* times nothing could be written (kept, tried again); records given up for want of room */
    unsigned long nudged, silent;               /* items the main conversation was told of once more; that went to the person, as it said nothing of them */
    int lists, works;
} yc_leads_stats;
extern yc_leads_stats yc_leads_count;           /* (works.c; yc_leads_get_stats has the last two too) */
void yc_leads_get_stats(yc_leads_stats *out);
#endif
