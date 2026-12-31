/* The main conversation and the list of work (plan 30, docs/design/lead/lead.md, worklist.md): a project's one list, what the
 * person wants done an item each. One conversation keeps it (adds, orders, judges); each item is done by a conversation of its
 * own in a worktree of its own; the program starts them, watches them and tells the one that keeps it. The parts marked pure
 * know nothing of the core: the list, an item and what they are asked are all they see (tests/unit/test_lead.c, fuzz_work). */
#ifndef YC_LEAD_H
#define YC_LEAD_H
#include "base/util.h"
#include "proto/msg.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <yyjson.h>

#define YC_WORKS_MAX 100               /* a list's unfinished items; one more is refused, said so */
#define YC_WORK_TITLE 200              /* bytes: cut */
#define YC_WORK_SAID_MAX (8u << 10)    /* past it refused: the part that matters is to be copied */
#define YC_WORK_DONE_MAX (2u << 10)    /* refused */
#define YC_WORK_BRIEF_MAX (16u << 10)  /* refused: into a file, and its path here */
#define YC_WORK_REPORT (8u << 10)      /* its own account, kept that far; its conversation has the rest */
#define YC_WORK_MESSAGE 4000           /* bytes of the commit message at its end */
#define YC_WORK_SAIDS 8                /* times the person's words were added to one; past it refused */
#define YC_WORK_AFTER 16               /* others one waits for; refused */
#define YC_WORK_TOUCHES 40             /* folders and files it names; refused */
#define YC_WORK_CHANGES 20             /* changes in one set_work; refused */
#define YC_WORK_BACKS 2                /* times one is returned to the same conversation; once more: another one takes it over ... */
#define YC_WORK_BACKS_MOST 5           /* ... and is told so often too: then it is the person's to say */
#define YC_WORK_FAILS 3                /* times one was held up: after them it is started again only when the person says so */
#define YC_WORK_PILE 3                 /* this many to judge (or as many as are done at once, where that is more): none is started */

typedef struct { char *text; int64_t thread; int seq; } yc_said;   /* the person's words; the message they are in (thread 0: typed into the list) */

typedef struct yc_work {
    int64_t id, project;               /* project: the one it is done in (a project group's: a member) */
    int64_t thread, was;               /* the conversation that does it, 0 none (yet); the one that did before it, 0 none */
    int state, source, fails, backs;   /* fails: times it was held up, since it was last passed; backs: returned */
    unsigned flags;                    /* YC_WORKF_* */
    int place;                         /* where it stands in the list, growing: as it was last given out */
    char *title, *done, *brief;
    char *touches;                     /* what it will change, a path a line; NULL not known: all of its repository */
    char *who;                         /* JSON: "agent", "role", and a session's choices ("model", "thought_level", "mode"); NULL the list's */
    yc_said said[YC_WORK_SAIDS];
    int nsaid;
    int64_t after[YC_WORK_AFTER];      /* what must be in the main branch first */
    int nafter;
    int64_t on[YC_WORK_AFTER];         /* ... and is there now: what it builds on */
    int non;
    int64_t gone;                      /* one it waited for that is not done after all (dropped), 0 none */
    char *gone_title;
    char *report;                      /* back: what the one who did it wrote last (and before it was told to commit: YC_WORKF_URGED); stuck: why */
    char *watch;                       /* passed: the small things to keep in mind */
    char *files;                       /* back: what it changed, "path +12 -3" a line */
    char *steps;                       /* its conversation's own plan as it last was, a step a line: YC_STEP_*, then its words (yc_work_steps); NULL it made none */
    char *branch, *tree, *base, *tip;  /* its worktree's: branch, folder, the commit it started from, the one it was at when it was last back */
    char *main;                        /* the branch its project's folder was at when it was begun: what it is merged into. NULL not known */
    char *begun;                       /* ... all that was in it when the item was begun there (a tree's name in git): what is otherwise is the item's. NULL not known (yet) */
    int64_t created, started, ended;
    int64_t tokens;                    /* what its conversations spent on it */
    int64_t asked;                     /* since when it goes no further without the person (yc_work_asks), 0 it does */
    /* as it is now, not kept */
    bool changed;                      /* to be written */
    bool permit;                       /* its conversation stopped at something only the person can answer */
    bool crowd;                        /* ... waits for a place among all the agents */
    bool making;                       /* its worktree is being made */
    bool stopping;                     /* the main conversation stopped its turn, not the person */
    unsigned job;                      /* what is being looked at for it, on the pool, before it goes on (push.c); 0 nothing. An answer of an older one is dropped */
    unsigned untold;                   /* YC_WH_*: changed since its conversation was told what it is to do */
    int told;                          /* of said: those it was told */
    int again;                         /* it was finished, and the person has more to say of it (YC_WE_MORE), or it does not hold (YC_WE_RETURN): its conversation is not told so yet. 1; 2: it was in the main branch */
    int64_t counted;                   /* of tokens: those its record has */
    char *head;                        /* the main branch's commit its work was last looked for in, NULL not looked for since it is back */
    bool plain;                        /* its project is no git repository: done in the folder itself, one at a time */
    int64_t until;                     /* its account's limit reached: its conversation goes on by itself then (Unix seconds), 0 not */
    bool net;                          /* ... no: its connection was lost */
    double left;                       /* since when it has been left to the main conversation, or that was told so once more (yb_now; push.c); 0 it is not */
    int land;                          /* to be merged, and why it was not: YC_LAND_*, 0 nothing is known to be in the way */
    char *unmerged;                    /* ... in words (YC_T); NULL with BUSY */
    char *then;                        /* what the person wants done once it is merged: the main conversation is woken for it then; NULL nothing */
    int moved;                         /* times the main branch was brought into it since that was asked for */
    bool force;                        /* the person: whoever works in the project's folder, whichever branch that is at */
    char *command;                     /* its repository's setup, which the person has not agreed to: not started before */
} yc_work;

typedef struct yc_lead {
    int64_t id, project;
    int64_t thread;                    /* the main conversation, 0 none: what it would do is the person's */
    int mode;                          /* YC_LEAD_*, as the person has it: what it goes by is yc_lead_mode */
    bool paused;                       /* they stopped it: nothing new starts by itself */
    int64_t stuck[YC_LEAD_ROW];        /* the items held up one after another, none being back since: as many as there is room for, and nothing new starts by itself either */
    int nstuck;
    int together;                      /* items done at once */
    char *who;                         /* as an item's: who does those that do not say */
    bool lands;                        /* what passed is merged by itself (what the person is to look at: once they have) */
    yc_work *works[YC_WORKS_MAX];      /* the unfinished, in their order (each its own: a pointer to one stands until it is swept) */
    int nworks;
    /* as it is now, not kept */
    bool changed;                      /* what is its own, not its items', is to be written */
    bool crowded;                      /* as many agents work that agents started, in all projects, as may at once */
    struct yc_lead_now *now;           /* the core's of it (leads.h); the rules know nothing of it */
    struct yc_lead *next;
} yc_lead;

yc_work *yc_lead_work(const yc_lead *l, int64_t id);   /* NULL: none such among the unfinished */

int64_t yc_work_number(yyjson_val *v);                 /* an item's number as agents write it: 12, "12", "#12"; 0 none (workargs.c) */

/* ---- said.c, pure ---- */
/* s as it is compared: no white space, punctuation or symbols, letters small, full width forms plain. *chars: how many
 * characters are left. malloc'd, at most n bytes and a NUL */
char *yc_said_fold(const char *s, size_t n, size_t *len, int *chars);
bool yc_said_in(const char *folded, size_t nfolded, const char *message, size_t n);   /* those words are in this message */
/* The person's messages in a conversation, the newest first (n): the sentence of theirs that has it wait with the work, or show a plan first, when they have
 * not said since to go on. A line, at most YC_SAID_HELD bytes, malloc'd; NULL none. By the words that people use for it, in Chinese and English: one in
 * other words is for the agent to notice (yc_work_awaits) */
#define YC_SAID_HELD 200
char *yc_said_held(const char *const *said, int n);
const char *yc_said_find(const char *all, size_t n, const char *folded, size_t nfolded);   /* where, both folded; NULL nowhere */

/* ---- pushrule.c, pure ---- */
typedef struct { int whom, why; int64_t item; } yc_wait;   /* YC_FOR_*, YC_WAIT_*; item: the other one (AFTER, GONE, CLASH) */
int yc_lead_mode(const yc_lead *l);                    /* what it goes by, YC_LEAD_*: by hand as long as it has no main conversation */
int yc_lead_paused(const yc_lead *l);                  /* YC_LEAD_GOES, _PAUSED, _BROKEN */
bool yc_lead_by_hand(const yc_lead *l);                /* nothing new starts unless it is told to, by either */
yc_wait yc_work_waits(const yc_lead *l, const yc_work *w);
yc_work *yc_lead_next(const yc_lead *l);               /* the one to start now, NULL none: the first that says YC_WAIT_NOW */
int yc_lead_together(const yc_lead *l);                /* how many items of it are done at once */
int yc_lead_running(const yc_lead *l);                 /* those being done; one that waits for the person is not */
bool yc_work_asks(const yc_lead *l, const yc_work *w); /* it goes no further without the person */
int yc_lead_for_person(const yc_lead *l);              /* how many do and call them from outside the list; and that it stopped by itself, one more */
int yc_lead_asked(const yc_lead *l);                   /* of them, those whose conversation waits for their answer */
bool yc_lead_rests(const yc_lead *l);                  /* nothing of it goes on by itself: neither is one being done, nor judged, nor about to start */

/* ---- workargs.c, pure ---- */
enum { YC_WC_ADD = 0, YC_WC_CHANGE, YC_WC_JUDGE, YC_WC_START, YC_WC_DROP, YC_WC_DECIDED, YC_WC_MERGE };
enum { YC_WH_TITLE = 1, YC_WH_SAID = 2, YC_WH_DONE = 4, YC_WH_BRIEF = 8, YC_WH_AFTER = 16, YC_WH_TOUCHES = 32, YC_WH_WHO = 64, YC_WH_LOOK = 128, YC_WH_PLACE = 256, YC_WH_LATER = 512,
       YC_WH_SAME = 1024 };                /* only this: what was asked is so already */
enum { YC_RUN_STOP = 1 /* nothing new starts for now */, YC_RUN_GO, YC_RUN_HAND, YC_RUN_AUTO };   /* set_work's run, 0 none */
typedef struct {
    int kind;                          /* YC_WC_* */
    int64_t id;                        /* the item; 0: one added, or a decision about no item; START: or -1 - the number of one added in this call
                                        * (yc_changes_do: all of them items' own) */
    unsigned has;                      /* YC_WH_*: what is given */
    const char *title, *said, *done, *brief;   /* in the arguments (valid as long as they are) */
    int64_t project;                   /* ADD: where it is done */
    int64_t after[YC_WORK_AFTER];      /* an item's id, or -1 - the number of one added in this call */
    int nafter;
    char *touches, *who;               /* malloc'd; NULL: given as nothing */
    bool look, pass, later;            /* later: put off by the person; false, not any more */
    int place;
    bool found;                        /* said: these are the person's words, in this message */
    int64_t in_thread;
    int in_seq;
    const char *why, *what, *undo;     /* JUDGE: why is what is wrong, or (pass) what to keep in mind; DROP: why; DECIDED: all three */
    bool another;                      /* JUDGE: returned once too often: another conversation takes it over */
} yc_change;

typedef struct {
    const yc_lead *lead;
    bool only_add;                     /* a conversation that does not keep the list: it may add */
    bool person_spoke;                 /* the person's message is what this turn answers */
    bool person;                       /* it is the person who changes the list: what they say is theirs, and theirs to decide */
    void *u;
    int (*over)(void *u, int64_t id);                         /* the state of one that is not among the unfinished; -1 none such */
    bool (*said)(void *u, const char *words, int64_t *thread, int *seq);   /* the person wrote these words: in which message */
    int64_t (*where)(void *u, yyjson_val *item, char **no);   /* the project "project" names (none: the list's own); 0 and why not */
    char *(*who)(void *u, const char *name, char **no);       /* a role or agent as yc_work's who; NULL and why not */
} yc_change_ask;

const char *yc_work_stays(const yc_work *w);   /* only the person has it go on: why, in a line for an agent. NULL: not so */
typedef struct { yc_change c[YC_WORK_CHANGES]; int n, run; const char *then; } yc_changes;   /* run: YC_RUN_*, before the others; then: of those it merges (yc_work's) */
/* set_work's arguments: all of it can be done as the list is, or false and every mistake, a line each, in *no */
bool yc_changes_read(yyjson_val *args, const yc_change_ask *ask, yc_changes *out, yb_buf *no);
void yc_changes_free(yc_changes *c);

/* ---- workstep.c, pure: every change of a list that is kept; what it touched is marked `changed` ---- */
enum {                                 /* what happens to an item */
    YC_WE_YES = 1,                     /* an idea: the person wants it */
    YC_WE_GO,                          /* the person starts it (an idea, one put off: and wants it) */
    YC_WE_LATER, YC_WE_READY,          /* put off (also one that WAITs for their word); not any more, and one of those begins */
    YC_WE_OPEN,                        /* the program starts it: only the one that waits for nothing (YC_WAIT_NOW) */
    YC_WE_HELD,                        /* it could not yet: its setup is not agreed to (command) */
    YC_WE_OPENED,                      /* its conversation is there (thread) */
    YC_WE_TURN,                        /* its conversation began a turn, whoever spoke to it */
    YC_WE_END,                         /* its turn ended as turns do */
    YC_WE_FAIL,                        /* it ended in an error, or was never begun (report: why) */
    YC_WE_HALT,                        /* the person stopped it */
    YC_WE_TAKE, YC_WE_GIVE, YC_WE_GIVE_BUSY,   /* its conversation is the person's; the program's again, with its turn ended; in the middle of one */
    YC_WE_PASS, YC_WE_RETURN,          /* judged; returned also when it was finished, merged or not, and does not hold after all */
    YC_WE_AGAIN,                       /* stuck, stopped by the person, or its conversation gone: from the start, with another one in the same worktree */
    YC_WE_LOOKED,                      /* the person looked at it */
    YC_WE_MERGED,                      /* it is in the main branch */
    YC_WE_DROP,
    YC_WE_LOST,                        /* its conversation was deleted (report: that) */
    YC_WE_REDO,                        /* the app went while it was being started: nothing came of it */
    YC_WE_HANDED,                      /* a conversation of the person's is this item (thread): it is being done by that one */
    YC_WE_TOLD,                        /* the one that does one handed over has been told so (YC_WORKF_TELL: until then the end of a turn is not its end) */
    YC_WE_URGE,                        /* its turn ended with files changed and nothing committed: it is told to commit (YC_WORKF_URGED) before anyone is asked
                                        * to judge it. Once: not one that was back like that, or was told so since it was last back */
    YC_WE_NUDGE,                       /* it is the main conversation's to decide, and that has long been at rest and said nothing of it: it is told once more */
    YC_WE_SILENT,                      /* ... nor did it then, or it reads nothing: the person's to decide. Both until it stands otherwise: then it is asked anew */
    YC_WE_MORE,                        /* the person has more to say of one that is finished, merged or not: whoever did it goes on with it; that one gone: another does */
    YC_WE_WAIT,                        /* handed over, and the person had told it to wait: it does not begin until they say so (READY; a word of theirs to it, by which it judges itself) */
    YC_WE_LAND,                        /* it is to be merged: the person says so (then they have looked at it), or the list goes by itself; asked once more after it was not */
    YC_WE_UNLAND,                      /* ... not any more: they said something else to it */
    YC_WE_CATCH,                       /* the main branch was brought into its worktree: its conversation is told, and asked */
    YC_WE_HOLDS,                       /* ... and says that it still holds: to be merged, nobody judges it again */
    YC_WES
};
bool yc_work_on(yc_lead *l, yc_work *w, int event);    /* false: not to an item as this one is; nothing changed */
yc_work *yc_lead_add(yc_lead *l, int64_t id);          /* a new idea at the end; NULL when the list is full */
/* a conversation of the person's, handed over: an item from now on. stays: that one goes on with it (it works in a worktree of its own, or there are none);
 * not: another one takes it over from it (was), started when there is room. NULL when the list is full */
yc_work *yc_lead_hand(yc_lead *l, int64_t id, int64_t thread, bool stays);
void yc_lead_ask_anew(yc_lead *l);                     /* another main conversation: what the one before it said nothing of is asked of this one */
/* how it goes on from now on: by that mode; stopped, or not any more. What had been told to start and has not is not, any more, where nothing starts by itself. false: so it was */
bool yc_lead_go_by(yc_lead *l, int mode);
bool yc_lead_pause(yc_lead *l, bool stop);
void yc_work_name(yc_work *w, const char *title);      /* its title: a line, at most YC_WORK_TITLE bytes */
void yc_lead_places(yc_lead *l);                       /* the places grow along the list: those that did not are given anew */
void yc_lead_sweep(yc_lead *l);                        /* those that are over, freed (once written) */
void yc_lead_free(yc_lead *l);
void yc_work_free(yc_work *w);                         /* (one that is in no list) */
/* what was read, done: ids are given to the added from *last on, and stand in the changes after it. What it asks for besides
 * (a conversation told, one stopped, one started) is the caller's, and so is to sweep */
void yc_changes_do(yc_lead *l, yc_changes *c, int64_t *last, int64_t now);

/* ---- workjson.c, pure: the columns of an item's row that are JSON ---- */
enum { YC_WJ_SAID = 0, YC_WJ_WAITS /* after, gone */, YC_WJ_RESULT /* report, watch, files */, YC_WJ_GIT /* branch, tree, base, was */, YC_WJS };
/* A conversation's plan (what the driver reports: [{"content", "status"}]) as yc_work.steps, NULL there is nothing in it: the first YC_WORK_STEPS, each on a line,
 * at most YC_WORK_STEP bytes of it. How far that is: false none; now: the words of the one that goes on, else of the first that is left (NULL none is) */
#define YC_WORK_STEPS 30
#define YC_WORK_STEP 160
enum { YC_STEP_DONE = '+', YC_STEP_NOW = '>', YC_STEP_NEXT = '-' };
char *yc_work_steps(const char *plan);
bool yc_work_step_at(const char *steps, int *done, int *of, const char **now, size_t *n);

char *yc_work_json(const yc_work *w, int part);        /* malloc'd; NULL nothing there */
void yc_work_from_json(yc_work *w, int part, const char *json);   /* what the part has in w, replaced (NULL, not JSON: nothing there) */
char *yc_lead_json(const yc_lead *l);                  /* leads.opts: together, who, stuck. malloc'd; NULL nothing there */
void yc_lead_from_json(yc_lead *l, const char *json);
/* as the clients get it (RK_LEAD, RK_WORK, RK_LEADDONE: proto/msg.h), into o; w is to outlive the document's writing. whole: its texts too */
void yc_work_show(yyjson_mut_doc *d, yyjson_mut_val *o, const yc_work *w, bool whole);

/* ---- leadtext.c, pure: what agents are told, in English, all malloc'd ---- */
#define YC_LEAD_TEXT (8u << 10)        /* the list as text: past it the titles are cut, then the last ones left out, said so */
#define YC_LEAD_BACK (6u << 10)        /* one that is back: its own account is what is cut */
#define YC_LEAD_ACCOUNT (3u << 10)     /* ... at least this much of it is there */
#define YC_LEAD_DIFF (8u << 10)        /* ... and its change besides: the files there is no room for are named, not cut */
#define YC_LEAD_FILES 40               /* files named in it; the rest counted */
typedef struct {
    bool keeper;                       /* the reader keeps the list: "you" */
    void *u;
    const char *(*project)(void *u, int64_t id);   /* its name; NULL: all of the list is one project's, not said */
    char *(*words)(const char *said);  /* what the core says of an error (YC_T), in an agent's words, malloc'd; NULL: as it is */
} yc_lead_view;
/* what the main conversation is told with its session's start; group: the list is a project group's; can_look: it has look_into */
char *yc_lead_role_text(bool group, bool can_look);
char *yc_lead_text(const yc_lead *l, const yc_lead_view *v);                    /* the list */
char *yc_work_text(const yc_lead *l, const yc_work *w, const yc_lead_view *v);  /* one of it, whole but for what is very long */
char *yc_lead_over_text(yc_work *const *w, int n, const yc_lead_view *v);       /* those that are over, as they come */
/* what of the list is other than it was, both as yc_lead_text has them: how it goes on (its first line); the lines that are new or another; those that are gone
 * (state: what became of one, YC_WORK_*; one still unfinished was only left out); the order, when that is another. NULL nothing */
char *yc_lead_news(const char *was, const char *now, int (*state)(void *u, int64_t id), void *u);
typedef struct {
    const char *project;               /* a project group's: the member's name; NULL */
    const char *intro;                 /* what the project is, as ycode has it; NULL */
    const char *before;                /* those it builds on, merged (yc_work_before of each); NULL */
    bool git, driver;                  /* in a worktree of its own; it has a main conversation to ask (tell_driver) */
    int64_t was;                       /* the conversation that did it before this one, 0 none */
    bool here;                         /* ... in this same worktree */
    const char *why;                   /* ... and why it did not finish; NULL */
    /* a conversation of the person's, handed over in the middle of it */
    bool same;                         /* this is that one: it goes on with it */
    bool theirs;                       /* was is that one (0: it is deleted), and this one takes it over; git, not here: it worked in the project's folder ... */
    const char *gone;                  /* ... or in a worktree that is not there any more: its branch, "" not known */
    const char *told;                  /* ... what was said and done in it (yc_handoff_told); NULL it is not known */
    const char *left;                  /* ... what is not committed there, and so not here, a path a line; NULL nothing it may have had a part in */
    int nleft;                         /* how many of them in all */
    const char *wrong;                 /* what was still wrong when it was returned once too often, and this one takes it over; NULL not that */
} yc_order;
char *yc_work_order(const yc_work *w, const yc_order *o);   /* the message its conversation starts with */
/* for the system prompt of a conversation begun for it: which language the person reads, by their words. NULL those do not say (its order asks for "the
 * language of the person's words" then) */
char *yc_work_reads(const yc_work *w);
char *yc_work_before(const yc_work *done);                  /* one that is merged, to those that build on it */
/* to its conversation, in the middle of it or after: what is wrong with what it did, or how to go on (wrong; NULL nothing), and what of its item is
 * other than it was told (untold, told); person: they say it themselves */
char *yc_work_word(const yc_work *w, const char *wrong, bool person);
char *yc_work_begin(const yc_work *w);                      /* to its conversation, that waited for the person's word: they say that it begins; and what is untold */
/* what it wrote says that it waits for the person's word, as its order has it say that: what for (it stands in said); NULL it does not, or for nothing */
const char *yc_work_awaits(const char *said);
/* to its conversation: nothing of it is committed (w->files: what is changed). left: those that ycode does not commit by itself, and why; why: git's words when
 * it could not; NULL */
char *yc_work_urge(const yc_work *w, const char *left, const char *why);
/* to its conversation: it is to be merged, and the main branch had moved: what came in with that */
typedef struct {
    int commits, nboth, nconflicts;    /* how many commits; files that both changed; those of them in conflict */
    const char *log;                   /* the commits, "<name> <title>" a line; NULL none: the worktree's branch is otherwise than when it was last back, whoever did it */
    const char *both, *conflicts;      /* paths, a line each, the first of them; NULL none */
} yc_moved;
char *yc_work_moved(const yc_work *w, const yc_moved *m);
const char *yc_work_unready(const char *said);              /* its account says that it is not to be merged as it is: why (it stands in said); NULL it does not */
/* its account when it was told that in between: what it wrote before, and after; at most YC_WORK_REPORT bytes. malloc'd; NULL neither */
char *yc_work_account(const char *first, const char *then);
typedef struct {
    const char *project, *facts;       /* facts: its model, context, time (yc_thread_facts); NULL */
    const char *why;                   /* stuck: its report in an agent's words; NULL: as it is */
    const char *said;                  /* what the person said to its conversation itself, NULL */
    int dirty, ahead;                  /* files not committed, commits; -1 not known */
    const char *left, *cannot;         /* of its files, those that ycode did not commit by itself, and why; what git said when it could not. NULL */
    int nleft, before;                 /* how many of those; and of others, not committed either, that were so before the item was begun */
    bool moved;                        /* it had passed, and the main branch was brought in to merge it: its conversation says that it is not ready, or did not settle the conflicts */
    bool hooks;                        /* ycode committed it, and the repository's hooks did not look at that */
    int files;                         /* files changed in all, where w->files has not all of them; 0: it has */
    const char *change;                /* what would be merged (yc_work_change), NULL not known, or none */
    const char *ran;                   /* yc_work_ran's, NULL nothing is known of it */
} yc_back;
/* to the main conversation, one that is back or stuck; where the account is in it: *at, *len (what is there of it) */
char *yc_work_back(const yc_work *w, const yc_back *b, size_t *at, size_t *len);
/* to the main conversation: these (n of them) are still its to decide, and it said nothing of them. *at, *len: where they are in it, a line each */
char *yc_lead_in_main(const yc_work *w, const char *root);   /* it is merged, and something is to follow (yc_work's then): to the main conversation; root: the folder it is in, NULL not known */
char *yc_lead_nudge(const yc_lead *l, yc_work *const *w, int n, const yc_lead_view *v, size_t *at, size_t *len);
#define YC_WORK_FILES 200              /* files yc_work.files names, and its bytes; past them they are counted */
#define YC_WORK_FILES_MAX (16u << 10)
/* yc_work.files from git's words: diff --numstat -z --no-renames, and ls-files --others -z (those it does not know yet: lines(u, path) says how many
 * lines one has). *n: how many files in all. NULL: none */
char *yc_work_files(const char *stat, size_t nstat, const char *others, size_t nothers, int (*lines)(void *u, const char *path), void *u, int *n);
char *yc_lead_path(const char *path, size_t len);   /* on one line, whatever is in it; NULL nothing */
/* what would be merged, for the one who judges it: diff is git's (n bytes; cut: there was more), between the commits base and tip, with a/ and b/ before
 * the names and no renames. A file is there whole while there is room, YC_LEAD_DIFF bytes in all; the others are named, with the command that
 * shows them. malloc'd; NULL nothing */
char *yc_work_change(const char *diff, size_t n, bool cut, const char *base, const char *tip);
/* What is not committed in a folder that a conversation had a part in; lists of paths, a NUL after each: dirty, those not committed (git's: a folder that is
 * a repository of its own is named whole); wrote, those its agent's edits went to; changed, those that changed while it was at work, by whomever. its: those
 * it wrote; maybe: the others of them that changed then. A path a line, YC_LEAD_UNSAVED of each at most; NULL none; and how many in all */
typedef struct { char *its, *maybe; int nits, nmaybe; } yc_unsaved;
void yc_work_unsaved(const char *dirty, size_t ndirty, const char *wrote, size_t nwrote, const char *changed, size_t nchanged, yc_unsaved *out);
/* ---- uncommitted.c: what an item's conversation changed and did not commit ---- */
#define YC_LEAD_TAKE_NEW 2000          /* files new to git that are committed for it, at most: more are what some tool made */
#define YC_LEAD_TAKE_SIZE (10 << 20)   /* bytes of one of them */
/* Which of a worktree's files are committed for the one that does the item, from git's words (status --porcelain=v2 -z --untracked-files=all --no-renames).
 * since: the paths that are otherwise than when the item was begun there, a NUL after each; known false: that is not known, all of them are. size: bytes
 * of a file (NULL: not asked) */
typedef struct {
    char *take;                        /* paths, a NUL after each; ntaken bytes in all, ntake of them. NULL none */
    size_t ntaken;
    int ntake;
    char *left;                        /* the item's, but not to be committed unasked: a line each, the path and why; YC_LEAD_UNSAVED at most, nleft in all */
    int nleft;
    int before;                        /* not committed, and just so when the item was begun: its setup's, the person's */
    bool merging;                      /* there are conflicts not settled: nothing is to be committed there */
} yc_picked;
void yc_work_pick(const char *status, size_t n, const char *since, size_t nsince, bool known, int64_t (*size)(void *u, const char *path), void *u, yc_picked *out);
bool yc_lead_marks(const char *text, size_t n);   /* a conflict's marks are in it, as git writes them: a line that begins with <<<<<<<, one with ======= after it, one with >>>>>>> after that */
/* Submodules that are at another commit, from git's words (diff-tree -r --raw -z, diff-index --cached --raw -z; full names): the path, what it was at ("" it was not there), what it is
 * at ("" it is not there any more; or not settled). How many, at most max */
typedef struct { const char *path; char was[65], is[65]; } yc_sub_at;   /* path: in raw */
int yc_lead_subs(const char *raw, size_t n, yc_sub_at *out, int max);
/* What .gitmodules calls the one at that path, and its address, from git's words (config -z --get-regexp, path and url): malloc'd, NULL it does not say. A name that is no folder below
 * another one ("..", one that begins at the root) is none: a repository can have anything written there */
void yc_lead_sub_named(const char *rows, size_t n, const char *path, char **name, char **url);
/* the paths (a NUL after each) that are in both lists, a line each, the first `most` of them; *n how many in all. NULL none */
char *yc_lead_in_both(const char *a, size_t na, const char *b, size_t nb, int most, int *n);
/* of rows, a NUL after each, those whose path (what stands after so many tabs) is among since: *n bytes are left of them */
void yc_work_own(char *rows, size_t *n, int tabs, const char *since, size_t nsince);
/* the message at the end of what it wrote ("Commit message:", then the message), at most YC_WORK_MESSAGE bytes; NULL there is none. *account: the rest of
 * it, NULL nothing. Both malloc'd */
char *yc_work_message(const char *said, char **account);
/* s, n bytes of it, as text that can be kept and shown: at most max bytes, what is no UTF-8 a question mark, a NUL its end. malloc'd; NULL: nothing is left */
char *yc_lead_clean(const char *s, size_t n, size_t max);
#endif
