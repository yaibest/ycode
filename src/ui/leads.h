/* The projects' lists of work in the window (plan 30, docs/design/lead/worklist.md). What each is at, in short (EV_LEAD: what the
 * sidebar, the Dock and the notifications go by); a list, those that are over, its record and one item whole, as the views read
 * them (RK_LEAD, RK_LEADDONE, RK_LEADLOG, RK_WORK: read once a version, their texts the document's); the person's commands
 * (CMD_LEAD, CMD_WORK) and what became of them (EV_LEAD_DONE). The views: views/leadpanel.c and those it names. */
#ifndef YC_UI_LEADS_H
#define YC_UI_LEADS_H

#include "client/res.h"
#include "proto/msg.h"
#include <stdbool.h>
#include <stdint.h>

/* ---- each in short ---- */
typedef struct {
    int64_t project, keeper;     /* its main conversation, 0 none: then it goes by hand, whatever its mode is */
    int mode, pause;             /* YC_LEAD_HAND ..., YC_LEAD_GOES ... */
    bool rests;                  /* nobody but the person can have anything of it go on */
    int doing, yours, asked, look, left;   /* being done; no further without the person (asked: of them those that wait in their own conversation, which counts them too); to look at; not over */
    int64_t since, call;         /* the one that came to wait for them last, by no doing of theirs: when (0 there is none), which (0 the list itself, that stopped) */
    int why;                     /* ... YC_WAIT_* */
    char title[204];
    struct { bool any, rests, posted; int64_t since, call; } told;   /* view.c: what the person was notified of; any: false until it is first seen (nothing of what it is at then is news) */
} ui_lead;

ui_lead *ui_lead_of(int64_t project);             /* NULL: it has no list. Not kept past the frame (an event may move them) */
ui_lead *ui_lead_kept_by(int64_t thread);         /* the one that conversation keeps, NULL none */
ui_lead *ui_lead_at(int i);                       /* the i-th; NULL past the last */
bool ui_lead_by_hand(const ui_lead *l);           /* nothing begins but what the person starts (stopped: not for now) */
int ui_lead_waiting(const ui_lead *l);            /* what waits for the person, but for what its conversations count themselves (NULL: 0) */
int ui_leads_waiting(void);                       /* ... in all of them */
bool ui_lead_calls(const ui_lead *l, char *out, size_t cap);   /* what waits for them there, in words ("Stopped: <title>"); false: nothing does */
void ui_lead_take(const yc_msg *m);               /* EV_LEAD */
void ui_lead_done(const yc_msg *m);               /* EV_LEAD_DONE */
void ui_lead_gone(int64_t project);               /* EV_PROJECT_GONE */

/* ---- as the views read them ---- */
#define UI_WORKS_MAX 100         /* unfinished ones of a list: the core's most */
#define UI_WORK_AFTER 16         /* others one waits for: the core's most */
#define UI_LEAD_WEEKS 8          /* the core's */
#define UI_WORK_SAIDS 8          /* the core's */
typedef struct { bool set; const char *role, *agent, *model, *level, *mode; } ui_work_who;   /* who does it; "" as that one starts */
typedef struct {                 /* a text: "" none */
    int64_t id, project, thread, was, tokens, created, started, ended, asked, gone, item;
    int state, source, flags, fails, backs, whom, why, nafter;   /* YC_WORK_*, YC_WORKF_*; whom it waits for and what for: YC_FOR_*, YC_WAIT_* (item: which one) */
    int64_t after[UI_WORK_AFTER];
    const char *title, *gone_title, *command, *report;
    int land;                    /* why it could not be merged (YC_LAND_*), 0 nothing is known to be in the way */
    const char *unmerged;        /* ... in words (yc_tr_core_rot) */
    int steps, at;               /* its conversation's plan, as RK_LEAD has it: how many steps (0 it made none), how many are done; the one it is at */
    const char *step;
    ui_work_who who;
} ui_work;
typedef struct {                 /* RK_LEAD */
    void *doc;
    bool made, lands;            /* made false: the project has no list yet (nothing below); lands: what passed is merged without being asked for */
    int64_t keeper, tokens;      /* tokens, done: today's */
    int mode, pause, together, done, more, n;   /* more: last ones left out */
    ui_work_who who;             /* who does its items, but for what is said of one */
    ui_work *works;
} ui_lead_list;
typedef struct { void *doc; int total, n; ui_work *works; } ui_lead_over;   /* RK_LEADDONE, a page */
typedef struct { int64_t id, at, n, work; int kind, whose; const char *text, *title, *what, *reason, *undo; } ui_lead_note;   /* YC_WL_*, YC_BY_*; the last three: DECIDED's, what, why, how it is undone */
typedef struct { int64_t from, tokens, lead_tokens, waited; int done, said, returned; } ui_lead_week;
typedef struct { void *doc; int total, decided, n, nweeks; ui_lead_note *rows; ui_lead_week weeks[UI_LEAD_WEEKS]; } ui_lead_log;   /* RK_LEADLOG, a page; decided: YC_WL_DECIDED in all */
typedef struct {                 /* RK_WORK */
    void *doc;
    ui_work w;                   /* its report whole; id 0: there is none of that number */
    int64_t list;                /* the project whose list it is on */
    const char *steps;           /* that plan, a step a line: '+' done, '>' it is at it, '-' to come, then its words */
    const char *done, *brief, *touches, *watch, *files, *branch, *tree, *base;
    int64_t on[UI_WORK_AFTER];
    struct { const char *text; int64_t thread; int seq; } said[UI_WORK_SAIDS];
    int non, nsaid, nlog;
    ui_lead_note *log;           /* the first first */
} ui_work_whole;

/* Used this frame; NULL not here yet (*r, when asked for: the resource, for ui_res_wait). Good until the frame's end, no longer */
const ui_lead_list *ui_lead_list_use(int64_t project, const ui_res **r);
const ui_lead_over *ui_lead_over_use(int64_t project, const char *find, int page, const ui_res **r);   /* find: in their titles, NULL all */
const ui_lead_log *ui_lead_log_use(int64_t project, bool decided, int page, const ui_res **r);
const ui_work_whole *ui_work_use(int64_t item, const ui_res **r);
const ui_work *ui_work_in(const ui_lead_list *l, int64_t item);   /* NULL: not among the unfinished */
void ui_lead_kinds(void);        /* model_res_kinds: how they are read */

/* ---- the person's commands: the number its answer comes with. json, text: copied ---- */
int ui_lead_send(int64_t project, int what, int64_t thread, int n, const char *json);   /* YC_LEADCMD_*; n: MODE's, PAUSE's */
int ui_work_send(int64_t project, int what, int64_t item, const char *text);            /* YC_WORKCMD_*, but for HAND */
int ui_work_merge(int64_t project, int64_t item, bool anyway);                            /* into the main branch; anyway: while something is at work there, or it is at another branch */
int ui_work_hand(int64_t project, int64_t thread, int sure);                             /* YC_WORKCMD_HAND; sure: YC_HAND_* */
/* a change of the list, in set_work's words */
int ui_work_add(int64_t project, int64_t in, const char *text, const char *brief, int64_t after, bool first);   /* in: a group's member, 0 the list's own; its title is what they wrote; before all others: first */
int ui_work_start(int64_t project, int64_t item);
int ui_work_drop(int64_t project, int64_t item);
int ui_work_place(int64_t project, int64_t item, int place);
int ui_work_anyway(int64_t project, int64_t item);                                       /* what it waited for will not be there: done all the same */
int ui_work_judge(int64_t project, int64_t item, bool pass, const char *wrong);
int ui_work_who_set(int64_t project, int64_t item, const char *who);                     /* who: a role's or an agent's id, or an object's JSON (with a model and the like) */
bool ui_lead_answered(int seq, int *why, int64_t *item);   /* its answer has come (the last few are kept), or will not come any more: that is said to the person, and it counts as refused. Asked until it is true, no longer */
/* something was asked for that item (0: of the list itself, -1: one added) and the list does not show it yet: the seconds its buttons wait for that, two at most; 0 none */
double ui_work_sent(int64_t project, int64_t item);

#endif
