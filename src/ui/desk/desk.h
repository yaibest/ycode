/* The remote desktop in the window (plan 19 D4b, docs/design/remote/desktop.md): libyremote's control page, its
 * sidebar row, the grants from the current environment's core (deskui.c). */
#ifndef YC_UI_DESK_H
#define YC_UI_DESK_H

#include <cui/cui.h>
#include <cui/cui_app.h>
#include <ykit/split.h>
#include <ykit/stack.h>
#include "proto/msg.h"

void ui_desk_init(cui_app *app);           /* main.c, once the window is made */
void ui_desk_quit(void);                   /* every session ended */
bool ui_desk_key(int code, bool down, int mods);   /* main.c's key hook: true taken (the picture has the keys) */
void ui_desk_frame_begin(void);            /* each frame before the window: the environment changed, RK_DESK read */
void ui_desk_frame_end(cui_ctx *ui);       /* ... after it: sessions closed, the clipboard, the keys' grab */
void ui_desk_event(const yc_msg *m);       /* model.c: EV_DESK */
bool ui_desk_shown(void);                  /* the page covers the main content */
void ui_desk_toggle(void);                 /* the shortcut, the command palette */
void ui_desk_leave(void);                  /* something of the main content picked (a thread, a file): the page put away, its session kept */
bool ui_desk_can_toggle(void);             /* it would do something: a session, or an environment to open one of */
int ui_desk_count(void);
int ui_desk_viewers(void);                 /* this computer's desktop viewed now (the current environment this one): by how many */
void ui_desk_viewers_menu(cui_ctx *ui, const char *id, cui_rect anchor);   /* the status bar item's menu: who, disconnect all */
bool ui_desk_test_ready(void);             /* self tests: the row shows and the desk may be opened */
cui_rect ui_desk_test_area(void);          /* ... the page as last laid out */
int ui_desk_test_live(void);               /* ... the session in front live: its pictures shown, 0 none */
/* the layout's parts (ui/layout/presets.c) */
void ui_desk_list(cui_ctx *ui);
void ui_desk_split(cui_ctx *ui, kit_split_opts *o);
void ui_desk_page(cui_ctx *ui);

#endif
