/* What the conversation's files share (views/chat.c, views/ownrow.c): which rows are open, a tool row's opened body, a
 * conversation's row in a list, the conversation beside this one. Of chat.c unless said. */
#ifndef YC_UI_CHAT_INTERNAL_H
#define YC_UI_CHAT_INTERNAL_H
#include "ui/ui_internal.h"
#include "client/owntool.h"
#include <ykit/toolrow.h>

int64_t ui_chat_item_key(const ui_thread *t, const ui_item *it);
bool ui_chat_item_open(int64_t key, bool fallback);
void ui_chat_item_toggle(int64_t key, bool was, double now);
float ui_chat_chevron(cui_ctx *ui, int64_t key, bool open);   /* its angle now, the next frame asked for while it turns */
bool ui_chat_tools_open(void);   /* self test: every tool row open */
void ui_chat_tool_body(cui_ctx *ui, ui_thread *t, ui_item *it);   /* a tool's arguments and output, as an opened row has them */
void ui_chat_tool_output(cui_ctx *ui, ui_thread *t, ui_item *it);   /* its output alone */
void ui_chat_agent_meta(char *out, size_t cap, int secs, int tokens);   /* "3:14 · 40k tokens"; -1 not known */

/* a conversation's row in a list: its role's or agent's mark, its title, how it does and when it last worked */
typedef struct {
    char title[160], what[96], agent[48];
    ui_role role;
    int status;
    bool selected, hovered, waiting;
    bool folder, server, dim;    /* a folder's (a server's) icon in the mark's place; the title dim (nothing to go to) */
    int level;       /* under a group's head: how deep (kit_level_x); 0 in a tool's row or a card */
} ui_list_row;
#define UI_UNDER_ROW (KIT_LEVEL_PAD(0) + KIT_LEVEL_ICON)   /* what a tool's row opens (words, code) is under the row's words; rows of its own are a level in (KIT_CHILD_INDENT) */
void ui_list_row_of(ui_list_row *r, const ui_thread *x);   /* filled from a thread */
cui_canvas_result ui_list_row_draw(cui_ctx *ui, const char *id, ui_list_row *r);   /* KIT_TREE_ROW high, a hand over it */

/* the conversation beside this one (sub_panel): the thread whose panel it is -- t's own, or, for a row inside a panel, the
 * one the panel belongs to: a click there changes what the panel shows */
ui_thread *ui_chat_host(ui_thread *t);
void ui_chat_beside(ui_thread *t, int64_t id);   /* shown there; the one shown already: closed */

/* views/ownrow.c: ycode's own tools (plan 25) */
bool ui_own_phrase(const ui_thread *t, const ui_item *it, kit_tool_row *rp);   /* the row's words, mark and right end; false: not one it has words for */
bool ui_own_row(cui_ctx *ui, ui_thread *t, ui_item *it);           /* drawn; false: as any tool's */
#define UI_SENT_APART 3   /* threads sent out one after another: this many a card each, more in one */
void ui_own_sent_many(cui_ctx *ui, ui_thread *t, int head, int n);   /* items[head..head+n), all start_thread's */
void ui_own_thread_row(cui_ctx *ui, ui_thread *t, int64_t id, const char *otherwise);   /* a conversation's row, clicked: beside t; otherwise: its words once it is gone */
void ui_chat_rows(cui_ctx *ui, const char *id, int n, int shown, void (*row)(cui_ctx *ui, int k, void *user), void *user);   /* rows of KIT_TREE_ROW, as high as shown of them at most, only those in view built */

/* views/ownsrv.c: those that did something on a server (OT8), for ownrow.c */
bool ui_ownsrv_goes(const ui_thread *t, const yc_own *o, const char **tip);   /* a click on its row goes somewhere: where, for the tooltip */
void ui_ownsrv_go(const ui_thread *t, const yc_own *o);
int ui_ownsrv_buttons(const yc_own *o);                      /* how many at a hovered row's end */
void ui_ownsrv_buttons_draw(cui_ctx *ui, const yc_own *o);
void ui_ownsrv_links(cui_ctx *ui, const yc_own *o);          /* the same under an opened row */
void ui_ownsrv_host_row(cui_ctx *ui, const yc_own *o, int k);

/* views/ownbot.c: a bot's own tools (OT9), for ownrow.c */
bool ui_ownbot_goes(const ui_thread *t, const yc_own *o, const char **tip);
void ui_ownbot_go(const ui_thread *t, const yc_own *o);
bool ui_ownbot_carded(const ui_thread *t, const yc_own *o);  /* it is the card of what it made or asked */
void ui_ownbot_card(cui_ctx *ui, ui_thread *t, ui_item *it, const yc_own *o, kit_tool_row *rp);

/* views/ownwork.c: what was done with the project's list of work (plan 30), for ownrow.c */
bool ui_ownwork_goes(const ui_thread *t, const yc_own *o, const char **tip);
void ui_ownwork_go(const ui_thread *t, const yc_own *o);
void ui_ownwork_rows(cui_ctx *ui, const ui_thread *t, const yc_own *o);   /* those it put there, as they are now: its card's */
float ui_ownwork_height(const ui_item *it);   /* that card's before it is measured, 0 it is a row */

/* views/ownask.c: the request to call one of them (plan 25 OT10) */
const char *ui_own_ask_kind(const ui_thread *t, int *icon);   /* the card's first line; NULL: the request is not one */
void ui_own_ask_body(cui_ctx *ui, ui_thread *t);              /* each argument, a row or a block */
bool ui_own_ask_title(int64_t thread, const ui_item *it, char *out, size_t cap);   /* a request's own item in short: "Write to another conversation: X" */
float ui_own_height(const ui_item *it, int n);   /* a card's height before it is measured (n > 1: one for n); 0 not a card */

/* how an item of a conversation is laid out (ui_item.fold), each frame before anything is: runs of tool calls (chat.c fold_tools), turns the list of
 * work woke it for (views/wokerow.c). FOLD_HIDDEN takes no room */
enum { FOLD_NONE = 0, FOLD_HEAD, FOLD_HEAD_OPEN, FOLD_HIDDEN, FOLD_MEMBER, FOLD_SENT /* threads sent out one after another: one card (UI_SENT_APART) */,
       FOLD_WOKE /* the first of such turns' message: their row, and nothing of it */, FOLD_WOKE_OPEN /* ... the row, then it */, FOLD_SEEN /* ... closed, that one is still in sight */ };

/* views/wokerow.c: the turns the list of work woke it for, one after another (docs/design/lead/lead.md LD8) */
int ui_woke_fold(ui_thread *t, int head, double now, bool *open);   /* those from there on folded: how many items, 0 none such. open: every item is laid out as ever, a level in */
void ui_woke_row(cui_ctx *ui, ui_thread *t, int head);              /* their row, from fold and the index */
int ui_woke_row_of(const ui_thread *t, int i);                      /* the closed row that item is folded into (its message's place), -1 none */
bool ui_woke_open(ui_thread *t, int i, double now);                 /* ... opened, to be folded again; false: it is in none */

const char *ui_msgcard_title(const ui_thread *t, const ui_item *it);   /* views/msgcard.c: the item of the list the first account in that message is of, as its conversation is called; "" none, or its content is not here */
#endif
