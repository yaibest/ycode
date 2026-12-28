/* What the views of a project's list of work share (docs/design/lead/lead.md LD8):
 *
 *   leadpanel.c  the page: the main conversation with the list's panel beside it, or the list alone (a project without one); the
 *                panel's header, how it goes (by hand, automatic, stopped), the field that adds one; who opens it from elsewhere
 *   leadlist.c   the list: for the person, to look at, not in the main branch, being done, next (dragged), not decided, put off, over
 *   workcards.c  what one item asks of the person, answered in its card (the list's, its own view's, the conversation's)
 *   leadbar.c    those cards in the conversation, one at a time over its message box, while the panel is not beside it
 *   workview.c   one item whole
 *   leadlog.c    the record: the weeks' numbers, what happened by day
 *   leadset.c    the list's settings
 *   leaddlg.c    the dialogs: a conversation handed over, someone else does it, what was decided for the person changed
 *
 * The data: ui/leads.h, asked for each frame; nothing of it is kept over one. */
#ifndef UI_LEAD_INTERNAL_H
#define UI_LEAD_INTERNAL_H

#include "ui/ui_internal.h"
#include "ui/leads.h"

enum { LEAD_LIST = 0, LEAD_LOG, LEAD_ITEM, LEAD_SET, LEAD_VIEWS };
#define LEAD_PAD 14.0f           /* the content's sides */
#define LEAD_WIDE 720.0f         /* the content's most, where the list is a page of its own */
#define LEAD_SAY_CAP 2000        /* bytes of what is typed in a card, in the field that adds one */

typedef struct {                 /* whose list is drawn: good for the frame */
    int64_t project;
    const ui_project *p;
    const ui_lead *l;            /* NULL: it has none yet */
    const ui_lead_list *list;    /* NULL: not here yet */
    bool whole;                  /* a page of its own: no conversation beside it */
    bool hand;                   /* nothing begins but what the person starts */
    bool group;                  /* a project group's: an item names its member */
} lead_view;

/* leadpanel.c */
const lead_view *lead_page_view(void);                               /* whose main conversation is drawn in its page now, NULL none */
void lead_show(int view);                                            /* LEAD_LIST, _LOG, _SET; asked for in the conversation, the panel comes with it */
void lead_show_item(int64_t item);                                   /* its own view; back from it to where it was opened from */
void lead_show_thread(int64_t thread);                               /* a conversation; the panel put away where it covers that */
void lead_show_said(int64_t thread, int seq);                        /* what the person said, in the conversation they said it */
void lead_show_changes(int64_t thread);                              /* what its conversation changed */
bool lead_can_open(int64_t thread);                                  /* that conversation is there */
void lead_tell_keeper(const lead_view *v, const char *text);         /* the person's words to the main conversation */
void lead_ask_merge(const lead_view *v, const int64_t *item, int n); /* ... that those are to be merged */
int64_t lead_now(void);                                              /* the core's clock */
void lead_join(char *out, size_t cap, const char *a, const char *b); /* "a · b", or the one there is */
const char *lead_repo(const lead_view *v, int64_t project);          /* the member's name in a project group, "" elsewhere */
void lead_waits(const lead_view *v, const ui_work *w, char *out, size_t cap);   /* whom it waits for, or what became of it, in words */
void lead_cut(const char *text, size_t most, char *out, size_t cap); /* its beginning, on one line, "…" after it when there is more */
void lead_day(int64_t at, char *out, size_t cap);                    /* today, yesterday, the date */
int64_t lead_midnight(int64_t at);
void lead_time(int64_t at, char *out, size_t cap);                   /* 14:05 */
void lead_head(cui_ctx *ui, const char *text, int n, int tone);      /* a part's heading, its number after it (0 none) */
bool lead_link(cui_ctx *ui, const char *id, const char *text);       /* muted text that begins at its column's edge (kit_link keeps room for a band round it) */
#define LEAD_HEAD(ui, text) kit_text((ui), (text), .small = true, .medium = true, .tone = KIT_TONE_MUTED, .nowrap = true)   /* over a field of an item, a part of the settings */

/* leadlist.c */
void lead_list(cui_ctx *ui, const lead_view *v);
void lead_list_seek(int64_t item);                                   /* scrolled to, when it is there */
int lead_yours(const ui_lead_list *l, const ui_work **w, bool *broken);   /* what waits for the person, the one that has waited longest first, those by their own doing last (w: UI_WORKS_MAX): how many; broken: the list itself does besides, stopped by three in a row */
bool lead_own_doing(const ui_work *w);                               /* ... for they took it over, or stopped it */
void lead_menu(cui_ctx *ui, const lead_view *v, const ui_work *w);   /* what can be done with one of the unfinished: a menu's items */

/* workcards.c */
bool lead_asks(const ui_work *w);                                    /* it goes no further without the person: it has a card */
void lead_card(cui_ctx *ui, const lead_view *v, const ui_work *w, bool own);   /* own: in its own view, without its title */
void lead_broken_card(cui_ctx *ui, const lead_view *v);
bool lead_sent(cui_ctx *ui, const lead_view *v, int64_t item);       /* something was asked for it, the list does not show it yet (two seconds at most): its buttons wait */
/* a field for a few words about an item, and what they do: returned to the one who did it with them, told to it, or a new item before all others (it is in the main branch) */
enum { LEAD_SAY_TELL = 0, LEAD_SAY_RETURN, LEAD_SAY_ADD };
void lead_say(cui_ctx *ui, const lead_view *v, const ui_work *w, const char *hint, int how);
#define LEAD_CARD(ui) cui_column((ui), .width = CUI_FILL, .pad_x = 12, .pad_y = 11, .gap = 7, .bg = kit_c(kit_pal()->group_bg), .border = 1, \
                                 .border_color = kit_over(kit_pal()->group_bg, kit_pal()->popup_border), .radius = 8)

/* workview.c, leadlog.c, leadset.c */
void lead_item(cui_ctx *ui, const lead_view *v, int64_t item);
void lead_log(cui_ctx *ui, const lead_view *v);
const char *lead_note_says(const ui_lead_note *r, char *more, size_t cap);   /* what happened, in a word or two; more: what is to say of it, "" nothing */
void lead_settings(cui_ctx *ui, const lead_view *v);
typedef struct { char role[129], agent[129], model[200], level[64], mode[65]; } lead_who;   /* who does it: one of the first two, "" both: as the person starts their own */
lead_who lead_who_from(const ui_work_who *w);
char *lead_who_json(const lead_who *w);                              /* as the core takes it, NULL none (malloc'd) */
bool lead_who_field(cui_ctx *ui, lead_who *w, const char *none);     /* roles and agents in one field, an agent's model under it; none: the words for "both \"\"", NULL: one is to be chosen. True: changed */
void lead_who_name(const ui_work_who *w, const ui_work_who *lists, char *out, size_t cap);   /* "Claude Code · opus"; not said of the item: the list's */

/* each file's, all from ui_lead_forget: what it keeps by a project's or an item's number, gone */
void lead_list_forget(void);
void lead_cards_forget(void);
void lead_bar_forget(void);
void lead_item_forget(void);
void lead_log_forget(void);
void lead_dialogs_forget(void);

/* leaddlg.c */
void lead_ask_swap(const lead_view *v, const ui_work *w);
void lead_ask_change(const lead_view *v, int64_t item, int64_t in, const char *title, const char *what, const char *undo);   /* in: its project */

#endif
