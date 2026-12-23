/* The terminals: libghostty-vt emulators, a root's by slot (a project's folder or a worktree, shared
 * by its threads; the terminal panel's tabs,
 * termpanel.c), each drawn on a CUI canvas in the theme's colors. The shells run on the core
 * thread (core/term/termhost.c, core/pty.c); bytes cross as EV_TERM_DATA / CMD_TERM_INPUT messages
 * with the slot in i3. */
#ifndef YC_TERM_H
#define YC_TERM_H

#include <cui/cui.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void term_install(cui_ctx *ui);                           /* once, before the first frame */
void term_feed(int64_t root, int slot, int gen, uint64_t at, const char *data, size_t len);   /* gen: the event's seq; at its offset */
void term_reattach_all(void);                          /* the link back: running emulators open again from what they hold */
void term_test_size(int64_t root, int slot, int *cols, int *rows, unsigned long *claims);   /* the grid, focus claims (the self test) */
const char *term_test_tail(int64_t root, int slot);   /* the last bytes fed (the self test) */
/* why: EV_TERM_EXIT s1 (it never ran), NULL none; closed: its i2 (a window closed it, or its folder went: the tab goes) */
void term_exited(int64_t root, int slot, int gen, int status, const char *why, bool closed, int ssh);   /* ssh: a server's, its ver (YC_SSH_*) */
const char *term_test_exit_why(int64_t root, int slot);   /* the self test: that reason as the core sent it, "" none */
void term_forget(int64_t root, int slot);                 /* -1: every one (the folder is gone) */
void term_close(int64_t root, int slot);                /* a tab closed: its shell ends */
void term_frame_begin(void);                            /* frees the terminals closed last frame (their canvases painted) */
void term_view(cui_ctx *ui, int64_t root, int slot, float height);   /* the terminal itself, `height` high */
bool term_is_running(int64_t root, int slot);
/* What its program said about itself: its title (OSC 0 / 2; "" none, or a run configuration's), a bell rung or a
 * notification sent (OSC 9 / 777) while nobody looked, until it has the keyboard again. Notifications go to the system
 * (ui_notify_terminal) when PREF_TERM_NOTIFY is on and nobody looks at it. */
const char *term_title(int64_t root, int slot);
bool term_bell(int64_t root, int slot);
void term_test_effects(int64_t root, int slot, unsigned long *titles, unsigned long *bells, unsigned long *notes);   /* counts so far */
bool term_has_exited(int64_t root, int slot);
int term_image_count(int64_t root, int slot);   /* Kitty images shown last frame (for the self test) */
uint64_t term_fed(int64_t root, int slot);       /* output bytes the emulator took (for the self test) */
void term_set_command(int64_t root, int slot, const char *name, const char *command, const char *cwd, const char *env);   /* runs that, not the shell; name: the configuration's */
void term_set_at(int64_t root, int slot, int64_t at);   /* its shell starts in another root's folder (plan 25: an attached worktree) */
void term_set_server(int64_t root, int slot, const char *id);   /* ssh to that server, not the shell (plan 22) */
void term_stop(int64_t root, int slot);                 /* ends its program; the output stays */
void term_focus(int64_t root, int slot);
bool term_has_focus(int64_t root, int slot);
/* self test: the selection */
bool term_test_find(int64_t root, int slot, const char *needle, int *col, int *row);   /* in view, as last drawn */
bool term_test_cell_point(int64_t root, int slot, float col, int row, float *x, float *y);   /* a cell (col may be fractional) in the window */
char *term_test_selected(int64_t root, int slot);   /* the selected text (malloc'd), NULL none */
int term_test_rows(int64_t root, int slot);
void term_test_paste(int64_t root, int slot, const char *text);   /* pasted as from the clipboard, the clipboard not touched */
unsigned long term_test_mouse_sent(int64_t root, int slot);   /* pointer presses, releases and moves sent to its program (mouse tracking) */
unsigned long term_test_wheel_sent(int64_t root, int slot);   /* wheel steps sent to its program (mouse tracking or alternate scroll) */
void term_test_drawn(int64_t root, int slot, int *cursor_cells, int *preedit_cols);   /* the cursor's cells (2 on a wide character) and an input method's composition, last painted */
void term_test_dump(int64_t root, int slot, const char *tag);   /* its rows in view, to stderr */
void term_test_restart(int64_t root, int slot);   /* its ended row's button */
int term_test_ssh_why(int64_t root, int slot);
int term_exit_status(int64_t root, int slot);           /* the exit status once it ended, else -1 */              /* had the keyboard last frame */                /* focus the terminal on its next frame */

#endif
