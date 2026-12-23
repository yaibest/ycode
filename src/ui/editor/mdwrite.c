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
#include <time.h>

bool md_write_doc(md_doc *m) {
    if (!kit_editor_doc(&m->d) || !m->d.editable) return false;
    m->t = kit_editor_doc_text();
    m->a = m->d.caret < m->d.anchor ? m->d.caret : m->d.anchor;
    m->b = m->d.caret < m->d.anchor ? m->d.anchor : m->d.caret;
    m->from = yb_text_line_of(m->t, md_live_from(m->a));
    return true;
}

bool md_write_make(yb_md_edit *e) {   /* the change made (none: only the caret moves), its text freed */
    bool ok = true;
    if (e->del || e->n) ok = kit_editor_doc_replace(e->at, e->del, e->ins ? e->ins : "", e->n, e->anchor, e->caret, false);
    else kit_editor_doc_select(e->anchor, e->caret);
    yb_md_edit_free(e);
    if (ok) md_live_wrote();
    return ok;
}

int md_write_kind(const md_doc *m, size_t at) {
    yb_md_block b;
    yb_md_block_at(m->t, m->from, yb_text_line_of(m->t, at), &b);
    return b.kind;
}

bool md_write_in_code(const md_doc *m, size_t at) {   /* an odd number of ` before it on its line (at most 4 KB of it read) */
    char s[4096];
    size_t from = yb_text_line_start(m->t, yb_text_line_of(m->t, at)), n;
    if (at - from > sizeof s) from = at - sizeof s;
    n = yb_text_read(m->t, from, at - from, s);
    bool in = false;
    for (size_t i = 0; i < n; i++) if (s[i] == '`' && (!i || s[i - 1] != '\\')) in = !in;
    return in;
}

static void md_write_today(char *out, size_t cap) {
    struct tm tm;
    yb_localtime((int64_t)time(NULL), &tm);
    yb_snprintf(out, cap, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
}

/* the cell the caret is in: its words are [a, b] (both the caret in an empty one). False: in no table */
static bool cell_at(const md_doc *m, size_t at, size_t *a, size_t *b) {
    if (md_write_kind(m, at) != YB_MD_TABLE) return false;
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
    if (!md_write_doc(&m)) return false;
    if (!one) return md_write_cell(s, n);
    yb_md_edit e;
    return m.a == m.b && yb_md_typed(m.t, m.from, m.a, c, &e) && md_write_make(&e);
}

bool md_write_cell(const char *s, size_t n) {   /* typed or pasted into a cell: it stays one */
    md_doc m;
    size_t a, b, cn;
    if (!md_write_doc(&m) || !cell_at(&m, m.a, &a, &b)) return false;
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
    if (!md_write_doc(&m)) return false;
    yb_md_edit e;
    size_t a, b;
    switch (key) {
    case CUI_KEY_ENTER:
        if (alt) return false;
        if (cmd) {
            if (yb_md_leave(m.t, m.from, m.d.caret, &e) || yb_md_tick(m.t, m.from, m.d.anchor, m.d.caret, &e)) return md_write_make(&e);
            if (md_write_kind(&m, m.d.caret) == YB_MD_TABLE && yb_md_table_change(m.t, m.from, m.d.caret, YB_MD_ROW_BELOW, &e)) return md_write_make(&e);
            return false;
        }
        if (md_write_kind(&m, m.d.caret) == YB_MD_TABLE) {
            if (!shift && yb_md_step(m.t, m.from, m.d.caret, YB_MD_DOWN, &e)) return md_write_make(&e);
            return true;   /* a row is one line: no break in it */
        }
        return (shift ? yb_md_break(m.t, m.from, m.a, m.b, &e) : yb_md_enter(m.t, m.from, m.a, m.b, YB_MD_PREVIEW, &e)) && md_write_make(&e);
    case CUI_KEY_TAB: {
        if (cmd || alt) return false;
        if (yb_md_step(m.t, m.from, m.d.caret, shift ? YB_MD_PREV : YB_MD_NEXT, &e)) return md_write_make(&e);
        int k = md_write_kind(&m, m.d.caret);
        if (k == YB_MD_FENCED || k == YB_MD_CODE || k == YB_MD_HTML) return false;
        if (yb_md_shift(m.t, m.from, m.d.anchor, m.d.caret, shift, &e)) md_write_make(&e);
        return true;   /* (in a paragraph: spaces at its start would make it code) */
    }
    default:
        if (cmd && shift && key == CUI_KEY_BACKSPACE) return md_write_kind(&m, m.d.caret) == YB_MD_TABLE && yb_md_table_change(m.t, m.from, m.d.caret, YB_MD_DEL_ROW, &e) && md_write_make(&e);
        if (m.a != m.b) return false;
        if (md_write_kind(&m, m.a) == YB_MD_TABLE && (!cell_at(&m, m.a, &a, &b) || m.a == (key == CUI_KEY_BACKSPACE ? a : b))) return true;   /* not past a cell's ends */
        if (cmd || alt) return false;
        return (key == CUI_KEY_BACKSPACE ? yb_md_backspace(m.t, m.from, m.a, &e) : yb_md_delete(m.t, m.from, m.a, &e)) && md_write_make(&e);
    }
}

bool md_write_append(void) {   /* Down past a last block that is no paragraph: one after it */
    md_doc m;
    yb_md_edit e;
    if (!md_write_doc(&m)) return false;
    return yb_md_append(m.t, m.from, &e) && md_write_make(&e);
}

bool md_write_language(size_t at, const char *lang) {   /* the caret stays when it is in that code */
    md_doc m;
    yb_md_edit e;
    yb_md_block b;
    if (!md_write_doc(&m) || at > m.d.len) return false;
    m.from = yb_text_line_of(m.t, md_live_from(at));
    size_t line = yb_text_line_of(m.t, m.d.caret);
    yb_md_block_at(m.t, m.from, yb_text_line_of(m.t, at), &b);
    if (m.d.caret == m.d.anchor && b.kind == YB_MD_FENCED && line >= b.first && line <= b.last) at = m.d.caret;
    return yb_md_set_language(m.t, m.from, at, lang, &e) && md_write_make(&e);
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
    return cmd <= UI_MD_STRIKE && md_write_doc(&m) && yb_md_marked(m.t, m.a, m.b, MARKS[cmd]);
}

/* the selection's lines in a fence of its own, the language's place first; without one an empty fence, the caret in it */
static bool code_block(const md_doc *m, yb_md_edit *e) {
    if (m->a == m->b) return yb_md_block_in(m->t, m->from, m->d.caret, "```\n\1\n```", e);
    size_t l0 = yb_text_line_of(m->t, m->a), l1 = yb_text_line_of(m->t, m->b);
    if (l1 > l0 && m->b == yb_text_line_start(m->t, l1)) l1--;
    if (md_write_kind(m, m->a) != YB_MD_PROSE || md_write_kind(m, m->b) != YB_MD_PROSE) return false;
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

static const char *template_of(int cmd, char *buf, size_t cap) {   /* a block put in as it is; \1 the caret's place. NULL: cmd is none */
    static const char *const BLOCKS[] = {
        [UI_MD_TABLE] = "| \1 |  |  |\n| --- | --- | --- |\n|  |  |  |\n|  |  |  |", [UI_MD_RULE] = "---\n\n\1",
        [UI_MD_NOTE] = "> [!NOTE]\n> \1", [UI_MD_TIP] = "> [!TIP]\n> \1", [UI_MD_IMPORTANT] = "> [!IMPORTANT]\n> \1",
        [UI_MD_WARNING] = "> [!WARNING]\n> \1", [UI_MD_CAUTION] = "> [!CAUTION]\n> \1", [UI_MD_DETAILS] = "<details>\n<summary>\1</summary>\n\n</details>",
        [UI_MD_FLOW] = "```mermaid\nflowchart TD\n    A --> B\1\n```", [UI_MD_SEQUENCE] = "```mermaid\nsequenceDiagram\n    A->>B: request\1\n```",
        [UI_MD_COUNT] = NULL,
    };
    if (cmd == UI_MD_GANTT) {
        char day[16];
        md_write_today(day, sizeof day);
        yb_snprintf(buf, cap, "```mermaid\ngantt\n    dateFormat YYYY-MM-DD\n    Task :%s, 3d\1\n```", day);
        return buf;
    }
    return cmd >= 0 && cmd < UI_MD_COUNT ? BLOCKS[cmd] : NULL;
}

static bool command(const md_doc *m, int cmd, yb_md_edit *e) {   /* the change a UI_MD_* makes; false: nothing to do there */
    char buf[128];
    const char *block = template_of(cmd, buf, sizeof buf);
    if (block) return yb_md_block_in(m->t, m->from, m->d.caret, block, e);
    if (cmd <= UI_MD_STRIKE) return yb_md_toggle(m->t, m->from, m->d.anchor, m->d.caret, MARKS[cmd], e);
    if (cmd == UI_MD_LINK || cmd == UI_MD_IMAGE) return yb_md_link(m->t, m->from, m->a, m->b, NULL, cmd == UI_MD_IMAGE, e);
    if (cmd >= UI_MD_PLAIN && cmd <= UI_MD_TASK) return yb_md_lines(m->t, m->from, m->d.anchor, m->d.caret, YB_MD_PLAIN + cmd - UI_MD_PLAIN, e);
    if (cmd == UI_MD_CODE_BLOCK) return code_block(m, e);
    if (cmd >= UI_MD_ROW_ABOVE && cmd <= UI_MD_ALIGN_RIGHT) return yb_md_table_change(m->t, m->from, m->d.caret, YB_MD_ROW_ABOVE + cmd - UI_MD_ROW_ABOVE, e);
    if (cmd != UI_MD_DATE) return false;
    md_write_today(buf, sizeof buf);
    size_t n = strlen(buf);
    *e = (yb_md_edit){ .at = m->a, .del = m->b - m->a, .ins = yb_strdup(buf), .n = n, .anchor = m->a + n, .caret = m->a + n };
    return true;
}

static bool command_make(const md_doc *m, void *u, yb_md_edit *e) { return command(m, *(int *)u, e); }

bool ui_md_run(int cmd) {
    md_doc m;
    if (!ui_md_can() || !md_write_doc(&m)) return false;
    yb_md_edit e;
    bool ok = command(&m, cmd, &e) && md_write_make(&e);
    if (ok && cmd == UI_MD_CODE_BLOCK && md_live_on()) md_tools_ask_language();
    md_live_refocus();   /* the palette or a menu had the keyboard */
    return ok;
}

bool md_write_over(const md_doc *m, size_t a, size_t b, bool (*make)(const md_doc *without, void *u, yb_md_edit *e), void *u, yb_md_edit *e) {
    if (a > b || b > m->d.len) return false;
    yb_text *t = yb_text_clone(m->t);   /* (its tree only) */
    yb_text_replace(t, a, b - a, "", 0);
    md_doc w = *m;
    w.t = t;
    w.a = w.b = w.d.caret = w.d.anchor = a;
    w.d.len -= b - a;
    yb_md_edit x;
    bool ok = make(&w, u, &x);
    if (ok) {   /* t[lo, hi) holds both the change and the place text[a, b) was in */
        size_t lo = x.at < a ? x.at : a, hi = x.at + x.del > a ? x.at + x.del : a;
        yb_buf o = { 0 };
        char *s = yb_text_dup(t, lo, x.at - lo);
        yb_buf_append(&o, s, x.at - lo);
        free(s);
        if (x.n) yb_buf_append(&o, x.ins, x.n);
        s = yb_text_dup(t, x.at + x.del, hi - x.at - x.del);
        yb_buf_append(&o, s, hi - x.at - x.del);
        free(s);
        yb_md_edit_free(&x);
        *e = (yb_md_edit){ .at = lo, .del = hi - lo + (b - a), .n = o.len, .anchor = x.anchor, .caret = x.caret };
        e->ins = yb_buf_take(&o);
    }
    yb_text_free(t);
    return ok;
}

bool md_write_over_run(size_t a, size_t b, int cmd) {
    md_doc m;
    yb_md_edit e;
    bool ok = md_write_doc(&m) && md_write_over(&m, a, b, command_make, &cmd, &e) && md_write_make(&e);
    if (ok && cmd == UI_MD_CODE_BLOCK && md_live_on()) md_tools_ask_language();
    return ok;
}

bool md_write_in_table(void) {
    md_doc m;
    return md_write_doc(&m) && md_write_kind(&m, m.d.caret) == YB_MD_TABLE;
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
