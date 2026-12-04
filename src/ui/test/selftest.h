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
void selftest_raised(const char *args);            /* main.c: EV_RAISE came (a second launch), with its arguments */
char *selftest_pick_allow(const char *options_json);   /* a permission request's option that allows once (malloc'd) */
#endif
