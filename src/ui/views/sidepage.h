/* A page with a panel beside its conversation: the bot page (botpage.c), the page of a project's list of work (leadpanel.c). Where
 * the panel is and how it opens is here once: wide enough for both, the conversation gets narrower as the panel grows, and the edge between them is dragged for its width; narrower than
 * UI_SIDE_NARROW, the open panel comes over the conversation, and the page is come to with it put away. C's workbench (files, tabs,
 * changes, the terminal) takes the same place: with that open the panel is not shown, and the workbench closed there leaves the
 * place empty (closing is closing). A view keeps one ui_side for its page. */
#ifndef YC_SIDEPAGE_H
#define YC_SIDEPAGE_H

#include <cui/cui.h>
#include <stdbool.h>
#include <stdint.h>

#define UI_SIDE_PANEL_W 340.0f   /* the panel beside the conversation, until its edge is dragged */
#define UI_SIDE_PANEL_MIN 280.0f
#define UI_SIDE_CONV_MIN 440.0f  /* the conversation's least (the composer's row of pickers; threadpage.c's PAGE_MIN) */
#define UI_SIDE_NARROW (UI_SIDE_CONV_MIN + UI_SIDE_PANEL_W + 1)   /* narrower: the open panel covers the conversation */

typedef struct {
    bool shut;               /* the panel closed (it opens with the page, unless it would cover the conversation) */
    bool fresh;              /* the page is come to: its panel's first state from the width */
    bool want;               /* ... with its panel, whatever the width */
    bool covering;           /* the panel covers the conversation now */
    bool bench_was;          /* the workbench was open the last frame drawn */
    int64_t of;              /* whose page was drawn last: another one (or the same come back to) is fresh */
    uint64_t frame;          /* ... and in which frame */
    float conv_w;            /* the conversation's width this frame (its header leaves out what has no room) */
    float panel_w;           /* the panel's, laid out */
    int moving;              /* self test: frames the panel was on its way (opening or closing) */
    char drew;               /* self test: 'p' the conversation and the panel beside it, 'c' the panel covering it, 'o' the conversation only */
} ui_side;

typedef void (*ui_side_part)(cui_ctx *ui, void *user);

bool ui_side_open(const ui_side *s);                             /* the panel is shown (not the workbench in its place) */
void ui_side_show(ui_side *s);                                   /* ... from now on, the workbench closed for it */
void ui_side_toggle(ui_side *s);
void ui_side_picked(ui_side *s);                                 /* something of the conversation was gone to from the panel: put away where it covers that */
bool ui_side_come(cui_ctx *ui, ui_side *s, int64_t of);          /* each frame, before ui_side_page: true when another's page than the last is come to */
/* width: the panel's as dragged, 0 the default (M's, kept with the window) */
void ui_side_page(cui_ctx *ui, ui_side *s, const char *id, float *width, ui_side_part conversation, ui_side_part panel, void *user);

#endif
