/* The editor's context menu actions (editor_internal.h): paste, copy a reference, bookmarks, format, ask the
 * agent about the selection. Split from editor.c (S1). */
#include "ui/editor/editor_internal.h"

void paste(cui_ctx *ui) {
    if (D.read_only) return;
    const char *clip = cui_get_clipboard_text(ui);
    if (clip && *clip) { ed_action act = { 0, false, false, false, clip, strlen(clip) }; apply_all(ui, &act, YC_EDIT_OTHER); }
}

/* "path:line", or "path:first-last" over a selection's lines (Winc's copy reference) */
void copy_reference(void) {
    if (!D.text || !D.path) return;
    size_t a = sel_from(), b = sel_to();
    size_t l0 = yc_text_line_of(D.text, a) + 1, l1 = yc_text_line_of(D.text, b > a ? b - 1 : b) + 1;
    char ref[1100];
    if (l0 == l1) yc_snprintf(ref, sizeof ref, "%s:%zu", D.path, l0);
    else yc_snprintf(ref, sizeof ref, "%s:%zu-%zu", D.path, l0, l1);
    cui_set_clipboard_text(D.ui, ref);
}

bool line_bookmarked(void) { return D.text && D.bm && yc_bookmarks_has(D.bm, yc_text_line_of(D.text, D.caret)); }
void toggle_bookmark(void) { if (D.text && D.bm) yc_bookmarks_toggle(D.bm, yc_text_line_of(D.text, D.caret)); }

/* the document through its language's formatter (core/fs/format.c): one edit when the answer comes,
 * dropped when the text was edited meanwhile */
void format_doc(void) {
    static int counter;
    if (!D.text || !D.path || D.format_seq) return;
    if (D.read_only) { yc_replace(&M.toast_text, TR(editor_read_only)); M.toast_tone = 0; return; }
    size_t n = yc_text_len(D.text);
    char *s = yc_text_dup(D.text, 0, n);
    D.format_seq = ++counter;
    D.format_ver = yc_history_version(D.hist);
    ui_cmd(CMD_FORMAT, 0, D.root, D.path, s, 0, D.format_seq);
    free(s);
}

void ask_agent(void) {
    ui_thread *t = M.selected > 0 ? model_thread(M.selected) : NULL;
    if (t && t->root != D.root) t = NULL;
    for (int i = 0; i < M.nthreads && !t; i++) if (M.threads[i]->root == D.root) t = M.threads[i];   /* newest first */
    ui_project *pr = model_root_project(D.root);
    bool draft = !t && pr && pr->root == D.root;   /* no thread on the project's folder: its draft, which becomes one */
    if (draft) t = model_draft(pr->id, true);
    if (!t) {
        yc_replace(&M.toast_text, TRS(editor_ask_no_thread, TS("keys", ui_keys(UI_K_NEW_THREAD))));
        M.toast_tone = 0;
        return;
    }
    size_t a = sel_from(), b = sel_to();
    size_t l0 = yc_text_line_of(D.text, a) + 1, l1 = yc_text_line_of(D.text, b > a ? b - 1 : b) + 1;
    char *code = yc_text_dup(D.text, a, b - a);
    char head[512];
    if (l0 == l1) yc_snprintf(head, sizeof head, "%s```%s:%zu\n", ui_draft(t)[0] ? "\n\n" : "", D.path ? D.path : "", l0);
    else yc_snprintf(head, sizeof head, "%s```%s:%zu-%zu\n", ui_draft(t)[0] ? "\n\n" : "", D.path ? D.path : "", l0, l1);
    size_t used = strlen(ui_draft(t)), cap = UI_DRAFT_CAP;
    int w = yc_snprintf(ui_draft(t) + used, cap - used, "%s%s%s```\n", head, code, code[0] && code[strlen(code) - 1] == '\n' ? "" : "\n");
    if (w < 0 || (size_t)w >= cap - used) {   /* too long for the composer: nothing half added */
        ui_draft(t)[used] = 0;
        yc_replace(&M.toast_text, TR(editor_ask_too_long));
        M.toast_tone = 2;
    } else if (draft) ui_new_thread(pr->id, false);
    else ui_tab_open_thread(t->id);
    free(code);
}

/* lint step 2, "Fix the problems": the file's errors and warnings as a message in the composer of the thread on its
 * folder (as ask_agent finds it), each "path:line: what  `the line`"; not sent: the person reads it first */
#define FIX_MAX 20   /* problems in the message; past them "and N more" */
bool ed_fix_problems(void) {
    int n = 0, nsp;
    const yc_problem *sp = ed_problems(&nsp);
    for (int k = 0; k < nsp; k++) n += sp[k].level <= YC_PROB_WARNING;
    if (!D.text || !n) return false;
    ui_thread *t = M.selected > 0 ? model_thread(M.selected) : NULL;
    if (t && t->root != D.root) t = NULL;
    for (int i = 0; i < M.nthreads && !t; i++) if (M.threads[i]->root == D.root) t = M.threads[i];
    ui_project *pr = model_root_project(D.root);
    bool draft = !t && pr && pr->root == D.root;
    if (draft) t = model_draft(pr->id, true);
    if (!t) {
        yc_replace(&M.toast_text, TRS(editor_ask_no_thread, TS("keys", ui_keys(UI_K_NEW_THREAD))));
        M.toast_tone = 0;
        return false;
    }
    yc_buf b = { 0 };
    char *head = yc_printf("%s%s\n", ui_draft(t)[0] ? "\n\n" : "", TRS(editor_fix_head, TS("path", D.path ? D.path : "")));
    yc_buf_puts(&b, head);
    free(head);
    int shown = 0;
    for (int k = 0; k < nsp && shown < FIX_MAX; k++) {
        const yc_problem *p = &sp[k];
        if (p->level > YC_PROB_WARNING) continue;
        char code[200] = "";
        if (p->line < yc_text_lines(D.text)) {
            size_t ls = yc_text_line_start(D.text, p->line), le = yc_text_line_end(D.text, p->line);
            size_t len = le - ls < sizeof code - 1 ? le - ls : sizeof code - 1;
            char *c = yc_text_dup(D.text, ls, len);
            size_t i = 0;
            while (c[i] == ' ' || c[i] == '\t') i++;
            yc_snprintf(code, sizeof code, "%s", c + i);
            free(c);
        }
        char *row = yc_printf("- %s:%u: %s%s%s%s\n", D.path ? D.path : "", p->line + 1, ed_problem_text(p), code[0] ? "  `" : "", code, code[0] ? "`" : "");
        yc_buf_puts(&b, row);
        free(row);
        shown++;
    }
    if (n > shown) { char *more = yc_printf("%s\n", TRS(editor_fix_more, TN("n", n - shown))); yc_buf_puts(&b, more); free(more); }
    size_t used = strlen(ui_draft(t));
    bool fits = used + b.len < UI_DRAFT_CAP;
    if (fits) memcpy(ui_draft(t) + used, b.p, b.len + 1);
    yc_buf_free(&b);
    if (!fits) { yc_replace(&M.toast_text, TR(editor_ask_too_long)); M.toast_tone = 2; return false; }
    if (draft) ui_new_thread(pr->id, false);
    else ui_tab_open_thread(t->id);
    t->want_focus = true;
    return true;
}
