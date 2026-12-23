/* What the Markdown preview (mdpreview.c) and its editing (mdlive.c) share: where each section of the text is laid out. */
#ifndef YC_MDVIEW_H
#define YC_MDVIEW_H

#include <cui/cui.h>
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
void md_live_after(cui_ctx *ui);                                             /* the text is built: its context menu */
bool md_live_on(void);                                                       /* the preview has a caret */
size_t md_live_from(size_t at);                                              /* where the section an offset is in starts (outside of code), 0 not known */
void md_live_wrote(void);                                                    /* the text or the caret changed: the view goes there */
void md_live_refocus(void);                                                  /* the keyboard to the preview again, when it is being edited */

/* ---- mdwrite.c: true: done, nothing left for the editor ---- */
bool md_write_key(int key, int mods);
bool md_write_typed(const char *s);
bool md_write_cell(const char *s, size_t n);   /* s into the table cell the caret is in; false: it is in none */
bool md_write_append(void);
int md_write_command(int key, int mods);       /* the UI_MD_* bound to it, -1 none */
bool md_write_in_table(void);
void md_write_copy_plain(cui_ctx *ui);
void md_write_menu(cui_ctx *ui);

#endif
