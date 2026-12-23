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
void ui_chat_agent_meta(char *out, size_t cap, int secs, int tokens);   /* "3:14 · 40k tokens"; -1 not known */

/* a conversation's row in a list: its role's or agent's mark, its title, how it does and when it last worked */
typedef struct {
    char title[160], what[96], agent[48];
    ui_role role;
    int status;
    bool selected, hovered, waiting;
    bool folder, server, dim;    /* a folder's (a server's) icon in the mark's place; the title dim (nothing to go to) */
} ui_list_row;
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

/* views/ownsrv.c: those that did something on a server (OT8), for ownrow.c */
bool ui_ownsrv_is(int tool);
void ui_ownsrv_phrase(const ui_item *it, const yc_own *o, bool running, bool bad, kit_tool_row *rp);
bool ui_ownsrv_goes(const ui_thread *t, const yc_own *o, const char **tip);   /* a click on its row goes somewhere: where, for the tooltip */
void ui_ownsrv_go(const ui_thread *t, const yc_own *o);
int ui_ownsrv_buttons(const yc_own *o);                      /* how many at a hovered row's end */
void ui_ownsrv_buttons_draw(cui_ctx *ui, const yc_own *o);
void ui_ownsrv_links(cui_ctx *ui, const yc_own *o);          /* the same under an opened row */
void ui_ownsrv_host_row(cui_ctx *ui, const yc_own *o, int k);

/* views/ownbot.c: a bot's own tools (OT9), for ownrow.c */
bool ui_ownbot_is(int tool);
void ui_ownbot_phrase(const ui_item *it, const yc_own *o, bool running, bool bad, kit_tool_row *rp);
bool ui_ownbot_goes(const ui_thread *t, const yc_own *o, const char **tip);
void ui_ownbot_go(const ui_thread *t, const yc_own *o);
bool ui_ownbot_carded(const ui_thread *t, const yc_own *o);  /* it is the card of what it made or asked */
void ui_ownbot_card(cui_ctx *ui, ui_thread *t, ui_item *it, const yc_own *o, kit_tool_row *rp);

/* views/ownask.c: the request to call one of them (plan 25 OT10) */
const char *ui_own_ask_kind(const ui_thread *t, int *icon);   /* the card's first line; NULL: the request is not one */
void ui_own_ask_body(cui_ctx *ui, ui_thread *t);              /* each argument, a row or a block */
bool ui_own_ask_title(int64_t thread, const ui_item *it, char *out, size_t cap);   /* a request's own item in short: "Write to another conversation: X" */
float ui_own_height(const ui_item *it, int n);   /* a card's height before it is measured (n > 1: one for n); 0 not a card */
#endif
