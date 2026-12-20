/* The editor's find bar and its matches (editor_internal.h): the query, case, word, regular expression, the
 * filter of matching lines, replace one or all. Split from editor.c (S1). */
#include "ui/editor/editor_internal.h"

/* ---- find and replace ---- */


long ed_find_runs;

void find_clear(void) {
    free(FD.at);
    free(FD.len);
    free(FD.rows);
    FD.rows = NULL;
    FD.nrows = FD.rows_cap = 0;
    FD.at = FD.len = NULL;
    FD.n = 0;
    FD.cur = -1;
    FD.last[0] = 0;
    FD.last_text = NULL;
    FD.pend_gen = 0;
}


/* every match of the query in the text, worked out again when either changes: the search view's
 * matching (text/searchmatch.c), so case, whole words and regular expressions work alike */
typedef struct { const char *base; int cap; } find_collect;

static bool find_hit(void *user, int line, const char *text, size_t n, size_t col, size_t len) {
    (void)n;
    find_collect *c = user;
    if (FD.n == MAX_MATCHES) return false;
    if (line >= 0 && (!FD.nrows || FD.rows[FD.nrows - 1] != (size_t)line)) {   /* its line, once */
        if (FD.nrows == FD.rows_cap) {
            FD.rows_cap = FD.rows_cap ? FD.rows_cap * 2 : 64;
            FD.rows = realloc(FD.rows, sizeof *FD.rows * (size_t)FD.rows_cap);
        }
        FD.rows[FD.nrows++] = (size_t)line;
    }
    if (FD.n == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 64;
        FD.at = realloc(FD.at, sizeof *FD.at * (size_t)c->cap);
        FD.len = realloc(FD.len, sizeof *FD.len * (size_t)c->cap);
    }
    FD.at[FD.n] = (size_t)(text - c->base) + col;
    FD.len[FD.n++] = len;
    return true;
}

void find_update(void) {
    unsigned long v = D.hist ? yb_history_version(D.hist) : 0;
    if (FD.last_text == D.text && FD.last_version == v && FD.last_flags == FD.flags && !strcmp(FD.last, FD.query)) return;
    FD.pend_gen = 0;   /* searched here: one still out is not wanted */
    free(FD.at);
    free(FD.len);
    FD.at = FD.len = NULL;
    FD.n = 0;
    FD.nrows = 0;
    FD.bad = false;
    yb_snprintf(FD.last, sizeof FD.last, "%s", FD.query);
    FD.last_flags = FD.flags;
    FD.last_version = v;
    FD.last_text = D.text;
    if (!FD.query[0] || !D.text || yb_text_len(D.text) > EDIT_MAX) { FD.cur = -1; return; }
    ed_find_runs++;
    yb_search_pat *pat = yb_search_pat_new(FD.query, FD.flags);
    if (!pat) { FD.bad = true; FD.cur = -1; return; }
    size_t len = yb_text_len(D.text);
    char *all = yb_text_dup(D.text, 0, len);
    find_collect c = { all, 0 };
    yb_search_buffer(pat, all, len, find_hit, &c);
    yb_search_pat_free(pat);
    free(all);
    /* the current one: the first at or after the caret */
    FD.cur = FD.n ? 0 : -1;
    for (int k = 0; k < FD.n; k++) if (FD.at[k] >= (D.caret < D.anchor ? D.caret : D.anchor)) { FD.cur = k; break; }
}

/* each frame (U12): a large text's search out on the analysis thread: at once for a new query or toggle, FIND_SETTLE
 * after typing stops for an edit, the matches it had shown meanwhile (the ones past the text's end dropped). Small texts,
 * and the bar's own actions (next, replace), search here at once (find_update) */
void find_update_frame(void) {
    unsigned long v = D.hist ? yb_history_version(D.hist) : 0;
    bool same_q = FD.last_flags == FD.flags && !strcmp(FD.last, FD.query);
    if (FD.last_text == D.text && FD.last_version == v && same_q) return;
    size_t n = D.text ? yb_text_len(D.text) : 0;
    if (!FD.query[0] || n <= AN_INLINE || n > EDIT_MAX) { FD.pend_gen = 0; find_update(); return; }
    if (FD.pend_gen && FD.pend_ver == v && FD.pend_text == D.text && FD.pend_flags == FD.flags && !strcmp(FD.pend_q, FD.query)) return;   /* out */
    double now = yb_now();
    if (v != FD.edit_ver) { FD.edit_ver = v; FD.edit_at = now; }
    if (same_q && FD.last_text == D.text && now - FD.edit_at < FIND_SETTLE) {   /* typing: the old matches, the ones still inside */
        while (FD.n && FD.at[FD.n - 1] + FD.len[FD.n - 1] > n) FD.n--;
        int lines = yb_text_lines(D.text);
        while (FD.nrows && FD.rows[FD.nrows - 1] >= (size_t)lines) FD.nrows--;
        if (FD.cur >= FD.n) FD.cur = FD.n - 1;
        cui_request_wakeup(D.ui, (float)(FIND_SETTLE - (now - FD.edit_at)) + 0.01f);
        return;
    }
    yb_search_pat *pat = yb_search_pat_new(FD.query, FD.flags);
    if (!pat) { FD.pend_gen = 0; find_update(); return; }   /* (says it does not parse) */
    static unsigned long gen_next;
    unsigned long gen = ++gen_next;
    char *all = yb_text_dup(D.text, 0, n);
    if (!ed_an_find(ed_doc_uid(), v, all, n, pat, gen)) { FD.pend_gen = 0; find_update(); return; }   /* no thread: here */
    ed_find_runs++;
    FD.pend_gen = gen;
    FD.pend_ver = v;
    FD.pend_text = D.text;
    FD.pend_flags = FD.flags;
    yb_snprintf(FD.pend_q, sizeof FD.pend_q, "%s", FD.query);
}

void find_step(int dir) {
    find_update();
    if (!FD.n) return;
    FD.cur = FD.cur < 0 ? 0 : (FD.cur + dir + FD.n) % FD.n;
    D.anchor = FD.at[FD.cur];
    move_to(FD.at[FD.cur] + FD.len[FD.cur], true);
}

void find_open(bool replace) {
    FD.open = true;
    FD.replace = FD.replace || replace;
    FD.focus_query = true;
    /* the selection, when it is one short line, becomes the query */
    if (D.text && D.caret != D.anchor) {
        size_t a = D.caret < D.anchor ? D.caret : D.anchor, b = D.caret < D.anchor ? D.anchor : D.caret;
        if (b - a < sizeof FD.query) {
            char *s = yb_text_dup(D.text, a, b - a);
            if (!strchr(s, '\n')) yb_snprintf(FD.query, sizeof FD.query, "%s", s);
            free(s);
        }
    }
}

/* ---- the find bar: over the editor's top right (Winc: 488 wide, 8 down, rows of 36, radius 10) ---- */

/* the replacement for match k: the text as typed, or with a regular expression's $0..$9 filled in
 * from that match (malloc'd, *n its length) */
static char *replacement(int k, size_t *n) {
    if (!(FD.flags & YB_SEARCH_REGEX)) { *n = strlen(FD.repl); return yb_strdup(FD.repl); }
    char *m = yb_text_dup(D.text, FD.at[k], FD.at[k] + FD.len[k]);
    yb_search_pat *pat = yb_search_pat_new(FD.query, FD.flags);
    int count = 0;
    char *out = pat ? yb_search_replace_buffer(pat, m, FD.len[k], FD.repl, n, &count) : NULL;
    yb_search_pat_free(pat);
    if (!out) { out = m; *n = FD.len[k]; } else free(m);   /* matched alone it no longer does (a look at its context): kept */
    return out;
}

static void replace_one(void) {
    find_update();
    if (FD.cur < 0 || D.read_only) return;
    size_t at = FD.at[FD.cur], rn = 0;
    char *r = replacement(FD.cur, &rn);
    D.anchor = at;
    D.caret = at + FD.len[FD.cur];
    insert(r, rn, YB_EDIT_OTHER);
    free(r);
    find_update();
    find_step(0);
}

void replace_all(void) {
    find_update();
    if (!FD.n || D.read_only) return;
    yb_history_begin(D.hist, D.anchor, D.caret);
    size_t first = FD.at[0], first_n = 0;
    for (int k = FD.n - 1; k >= 0; k--) {   /* last first: the offsets before it stay */
        size_t rn = 0;
        char *r = replacement(k, &rn);
        yb_history_replace(D.hist, D.text, FD.at[k], FD.len[k], r, rn);
        if (!k) first_n = rn;
        free(r);
    }
    D.caret = D.anchor = first + first_n;
    yb_history_commit(D.hist, D.anchor, D.caret, YB_EDIT_OTHER, 0, cui_time(D.ui));
    yb_highlighter_invalidate_from(D.hl, yb_text_line_of(D.text, first));
    find_update();
}

/* Winc's draw_search_bar (view/overlays.rs, layout/overlays.rs SearchParts): a card 488 wide, rows of
 * 36. The first: the arrow that opens the replacement, the query with the count at its right, the
 * toggles for case, whole words and regular expressions, a line, Previous, Next and Close. Opened,
 * the second under a line: the replacement, and Replace and Replace all under Next and Close. */

typedef struct { bool lit; } find_line_paint;
static void paint_find_line(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), kit_over(kit_pal()->popup_bg, kit_pal()->popup_border));
}

static int find_field(cui_ctx *ui, const char *id, char *buf, size_t cap, const char *placeholder, bool autofocus) {
    return kit_input(ui, id, buf, cap, .placeholder = placeholder, .autofocus = autofocus, .height = FIND_B);
}

void find_bar(cui_ctx *ui, cui_id editor_id) {
    const kit_palette *p = kit_pal();
    float w = D.area.w - 48 < SEARCH_W ? D.area.w - 48 : SEARCH_W;
    find_update_frame();   /* (a large text's: on the analysis thread, U12) */
    bool can_step = FD.n > 0, can_replace = !D.read_only;
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END, .pad_top = 8, .pad_right = KIT_SCROLLBAR_HIT + 8) {
        cui_column(ui, .width = CUI_PX(w), .bg = kit_c(p->popup_bg), .border = 1, .border_color = kit_over(p->popup_bg, p->popup_border),
                   .radius = KIT_RADIUS_BAR, .elevation = CUI_ELEVATION_FLOATING) {
            cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_BAR_HEIGHT), .align = CUI_ALIGN_CENTER, .pad_x = 6, .gap = 2) {
                float turn = cui_animate(ui, cui_make_id(ui, "find-turn"), FD.replace ? 1.0f : 0.0f);
                if (kit_tool(ui, "find-expand", KIT_TOOL_CHEVRON, false, can_replace, turn, FD.replace ? TR(search_hide_replace) : TR(search_replace), FIND_B, FIND_B)) {
                    FD.replace = !FD.replace;
                    FD.focus_repl = FD.replace;
                }
                cui_gap(ui, 4);
                int r = find_field(ui, "find-query", FD.query, sizeof FD.query, TR(editor_find), FD.focus_query);
                FD.focus_query = false;
                if (r & CUI_SUBMITTED) find_step((cui_key_mods(ui) & CUI_MOD_SHIFT) ? -1 : 1);
                char count[48] = "";
                if (FD.bad) yb_snprintf(count, sizeof count, "%s", TR(editor_not_regex));
                else if (FD.query[0] && !FD.n) yb_snprintf(count, sizeof count, "%s", TR(search_none));
                else if (FD.n) yb_snprintf(count, sizeof count, FD.cur >= 0 ? "%d/%d" : "%d", FD.cur >= 0 ? FD.cur + 1 : FD.n, FD.n);
                if (count[0]) kit_text(ui, count, .small = true, .tone = FD.bad || (FD.query[0] && !FD.n) ? KIT_TONE_ERROR : KIT_TONE_DIM, .nowrap = true);
                cui_gap(ui, 8);
                static const struct { int kind, flag, tip; } toggles[3] = {
                    { KIT_TOOL_CASE, YB_SEARCH_CASE, TR_search_case }, { KIT_TOOL_WORD, YB_SEARCH_WORD, TR_search_word }, { KIT_TOOL_REGEX, YB_SEARCH_REGEX, TR_search_regex } };
                for (int k = 0; k < 3; k++) {
                    char id[16];
                    yb_snprintf(id, sizeof id, "find-opt-%d", k);
                    if (kit_tool(ui, id, toggles[k].kind, (FD.flags & toggles[k].flag) != 0, true, 0, yc_tr(toggles[k].tip), FIND_TOGGLE, FIND_B)) FD.flags ^= toggles[k].flag;
                }
                if (kit_tool(ui, "find-only", KIT_TOOL_FILTER, FD.only, true, 0, TR(editor_only_matches), FIND_TOGGLE, FIND_B)) {
                    FD.only = !FD.only;
                    D.reveal = true;   /* the caret's line stays in view */
                }
                cui_gap(ui, 3);
                cui_canvas(ui, "find-line", CUI_PX(1), CUI_PX(KIT_BAR_HEIGHT - 20), paint_find_line, NULL, 0);
                cui_gap(ui, 4);
                if (kit_tool(ui, "find-prev", KIT_TOOL_UP, false, can_step, 0, TRS(editor_previous, TS("keys", "\xe2\x87\xa7\xe2\x86\xa9")), FIND_B, FIND_B)) find_step(-1);
                if (kit_tool(ui, "find-next", KIT_TOOL_DOWN, false, can_step, 0, TRS(editor_next, TS("keys", "\xe2\x86\xa9")), FIND_B, FIND_B)) find_step(1);
                if (kit_tool(ui, "find-close", KIT_TOOL_CLOSE, false, true, 0, TR(editor_close), FIND_B, FIND_B) || cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
                    FD.open = false;
                    cui_request_component_focus(ui, editor_id);
                }
            }
            if (FD.replace && can_replace) {
                cui_row(ui, .width = CUI_FILL, .pad_left = 6 + FIND_B + 6, .pad_right = 6) {
                    cui_canvas(ui, "find-rule", CUI_FILL, CUI_PX(1), paint_find_line, NULL, 0);
                }
                cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_BAR_HEIGHT - 1), .align = CUI_ALIGN_CENTER, .pad_left = 6 + FIND_B + 6, .pad_right = 6, .gap = 2) {
                    int r = find_field(ui, "find-repl", FD.repl, sizeof FD.repl, TR(search_replace), FD.focus_repl);
                    FD.focus_repl = false;
                    if (r & CUI_SUBMITTED) replace_one();
                    cui_gap(ui, 8);
                    if (kit_tool(ui, "find-replace", KIT_TOOL_REPLACE, false, can_step, 0, FD.flags & YB_SEARCH_REGEX ? TR(editor_replace_regex) : TR(search_replace), FIND_B, FIND_B))
                        replace_one();
                    if (kit_tool(ui, "find-replace-all", KIT_TOOL_REPLACE_ALL, false, can_step, 0, TR(search_replace_all), FIND_B, FIND_B)) replace_all();
                }
            }
        }
    }
}
