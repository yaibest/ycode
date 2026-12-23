/* Writing in a Markdown document (docs/design/editor/markdown-live.md ML5, ML6): what the keys do in the editable preview
 * (mdlive.c asks before the editor's own handling), and the commands (bold, headings, lists, tables), which act on the
 * source as well. The rules are ybase's (text/mdedit.h, text/mdcells.h): pure, one change each, done here as one step of
 * the editor's undo. Fences are looked for from the start of the section the caret is in when its layout is known, else
 * from the text's start. */
#include "ui/ui_internal.h"
#include "ui/editor/mdview.h"
#include "ui/lang/tr.h"
#include "text/mdcells.h"
#include "text/mdedit.h"
#include <stdlib.h>
#include <string.h>

typedef struct { const yb_text *t; kit_editor_doc_info d; size_t a, b, from; } md_doc;   /* a, b: the selection in order; from: a line in no fence */

static bool doc_get(md_doc *m) {
    if (!kit_editor_doc(&m->d) || !m->d.editable) return false;
    m->t = kit_editor_doc_text();
    m->a = m->d.caret < m->d.anchor ? m->d.caret : m->d.anchor;
    m->b = m->d.caret < m->d.anchor ? m->d.anchor : m->d.caret;
    m->from = yb_text_line_of(m->t, md_live_from(m->a));
    return true;
}

static bool done(yb_md_edit *e) {   /* the change made (none: only the caret moves), its text freed */
    bool ok = true;
    if (e->del || e->n) ok = kit_editor_doc_replace(e->at, e->del, e->ins ? e->ins : "", e->n, e->anchor, e->caret, false);
    else kit_editor_doc_select(e->anchor, e->caret);
    yb_md_edit_free(e);
    if (ok) md_live_wrote();
    return ok;
}

static int block_kind(const md_doc *m, size_t at) {
    yb_md_block b;
    yb_md_block_at(m->t, m->from, yb_text_line_of(m->t, at), &b);
    return b.kind;
}

/* the cell the caret is in: its words are [a, b] (both the caret in an empty one). False: in no table */
static bool cell_at(const md_doc *m, size_t at, size_t *a, size_t *b) {
    if (block_kind(m, at) != YB_MD_TABLE) return false;
    size_t line = yb_text_line_of(m->t, at);
    for (int c = 0; c < YB_MD_COLS && yb_md_table_cell(m->t, line, c, a, b); c++) if (at <= *b) return at >= *a;
    return false;
}

/* ---- keys ---- */

bool md_write_typed(const char *s) {
    size_t n = strlen(s);
    char c = s[0];
    bool one = !s[1] && (c == ' ' || c == '`' || c == '~');
    if (!one && !strpbrk(s, "|\n")) return false;   /* an ordinary letter: nothing read */
    md_doc m;
    if (!doc_get(&m)) return false;
    if (!one) return md_write_cell(s, n);
    yb_md_edit e;
    return m.a == m.b && yb_md_typed(m.t, m.from, m.a, c, &e) && done(&e);
}

bool md_write_cell(const char *s, size_t n) {   /* typed or pasted into a cell: it stays one */
    md_doc m;
    size_t a, b, cn;
    if (!doc_get(&m) || !cell_at(&m, m.a, &a, &b)) return false;
    char *t = yb_md_cell_text(s, n, &cn);
    bool ok = kit_editor_doc_replace(m.a, m.b - m.a, t, cn, m.a + cn, m.a + cn, false);
    free(t);
    if (ok) md_live_wrote();
    return true;
}

bool md_write_key(int key, int mods) {
    bool cmd = mods & (CUI_MOD_SUPER | CUI_MOD_CTRL), shift = mods & CUI_MOD_SHIFT, alt = mods & CUI_MOD_ALT;
    if (key != CUI_KEY_ENTER && key != CUI_KEY_TAB && key != CUI_KEY_BACKSPACE && key != CUI_KEY_DELETE) return false;
    md_doc m;
    if (!doc_get(&m)) return false;
    yb_md_edit e;
    size_t a, b;
    switch (key) {
    case CUI_KEY_ENTER:
        if (alt) return false;
        if (cmd) {
            if (yb_md_leave(m.t, m.from, m.d.caret, &e) || yb_md_tick(m.t, m.from, m.d.anchor, m.d.caret, &e)) return done(&e);
            if (block_kind(&m, m.d.caret) == YB_MD_TABLE && yb_md_table_change(m.t, m.from, m.d.caret, YB_MD_ROW_BELOW, &e)) return done(&e);
            return false;
        }
        if (block_kind(&m, m.d.caret) == YB_MD_TABLE) {
            if (!shift && yb_md_step(m.t, m.from, m.d.caret, YB_MD_DOWN, &e)) return done(&e);
            return true;   /* a row is one line: no break in it */
        }
        return (shift ? yb_md_break(m.t, m.from, m.a, m.b, &e) : yb_md_enter(m.t, m.from, m.a, m.b, YB_MD_PREVIEW, &e)) && done(&e);
    case CUI_KEY_TAB: {
        if (cmd || alt) return false;
        if (yb_md_step(m.t, m.from, m.d.caret, shift ? YB_MD_PREV : YB_MD_NEXT, &e)) return done(&e);
        int k = block_kind(&m, m.d.caret);
        if (k == YB_MD_FENCED || k == YB_MD_CODE || k == YB_MD_HTML) return false;
        if (yb_md_shift(m.t, m.from, m.d.anchor, m.d.caret, shift, &e)) done(&e);
        return true;   /* (in a paragraph: spaces at its start would make it code) */
    }
    default:
        if (cmd && shift && key == CUI_KEY_BACKSPACE) return block_kind(&m, m.d.caret) == YB_MD_TABLE && yb_md_table_change(m.t, m.from, m.d.caret, YB_MD_DEL_ROW, &e) && done(&e);
        if (m.a != m.b) return false;
        if (block_kind(&m, m.a) == YB_MD_TABLE && (!cell_at(&m, m.a, &a, &b) || m.a == (key == CUI_KEY_BACKSPACE ? a : b))) return true;   /* not past a cell's ends */
        if (cmd || alt) return false;
        return (key == CUI_KEY_BACKSPACE ? yb_md_backspace(m.t, m.from, m.a, &e) : yb_md_delete(m.t, m.from, m.a, &e)) && done(&e);
    }
}

bool md_write_append(void) {   /* Down past a last block that is no paragraph: one after it */
    md_doc m;
    yb_md_edit e;
    if (!doc_get(&m)) return false;
    return yb_md_append(m.t, m.from, &e) && done(&e);
}

/* ---- commands ---- */

static const struct { int cmd, key; } KEYS[] = {   /* the shortcuts, in the preview */
    { UI_MD_BOLD, UI_K_MD_BOLD }, { UI_MD_ITALIC, UI_K_MD_ITALIC }, { UI_MD_CODE, UI_K_MD_CODE }, { UI_MD_STRIKE, UI_K_MD_STRIKE }, { UI_MD_LINK, UI_K_MD_LINK },
};

int md_write_command(int key, int mods) {
    int among[sizeof KEYS / sizeof KEYS[0]], n = (int)(sizeof KEYS / sizeof KEYS[0]);
    for (int i = 0; i < n; i++) among[i] = KEYS[i].key;
    int k = ui_key_match(mods, (cui_key)key, among, n);
    for (int i = 0; i < n; i++) if (KEYS[i].key == k) return KEYS[i].cmd;
    return -1;
}

bool ui_md_can(void) {
    ui_tab *tab = ui_tab_active();
    kit_editor_doc_info d;
    int64_t root;
    const char *p = kit_editor_doc_path(&root);
    if (!tab || tab->kind != TAB_FILE || !tab->path || !ui_file_markdown(tab->path) || !p || root != tab->root || strcmp(p, tab->path)) return false;
    return kit_editor_doc(&d) && d.editable && (tab->mode != FILE_MODE_PREVIEW || md_live_on());
}

static const char *const MARKS[] = { [UI_MD_BOLD] = "**", [UI_MD_ITALIC] = "*", [UI_MD_CODE] = "`", [UI_MD_STRIKE] = "~~" };

bool ui_md_marked(int cmd) {
    md_doc m;
    return cmd <= UI_MD_STRIKE && doc_get(&m) && yb_md_marked(m.t, m.a, m.b, MARKS[cmd]);
}

/* the selection's lines in a fence of its own, the language's place first; without one an empty fence, the caret in it */
static bool code_block(const md_doc *m, yb_md_edit *e) {
    if (m->a == m->b) return yb_md_block_in(m->t, m->from, m->d.caret, "```\n\1\n```", e);
    size_t l0 = yb_text_line_of(m->t, m->a), l1 = yb_text_line_of(m->t, m->b);
    if (l1 > l0 && m->b == yb_text_line_start(m->t, l1)) l1--;
    if (block_kind(m, m->a) != YB_MD_PROSE || block_kind(m, m->b) != YB_MD_PROSE) return false;
    size_t s = yb_text_line_start(m->t, l0), n = yb_text_line_end(m->t, l1) - s;
    char *body = yb_text_dup(m->t, s, n);
    if (!body) return false;
    while (n && body[n - 1] == '\r') n--;
    size_t run = 0, ticks = 3;   /* longer than any run of ` in it */
    for (size_t i = 0; i < n; i++) { run = body[i] == '`' ? run + 1 : 0; if (run >= ticks) ticks = run + 1; }
    const char *eol = memchr(body, '\r', n) ? "\r\n" : "\n";
    yb_buf o = { 0 };
    for (size_t i = 0; i < ticks; i++) yb_buf_append(&o, "`", 1);
    size_t lang = o.len;
    yb_buf_puts(&o, eol);
    yb_buf_append(&o, body, n);
    yb_buf_puts(&o, eol);
    for (size_t i = 0; i < ticks; i++) yb_buf_append(&o, "`", 1);
    free(body);
    *e = (yb_md_edit){ .at = s, .del = n, .n = o.len, .anchor = s + lang, .caret = s + lang };
    e->ins = yb_buf_take(&o);
    return true;
}

bool ui_md_run(int cmd) {
    md_doc m;
    if (!ui_md_can() || !doc_get(&m)) return false;
    yb_md_edit e;
    bool ok = false;
    if (cmd <= UI_MD_STRIKE) ok = yb_md_toggle(m.t, m.from, m.d.anchor, m.d.caret, MARKS[cmd], &e);
    else if (cmd == UI_MD_LINK || cmd == UI_MD_IMAGE) ok = yb_md_link(m.t, m.from, m.a, m.b, NULL, cmd == UI_MD_IMAGE, &e);
    else if (cmd >= UI_MD_PLAIN && cmd <= UI_MD_TASK) ok = yb_md_lines(m.t, m.from, m.d.anchor, m.d.caret, YB_MD_PLAIN + cmd - UI_MD_PLAIN, &e);
    else if (cmd == UI_MD_CODE_BLOCK) ok = code_block(&m, &e);
    else if (cmd == UI_MD_TABLE) ok = yb_md_block_in(m.t, m.from, m.d.caret, "| \1 |  |  |\n| --- | --- | --- |\n|  |  |  |\n|  |  |  |", &e);
    else if (cmd == UI_MD_RULE) ok = yb_md_block_in(m.t, m.from, m.d.caret, "---\n\n\1", &e);
    else if (cmd >= UI_MD_ROW_ABOVE && cmd < UI_MD_COUNT) ok = yb_md_table_change(m.t, m.from, m.d.caret, YB_MD_ROW_ABOVE + cmd - UI_MD_ROW_ABOVE, &e);
    ok = ok && done(&e);
    md_live_refocus();   /* the palette or a menu had the keyboard */
    return ok;
}

bool md_write_in_table(void) {
    md_doc m;
    return doc_get(&m) && block_kind(&m, m.d.caret) == YB_MD_TABLE;
}

void md_write_copy_plain(cui_ctx *ui) {
    kit_editor_doc_info d;
    if (!kit_editor_doc(&d) || d.caret == d.anchor) return;
    size_t a = d.caret < d.anchor ? d.caret : d.anchor, n = d.caret < d.anchor ? d.anchor - a : d.caret - a;
    char *s = kit_editor_doc_copy(a, n), *p = s ? yb_md_plain(s, n) : NULL;
    if (p) cui_set_clipboard_text(ui, p);
    free(s);
    free(p);
}

void md_write_menu(cui_ctx *ui) {   /* the context menu's table part */
    static const struct { int cmd, name; } T[] = {
        { UI_MD_ROW_ABOVE, TR_md_row_above }, { UI_MD_ROW_BELOW, TR_md_row_below }, { UI_MD_COL_LEFT, TR_md_col_left }, { UI_MD_COL_RIGHT, TR_md_col_right }, { -1, 0 },
        { UI_MD_ALIGN_LEFT, TR_md_align_left }, { UI_MD_ALIGN_CENTER, TR_md_align_center }, { UI_MD_ALIGN_RIGHT, TR_md_align_right }, { UI_MD_ALIGN_NONE, TR_md_align_none }, { -1, 0 },
        { UI_MD_DEL_ROW, TR_md_del_row }, { UI_MD_DEL_COL, TR_md_del_col }, { UI_MD_DEL_TABLE, TR_md_del_table },
    };
    if (!md_write_in_table()) return;
    kit_menu_separator(ui);
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        if (T[i].cmd < 0) kit_menu_separator(ui);
        else if (kit_menu_item(ui, yc_tr(T[i].name), .danger = T[i].cmd == UI_MD_DEL_TABLE)) ui_md_run(T[i].cmd);
    }
}
