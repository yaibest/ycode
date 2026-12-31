/* YCODE_SELFTEST=<project dir> drives a real agent conversation through the UI
 * and writes screenshots to YCODE_SHOT_DIR, then quits. Use with YCODE_DATA_DIR. */
#ifndef YC_SELFTEST_H
#define YC_SELFTEST_H
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdbool.h>
bool selftest_enabled(void);
void selftest_frame(cui_ctx *ui, cui_app *app);   /* before view_frame */
void selftest_after(cui_ctx *ui, cui_app *app);   /* after the frame is presented */
void selftest_kept_back(const char *what);         /* ui_kept_back: a line in the file YCODE_HIDDEN names, where it names one, with the YCODE_SELFTEST_* this was started with */
void selftest_raised(const char *args);            /* main.c: EV_RAISE came (a second launch), with its arguments */
char *selftest_pick_allow(const char *options_json);   /* a permission request's option that allows once (malloc'd) */
void selftest_shot(const char *name);              /* a screenshot after this frame, to YCODE_SHOT_DIR/<name>.png */
/* for the self tests in files of their own (bottests.c) */
#define STILL_WAITING(not_yet, since, secs) ((not_yet) && still_waiting_((since), (secs), __LINE__, #not_yet))
bool still_waiting_(double since, double secs, int line, const char *what);   /* selftest.c, beside STILL_WAITING's words there */
void selftest_done(const char *name);              /* a scenario's variable cleared: the next one, or the self test's own steps */
bool selftest_shooting(void);                      /* a shot asked for, not taken yet */
/* bottests.c: batch 21's scenarios (BOTFULL, BOTCAP, ...): one asked for goes a step (true), false none */
bool selftest_bots(void);
/* spacetests.c: batch 23's (PROJJUMP, SPACEDOCK, ...), the same */
bool selftest_spaces(cui_ctx *ui);
/* owntests.c: batch 25's (OWNTOOLS, ...), the same */
bool selftest_own(void);
bool selftest_look(void);    /* looktests.c: batch 26's agents sent to find something out (asked by selftest_own) */
bool selftest_intro(void);   /* introtests.c: batch 26's projects' intros (the same) */
bool selftest_group(cui_ctx *ui);   /* grouptests.c: batch 26's project groups */
bool selftest_trees(void);   /* treetests.c: plan 25's worktrees (asked by selftest_own) */
bool selftest_lead(void);    /* leadtests.c: plan 30's list of work (the same) */
bool selftest_leadpanel(cui_ctx *ui);   /* leadpaneltests.c: how the person sees it */
bool selftest_lists(cui_ctx *ui);   /* listtests.c: what is in which list, and what stays put (LISTS) */
bool selftest_asks(void);    /* asktests.c: ASKS (the question before something is deleted), AUTOWHEN, PAIRS (the same) */
bool selftest_knows(void);   /* knowtests.c: BOTWAKE, KNOWSCODEX, KNOWSREAL (the same) */
char *selftest_real_options(void);                /* a real agent's thread options: the cheapest model, the lowest thinking (malloc'd) */
/* servers_test.c: YCODE_SELFTEST_SERVERS, called each frame (busy: a screenshot is waited for): 1 done, -1 failed, 0 going */
int ui_servers_selftest(bool busy);
/* rtoolstest.c: YCODE_SELFTEST_RTOOLS, the same */
int ui_rtools_selftest(cui_ctx *ui, bool busy);
/* mdlivetest.c: YCODE_SELFTEST_MDLIVE, each frame: 1 done, 0 going */
int ui_mdlive_selftest(cui_ctx *ui);
/* scenes.c: YCODE_SCENE, the website's scenes, run instead of the self test's steps */
bool ui_scene_enabled(void);
void ui_scene_frame(cui_ctx *ui, cui_app *app);
/* record.c: YCODE_RECORD, every frame written for a video (the website's) */
bool ui_record_enabled(void);
float ui_record_dt(void);                          /* the window's fixed step (cui_app_desc.fixed_dt), 0 when not recording */
void ui_record_set(bool on);                       /* a scene starts or pauses it (YCODE_RECORD_WAIT starts paused) */
long ui_record_frames(void);
void ui_record_frame_begin(cui_ctx *ui);           /* before the frame is built */
void ui_record_frame(cui_ctx *ui, cui_app *app);   /* after it is presented */
void ui_record_end(void);
#endif
