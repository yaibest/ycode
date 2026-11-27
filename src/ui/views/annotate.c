/* Review notes on a diff (research/ycode-竞品差距与借鉴.html 5.1, after Orca's "Annotate AI Diff"): pick a
 * change in the diff tab, write what should change there; the notes gather over the diff, a click goes back
 * to one, and "Send to the agent" puts them all in one message (the file and lines, the code, the note), so
 * the agent revises once, not once a note. Queued like any message when it is working. The notes are the
 * UI's (per thread, or per folder for the working tree), at most UI_NOTES, kept for this run. */
#include "ui/ui_internal.h"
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
    snprintf(n->path, sizeof n->path, "%s", f->path);
    n->first = first + 1;
    n->last = last + 1;
    n->old_side = old_side;
    n->change = change;
    quote_lines(n->quote, sizeof n->quote, old_side ? x->old_text : x->new_text, first, last);
    snprintf(n->text, sizeof n->text, "%s", text);
    return true;
}

/* self test: a note on the selected change, as the editor would save it */
static struct { char text[256]; bool want; } test_add;
void ui_notes_test_add(const char *text) { snprintf(test_add.text, sizeof test_add.text, "%s", text); test_add.want = true; }

/* The diff toolbar's "Note": a card under it to write the note on the selected change; Cmd+Enter saves. */
void ui_notes_button(cui_ctx *ui, int64_t thread, int64_t root, const ui_diff_file *f, const ui_diff_text *x, int change, bool any) {
    if (test_add.want) { test_add.want = false; add_note(ui, thread, root, f, x, change, test_add.text); }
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
    yc_buf b = { 0 };
    yc_buf_puts(&b, TR(notes_message_head));
    yc_buf_puts(&b, "\n\n");
    int k = 0;
    for (int i = 0; i < nnotes; i++) {
        const ui_note *n = &notes[i];
        if (!mine(n, thread, root)) continue;
        char head[700];
        if (n->first == n->last) snprintf(head, sizeof head, "%d. `%s:%d`%s\n", ++k, n->path, n->first, n->old_side ? TR(notes_removed) : "");
        else snprintf(head, sizeof head, "%d. `%s:%d-%d`%s\n", ++k, n->path, n->first, n->last, n->old_side ? TR(notes_removed) : "");
        yc_buf_puts(&b, head);
        if (n->quote[0]) { yc_buf_puts(&b, "```\n"); yc_buf_puts(&b, n->quote); yc_buf_puts(&b, "\n```\n"); }
        yc_buf_puts(&b, n->text);
        yc_buf_puts(&b, "\n\n");
    }
    ui_cmd(CMD_PROMPT, 0, to->id, b.p, NULL, 0, 0);   /* queued when it is working */
    yc_buf_free(&b);
    int keep = 0;
    for (int i = 0; i < nnotes; i++) if (!mine(&notes[i], thread, root)) notes[keep++] = notes[i];
    nnotes = keep;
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
    const yc_palette *p = ui_pal();
    ui_thread *to = receiver(thread, root);
    cui_column(ui, .width = CUI_FILL, .pad_x = 14, .pad_y = 8, .gap = 4, .bg = ui_c(yc_alpha(p->accent_fill, 0.08f))) {
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            char n[64];
            TRF(n, sizeof n, notes_count, TN("n", count));
            kit_text(ui, n, .small = true, .medium = true, .fill = true, .nowrap = true);
            if (kit_button(ui, "notes-clear", TR(notes_clear), KIT_BUTTON_GHOST, true)) {
                int keep = 0;
                for (int i = 0; i < nnotes; i++) if (!mine(&notes[i], thread, root)) notes[keep++] = notes[i];
                nnotes = keep;
            }
            bool send = kit_button_ex(ui, "notes-send", TR(notes_send), KIT_BUTTON_PRIMARY, to != NULL, to ? NULL : TR(notes_no_thread)) || test_send;
            test_send = false;
            if (send && to) send_notes(ui, to, thread, root);
        }
        for (int i = 0; i < nnotes; i++) {
            ui_note *n = &notes[i];
            if (!mine(n, thread, root)) continue;
            cui_push_id_int(ui, i);
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                char where[600];
                if (n->first == n->last) snprintf(where, sizeof where, "%s:%d", n->path, n->first);
                else snprintf(where, sizeof where, "%s:%d-%d", n->path, n->first, n->last);
                if (kit_link(ui, "note-go", where)) {   /* back to it: its file, its change */
                    for (int k = 0; k < M.ndiff; k++) if (!strcmp(M.diff_files[k].path, n->path)) M.diff_selected = k;
                    go_change = n->change;
                }
                kit_text(ui, n->text, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .nowrap = true);
                if (kit_tool(ui, "note-drop", KIT_TOOL_CLOSE, false, true, 0, TR(notes_remove), UI_BUTTON_SMALL, UI_BUTTON_SMALL)) {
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
