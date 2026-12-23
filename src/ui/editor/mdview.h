/* What the Markdown preview (mdpreview.c) and its editing (mdlive.c) share: where each section of the text is laid out. */
#ifndef YC_MDVIEW_H
#define YC_MDVIEW_H

#include <cui/cui.h>
#include "text/mdedit.h"
#include <ykit/editor.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* a section of the shown text (a cui_markdown each): text[from, to), its top in the scrolled content and its height, from
 * the latest layout. id: its cui_markdown's, to be asked about in the scope `scope` (cui_push_id_scope) */
typedef struct { size_t from, to; float y, h; cui_id scope; char id[20]; } md_place;
int md_sections(void);
bool md_section_at(int i, md_place *out);
int md_section_of(size_t offset);           /* the one an offset of the text is in */

typedef struct { cui_scroll_info si; cui_rect view; float pad; } md_view;   /* the scroll area: last frame's */

/* ---- mdlive.c ---- */
bool md_live_can(void);                                                      /* this frame's preview can be edited */
void md_live_begin(cui_ctx *ui, const md_view *v, const char *text, size_t len);   /* before the text is built: the scroll follows the caret */
void md_live_pointer(cui_ctx *ui, const md_view *v, const cui_text_pointer *p, cui_id id);   /* inside its scroll area, before the sections; id: the text's, to give it the keyboard */
const cui_md_edit *md_live_edit(cui_ctx *ui, size_t from, size_t to);        /* a section's caret and selection */
void md_live_task(cui_ctx *ui, size_t offset, bool checked);                 /* a task's box was clicked */
void md_live_after(cui_ctx *ui, const md_view *v);                                           /* the text is built: its context menu */
bool md_live_on(void);                                                       /* the preview has a caret */
size_t md_live_from(size_t at);                                              /* where the section an offset is in starts (outside of code), 0 not known */
void md_live_wrote(void);                                                    /* the text or the caret changed: the view goes there */
void md_live_refocus(void);                                                  /* the keyboard to the preview again, when it is being edited */

bool md_live_where(cui_ctx *ui, size_t at, cui_rect *r);                     /* where an offset is drawn; false: not in view */
bool md_live_focused(void);
bool md_live_over(void);                                                     /* the pointer is over the text this frame, no link or button in it */
bool md_live_held(void);                                                     /* selecting with it */
bool md_live_caret(size_t *at);                                              /* where the caret is; false: none, or not its keyboard and no list of its own open */
void md_live_do(cui_ctx *ui, size_t at, int cmd, const char *lang);          /* next frame, the document opened when it is not: the caret there and a UI_MD_* run; cmd -1: the fence there made `lang` */
bool md_live_steady(size_t from, size_t to);                                 /* the caret is in this section, and in view: what grows above it moves the scroll, not it */

/* ---- mdwrite.c: the document as the rules read it ---- */
typedef struct { const yb_text *t; kit_editor_doc_info d; size_t a, b, from; } md_doc;   /* a, b: the selection in order; from: a line in no fence */
bool md_write_doc(md_doc *m);                  /* the pane's; to use at once. false: none, or not to be written in */
bool md_write_make(yb_md_edit *e);             /* the change made (none: only the caret moves), its text freed */
int md_write_kind(const md_doc *m, size_t at);      /* YB_MD_PROSE.. */
bool md_write_in_code(const md_doc *m, size_t at);   /* within `code` of its line */
/* what make would do were text[a, b) not there and the caret at a, as one change of the text as it is */
bool md_write_over(const md_doc *m, size_t a, size_t b, bool (*make)(const md_doc *without, void *u, yb_md_edit *e), void *u, yb_md_edit *e);
bool md_write_over_run(size_t a, size_t b, int cmd);   /* a UI_MD_* there, in the place of text[a, b) */

/* ---- mdpaste.c ---- */
bool md_paste(cui_ctx *ui);                    /* true: done; false: the editor's own paste */
bool md_paste_waiting(void);
void md_paste_frame(cui_ctx *ui);              /* the pictures the core has written: linked */

/* ---- mdinsert.c: the "/" list, the toolbar over a selection ---- */
void md_insert_typed(const char *s);           /* s was typed just now */
bool md_insert_key(int key, int mods);         /* the list's keys while it shows. true: used */
void md_insert_selected(void);                 /* the pointer has selected words */
void md_insert_view(cui_ctx *ui, cui_rect view);

/* ---- mdtools.c: the buttons around a table and a code block ---- */
void md_tools_view(cui_ctx *ui, const md_view *v, const char *text, size_t len);   /* in the preview's own area, over its scroll */
void md_tools_ask_language(void);              /* a code block was put in at the caret: its languages listed */
bool md_tools_busy(void);                      /* a list of theirs is open: the caret's marks stay shown */

/* ---- mdwrite.c: true: done, nothing left for the editor ---- */
bool md_write_key(int key, int mods);
bool md_write_typed(const char *s);
bool md_write_cell(const char *s, size_t n);   /* s into the table cell the caret is in; false: it is in none */
bool md_write_append(void);
bool md_write_language(size_t at, const char *lang);   /* the fence at `at` */
int md_write_command(int key, int mods);       /* the UI_MD_* bound to it, -1 none */
bool md_write_in_table(void);
void md_write_copy_plain(cui_ctx *ui);
void md_write_menu(cui_ctx *ui);

#endif
