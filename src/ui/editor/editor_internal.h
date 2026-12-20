/* ycode's pieces of the editor (park.c, edmenu.c, links.c, blame.c, nav.c, mdpreview.c, edhost.c): YKit's editor
 * (ykit/editor_internal.h: the document type, the pane's document D) with what ycode gives it (edhost.c registers
 * them in kit_editor_host). Only these files include it. */
#ifndef YC_EDITOR_INTERNAL_H
#define YC_EDITOR_INTERNAL_H

#include <ykit/editor_internal.h>
#include "client/res.h"
#include "ui/ui_internal.h"

/* park.c: the documents' lifecycle (read, follow the disk, backups, put away) */
int doc_sync(int64_t root, const char *path, int prio);
void yc_ed_put_away(void);
void yc_ed_backup_tick(double now);
/* links.c: links and paths in the text */
bool yc_ed_link_at(size_t at, yb_link *out, size_t *line_start);
bool yc_ed_follow_link(cui_ctx *ui, size_t at);
void yc_ed_links_frame(void);
/* blame.c: the caret line's last change */
bool yc_ed_blame_text(size_t ln, char *out, size_t cap);
/* edmenu.c: the menu's actions that are ycode's: format (core), the selection or its problems to the agent */
bool yc_ed_fix_problems(void);
void yc_ed_format_doc(void);
void yc_ed_ask_agent(void);

#endif
