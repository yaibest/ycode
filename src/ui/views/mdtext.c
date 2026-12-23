/* The conversation's Markdown: every place that shows an agent's words (answers, reports, a tool's text, message cards,
 * translations) draws them through here, so all have the same code blocks and their links are all followed. A link, or a
 * file's path written as inline code (`src/a.c:12`, the way agents name files), opens in a tab of the thread's folder
 * (editor/links.c); a URL goes to the browser. */
#include "ui/ui_internal.h"
#include "syntax/suggest.h"
#include <string.h>

#define LIVE_COLORS_MAX (32 * 1024)   /* bytes of a code block colored while its text still arrives (lexed whole each time it grows) */

typedef struct { int64_t root; bool live; } md_user;

static bool code_block(cui_ctx *ui, void *user, const char *lang, const char *code, int len, int index) {
    const md_user *u = user;
    if (!u->live) return ui_markdown_code(ui, NULL, lang, code, len, index);
    /* still arriving: the same block as when it is done, but a diagram is drawn only then */
    char id[24];
    yb_snprintf(id, sizeof id, "code-%d", index);
    ui_code_view(ui, id, len > LIVE_COLORS_MAX ? "text" : lang, code, len, 0);
    return true;
}

static bool code_link(cui_ctx *ui, void *user, const char *code, int len) {
    const md_user *u = user;
    return ui_link_is_file(ui, u->root, code, len);
}

const cui_markdown_opts *ui_markdown_opts(cui_ctx *ui, int64_t root, bool live) {
    md_user *u = cui_frame_alloc(ui, sizeof *u);
    cui_markdown_opts *o = cui_frame_alloc(ui, sizeof *o);
    *u = (md_user){ root, live };
    *o = (cui_markdown_opts){ .size = KIT_FONT, .color = kit_c(kit_pal()->text), .streaming = live, .code_block = code_block, .code_block_user = u,
                              .code_link = root ? code_link : NULL, .code_link_user = u, .inline_html = true, .tasks_read_only = true };
    return o;
}

void ui_markdown_follow(cui_ctx *ui, int64_t root, const char *link) {
    if (!link || !*link || *link == '#') return;   /* (an answer has no headings to go to) */
    ui_open_link(ui, root, "", YB_PATH_LINK, true, link);
}

static uint64_t hover_frame;   /* self test: the last frame a link was under the pointer */

void ui_markdown_text(cui_ctx *ui, const char *id, const char *text, int64_t root, bool live) {
    cui_markdown_result r = cui_markdown_ex(ui, id, text, ui_markdown_opts(ui, root, live));
    if (r.hovered_link) hover_frame = cui_frame_count(ui);
    ui_markdown_follow(ui, root, r.link);
}

bool ui_markdown_test_hovered(cui_ctx *ui) { return hover_frame && hover_frame + 1 >= cui_frame_count(ui); }
