/* Review notes on a diff (research/ycode-竞品差距与借鉴.html 5.1, after Orca's "Annotate AI Diff"): pick a
 * change in the diff tab, write what should change there; the notes gather over the diff, a click goes back
 * to one, and "Send to the agent" puts them all in one message (the file and lines, the code, the note), so
 * the agent revises once, not once a note. Queued like any message when it is working. The notes are the
 * UI's (per thread, or per folder for the working tree), at most UI_NOTES, kept with the window's session (F8).
 * F8: each shows in the diff under its last line (cui_diff_opts.notes); sent ones stay, marked sent, and once a
 * turn of the thread they went to has ended since, each can be ticked "resolved" (it goes); a send takes only the
 * notes not sent yet. */
#include "ui/ui_internal.h"
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UI_NOTES 64            /* notes kept; past them, a new one is refused (a toast) */
#define NOTE_QUOTE 1200        /* the code a note quotes, cut there (and at NOTE_LINES lines) */
#define NOTE_LINES 12
#define NOTE_TEXT 2000

typedef struct {
    int64_t thread, root;      /* the diff they were written on: a thread's turn, or the folder's working tree (thread 0) */
    char path[512];
    int first, last;           /* lines, 1-based, on the side quoted */
    bool old_side;             /* the change only removed lines: those are quoted */
    int change;                /* the change's index when written (where a click goes back to) */
    char quote[NOTE_QUOTE];
    char text[NOTE_TEXT];
    bool sent;                 /* F8: sent to its thread, at its turn sent_turn (resolvable after a later one ended) */
    int sent_turn;
    int64_t sent_to;
} ui_note;

static ui_note notes[UI_NOTES];
static int nnotes;
static char draft[NOTE_TEXT];
static int go_change = -1;     /* a note clicked: its change, for the diff tab to select */

static bool mine(const ui_note *n, int64_t thread, int64_t root) { return n->thread == thread && n->root == root; }

int ui_notes_count(int64_t thread, int64_t root) {
    int c = 0;
    for (int i = 0; i < nnotes; i++) c += mine(&notes[i], thread, root);
    return c;
}

static int unsent(int64_t thread, int64_t root) {
    int c = 0;
    for (int i = 0; i < nnotes; i++) c += mine(&notes[i], thread, root) && !notes[i].sent;
    return c;
}

/* the thread a sent note went to has ended a turn since (and does not work now): it may be ticked resolved */
static bool resolvable(const ui_note *n) {
    const ui_thread *t = n->sent ? model_thread(n->sent_to) : NULL;
    return t && t->turn_count > n->sent_turn && !ui_thread_busy((ui_thread *)t);
}

/* F8: the notes on this file of this diff, for the diff view (under each one's last line); valid this frame */
int ui_notes_inline(int64_t thread, int64_t root, const char *path, cui_diff_note *out, int cap) {
    int k = 0;
    for (int i = 0; i < nnotes && k < cap; i++) {
        const ui_note *n = &notes[i];
        if (!mine(n, thread, root) || strcmp(n->path, path)) continue;
        out[k].side = n->old_side ? 0 : 1;
        out[k].line = n->last - 1;
        out[k].text = n->text;
        k++;
    }
    return k;
}

/* F8: kept with the window's session (session.c): the notes as JSON, and back. A working tree's by its folder's path */
void ui_notes_save(void *doc, void *obj) {
    yyjson_mut_doc *d = doc;
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (int i = 0; i < nnotes; i++) {
        const ui_note *n = &notes[i];
        const ui_project *p = n->thread ? NULL : model_root_project(n->root);
        if (!n->thread && !p) continue;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        if (n->thread) yyjson_mut_obj_add_int(d, o, "thread", n->thread);
        const ui_tree *w = n->thread ? model_tree_root(n->root, NULL) : NULL;
        if (w) yyjson_mut_obj_add_strcpy(d, o, "tree", w->path);
        if (!n->thread) yyjson_mut_obj_add_strcpy(d, o, "folder", p->path);
        yyjson_mut_obj_add_strcpy(d, o, "path", n->path);
        yyjson_mut_obj_add_int(d, o, "first", n->first);
        yyjson_mut_obj_add_int(d, o, "last", n->last);
        yyjson_mut_obj_add_bool(d, o, "old", n->old_side);
        yyjson_mut_obj_add_int(d, o, "change", n->change);
        yyjson_mut_obj_add_strcpy(d, o, "quote", n->quote);
        yyjson_mut_obj_add_strcpy(d, o, "text", n->text);
        if (n->sent) { yyjson_mut_obj_add_int(d, o, "sent_turn", n->sent_turn); yyjson_mut_obj_add_int(d, o, "sent_to", n->sent_to); }
    }
    yyjson_mut_obj_add_val(d, obj, "notes", arr);
}

void ui_notes_load(void *val) {
    size_t i, max;
    yyjson_val *o;
    nnotes = 0;
    yyjson_arr_foreach((yyjson_val *)val, i, max, o) {
        if (nnotes == UI_NOTES) break;
        ui_note n;
        memset(&n, 0, sizeof n);
        n.thread = yyjson_get_sint(yyjson_obj_get(o, "thread"));
        const char *folder = yyjson_get_str(yyjson_obj_get(o, "folder"));
        if (n.thread) { const ui_thread *t = model_thread(n.thread); if (!t) continue; const char *tree = yyjson_get_str(yyjson_obj_get(o, "tree")); n.root = tree ? model_tree_root_of_path(tree) : t->root; if (!n.root) continue; }
        else {
            for (int k = 0; folder && k < M.nprojects; k++) if (M.projects[k].path && !strcmp(M.projects[k].path, folder)) n.root = M.projects[k].root;
            if (!n.root) continue;
        }
        yb_snprintf(n.path, sizeof n.path, "%s", yyjson_get_str(yyjson_obj_get(o, "path")) ? yyjson_get_str(yyjson_obj_get(o, "path")) : "");
        n.first = (int)yyjson_get_int(yyjson_obj_get(o, "first"));
        n.last = (int)yyjson_get_int(yyjson_obj_get(o, "last"));
        n.old_side = yyjson_get_bool(yyjson_obj_get(o, "old"));
        n.change = (int)yyjson_get_int(yyjson_obj_get(o, "change"));
        yb_snprintf(n.quote, sizeof n.quote, "%s", yyjson_get_str(yyjson_obj_get(o, "quote")) ? yyjson_get_str(yyjson_obj_get(o, "quote")) : "");
        yb_snprintf(n.text, sizeof n.text, "%s", yyjson_get_str(yyjson_obj_get(o, "text")) ? yyjson_get_str(yyjson_obj_get(o, "text")) : "");
        if (yyjson_obj_get(o, "sent_to")) { n.sent = true; n.sent_turn = (int)yyjson_get_int(yyjson_obj_get(o, "sent_turn")); n.sent_to = yyjson_get_sint(yyjson_obj_get(o, "sent_to")); }
        if (n.path[0] && n.text[0]) notes[nnotes++] = n;
    }
}

int ui_notes_go_change(void) { int c = go_change; go_change = -1; return c; }

/* lines [first, last] (0-based) of text, at most NOTE_LINES and NOTE_QUOTE bytes */
static void quote_lines(char *out, size_t cap, const char *text, int first, int last) {
    out[0] = 0;
    if (!text || first < 0) return;
    const char *p = text;
    for (int l = 0; l < first && *p; l++) { p = strchr(p, '\n'); if (!p) return; p++; }
    size_t at = 0;
    for (int l = first; l <= last && l < first + NOTE_LINES && *p; l++) {
        size_t n = strcspn(p, "\n");
        if (at + n + 2 >= cap) break;
        memcpy(out + at, p, n);
        at += n;
        out[at++] = '\n';
        p += n;
        if (*p) p++;
    }
    if (at && out[at - 1] == '\n') at--;
    out[at] = 0;
}

/* the selected change's lines (cui_diff_view_rows, last frame's, in the view's id scope): the new side's,
 * or the old side's when it only removed lines; false when nothing is selected */
static bool change_lines(cui_ctx *ui, int change, int *first, int *last, bool *old_side) {
    cui_diff_row rows[256];
    int nf = -1, nl = -1, of = -1, ol = -1;
    for (int at = 0;; at += 256) {
        int total = cui_diff_view_rows(ui, "diff", rows, at, 256);
        int got = total - at < 256 ? total - at : 256;
        for (int i = 0; i < got; i++) {
            if (rows[i].change != change) continue;
            if (rows[i].new_line >= 0 && rows[i].kind != CUI_DIFF_ROW_SAME) { if (nf < 0) nf = rows[i].new_line; nl = rows[i].new_line; }
            if (rows[i].old_line >= 0 && rows[i].kind != CUI_DIFF_ROW_SAME) { if (of < 0) of = rows[i].old_line; ol = rows[i].old_line; }
        }
        if (total <= at + 256) break;
    }
    if (nf >= 0) { *first = nf; *last = nl; *old_side = false; return true; }
    if (of >= 0) { *first = of; *last = ol; *old_side = true; return true; }
    return false;
}

static bool add_note(cui_ctx *ui, int64_t thread, int64_t root, const ui_diff_file *f, const ui_diff_text *x, int change, const char *text) {
    if (!text || !*text) return false;
    if (nnotes == UI_NOTES) { kit_toast(ui, TR(notes_full), 0); return false; }
    int first, last;
    bool old_side;
    if (!change_lines(ui, change, &first, &last, &old_side)) return false;
    ui_note *n = &notes[nnotes++];
    memset(n, 0, sizeof *n);
    n->thread = thread;
    n->root = root;
    yb_snprintf(n->path, sizeof n->path, "%s", f->path);
    n->first = first + 1;
    n->last = last + 1;
    n->old_side = old_side;
    n->change = change;
    quote_lines(n->quote, sizeof n->quote, old_side ? x->old_text : x->new_text, first, last);
    yb_snprintf(n->text, sizeof n->text, "%s", text);
    return true;
}

/* self test: a note on the selected change, as the editor would save it */
static struct { char text[256]; bool want; } test_add;
void ui_notes_test_add(const char *text) { yb_snprintf(test_add.text, sizeof test_add.text, "%s", text); test_add.want = true; }

/* The diff toolbar's "Note": a card under it to write the note on the selected change; Cmd+Enter saves. */
void ui_notes_button(cui_ctx *ui, int64_t thread, int64_t root, const ui_diff_file *f, const ui_diff_text *x, int change, bool any) {
    if (test_add.want && add_note(ui, thread, root, f, x, change, test_add.text)) test_add.want = false;   /* (self test: until the view has the change's rows) */
    if (kit_icon_button(ui, CUI_ICON_MESSAGE_SQUARE, any ? TR(notes_add_tip) : TR(notes_pick_tip)) && any) {
        draft[0] = 0;
        cui_popover_open(ui, "note-card");
    }
    if (!kit_popover_begin_ex(ui, "note-card", &(kit_popover_opts){ .placement = CUI_PLACE_BOTTOM_END, .width = 380, .pad = 10, .gap = 8 })) return;
    kit_text(ui, TR(notes_add_title), .small = true, .tone = KIT_TONE_MUTED);
    kit_textarea(ui, "note-text", draft, sizeof draft, .placeholder = TR(notes_placeholder), .autofocus = true, .framed = true, .height = 72);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .justify = CUI_JUSTIFY_END) {
        if (kit_button(ui, "note-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) cui_popover_close(ui, "note-card");
        bool save = kit_button(ui, "note-save", TR(notes_save), KIT_BUTTON_PRIMARY, draft[0] != 0) || (draft[0] && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_ENTER));
        if (save && add_note(ui, thread, root, f, x, change, draft)) { draft[0] = 0; cui_popover_close(ui, "note-card"); }
    }
    kit_popover_end(ui);
}

/* the thread the notes go to: the diff's own, else the one on that folder */
static ui_thread *receiver(int64_t thread, int64_t root) { return thread ? model_thread(thread) : ui_thread_on_root(root); }

/* all of this diff's notes as one message; they go once it is sent */
static void send_notes(cui_ctx *ui, ui_thread *to, int64_t thread, int64_t root) {
    yb_buf b = { 0 };
    yb_buf_puts(&b, TR(notes_message_head));
    yb_buf_puts(&b, "\n\n");
    int k = 0;
    const ui_tree *w = thread ? model_tree_root(root, NULL) : NULL;   /* plan 25: an attached worktree's: its files whole, the agent may be elsewhere */
    for (int i = 0; i < nnotes; i++) {
        const ui_note *n = &notes[i];
        if (!mine(n, thread, root) || n->sent) continue;
        char head[1300], file[1100];
        yb_snprintf(file, sizeof file, "%s%s%s", w && w->root != to->root ? w->path : "", w && w->root != to->root ? "/" : "", n->path);
        if (n->first == n->last) yb_snprintf(head, sizeof head, "%d. `%s:%d`%s\n", ++k, file, n->first, n->old_side ? TR(notes_removed) : "");
        else yb_snprintf(head, sizeof head, "%d. `%s:%d-%d`%s\n", ++k, file, n->first, n->last, n->old_side ? TR(notes_removed) : "");
        yb_buf_puts(&b, head);
        if (n->quote[0]) { yb_buf_puts(&b, "```\n"); yb_buf_puts(&b, n->quote); yb_buf_puts(&b, "\n```\n"); }
        yb_buf_puts(&b, n->text);
        yb_buf_puts(&b, "\n\n");
    }
    ui_cmd(CMD_PROMPT, 0, to->id, b.p, NULL, 0, 0);   /* queued when it is working */
    yb_buf_free(&b);
    for (int i = 0; i < nnotes; i++)   /* F8: kept, marked sent: resolved once the agent's turn on them ended */
        if (mine(&notes[i], thread, root) && !notes[i].sent) { notes[i].sent = true; notes[i].sent_turn = to->turn_count; notes[i].sent_to = to->id; }
    char t[96];
    TRF(t, sizeof t, notes_sent, TN("n", k));
    kit_toast(ui, t, 1);
}

static bool test_send;
void ui_notes_test_send(void) { test_send = true; }

/* Over the diff: the notes written on it, each "path:line  note" (a click goes back to it, x drops it), then
 * "Send to the agent" and "Clear". */
void ui_notes_bar(cui_ctx *ui, int64_t thread, int64_t root) {
    int count = ui_notes_count(thread, root);
    if (!count) { test_send = false; return; }
    const kit_palette *p = kit_pal();
    ui_thread *to = receiver(thread, root);
    cui_column(ui, .width = CUI_FILL, .pad_x = 14, .pad_y = 8, .gap = 4, .bg = kit_c(kit_alpha(p->accent_fill, 0.08f))) {
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            char n[64];
            TRF(n, sizeof n, notes_count, TN("n", count));
            int fresh = unsent(thread, root);
            kit_text(ui, n, .small = true, .medium = true, .fill = true, .nowrap = true);
            if (kit_button(ui, "notes-clear", TR(notes_clear), KIT_BUTTON_GHOST, true)) {
                int keep = 0;
                for (int i = 0; i < nnotes; i++) if (!mine(&notes[i], thread, root)) notes[keep++] = notes[i];
                nnotes = keep;
            }
            bool send = kit_button_ex(ui, "notes-send", TR(notes_send), KIT_BUTTON_PRIMARY, to != NULL && fresh, to ? NULL : TR(notes_no_thread)) || (test_send && fresh);
            test_send = false;
            if (send && to) send_notes(ui, to, thread, root);
        }
        for (int i = 0; i < nnotes; i++) {
            ui_note *n = &notes[i];
            if (!mine(n, thread, root)) continue;
            cui_push_id_int(ui, i);
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                char where[600];
                if (n->first == n->last) yb_snprintf(where, sizeof where, "%s:%d", n->path, n->first);
                else yb_snprintf(where, sizeof where, "%s:%d-%d", n->path, n->first, n->last);
                if (kit_link(ui, "note-go", where)) {   /* back to it: its file, its change */
                    for (int k = 0; k < M.ndiff; k++) if (!strcmp(M.diff_files[k].path, n->path)) M.diff_selected = k;
                    go_change = n->change;
                }
                kit_text(ui, n->text, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .nowrap = true);
                if (n->sent && !resolvable(n)) kit_text(ui, TR(notes_sent_tag), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
                bool done = false;
                if (n->sent && resolvable(n) && kit_checkbox(ui, "note-resolved", TR(notes_resolved), &done) && done) {   /* F8: resolved: it goes */
                    memmove(&notes[i], &notes[i + 1], sizeof notes[0] * (size_t)(nnotes - i - 1));
                    nnotes--;
                    cui_pop_id(ui);
                    break;
                }
                if (kit_tool(ui, "note-drop", KIT_TOOL_CLOSE, false, true, 0, TR(notes_remove), KIT_BUTTON_SMALL, KIT_BUTTON_SMALL)) {
                    memmove(&notes[i], &notes[i + 1], sizeof notes[0] * (size_t)(nnotes - i - 1));
                    nnotes--;
                    cui_pop_id(ui);
                    break;
                }
            }
            cui_pop_id(ui);
        }
    }
    kit_separator(ui);
}

/* self test (F8) */
void ui_notes_test(int64_t thread, int64_t root, int *total, int *sent, int *resolvable_n) {
    *total = *sent = *resolvable_n = 0;
    for (int i = 0; i < nnotes; i++) {
        if (!mine(&notes[i], thread, root)) continue;
        (*total)++;
        *sent += notes[i].sent;
        *resolvable_n += resolvable(&notes[i]);
    }
}
void ui_notes_test_resolve(int64_t thread, int64_t root) {
    int keep = 0;
    for (int i = 0; i < nnotes; i++) if (!(mine(&notes[i], thread, root) && resolvable(&notes[i]))) notes[keep++] = notes[i];
    nnotes = keep;
}
