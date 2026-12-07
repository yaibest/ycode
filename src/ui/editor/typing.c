/* Typing in the editor (syntax/editing.c decides from the caret's line, here the edits; at each caret, as apply_all
 * runs them):
 *   pairs        a bracket or quote typed opens its pair (editor.autoClosePairs); over a selection it wraps it; a
 *                closer typed before the same closer goes over it; Backspace in an empty pair takes both
 *   Return       the line's indent, one unit more after an opener ("{|}" split over three lines); a comment, a doc
 *                comment's star lines, a Markdown list continued (editor.continueComments for line comments); an
 *                empty one ended
 *   Tab          the file's indent unit (its own, else its language's), not four spaces; over lines (or with Shift)
 *                the lines indented or outdented
 *   ⇧⌥A          a block comment around the selection (the caret's line without one), or taken off */
#include "ui/editor/editor_internal.h"
#include "syntax/editing.h"

#define LINE_READ 4096   /* bytes of the caret's line looked at; a longer line: typed as it is */

/* line ln's first bytes into buf (NUL ended); its length, 0 when longer than cap - 1 (not looked at) */
static size_t line_copy(size_t ln, char *buf, size_t cap) {
    size_t ls = yc_text_line_start(D.text, ln), le = yc_text_line_end(D.text, ln);
    if (le > ls && yc_text_byte(D.text, le - 1) == '\r') le--;
    if (le - ls >= cap) { buf[0] = 0; return 0; }
    for (size_t i = ls; i < le; i++) buf[i - ls] = (char)yc_text_byte(D.text, i);
    buf[le - ls] = 0;
    return le - ls;
}

/* the document's indent unit: tabs, or n spaces (its own lines say, else its language's; four) */
void ed_indent_unit(char *out, size_t cap) {
    int found = yc_indent_detect(D.text);
    if (!found) {
        const char *unit = D.lang && D.lang->indent_unit ? D.lang->indent_unit : "    ";
        yc_snprintf(out, cap, "%s", unit);
        return;
    }
    if (found < 0) { yc_snprintf(out, cap, "\t"); return; }
    if (found > 8) found = 8;
    yc_snprintf(out, cap, "%.*s", found, "        ");
}

void ed_type_text(const char *s, size_t n, int kind) {
    if (n == 1 && ui_pref(PREF_AUTO_CLOSE) && !D.read_only && !D.locked) {
        char c = s[0];
        if (D.caret != D.anchor) {   /* a selection: wrapped */
            char close = yc_pair_closer(c, D.lang);
            if (close) {
                size_t from = sel_from(), to = sel_to();
                char *mid = yc_text_dup(D.text, from, to - from);
                size_t mn = to - from;
                char *w = malloc(mn + 3);
                if (!mid || !w) abort();   /* (a selection's size: small next to the text) */
                w[0] = c;
                memcpy(w + 1, mid, mn);
                w[mn + 1] = close;
                replace(from, mn, w, mn + 2, kind);
                D.anchor = from + 1;   /* the text inside still selected */
                D.caret = from + 1 + mn;
                free(mid);
                free(w);
                return;
            }
        } else {
            size_t ln = yc_text_line_of(D.text, D.caret), ls = yc_text_line_start(D.text, ln);
            char buf[LINE_READ];
            size_t len = line_copy(ln, buf, sizeof buf);
            if (len || D.caret == ls) {
                char close = 0;
                int what = yc_pair_typed(c, buf, len, D.caret - ls, D.lang, &close);
                if (what == YC_PAIR_OVER) { move_to(D.caret + 1, false); D.want_x = -1; return; }
                if (what == YC_PAIR_OPEN) {
                    char two[2] = { c, close };
                    insert(two, 2, kind);
                    D.caret = D.anchor = D.caret - 1;
                    return;
                }
            }
        }
    }
    insert(s, n, kind);
}

bool ed_delete_pair(void) {   /* Backspace between an empty pair: both taken; false not one */
    if (!ui_pref(PREF_AUTO_CLOSE) || D.caret != D.anchor || !D.caret) return false;
    size_t ln = yc_text_line_of(D.text, D.caret), ls = yc_text_line_start(D.text, ln);
    char buf[LINE_READ];
    size_t len = line_copy(ln, buf, sizeof buf);
    if (!yc_pair_empty(buf, len, D.caret - ls, D.lang)) return false;
    D.anchor = D.caret - 1;
    D.caret += 1;
    insert("", 0, YC_EDIT_DELETING);
    return true;
}

void ed_newline(void) {
    size_t from = sel_from(), ln = yc_text_line_of(D.text, from), ls = yc_text_line_start(D.text, ln);
    char head[512] = "\n", tail[320] = "", buf[LINE_READ];
    size_t hn = 1;
    for (size_t i = ls; i < from && hn < 256; i++) {   /* the line's indent (up to the caret) */
        int b = yc_text_byte(D.text, i);
        if (b != ' ' && b != '\t') break;
        head[hn++] = (char)b;
    }
    head[hn] = 0;
    size_t len = line_copy(ln, buf, sizeof buf);
    yc_enter e;
    memset(&e, 0, sizeof e);
    if (len) yc_enter_plan(buf, len, from - ls, D.lang, ui_pref(PREF_CONTINUE_COMMENTS) != 0, &e);
    if (e.end && D.caret == D.anchor) {   /* an empty comment line or list item: its marker out, no new line */
        replace(ls + e.end_from, e.end_len, "", 0, YC_EDIT_OTHER);
        return;
    }
    if (e.split || e.close[0]) yc_snprintf(tail, sizeof tail, "%s%s", head, e.close);   /* the closer's line, at the line's indent */
    if (e.indent) { char unit[16]; ed_indent_unit(unit, sizeof unit); strncat(head, unit, sizeof head - strlen(head) - 1); }
    strncat(head, e.prefix, sizeof head - strlen(head) - 1);
    size_t h = strlen(head), t = strlen(tail);
    char all[sizeof head + sizeof tail];
    memcpy(all, head, h);
    memcpy(all + h, tail, t);
    insert(all, h + t, YC_EDIT_OTHER);
    if (t) D.caret = D.anchor = D.caret - t;   /* between: on the new middle line */
}

/* Tab over lines, Shift+Tab: each line of the selection (the caret's without one) one unit in or out; true done */
bool ed_indent_lines(bool out) {
    if (D.read_only || D.locked) return false;
    size_t first, last;
    ed_selected_lines(&first, &last);
    if (!out && first == last) return false;   /* Tab within a line: typed (over the selection) */
    char unit[16];
    ed_indent_unit(unit, sizeof unit);
    size_t un = strlen(unit);
    yc_history_begin(D.hist, D.anchor, D.caret);
    for (size_t ln = last + 1; ln-- > first;) {   /* the last line first: the earlier offsets stay */
        size_t ls = yc_text_line_start(D.text, ln), le = yc_text_line_end(D.text, ln);
        if (!out) { if (le > ls) ed_edit_keep(ls, 0, unit, un); continue; }
        size_t k = 0;   /* a tab, or up to a unit's spaces */
        if (ls < le && yc_text_byte(D.text, ls) == '\t') k = 1;
        else while (k < (unit[0] == '\t' ? 4 : un) && ls + k < le && yc_text_byte(D.text, ls + k) == ' ') k++;
        if (k) ed_edit_keep(ls, k, "", 0);
    }
    yc_history_commit(D.hist, D.anchor, D.caret, YC_EDIT_OTHER, 0, cui_time(D.ui));
    yc_highlighter_invalidate_from(D.hl, first);
    D.reveal = true;
    return true;
}

/* ⇧⌥A: the selection in the language's block comment, or out of one (it and the comment's marks selected or around it);
 * without a selection the caret's line's text. A language with none: nothing */
void ed_block_comment(void) {
    const yc_language *l = D.lang;
    if (D.read_only || D.locked || !l || !l->block_comments || !l->block_comments[0].open) return;
    const char *open = l->block_comments[0].open, *close = l->block_comments[0].close;
    size_t on = strlen(open), cn = strlen(close), from = sel_from(), to = sel_to();
    if (from == to) {   /* the line's text, its indent and trailing blanks left out */
        size_t ln = yc_text_line_of(D.text, from), ls = yc_text_line_start(D.text, ln), le = yc_text_line_end(D.text, ln);
        from = ls;
        while (from < le && (yc_text_byte(D.text, from) == ' ' || yc_text_byte(D.text, from) == '\t')) from++;
        to = le;
        while (to > from && strchr(" \t\r", yc_text_byte(D.text, to - 1))) to--;
    }
    bool has_open = to - from >= on + cn, has_close = has_open;
    for (size_t i = 0; i < on && has_open; i++) has_open = yc_text_byte(D.text, from + i) == (unsigned char)open[i];
    for (size_t i = 0; i < cn && has_close; i++) has_close = yc_text_byte(D.text, to - cn + i) == (unsigned char)close[i];
    yc_history_begin(D.hist, D.anchor, D.caret);
    if (has_open && has_close) {   /* off: the marks and one space inside each */
        size_t hs = on + (to - from > on + cn + 1 && yc_text_byte(D.text, from + on) == ' ');
        size_t fs = cn + (to - from > hs + cn && yc_text_byte(D.text, to - cn - 1) == ' ');
        ed_edit_keep(to - fs, fs, "", 0);
        ed_edit_keep(from, hs, "", 0);
    } else {
        char h[16], f[16];
        yc_snprintf(h, sizeof h, "%s ", open);
        yc_snprintf(f, sizeof f, " %s", close);
        ed_edit_keep(to, 0, f, strlen(f));
        ed_edit_keep(from, 0, h, strlen(h));
        if (D.caret == D.anchor) D.caret = D.anchor = to + strlen(h);   /* (no selection: after the text, inside the comment) */
    }
    yc_history_commit(D.hist, D.anchor, D.caret, YC_EDIT_OTHER, 0, cui_time(D.ui));
    yc_highlighter_invalidate_from(D.hl, yc_text_line_of(D.text, from));
    D.reveal = true;
}
