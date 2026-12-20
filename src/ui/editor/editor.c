/* The editor: a file's text (text/, a piece table; a file over 1 MB is mapped,
 * not read) drawn line by line in view only, colored by the syntax lexer
 * from per-line start states (syntax/highlighter.c) worked out at most 4000
 * lines a frame. One caret with a selection; typing, deleting, the arrows,
 * words, lines, pages, the clipboard, undo by transactions (text/history.c)
 * and saving (CMD_SAVE_FILE). The document text lives here, on the UI thread
 * (CLAUDE.md: the one exception to "the core owns state").
 *
 * Geometry and colors are Winc's (https://github.com/DEEIX-AI/Winc,
 * crates/winc-app/src/app/editor/editing.rs gutter_width, view/editor/area.rs,
 * theme.rs, Apache-2.0): code 12 on 18 high lines starting at the card's top
 * bar; the gutter is max(2, digits) cells plus 18 on each side, numbers right
 * aligned 18 in from its edge, the caret's line number brighter; the text 8
 * after the gutter; a 6 wide scrollbar 1 in from the right; the caret line
 * tinted, the selection in the theme's selection color (paler without the
 * keyboard). */
#include "base/util.h"
#include "ui/editor/editor_internal.h"

static char sticky_seen[64];   /* the lines pinned last frame, for the self test */
ed_doc eds[YC_EDITORS];
ed_doc *ed = &eds[0];           /* the one the code below works on */
int caret_paints;   /* frames that painted a caret: the self test's check that it shows */

/* ---- the caret's slide ----
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-app/src/app/animation/caret.rs
 * (CaretMotion, ease), Apache-2.0. Modified: positions in the canvas, x from the text's left and y
 * from the canvas top. A move starts a slide of 120 ms from where the caret is drawn; moves close
 * together (a held arrow key) slide faster, down to a fifth of that, so it never lags behind. */
int ui_smooth_caret;                       /* 0 off (Winc's default), 1 snappy, 2 gliding */
static float caret_drawn_y, caret_target_y;  /* last frame, for the self test */
#define CARET_MOVE 0.12

static float caret_ease(int style, float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float e = 1;
    if (style == 1) { float r = cbrtf(t); e = 3 * r - 3 * r * r + t; }
    else if (style == 2) e = t * ((((-5.4f * t + 17.6f) * t - 20.6f) * t + 9.0f) * t + 0.4f);
    return e < 0 ? 0 : e > 1 ? 1 : e;
}

static void caret_painted(double now, float *x, float *y) {
    float t = D.cm.dur > 0 ? caret_ease(ui_smooth_caret, (float)((now - D.cm.start) / D.cm.dur)) : 1;
    *x = D.cm.fx + (D.cm.tx - D.cm.fx) * t;
    *y = D.cm.fy + (D.cm.ty - D.cm.fy) * t;
}

/* where to draw the caret this frame, the target being (x, y); true while it slides. edited: the
 * text changed since the last frame, so the caret goes there at once (VS Code's "explicit" smooth
 * caret: a slide for moves, none for typing) */
static bool caret_advance(double now, size_t pos, float x, float y, bool scrolled, bool edited, float *ox, float *oy) {
    if (!ui_smooth_caret) { D.cm.have = false; *ox = x; *oy = y; return false; }
    if (D.cm.moving && now - D.cm.start >= D.cm.dur) { D.cm.moving = false; D.cm.fx = D.cm.tx; D.cm.fy = D.cm.ty; }   /* settled */
    bool same_spot = fabsf(D.cm.tx - x) <= 0.1f && fabsf(D.cm.ty - y) <= 0.1f;
    if (!D.cm.have || D.cm.doc != (const void *)D.text || edited || (D.cm.pos == pos && !same_spot && !(D.cm.moving && scrolled))) {
        /* first, another document, an edit, or the same place drawn elsewhere (an edit above it): no slide */
        D.cm.have = true;
        D.cm.doc = D.text;
        D.cm.pos = pos;
        D.cm.fx = D.cm.tx = x;
        D.cm.fy = D.cm.ty = y;
        D.cm.moving = false;
        D.cm.dur = 0;
        *ox = x; *oy = y;
        return false;
    }
    if (D.cm.pos == pos) {   /* still going there; a scroll moves the target along */
        D.cm.tx = x;
        D.cm.ty = y;
        if (!D.cm.moving) { *ox = x; *oy = y; return false; }
        caret_painted(now, ox, oy);
        return true;
    }
    float px, py;
    if (D.cm.moving) caret_painted(now, &px, &py); else { px = D.cm.tx; py = D.cm.ty; }
    D.cm.urgency = D.cm.run && now - D.cm.run_start < CARET_MOVE ? fmaxf(D.cm.urgency * 0.8f, 0.2f) : 1;
    D.cm.run = true;
    D.cm.run_start = now;
    D.cm.pos = pos;
    D.cm.tx = x;
    D.cm.ty = y;
    if (fabsf(px - x) <= 0.1f && fabsf(py - y) <= 0.1f) { D.cm.moving = false; D.cm.fx = x; D.cm.fy = y; *ox = x; *oy = y; return false; }
    D.cm.fx = px;
    D.cm.fy = py;
    D.cm.start = now;
    D.cm.dur = CARET_MOVE * D.cm.urgency;
    D.cm.moving = true;
    *ox = px;
    *oy = py;
    return true;
}

/* ---- lines ---- */

static char line_buf[YB_SYN_MAX_LINE_CHARS * 4 + 8];

/* the line read last: the next one starts after it, with no walk down the piece tree (finding a
 * line's start counts the breaks in its piece, so reading a file line by line that way costs the
 * square of a piece's lines). Forgotten at each frame's start, as the text may have changed. */
static struct { const yb_text *t; size_t line, end; bool have; } read_at;

static void read_line_forget(void) { read_at.have = false; }

static bool read_line(void *user, size_t i, const char **bytes, size_t *len) {
    const yb_text *t = user;
    if (i >= yb_text_lines(t)) return false;
    size_t total = yb_text_len(t), s;
    if (read_at.have && read_at.t == t && i == read_at.line + 1 && read_at.end < total) s = read_at.end + 1;
    else s = yb_text_line_start(t, i);
    /* a short read first: most lines end well within it, and copying the whole buffer (40 KB) for
     * each line was most of the cost of catching the highlighter up after an edit */
    size_t room = total - s < sizeof line_buf ? total - s : sizeof line_buf;
    size_t n = yb_text_read(t, s, room < 512 ? room : 512, line_buf);
    const char *nl = memchr(line_buf, '\n', n);
    if (!nl && n < room) {   /* a longer line: the rest of what the buffer holds */
        n += yb_text_read(t, s + n, room - n, line_buf + n);
        nl = memchr(line_buf, '\n', n);
    }
    size_t e;
    if (nl) { e = s + (size_t)(nl - line_buf); n = (size_t)(nl - line_buf); }
    else if (s + n >= total) e = total;
    else e = yb_text_line_end(t, i);   /* longer than any line the lexer looks at: it keeps the state */
    read_at.t = t;
    read_at.line = i;
    read_at.end = e;
    read_at.have = true;
    *len = n;
    *bytes = line_buf;
    return true;
}

/* where the caret may stand at the end of a line: before a CRLF's '\r' */
size_t line_end_at(size_t line) {
    size_t e = yb_text_line_end(D.text, line);
    if (e > yb_text_line_start(D.text, line) && yb_text_byte(D.text, e - 1) == '\r') e--;
    return e;
}

static size_t cp_len(int b) { return b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : (b & 0xF8) == 0xF0 ? 4 : 1; }

/* x of byte `at` in its line, from the text's left edge: tabs to the next stop of 4 cells */
static float x_in_line(cui_ctx *ui, size_t line, size_t at) {
    size_t s = yb_text_line_start(D.text, line);
    char buf[MAX_DRAWN * 4];
    size_t n = at - s < sizeof buf ? at - s : sizeof buf;
    n = yb_text_read(D.text, s, n, buf);
    float x = 0, stop = TAB_COLS * D.cw;
    size_t run = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || buf[i] == '\t') {
            if (i > run) x += cui_measure_text(ui, CUI_FONT_MONO, UI_CODE_FONT, buf + run, (int)(i - run)).width;
            if (i < n) x = (floorf(x / stop + 0.001f) + 1) * stop;
            run = i + 1;
        }
    }
    return x;
}

/* the byte in `line` nearest to x */
static size_t at_x(cui_ctx *ui, size_t line, float x) {
    size_t s = yb_text_line_start(D.text, line), e = line_end_at(line), best = s;
    float px = 0, stop = TAB_COLS * D.cw;
    for (size_t i = s; i < e;) {
        int b = yb_text_byte(D.text, i);
        size_t len = cp_len(b);
        float w;
        if (b == '\t') w = (floorf(px / stop + 0.001f) + 1) * stop - px;
        else {
            char cp[4];
            size_t got = yb_text_read(D.text, i, len, cp);
            w = cui_measure_text(ui, CUI_FONT_MONO, UI_CODE_FONT, cp, (int)got).width;
        }
        if (x < px + w / 2) return i;
        px += w;
        i += len;
        best = i;
        if (px > x + 4000) break;
    }
    return best > e ? e : best;
}

/* ---- moving ---- */

static size_t prev_cp(size_t at) {
    if (!at) return 0;
    at--;
    while (at && (yb_text_byte(D.text, at) & 0xC0) == 0x80) at--;
    return at;
}

static size_t next_cp(size_t at) {
    size_t len = yb_text_len(D.text);
    if (at >= len) return len;
    return at + cp_len(yb_text_byte(D.text, at));
}

static int word_class(int b) {
    if (b < 0) return -1;
    if (b == ' ' || b == '\t') return 0;
    if (b == '\n' || b == '\r') return 3;
    if ((b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || b == '_' || b >= 0x80) return 1;
    return 2;
}

static size_t word_left(size_t at) {
    while (at && word_class(yb_text_byte(D.text, at - 1)) == 0) at--;
    if (!at) return 0;
    int k = word_class(yb_text_byte(D.text, at - 1));
    if (k == 3) return at - 1;
    while (at && word_class(yb_text_byte(D.text, at - 1)) == k) at--;
    return at;
}

static size_t word_right(size_t at) {
    size_t len = yb_text_len(D.text);
    while (at < len && word_class(yb_text_byte(D.text, at)) == 0) at++;
    if (at >= len) return len;
    int k = word_class(yb_text_byte(D.text, at));
    if (k == 3) return at + 1;
    while (at < len && word_class(yb_text_byte(D.text, at)) == k) at++;
    return at;
}

void move_to(size_t at, bool extend) {
    D.caret = at;
    if (!extend) D.anchor = at;
    D.reveal = true;
    D.blink_t = cui_time(D.ui);
}

static bool has_selection(void) { return D.caret != D.anchor; }

size_t sel_from(void) { return D.caret < D.anchor ? D.caret : D.anchor; }
size_t sel_to(void) { return D.caret < D.anchor ? D.anchor : D.caret; }

/* ---- editing ---- */

static size_t shifted(size_t pos, size_t at, size_t del, size_t ins);

void replace(size_t at, size_t del, const char *s, size_t n, int kind) {
    if (D.read_only || D.locked) {
        if (D.generated) { yb_replace(&M.toast_text, TR(editor_bot_generated)); M.toast_tone = 0; }   /* P5a: why */
        return;
    }
    if (D.nfold) {
        size_t l0 = yb_text_line_of(D.text, at), l1 = yb_text_line_of(D.text, at + del);
        long added = 0;
        for (size_t k = 0; k < n; k++) added += s[k] == '\n';
        folds_edited(l0, l1, added - (long)(l1 - l0));
    }
    if (D.batch) {   /* one caret of many: the edit goes into the open step, the other carets move with it */
        yb_history_replace(D.hist, D.text, at, del, s, n);
        for (int k = 0; k < D.nbatch; k++) {
            if (k == D.batch_self) continue;
            D.batch[k].anchor = shifted(D.batch[k].anchor, at, del, n);
            D.batch[k].caret = shifted(D.batch[k].caret, at, del, n);
        }
        D.caret = D.anchor = at + n;
        yb_highlighter_invalidate_from(D.hl, yb_text_line_of(D.text, at));
        D.want_x = -1;
        return;
    }
    yb_history_begin(D.hist, D.anchor, D.caret);
    yb_history_replace(D.hist, D.text, at, del, s, n);
    D.caret = D.anchor = at + n;
    yb_history_commit(D.hist, D.anchor, D.caret, kind, 0, cui_time(D.ui));
    yb_highlighter_invalidate_from(D.hl, yb_text_line_of(D.text, at));
    D.want_x = -1;
    D.reveal = true;
    D.blink_t = cui_time(D.ui);
}

void insert(const char *s, size_t n, int kind) { replace(sel_from(), sel_to() - sel_from(), s, n, kind); }

/* ---- the bracket next to the caret and its partner (Winc's matching_bracket, crates/winc-core/src/editing/movement.rs,
 * and matching_brace in view/editor/caret.rs, Apache-2.0): the one left of the caret first, then right; (), [] and {}
 * only, strings and comments not told apart; at most 20 000 bytes scanned, each line break counting one ---- */

#define BRACE_SCAN_LIMIT 20000

static long scan_bracket(size_t at, char open, char close, bool forward) {
    long depth = 0, budget = BRACE_SCAN_LIMIT;
    size_t len = yb_text_len(D.text);
    for (size_t i = at;; ) {
        if (--budget < 0) return -1;
        int c = yb_text_byte(D.text, i);
        depth += (c == open) - (c == close);
        if (depth == 0) return (long)i;
        if (forward) { if (++i >= len) return -1; }
        else { if (i == 0) return -1; i--; }
    }
}

/* the pair at the caret, smaller first; false none; cached until the caret or the text moves */
static bool matching_bracket(size_t *a, size_t *b) {
    static uint64_t seen_uid;   /* with the text: its address may be a closed file's, freed and given to the next one */
    static const yb_text *seen;
    static unsigned long version;
    static size_t at = (size_t)-1, ra, rb;
    static bool found;
    unsigned long v = yb_history_version(D.hist);
    uint64_t uid = ed_doc_uid();
    if (seen_uid == uid && seen == D.text && version == v && at == D.caret) { *a = ra; *b = rb; return found; }
    seen_uid = uid;
    seen = D.text;
    version = v;
    at = D.caret;
    found = false;
    size_t line = yb_text_line_of(D.text, D.caret), ls = yb_text_line_start(D.text, line), le = yb_text_line_end(D.text, line);
    size_t cand[2];
    int nc = 0;
    if (D.caret > ls) cand[nc++] = D.caret - 1;
    if (D.caret < le) cand[nc++] = D.caret;
    for (int k = 0; k < nc && !found; k++) {
        int c = yb_text_byte(D.text, cand[k]);
        char open, close;
        bool forward;
        switch (c) {
        case '(': open = '('; close = ')'; forward = true; break;
        case '[': open = '['; close = ']'; forward = true; break;
        case '{': open = '{'; close = '}'; forward = true; break;
        case ')': open = '('; close = ')'; forward = false; break;
        case ']': open = '['; close = ']'; forward = false; break;
        case '}': open = '{'; close = '}'; forward = false; break;
        default: continue;
        }
        long other = forward ? scan_bracket(cand[k], open, close, true) : scan_bracket(cand[k], close, open, false);
        if (other >= 0) {
            ra = cand[k] < (size_t)other ? cand[k] : (size_t)other;
            rb = cand[k] < (size_t)other ? (size_t)other : cand[k];
            found = true;
        }
    }
    *a = ra;
    *b = rb;
    return found;
}

/* ---- toggling comments (Winc's toggle_comment and toggle_block_comment, crates/winc-core/src/editing/edit.rs,
 * and Language::comment_prefix, Apache-2.0) ---- */

static const char *comment_prefix(const yb_language *l) {
    const char *c = l && l->line_comments ? l->line_comments[0] : NULL;
    if (!c) return NULL;
    static const char *const spaced[][2] = { { "#", "# " }, { "//", "// " }, { "--", "-- " }, { ";", "; " }, { "%", "% " }, { "::", ":: " } };
    for (size_t i = 0; i < sizeof spaced / sizeof spaced[0]; i++) if (!strcmp(c, spaced[i][0])) return spaced[i][1];
    return c;
}

static size_t leading_blank(size_t ls, size_t le) {
    size_t i = ls;
    while (i < le) { int c = yb_text_byte(D.text, i); if (c != ' ' && c != '\t') break; i++; }
    return i - ls;
}

static bool text_at(size_t at, size_t end, const char *s) {
    size_t n = strlen(s);
    if (at + n > end) return false;
    for (size_t i = 0; i < n; i++) if (yb_text_byte(D.text, at + i) != (unsigned char)s[i]) return false;
    return true;
}

/* positions after an edit at `at` that took del bytes and put in ins */
static size_t shifted(size_t pos, size_t at, size_t del, size_t ins) {
    if (pos <= at) return pos;
    if (pos >= at + del) return pos - del + ins;
    return at + ins;
}

static void edit_keep(size_t at, size_t del, const char *s, size_t n) {
    yb_history_replace(D.hist, D.text, at, del, s, n);
    D.caret = shifted(D.caret, at, del, n);
    D.anchor = shifted(D.anchor, at, del, n);
}

/* the lines the selection covers; one that it reaches only at its start is left out */
static void selected_lines(size_t *first, size_t *last) {
    *first = yb_text_line_of(D.text, sel_from());
    *last = yb_text_line_of(D.text, sel_to());
    if (*last > *first && sel_to() == yb_text_line_start(D.text, *last)) (*last)--;
}
void ed_selected_lines(size_t *first, size_t *last) { selected_lines(first, last); }   /* (typing.c) */
void ed_edit_keep(size_t at, size_t del, const char *s, size_t n) { edit_keep(at, del, s, n); }

static void toggle_comment(void) {
    if (D.read_only || D.locked) return;
    const yb_language *l = D.path ? ui_syn_detect(D.path) : NULL;
    const char *prefix = comment_prefix(l);
    size_t first, last;
    selected_lines(&first, &last);
    yb_history_begin(D.hist, D.anchor, D.caret);
    bool changed = false;
    if (prefix) {
        char trimmed[16];
        yb_snprintf(trimmed, sizeof trimmed, "%s", prefix);
        for (size_t k = strlen(trimmed); k && trimmed[k - 1] == ' ';) trimmed[--k] = 0;
        bool all = true, any = false;
        size_t column = (size_t)-1;
        for (size_t ln = first; ln <= last; ln++) {
            size_t ls = yb_text_line_start(D.text, ln), le = yb_text_line_end(D.text, ln), ind = leading_blank(ls, le);
            if (ls + ind >= le) continue;   /* blank */
            any = true;
            if (!text_at(ls + ind, le, trimmed)) all = false;
            if (ind < column) column = ind;
        }
        if (!any) { yb_history_commit(D.hist, D.anchor, D.caret, YB_EDIT_OTHER, 0, cui_time(D.ui)); return; }
        for (size_t ln = last + 1; ln-- > first;) {   /* the last line first: the earlier offsets stay */
            size_t ls = yb_text_line_start(D.text, ln), le = yb_text_line_end(D.text, ln), ind = leading_blank(ls, le);
            if (ls + ind >= le) continue;
            if (all) {
                const char *rm = text_at(ls + ind, le, prefix) ? prefix : trimmed;
                edit_keep(ls + ind, strlen(rm), "", 0);
            } else edit_keep(ls + column, 0, prefix, strlen(prefix));
            changed = true;
        }
    } else if (l && l->block_comments && l->block_comments[0].open) {   /* CSS, HTML: the lines wrapped whole */
        const char *open = l->block_comments[0].open, *close = l->block_comments[0].close;
        long top = -1, bottom = -1;
        for (size_t ln = first; ln <= last; ln++) {
            size_t ls = yb_text_line_start(D.text, ln), le = yb_text_line_end(D.text, ln);
            if (ls + leading_blank(ls, le) < le) { if (top < 0) top = (long)ln; bottom = (long)ln; }
        }
        if (top >= 0) {
            size_t ts = yb_text_line_start(D.text, (size_t)top), start = ts + leading_blank(ts, yb_text_line_end(D.text, (size_t)top));
            size_t end = yb_text_line_end(D.text, (size_t)bottom);
            while (end > start) { int c = yb_text_byte(D.text, end - 1); if (c != ' ' && c != '\t' && c != '\r') break; end--; }
            size_t on = strlen(open), cn = strlen(close);
            if (end - start >= on + cn && text_at(start, end, open) && text_at(end - cn, end, close)) {
                bool spaced = end - start >= on + cn + 2 && yb_text_byte(D.text, start + on) == ' ' && yb_text_byte(D.text, end - cn - 1) == ' ';
                size_t hn = on + spaced, fn = cn + spaced;
                edit_keep(end - fn, fn, "", 0);
                edit_keep(start, hn, "", 0);
            } else {
                char head[16], foot[16];
                yb_snprintf(head, sizeof head, "%s ", open);
                yb_snprintf(foot, sizeof foot, " %s", close);
                edit_keep(end, 0, foot, strlen(foot));
                edit_keep(start, 0, head, strlen(head));
            }
            changed = true;
        }
    }
    yb_history_commit(D.hist, D.anchor, D.caret, YB_EDIT_OTHER, 0, cui_time(D.ui));
    if (changed) yb_highlighter_invalidate_from(D.hl, first);
    D.reveal = true;
}

/* a line break that keeps the line's indent, and more (typing.c: a pair split, a comment or a list continued) */
static void newline(void) { ed_newline(); }

static void delete_back(bool word) {
    if (has_selection()) { insert("", 0, YB_EDIT_DELETING); return; }
    if (!word && ed_delete_pair()) return;   /* "(|)": both */
    size_t to = D.caret, from = word ? word_left(to) : prev_cp(to);
    if (from < to) { D.anchor = from; insert("", 0, YB_EDIT_DELETING); }
}

static void delete_forward(bool word) {
    if (has_selection()) { insert("", 0, YB_EDIT_DELETING); return; }
    size_t from = D.caret, to = word ? word_right(from) : next_cp(from);
    if (to > from) { D.anchor = to; insert("", 0, YB_EDIT_DELETING); }
}

/* what a key or typed text does at one caret: key 0 with text inserts it */

static void copy_selection(bool cut) {
    if (D.nex) {   /* several: each selection on its own line, in the file's order */
        struct ed_cursor all[MAX_CURSORS + 1];
        int n = 0;
        all[n++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
        for (int i = 0; i < D.nex; i++) all[n++] = D.ex[i];
        yb_buf b = { 0 };
        /* in the file's order */
        for (int i = 1; i < n; i++) {
            struct ed_cursor v = all[i];
            int j = i;
            size_t pv = v.caret < v.anchor ? v.caret : v.anchor;
            while (j > 0 && (all[j - 1].caret < all[j - 1].anchor ? all[j - 1].caret : all[j - 1].anchor) > pv) { all[j] = all[j - 1]; j--; }
            all[j] = v;
        }
        bool any = false;
        for (int i = 0; i < n; i++) {
            size_t lo = all[i].caret < all[i].anchor ? all[i].caret : all[i].anchor, hi = all[i].caret < all[i].anchor ? all[i].anchor : all[i].caret;
            if (hi == lo) continue;
            char *s = yb_text_dup(D.text, lo, hi - lo);
            if (any) yb_buf_append(&b, "\n", 1);
            yb_buf_append(&b, s, hi - lo);
            free(s);
            any = true;
        }
        if (any) { char *s = yb_buf_take(&b); cui_set_clipboard_text(D.ui, s); free(s); }
        yb_buf_free(&b);
        if (cut && any) { ed_action del = { 0, false, false, false, "", 0 }; apply_all(D.ui, &del, YB_EDIT_OTHER); }
        return;
    }
    if (!has_selection()) {   /* nothing selected: the caret's whole line, its break included */
        size_t ln = yb_text_line_of(D.text, D.caret), a = yb_text_line_start(D.text, ln), b = yb_text_line_start(D.text, ln + 1);
        if (b <= a) return;
        char *s = yb_text_dup(D.text, a, b - a);
        cui_set_clipboard_text(D.ui, s);
        free(s);
        if (cut && !D.read_only) { size_t c = D.caret; D.anchor = a; D.caret = b; insert("", 0, YB_EDIT_OTHER); D.anchor = D.caret = a < c ? a : c; }
        return;
    }
    char *s = yb_text_dup(D.text, sel_from(), sel_to() - sel_from());
    cui_set_clipboard_text(D.ui, s);
    free(s);
    if (cut) insert("", 0, YB_EDIT_OTHER);
}

void save(void) {
    if (!D.text || D.read_only || !dirty() || D.saving) return;
    size_t n = yb_text_len(D.text);
    char *s = yb_text_dup(D.text, 0, n);
    D.saving = yb_history_version(D.hist);
    ui_cmd(CMD_SAVE_FILE, 0, D.root, D.path, s, (int)n, 0);
    free(D.saving_text);
    D.saving_text = s;
}

void ui_editor_saved(int64_t root, const char *path, bool ok) {
    if (!D.text || D.root != root || !D.path || strcmp(D.path, path)) return;
    if (ok && D.saving) {
        D.saved = D.saving;
        free(D.base);
        D.base = D.saving_text;   /* what is on disk now */
        D.saving_text = NULL;
    }
    free(D.saving_text);
    D.saving_text = NULL;
    D.saving = 0;
}



bool ui_editor_dirty(int64_t root, const char *path) {   /* in any pane */
    ed_doc *was = ed;
    bool any = false;
    for (int i = 0; i < YC_EDITORS + nparked && !any; i++) {   /* the panes', then the parked ones */
        ed = i < YC_EDITORS ? &eds[i] : &parked[i - YC_EDITORS];
        any = D.text && D.root == root && D.path && path && !strcmp(D.path, path) && dirty();
    }
    ed = was;
    return any;
}

void ui_editor_use(int slot) { if (slot >= 0 && slot < YC_EDITORS) ed = &eds[slot]; }

/* on quit: every backup as the documents are now (edits undone back to the disk's leave none) */
void ui_editor_flush_backups(void) { backup_tick(-1); }

/* each frame, before anything is drawn: an editor has the keyboard only if it is drawn again (a
 * pane showing a thread keeps its editor's document, and that editor must not take the keys) */
void ui_editor_frame_begin(void) {
    for (int i = 0; i < YC_EDITORS; i++) { eds[i].was_focused = eds[i].focused; eds[i].focused = false; }
}

void ui_editor_move(int from, int to, int64_t root, const char *path) {
    if (from < 0 || from >= YC_EDITORS || to < 0 || to >= YC_EDITORS || from == to) return;
    ed_doc *f = &eds[from];
    if (!f->text || f->root != root || !f->path || !path || strcmp(f->path, path)) return;
    ed_doc tmp = eds[to];   /* the documents trade places; no pointer leads into an ed_doc */
    eds[to] = *f;
    *f = tmp;
}
int ui_editor_slot(void) { return (int)(ed - eds); }
void ui_editor_release(int slot) {   /* a pane closed: its editor gives the document back */
    if (slot < 0 || slot >= YC_EDITORS) return;
    ed_doc *was = ed;
    ed = &eds[slot];
    put_away();
    ed = was;
}

void undo(bool redo) {
    size_t a, c;
    long long origin;
    bool ok = redo ? yb_history_redo(D.hist, D.text, &a, &c, &origin) : yb_history_undo(D.hist, D.text, &a, &c, &origin);
    if (!ok) return;
    D.anchor = a;
    D.caret = c;
    /* a step's edits are around its selection, but one can reach further (an agent's): in files
     * of ordinary size the states are worked out again from the top */
    size_t line = yb_text_line_of(D.text, a < c ? a : c);
    yb_highlighter_invalidate_from(D.hl, yb_text_lines(D.text) < 200000 ? 0 : line);
    D.reveal = true;
}

/* ---- keys and text (from term.c's input hook, which sees them first) ---- */

static void vertical(cui_ctx *ui, int lines, bool extend) {
    size_t line = yb_text_line_of(D.text, D.caret), total = yb_text_lines(D.text);
    if (D.want_x < 0) D.want_x = x_in_line(ui, line, D.caret);
    long target = row_of(line) + lines;   /* rows: a folded block is stepped over */
    if (target < 0) { move_to(0, extend); return; }
    if ((size_t)target >= rows_total()) { move_to(yb_text_len(D.text), extend); return; }
    (void)total;
    float keep = D.want_x;
    move_to(at_x(ui, line_of_row(target), keep), extend);
    D.want_x = keep;
}

/* ---- many carets ---- */


/* the action at the primary caret (D.caret, D.anchor, D.want_x) */
static void apply_one(cui_ctx *ui, const ed_action *a) {
    size_t line = yb_text_line_of(D.text, D.caret);
    float page = D.area.h > 0 ? D.area.h : 600;
    int page_lines = (int)(page / UI_CODE_LINE) - 1;
    bool shift = a->shift, alt = a->alt, cmd = a->cmd;
    if (!a->key) { ed_type_text(a->text, a->n, YB_EDIT_TYPING); return; }   /* (a bracket or quote: its pair, typing.c) */
    switch (a->key) {
    case CUI_KEY_LEFT:
        if (has_selection() && !shift && !cmd && !alt) { move_to(sel_from(), false); break; }
        move_to(cmd ? yb_text_line_start(D.text, line) : alt ? word_left(D.caret) : prev_cp(D.caret), shift);
        { int f = hiding(yb_text_line_of(D.text, D.caret)); if (f >= 0) move_to(line_end_at((size_t)D.fold[f].start), shift); }   /* over the fold */
        D.want_x = -1;
        break;
    case CUI_KEY_RIGHT:
        if (has_selection() && !shift && !cmd && !alt) { move_to(sel_to(), false); break; }
        move_to(cmd ? line_end_at(line) : alt ? word_right(D.caret) : next_cp(D.caret), shift);
        {
            int f = hiding(yb_text_line_of(D.text, D.caret));
            if (f >= 0) {
                size_t after = (size_t)D.fold[f].end + 1;
                move_to(after < yb_text_lines(D.text) ? yb_text_line_start(D.text, after) : yb_text_len(D.text), shift);
            }
        }
        D.want_x = -1;
        break;
    case CUI_KEY_UP: if (cmd) move_to(0, shift); else vertical(ui, -1, shift); break;
    case CUI_KEY_DOWN: if (cmd) move_to(yb_text_len(D.text), shift); else vertical(ui, 1, shift); break;
    case CUI_KEY_HOME: move_to(cmd ? 0 : yb_text_line_start(D.text, line), shift); D.want_x = -1; break;
    case CUI_KEY_END: move_to(cmd ? yb_text_len(D.text) : line_end_at(line), shift); D.want_x = -1; break;
    case CUI_KEY_PAGE_UP: vertical(ui, -page_lines, shift); break;
    case CUI_KEY_PAGE_DOWN: vertical(ui, page_lines, shift); break;
    case CUI_KEY_BACKSPACE: delete_back(alt); break;
    case CUI_KEY_DELETE: delete_forward(alt); break;
    case CUI_KEY_ENTER: newline(); break;
    default: break;
    }
}

static int cmp_cursor_desc(const void *x, const void *y) {
    const struct ed_cursor *a = x, *b = y;
    size_t pa = a->caret > a->anchor ? a->caret : a->anchor, pb = b->caret > b->anchor ? b->caret : b->anchor;
    return pa < pb ? 1 : pa > pb ? -1 : 0;
}

/* carets on the same place, or selections that overlap, become one */
static void merge_cursors(void) {
    if (!D.nex) return;
    struct ed_cursor all[MAX_CURSORS + 1];
    int n = 0;
    all[n++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
    for (int i = 0; i < D.nex; i++) all[n++] = D.ex[i];
    yb_qsort(all, (size_t)n, sizeof *all, cmp_cursor_desc);
    int w = 0;
    for (int i = 0; i < n; i++) {
        size_t lo = all[i].caret < all[i].anchor ? all[i].caret : all[i].anchor, hi = all[i].caret < all[i].anchor ? all[i].anchor : all[i].caret;
        if (w) {
            struct ed_cursor *p = &all[w - 1];
            size_t plo = p->caret < p->anchor ? p->caret : p->anchor;
            if (hi > plo || (hi == plo && lo == hi)) {   /* overlaps the one after it (they run down the file backwards) */
                size_t phi = p->caret < p->anchor ? p->anchor : p->caret;
                bool fwd = p->caret >= p->anchor;
                size_t nlo = lo < plo ? lo : plo;
                p->anchor = fwd ? nlo : phi;
                p->caret = fwd ? phi : nlo;
                continue;
            }
        }
        all[w++] = all[i];
    }
    /* the primary: the last one in the file (the one added last stays visible) */
    D.anchor = all[0].anchor;
    D.caret = all[0].caret;
    D.want_x = all[0].want_x;
    D.nex = w - 1;
    for (int i = 1; i < w; i++) D.ex[i - 1] = all[i];
}

/* the action at every caret, the furthest first so earlier offsets stay right; edits as one undo step
 * (kind; -1: no edit, a movement) */
void apply_all(cui_ctx *ui, const ed_action *a, int kind) {
    if (!D.nex) {
        if (kind >= 0 && !a->key) { ed_type_text(a->text, a->n, kind); return; }
        apply_one(ui, a);
        return;
    }
    struct ed_cursor all[MAX_CURSORS + 1];
    int n = 0;
    all[n++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
    for (int i = 0; i < D.nex; i++) all[n++] = D.ex[i];
    yb_qsort(all, (size_t)n, sizeof *all, cmp_cursor_desc);
    bool edits = kind >= 0 && !D.read_only && !D.locked;
    if (edits) yb_history_begin(D.hist, D.anchor, D.caret);
    D.batch = all;
    D.nbatch = n;
    for (int i = 0; i < n; i++) {
        D.batch_self = i;
        D.anchor = all[i].anchor;
        D.caret = all[i].caret;
        D.want_x = all[i].want_x;
        apply_one(ui, a);
        all[i] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
    }
    D.batch = NULL;
    D.anchor = all[0].anchor;
    D.caret = all[0].caret;
    D.want_x = all[0].want_x;
    D.nex = n - 1;
    for (int i = 1; i < n; i++) D.ex[i - 1] = all[i];
    if (edits) yb_history_commit(D.hist, D.anchor, D.caret, kind == YB_EDIT_TYPING && D.nex ? YB_EDIT_OTHER : kind, 0, cui_time(ui));
    merge_cursors();
    D.reveal = true;
    D.blink_t = cui_time(ui);
}

/* a caret on the line above or below the topmost or bottommost one, at the same x */
static void add_cursor_vertical(cui_ctx *ui, int dir) {
    if (D.nex >= MAX_CURSORS) return;
    size_t edge = D.caret;
    for (int i = 0; i < D.nex; i++) edge = dir < 0 ? (D.ex[i].caret < edge ? D.ex[i].caret : edge) : (D.ex[i].caret > edge ? D.ex[i].caret : edge);
    size_t line = yb_text_line_of(D.text, edge);
    if ((dir < 0 && line == 0) || (dir > 0 && line + 1 >= yb_text_lines(D.text))) return;
    float x = x_in_line(ui, line, edge);
    size_t at = at_x(ui, dir < 0 ? line - 1 : line + 1, x);
    D.ex[D.nex++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };   /* the old primary becomes an extra; the new one leads */
    D.anchor = D.caret = at;
    D.want_x = x;
    merge_cursors();
    D.reveal = true;
}

/* ⌘D: the word at the caret selected; again, the next place with the same text gets a selection too */
static void add_next_occurrence(void) {
    if (!has_selection()) {
        size_t a = word_left(next_cp(D.caret)), b = word_right(a);
        if (b <= a) return;
        D.anchor = a;
        D.caret = b;
        return;
    }
    if (D.nex >= MAX_CURSORS) return;
    size_t lo = sel_from(), hi = sel_to(), len = hi - lo, total = yb_text_len(D.text);
    char *want = yb_text_dup(D.text, lo, len);
    size_t furthest = hi;   /* after the furthest selection, wrapping round */
    for (int i = 0; i < D.nex; i++) { size_t e = D.ex[i].caret > D.ex[i].anchor ? D.ex[i].caret : D.ex[i].anchor; if (e > furthest) furthest = e; }
    for (size_t step = 0; step < total; step++) {
        size_t at = (furthest + step) % total;
        if (at + len > total) continue;
        bool same = true;
        for (size_t k = 0; k < len && same; k++) same = yb_text_byte(D.text, at + k) == (unsigned char)want[k];
        if (!same) continue;
        bool taken = at == lo;
        for (int i = 0; i < D.nex && !taken; i++) taken = (D.ex[i].caret < D.ex[i].anchor ? D.ex[i].caret : D.ex[i].anchor) == at;
        if (taken) continue;
        D.ex[D.nex++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
        D.anchor = at;
        D.caret = at + len;
        D.reveal = true;
        break;
    }
    free(want);
}

static bool editor_input(cui_ctx *ui, const cui_input_event *e);
static void translate_selection(cui_ctx *ui);
static unsigned long long menu_frame;   /* the frame the context menu was last built in */

bool ui_editor_input(cui_ctx *ui, const cui_input_event *e) {   /* to the editor that has the keyboard */
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS; i++)
        if (eds[i].focused && eds[i].text) {
            ed = &eds[i];
            bool used = editor_input(ui, e);
            ed = was;
            return used;
        }
    return false;
}

/* ---- lint's problems (lint step 1): F8, the hover, the status bar ---- */

/* the next (dir 1) or previous error or warning from the caret's line, around the end; the caret to it */
static void problem_step(int dir) {
    int nsp;
    const yb_problem *sp = ed_problems(&nsp);
    if (!D.text || !nsp) return;
    size_t cl = yb_text_line_of(D.text, D.caret), cc = D.caret - yb_text_line_start(D.text, cl);
    int pick = -1;
    for (int pass = 0; pass < 2 && pick < 0; pass++)
        for (int k = 0; k < nsp && pick < 0; k++) {
            int i = dir > 0 ? k : nsp - 1 - k;
            const yb_problem *pr = &sp[i];
            if (pr->level > YB_PROB_WARNING) continue;
            bool after = pr->line > cl || (pr->line == cl && pr->col > cc), before = pr->line < cl || (pr->line == cl && pr->col < cc);
            if (pass == 1 || (dir > 0 ? after : before)) pick = i;   /* the second pass: around the end */
        }
    if (pick < 0) return;
    size_t at = yb_text_line_start(D.text, sp[pick].line) + sp[pick].col;
    if (at > yb_text_len(D.text)) at = yb_text_len(D.text);
    D.anchor = D.caret = at;
    unfold_around(sp[pick].line);
    D.reveal = true;
}

/* the hover card (the problem under the pointer): a copy of it, since the lint may replace the problems while the card is up,
 * and the rectangle of its span, which the card is placed under and stays open for while the pointer is on it */
static yb_problem hover_pr;
static cui_rect hover_span;
static bool hover_have;
static bool card_open;   /* the card was open at the end of the editor's last build (self test) */

/* the screen rectangle of a problem's span: its row, its columns (at least 4 px; a "never closed" one to the line's end) */
static cui_rect problem_span(cui_ctx *ui, const yb_problem *pr) {
    size_t ln = pr->line, ls = yb_text_line_start(D.text, ln), le = yb_text_line_end(D.text, ln);
    size_t a = ls + pr->col < le ? ls + pr->col : le;
    size_t b = pr->len ? ls + pr->col + pr->len : le;
    if (b > le) b = le;
    if (b < a) b = a;
    float x0 = D.area.x + D.gutter + KIT_TEXT_PAD - D.sx + x_in_line(ui, ln, a);
    float x1 = D.area.x + D.gutter + KIT_TEXT_PAD - D.sx + x_in_line(ui, ln, b);
    if (x1 < x0 + 4) x1 = x0 + 4;
    float y0 = D.area.y + (float)((double)row_of(ln) * UI_CODE_LINE - D.sy);
    return (cui_rect){ x0, y0, x1 - x0, UI_CODE_LINE };
}

/* self test: the middle of the first problem's span on screen (last frame's layout); false when none is shown */
bool ui_editor_test_problem_point(cui_ctx *ui, float *x, float *y) {
    int nsp;
    const yb_problem *sp = ed_problems(&nsp);
    if (!D.text || !nsp || !D.area.w) return false;
    cui_rect s = problem_span(ui, &sp[0]);
    *x = s.x + s.w / 2; *y = s.y + s.h / 2;
    return true;
}
bool ui_editor_test_card_open(cui_ctx *ui) { (void)ui; return card_open; }   /* as the editor's build last saw it (ids hash the scope they are asked in) */
/* the card: its level and tool in a head, the words selectable, a copy button with the words and the tool's name */
static void problem_card(cui_ctx *ui) {
    const yb_problem *pr = &hover_pr;
    const kit_palette *p = kit_pal();
    const char *level = pr->level == YB_PROB_ERROR ? TR(editor_problem_level_error)
                      : pr->level == YB_PROB_WARNING ? TR(editor_problem_level_warning) : TR(editor_problem_level_hint);
    int tone = pr->level == YB_PROB_ERROR ? KIT_TONE_ERROR : pr->level == YB_PROB_WARNING ? KIT_TONE_WARNING : KIT_TONE_MUTED;
    cui_color border = pr->level == YB_PROB_ERROR ? kit_c(p->error) : pr->level == YB_PROB_WARNING ? kit_c(p->warning) : (cui_color){ 0, 0, 0, 0 };
    const char *msg = ed_problem_text(pr);
    char copy[384];   /* the words with the tool's name, cut at the end when long (the card shows them whole) */
    if (pr->source[0]) yb_snprintf(copy, sizeof copy, "%s: %s", pr->source, msg);
    else yb_snprintf(copy, sizeof copy, "%s", msg);
    kit_popover(ui, "lint-card", .placement = CUI_PLACE_BOTTOM_START, .width = 340, .pad = 12, .gap = 8, .max_height = 260,
                .anchor = hover_span, .hover = true, .border = border) {
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_BETWEEN, .gap = 8) {
            kit_text(ui, pr->source[0] ? TRS(editor_problem_head, TS("level", level), TS("source", pr->source)) : level,
                     .small = true, .tone = tone);
            kit_copy_button(ui, "lint-copy", copy);
        }
        cui_selectable(ui, "lint-text") { kit_text(ui, msg, .fill = true); }
    }
}

/* what a problem says (the interface's words; a tool's or the parser's message as it is) */
const char *ed_problem_text(const yb_problem *pr) {
    switch (pr->rule) {
    case YB_RULE_BRACKET: return TRS(editor_problem_bracket, TS("b", pr->arg));
    case YB_RULE_UNCLOSED: return TR(editor_problem_unclosed);
    case YB_RULE_CONFLICT: return TR(editor_problem_conflict);
    case YB_RULE_JSON: return TRS(editor_problem_json, TS("msg", pr->arg));
    case YB_RULE_TODO: return pr->arg;
    case YB_RULE_TOOL: return TRS(editor_problem_tool, TS("tool", pr->source), TS("msg", pr->arg));   /* its words as they are */
    case YB_RULE_DUP_KEY: return TRS(editor_problem_dup_key, TS("key", pr->arg));
    case YB_RULE_DUP_TABLE: return TRS(editor_problem_dup_table, TS("table", pr->arg));
    case YB_RULE_YAML_TAB: return TR(editor_problem_yaml_tab);
    case YB_RULE_DUP_DEF: return TRS(editor_problem_dup_def, TS("name", pr->arg));
    case YB_RULE_UNREACHABLE: return TRS(editor_problem_unreachable, TS("kw", pr->arg));
    case YB_RULE_UNUSED: return TRS(editor_problem_unused, TS("name", pr->arg));
    case YB_RULE_MISSING_FILE: return TRS(editor_problem_missing_file, TS("path", pr->arg));
    case YB_RULE_MISSING_ANCHOR: return TRS(editor_problem_missing_anchor, TS("anchor", pr->arg));
    }
    return "";
}

static bool editor_input(cui_ctx *ui, const cui_input_event *e) {
    if (!D.focused || !D.text) return false;
    if (ui_nav_shown() && e->kind == CUI_INPUT_KEY &&
        (e->key == CUI_KEY_ENTER || e->key == CUI_KEY_ESCAPE || e->key == CUI_KEY_UP || e->key == CUI_KEY_DOWN))
        return false;   /* the results card's, while it shows */
    if (e->kind == CUI_INPUT_TEXT && e->text) {
        if (D.read_only) return true;
        const char *s = e->text;
        if ((unsigned char)s[0] < 0x20 || s[0] == 0x7F) return true;   /* controls come as keys */
        ed_action act = { 0, false, false, false, s, strlen(s) };
        apply_all(ui, &act, YB_EDIT_TYPING);
        ed_suggest_typed();   /* the completion list follows typing */
        return true;
    }
    if (e->kind != CUI_INPUT_KEY || !e->down) return false;
    if (ed_suggest_key(ui, e->key, e->mods)) return true;   /* the completion list's keys, while it shows */
    bool cmd = e->mods & (CUI_MOD_SUPER | CUI_MOD_CTRL), shift = e->mods & CUI_MOD_SHIFT, alt = e->mods & CUI_MOD_ALT;
    ed_action act = { e->key, shift, alt, cmd, NULL, 0 };
    /* the editor's commands, by the binding in force (keys.c, F4): a key rebound away is not one of them any more */
    static const int ED_KEYS[] = { UI_K_SELECT_NEXT, UI_K_FOLD, UI_K_UNFOLD, UI_K_SELECT_ALL, UI_K_COPY_REFERENCE, UI_K_COPY, UI_K_CUT,
                                   UI_K_PASTE, UI_K_BOOKMARK, UI_K_BOOKMARKS, UI_K_UNDO, UI_K_REDO, UI_K_SAVE, UI_K_FORMAT, UI_K_REPLACE,
                                   UI_K_FIND, UI_K_DEFINITION, UI_K_USAGES, UI_K_NEXT_PROBLEM, UI_K_PREV_PROBLEM, UI_K_COMMENT, UI_K_RENAME, UI_K_SUGGEST,
                                   UI_K_BLOCK_COMMENT, UI_K_TRANSLATE_SEL };
    int command = ui_key_match(e->mods, e->key, ED_KEYS, (int)(sizeof ED_KEYS / sizeof ED_KEYS[0]));
    if (command != UI_K_NONE && command != UI_K_SUGGEST) ed_suggest_cancel();   /* a command closes the completion list */
    switch (command) {
    case UI_K_SUGGEST: if (!D.read_only) ed_suggest_manual(); return true;
    case UI_K_SELECT_NEXT: add_next_occurrence(); return true;
    case UI_K_RENAME: ed_rename_in_block(); return true;
    case UI_K_FOLD: fold_caret(true); return true;
    case UI_K_UNFOLD: fold_caret(false); return true;
    case UI_K_SELECT_ALL: D.anchor = 0; D.caret = yb_text_len(D.text); return true;
    case UI_K_COPY_REFERENCE: copy_reference(); return true;
    case UI_K_COPY: copy_selection(false); return true;
    case UI_K_CUT: if (!D.read_only) copy_selection(true); return true;
    case UI_K_PASTE: paste(ui); return true;
    case UI_K_BOOKMARK: toggle_bookmark(); return true;
    case UI_K_BOOKMARKS: ui_picker_open_query(ui, "*"); return true;
    case UI_K_UNDO: undo(false); return true;
    case UI_K_REDO: undo(true); return true;
    case UI_K_SAVE: save(); return true;
    case UI_K_FORMAT: format_doc(); return true;
    case UI_K_REPLACE: find_open(true); return true;
    case UI_K_FIND: find_open(false); return true;
    case UI_K_DEFINITION: if (!ed_follow_link(ui, D.caret)) ui_nav_find(D.ui, false); return true;   /* a link or a path: opened */
    case UI_K_USAGES: ui_nav_find(D.ui, true); return true;
    case UI_K_NEXT_PROBLEM: problem_step(1); return true;
    case UI_K_PREV_PROBLEM: problem_step(-1); return true;
    case UI_K_COMMENT: toggle_comment(); return true;
    case UI_K_BLOCK_COMMENT: ed_block_comment(); return true;
    case UI_K_TRANSLATE_SEL: if (!has_selection()) return false; translate_selection(ui); return true;
    default: break;
    }
    switch (e->key) {
    case CUI_KEY_UP: case CUI_KEY_DOWN:
        if (cmd && alt) { add_cursor_vertical(ui, e->key == CUI_KEY_UP ? -1 : 1); break; }   /* a caret above or below */
        /* fall through */
    case CUI_KEY_LEFT: case CUI_KEY_RIGHT: case CUI_KEY_HOME: case CUI_KEY_END:
        apply_all(ui, &act, -1);
        break;
    case CUI_KEY_PAGE_UP: case CUI_KEY_PAGE_DOWN: {
        float page = D.area.h > 0 ? D.area.h : 600;
        int page_lines = (int)(page / UI_CODE_LINE) - 1;
        apply_all(ui, &act, -1);
        D.sy += (e->key == CUI_KEY_PAGE_UP ? -1 : 1) * page_lines * UI_CODE_LINE;
        break;
    }
    case CUI_KEY_BACKSPACE: case CUI_KEY_DELETE: apply_all(ui, &act, YB_EDIT_DELETING); break;
    case CUI_KEY_ENTER: if (cmd) return false; apply_all(ui, &act, YB_EDIT_OTHER); break;
    case CUI_KEY_TAB: {
        if (cmd) return false;
        if (!shift && ed_complete_key(ui, CUI_KEY_TAB)) break;
        if (ed_indent_lines(shift) || shift) break;   /* over lines: indented; Shift: outdented */
        char unit[16];   /* the file's indent unit (typing.c), not always four spaces */
        ed_indent_unit(unit, sizeof unit);
        act.text = unit; act.n = strlen(unit); act.key = 0;
        apply_all(ui, &act, YB_EDIT_TYPING);
        break;
    }
    case CUI_KEY_ESCAPE:
        if (ed_complete_key(ui, CUI_KEY_ESCAPE)) break;   /* the completion put away */
        if (D.nex) { D.nex = 0; break; }   /* one caret again */
        if (has_selection()) move_to(D.caret, false); else return false;
        break;
    case CUI_KEY_Y: if (!cmd) return false; undo(true); break;   /* (redo's other key, fixed) */
    case CUI_KEY_G: if (!cmd) return false; find_step(shift ? -1 : 1); break;
    default: return cmd ? false : (e->key != CUI_KEY_NONE);
    }
    return true;
}

/* ---- one frame's lines, built before painting ---- */

typedef struct { int start, len; cui_color color; } run;

typedef struct {
    char text[MAX_DRAWN + 1];
    int len;
    run runs[MAX_RUNS];
    int nruns;
    int mark;                      /* git mark: 1 modified, 2 added, 0 none */
    float sel_x0, sel_x1;          /* the selection on this line, text x; sel_x1 < 0 none */
    int line;                      /* its line in the file (rows skip folded blocks) */
    bool bookmark;                 /* bookmarked: a mark in the gutter */
    bool foldable, folded;         /* it starts a block; the block is folded */
    float xs0[8], xs1[8];          /* the extra carets' selections on this line, text x */
    int nxs;
    float xc[8];                   /* the extra carets on this line, text x */
    int nxc;
    float bx[2], bw[2];            /* the matching brackets on this line, text x and width; nb of them */
    int nb;
    float mx0[16], mx1[16];        /* find matches on this line, text x */
    bool mcur[16];
    int nm;
    float px0[4], px1[4];          /* lint: the problems on this line (errors and warnings), text x; their level */
    uint8_t plevel[4];
    int np;
    int pdot;                      /* the gutter's dot: the line's worst level, -1 none */
} drawn_line;

typedef struct {
    drawn_line *lines;
    int first, count, total;
    float lh, cw, gutter, size;
    double sy, sy_slack;
    float sx, text_w, max_sx;      /* sideways: the scroll, the text's width in view, how far it goes */
    bool scroll_hover, hscroll_hover, focused, show_caret, has_selection;
    float bar_opacity;
    int pulse_first, pulse_last;   /* lines tinted, -1 none */
    int fm_line;                   /* a fold moving: rows of lines after this one shift by fm_dy, under fm_clip_y; -1 none */
    float fm_dy, fm_clip_y;
    float pulse;                   /* their tint, 1 to 0 */
    int caret_line;
    float caret_x;
    float caret_px, caret_py;      /* where the primary caret is drawn, from the canvas's corner (it may be sliding) */
    char preedit[256];
    char ghost[128];               /* word completion's rest of the word after the caret, dim */
    char blame[160];               /* the caret line's blame (blame.c), dim after its text from blame_x (text x); "" none */
    float blame_x;
    int link_line;                 /* ⌘ held over a link: its line, underlined from link_x0 to link_x1 (text x); -1 none */
    float link_x0, link_x1;
    bool gutter_hover;             /* the pointer over the gutter: the fold arrows show */
    drawn_line *sticky;            /* the blocks' first lines pinned at the top (Winc's sticky scroll), outermost first */
    int sticky_line[5];
    float sticky_y[5];
    int nsticky;
    ed_doc *doc;                   /* the pane's document, given its folded chips' rectangles (the paint runs after ed moved on) */
} editor_paint;

static cui_color token_color(const kit_palette *p, int kind) { return kit_c(p->tok[kind >= 0 && kind < KIT_TOKEN_COLORS ? kind : 0]); }

/* expands tabs to the next stop of 4 columns and keeps the color runs over the expanded text */
static void build_line(drawn_line *dl, const char *bytes, size_t n, const yb_token *toks, size_t ntok, const uint32_t *offsets,
                       const kit_palette *p) {
    int map[MAX_DRAWN + 1];
    int out = 0, col = 0;
    size_t lim = n < MAX_DRAWN ? n : MAX_DRAWN;
    for (size_t i = 0; i < lim && out < MAX_DRAWN; i++) {
        map[i] = out;
        if (bytes[i] == '\t') {
            int to = (col / TAB_COLS + 1) * TAB_COLS;
            while (col < to && out < MAX_DRAWN) { dl->text[out++] = ' '; col++; }
        } else {
            dl->text[out++] = bytes[i];
            if (((unsigned char)bytes[i] & 0xC0) != 0x80) col++;
        }
    }
    for (size_t i = 0; i <= lim; i++) if (i == lim || i >= MAX_DRAWN) { map[i] = out; break; }
    dl->text[out] = 0;
    dl->len = out;
    dl->nruns = 0;
    int at = 0;
    cui_color plain = token_color(p, YB_TOK_TEXT);
    for (size_t k = 0; k < ntok && dl->nruns < MAX_RUNS - 2; k++) {
        size_t sb = offsets[toks[k].start], eb = offsets[toks[k].end];
        if (sb >= lim) break;
        if (eb > lim) eb = lim;
        int s = map[sb], e = map[eb];
        if (s < at) s = at;
        if (e <= s) continue;
        if (s > at) dl->runs[dl->nruns++] = (run){ at, s - at, plain };
        dl->runs[dl->nruns++] = (run){ s, e - s, token_color(p, toks[k].kind) };
        at = e;
    }
    if (at < out) dl->runs[dl->nruns++] = (run){ at, out - at, plain };
}

/* sideways: the text's width in view (right of the gutter, short of the vertical scrollbar), and the
 * horizontal scrollbar along the bottom (the same overlay bar on its side; its track stops short of
 * the vertical one's column) */
#define RIGHT_ROOM (KIT_SCROLLBAR_INSET + KIT_SCROLLBAR_THUMB + KIT_TEXT_PAD)
static float text_view_w(cui_rect area, float gutter) {
    float w = area.w - gutter - KIT_TEXT_PAD - RIGHT_ROOM;
    return w > 1 ? w : 1;
}
static void hbar_geom(cui_rect area, float gutter, float text_w, float max_sx, double sx, float *track, float *th, float *thx) {
    float x0 = area.x + gutter;
    *track = fmaxf(1, area.w - gutter - 2 * KIT_SCROLLBAR_INSET - KIT_SCROLLBAR_THUMB);
    *th = fmaxf(24, *track * text_w / (text_w + max_sx));
    if (*th > *track) *th = *track;
    *thx = x0 + (*track - *th) * (float)(max_sx > 0 ? sx / max_sx : 0);
}

static void paint_editor(cui_ctx *ui, cui_rect r, void *user) {
    const editor_paint *e = user;
    const kit_palette *p = kit_pal();
    cui_text_metrics m = cui_measure_text(ui, CUI_FONT_MONO, e->size, "M", 1);
    (void)m;
    float tx = r.x + e->gutter + KIT_TEXT_PAD - e->sx;
    cui_rect text_clip = { r.x + e->gutter, r.y, r.w - e->gutter, r.h };   /* text scrolled sideways goes under the gutter */
    cui_push_clip(ui, r);
    e->doc->nchip_hit = 0;   /* (painted at the frame's end: ed may be another pane's by then) */
    bool fm_clipped = false;
    for (int i = 0; i < e->count; i++) {
        const drawn_line *dl = &e->lines[i];
        int line = dl->line;
        float y = r.y + (float)((double)(e->first + i) * e->lh - e->sy);
        if (e->fm_line >= 0 && line > e->fm_line) {   /* under a fold that moves: shifted, and only below its first line */
            y += e->fm_dy;
            if (!fm_clipped) {
                float top = r.y + e->fm_clip_y;
                if (top < r.y) top = r.y;
                cui_push_clip(ui, (cui_rect){ r.x, top, r.w, r.y + r.h - top });
                fm_clipped = true;
            }
            if (y + e->lh < r.y + e->fm_clip_y) continue;   /* behind the fold line */
        }
        bool caret_line = line == e->caret_line;
        /* Winc's current line: inset 6 at both ends, the row's radius; not under a selection */
        if (caret_line && !e->has_selection) cui_draw_rect(ui, (cui_rect){ r.x + 6, y, r.w - 12, e->lh }, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->current_line));
        if (line >= e->pulse_first && line <= e->pulse_last && e->pulse > 0)
            cui_draw_rect(ui, (cui_rect){ r.x, y, r.w, e->lh }, CUI_CORNERS(0), kit_c(kit_alpha(p->diff_added.line, e->pulse)));
        cui_push_clip(ui, text_clip);
        for (int k = 0; k < dl->nb; k++)   /* Winc's match_brace, radius 3 */
            cui_draw_rect(ui, (cui_rect){ tx + dl->bx[k], y, dl->bw[k], e->lh }, CUI_CORNERS(3), kit_c(p->match_brace));
        for (int k = 0; k < dl->nm; k++)
            cui_draw_rect(ui, (cui_rect){ tx + dl->mx0[k], y, dl->mx1[k] - dl->mx0[k], e->lh }, CUI_CORNERS(KIT_RADIUS_SELECTION),
                          kit_c(dl->mcur[k] ? p->search_current : p->search_match));
        for (int k = 0; k < dl->nxs; k++)
            cui_draw_rect(ui, (cui_rect){ tx + dl->xs0[k], y, fmaxf(dl->xs1[k] - dl->xs0[k], 4), e->lh }, CUI_CORNERS(KIT_RADIUS_SELECTION),
                          kit_c(e->focused ? p->selection : p->selection_inactive));
        if (dl->sel_x1 >= 0) {   /* a block a line, joined to the next (Winc's draw_selection): only corners no neighbour covers are round */
            const drawn_line *up = i > 0 ? &e->lines[i - 1] : NULL, *down = i + 1 < e->count ? &e->lines[i + 1] : NULL;
            float x0 = dl->sel_x0, x1 = dl->sel_x1 - dl->sel_x0 < 4 ? dl->sel_x0 + 4 : dl->sel_x1, R = KIT_RADIUS_SELECTION;
#define SEL_COVERS(l, x) ((l) && (l)->sel_x1 >= 0 && (l)->sel_x0 <= (x) + 0.5f && fmaxf((l)->sel_x1, (l)->sel_x0 + 4) >= (x) - 0.5f)
            cui_corners c = { SEL_COVERS(up, x0 + 1) ? 0 : R, SEL_COVERS(up, x1 - 1) ? 0 : R, SEL_COVERS(down, x1 - 1) ? 0 : R, SEL_COVERS(down, x0 + 1) ? 0 : R };
#undef SEL_COVERS
            cui_draw_rect(ui, (cui_rect){ tx + x0, y, x1 - x0, e->lh }, c, kit_c(e->focused ? p->selection : p->selection_inactive));
            /* the spaces inside it as dots, so what is selected shows even where there is no text */
            float cy = roundf(y + e->lh / 2) - 1;
            for (int k = 0; k < dl->len && ui_pref(PREF_SELECTION_SPACES); k++) {
                if (dl->text[k] != ' ') continue;
                float sx = cui_measure_text(ui, CUI_FONT_MONO, e->size, dl->text, k).width;
                if (sx + 0.5f < x0 || sx + e->cw / 2 > x1) continue;
                cui_draw_rect(ui, (cui_rect){ tx + roundf(sx + e->cw / 2) - 1, cy, 2, 2 }, CUI_CORNERS(1), kit_c(kit_alpha(p->text_dim, p->text_dim.a * 0.8f)));
            }
        }
        cui_pop_clip(ui);
        char num[16];
        yb_snprintf(num, sizeof num, "%d", line + 1);
        float nw = cui_measure_text(ui, CUI_FONT_MONO, e->size, num, -1).width;
        cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ r.x + e->gutter - KIT_GUTTER_PADDING - nw, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) },
                      kit_c(caret_line ? p->gutter_text_current : p->gutter_text), num, -1);
        if (dl->pdot >= 0) {   /* lint: a dot by the numbers, the line's worst problem's color */
            cui_color dc = kit_c(dl->pdot == YB_PROB_ERROR ? p->error : p->warning);
            cui_draw_circle(ui, (cui_vec2){ r.x + 9, y + e->lh / 2 }, 3, dc);
        }
        if (dl->bookmark) {   /* a ribbon at the gutter's left */
            float bx = r.x + 6, by = y + 3, bh = e->lh - 6;
            cui_draw_rect(ui, (cui_rect){ bx, by, 7, bh }, CUI_CORNERS(1.5f), kit_c(p->accent));
        }
        if (dl->mark) {   /* by the numbers, left of the fold arrows' column (it touched the arrows when it was by the text) */
            const kit_diff_shade *s = dl->mark == 1 ? &p->diff_modified : &p->diff_added;
            cui_draw_rect(ui, (cui_rect){ r.x + e->gutter - KIT_GUTTER_PADDING + 1, y, 3, e->lh }, CUI_CORNERS(1), kit_c(s->mark));
        }
        if (dl->folded || (dl->foldable && e->gutter_hover)) {   /* Winc's fold arrow: down open, right folded, in the gutter's padding by the text */
            float cx = r.x + e->gutter - KIT_GUTTER_PADDING + KIT_GUTTER_PADDING / 2 + 1;
            kit_icon_chevron(ui, cx, y + e->lh / 2, 6, dl->folded ? 0 : 1.5707963f, kit_c(p->text_dim));
        }
        cui_push_clip(ui, text_clip);
        float x = tx;
        for (int k = 0; k < dl->nruns; k++) {
            const run *u = &dl->runs[k];
            cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ x, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) }, u->color, dl->text + u->start, u->len);
            x += cui_measure_text(ui, CUI_FONT_MONO, e->size, dl->text + u->start, u->len).width;
        }
        if (dl->folded) {   /* a chip with three dots after the line: click to open */
            float cx = (float)round(x + e->cw);
            cui_rect chip = { cx, y + 3, 22, e->lh - 6 };
            cui_vec2 mp = cui_mouse_pos(ui);
            cui_draw_rect(ui, chip, CUI_CORNERS(4), kit_c(p->selected_inactive));
            if (mp.x >= chip.x && mp.x < chip.x + chip.w && mp.y >= chip.y && mp.y < chip.y + chip.h) cui_draw_rect(ui, chip, CUI_CORNERS(4), kit_c(p->hover));
            float dy = (float)round(chip.y + chip.h / 2 - 1);
            for (int k = 0; k < 3; k++) cui_draw_rect(ui, (cui_rect){ chip.x + 6 + (float)k * 4, dy, 2, 2 }, CUI_CORNERS(1), kit_c(p->text_muted));
            if (e->doc->nchip_hit < 64) e->doc->chip_hit[e->doc->nchip_hit++] = (struct chip_hit){ chip, line };
        }
        if (line == e->link_line)   /* ⌘ over a link: underlined, a click follows it */
            cui_draw_rect(ui, (cui_rect){ tx + e->link_x0, y + e->lh - 3, fmaxf(e->link_x1 - e->link_x0, 2), 1 }, CUI_CORNERS(0), kit_c(p->accent));
        for (int k = 0; k < dl->np; k++) {   /* lint: a wavy line under the problem, its level's color; a hint dotted, dim */
            if (dl->plevel[k] == YB_PROB_HINT) {
                float hy = y + e->lh - 2, x0 = tx + dl->px0[k], x1 = tx + fmaxf(dl->px1[k], dl->px0[k] + 4);
                for (float hx = x0; hx < x1; hx += 4) cui_draw_rect(ui, (cui_rect){ hx, hy, 2, 1 }, CUI_CORNERS(0), kit_c(p->text_dim));
                continue;
            }
            cui_color wc = kit_c(dl->plevel[k] == YB_PROB_ERROR ? p->error : p->warning);
            float wy = y + e->lh - 3, x0 = tx + dl->px0[k], x1 = tx + fmaxf(dl->px1[k], dl->px0[k] + 4);
            for (float wx = x0; wx < x1; wx += 2) {
                bool up = ((int)((wx - x0) / 2)) & 1;
                cui_draw_rect(ui, (cui_rect){ wx, wy + (up ? 0 : 1), 2, 1 }, CUI_CORNERS(0), wc);
            }
        }
        if (e->focused && e->show_caret)
            for (int k = 0; k < dl->nxc; k++) cui_draw_rect(ui, (cui_rect){ tx + dl->xc[k], y + 1, 2, e->lh - 2 }, CUI_CORNERS(1), kit_c(p->caret));
        if (caret_line && e->focused) {
            float cx = tx + e->caret_x;
            if (e->preedit[0]) {   /* the input method's composition, underlined at the caret */
                float pw = cui_measure_text(ui, CUI_FONT_MONO, e->size, e->preedit, -1).width;
                cui_draw_rect(ui, (cui_rect){ cx, y, pw, e->lh }, CUI_CORNERS(0), kit_c(p->editor_bg));
                cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ cx, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) }, kit_c(p->text), e->preedit, -1);
                cui_draw_rect(ui, (cui_rect){ cx, y + e->lh - 2, pw, 1 }, CUI_CORNERS(0), kit_c(p->text_muted));
                cx += pw;
            }
            if (e->ghost[0])   /* word completion: the rest of the word, dim (Tab takes it) */
                cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ cx, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) }, kit_c(p->text_dim), e->ghost, -1);
            else if (e->blame[0])   /* who changed the line last (blame.c), dim, after its text */
                cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ tx + e->blame_x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, y, e->lh) },
                              kit_c(p->text_dim), e->blame, -1);
            if (e->show_caret && e->preedit[0]) cui_draw_rect(ui, (cui_rect){ cx, y + 1, 2, e->lh - 2 }, CUI_CORNERS(0), kit_c(p->caret));
        }
        cui_pop_clip(ui);
    }
    if (fm_clipped) cui_pop_clip(ui);
    if (e->focused && e->show_caret && !e->preedit[0]) {   /* the primary caret, where its slide has got to */
        caret_paints++;
        float cdy = e->fm_line >= 0 && e->caret_line > e->fm_line ? e->fm_dy : 0;
        cui_push_clip(ui, text_clip);
        if (!(cdy != 0 && e->caret_py + cdy + e->lh < e->fm_clip_y))
            cui_draw_rect(ui, (cui_rect){ r.x + e->caret_px, r.y + e->caret_py + cdy + 1, 2, e->lh - 2 }, CUI_CORNERS(0), kit_c(p->caret));
        cui_pop_clip(ui);
    }
    if (e->nsticky) {   /* pinned rows: the inner ones first, so an outer one pushed up covers them; a shadow under them */
        float bottom = 0;
        for (int i = 0; i < e->nsticky; i++) if (e->sticky_y[i] + e->lh > bottom) bottom = e->sticky_y[i] + e->lh;
        for (int k = 0; k < 6; k++)
            cui_draw_rect(ui, (cui_rect){ r.x, r.y + bottom + (float)k, r.w, 1 }, CUI_CORNERS(0), kit_c(kit_alpha(p->shadow, p->shadow.a * (1 - (float)k / 6) * 0.5f)));
        for (int i = e->nsticky - 1; i >= 0; i--) {
            const drawn_line *dl = &e->sticky[i];
            float y = r.y + e->sticky_y[i];
            cui_draw_rect(ui, (cui_rect){ r.x, y, r.w, e->lh }, CUI_CORNERS(0), kit_c(p->editor_bg));
            char num[16];
            yb_snprintf(num, sizeof num, "%d", e->sticky_line[i] + 1);
            float nw = cui_measure_text(ui, CUI_FONT_MONO, e->size, num, -1).width;
            cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ r.x + e->gutter - KIT_GUTTER_PADDING - nw, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) },
                          kit_c(p->gutter_text), num, -1);
            float x = tx;
            cui_push_clip(ui, text_clip);
            for (int k = 0; k < dl->nruns; k++) {
                const run *u = &dl->runs[k];
                cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ x, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) }, u->color, dl->text + u->start, u->len);
                x += cui_measure_text(ui, CUI_FONT_MONO, e->size, dl->text + u->start, u->len).width;
            }
            cui_pop_clip(ui);
        }
    }
    double max_sy = (double)e->total * e->lh - r.h;   /* the last line ends at the bottom (plus any fold slack) */
    if (max_sy < 0) max_sy = 0;
    double eff_max = max_sy + e->sy_slack;
    if (eff_max > 0 && e->bar_opacity > 0) {
        double content = r.h + eff_max;
        float th = fmaxf(24, (float)(r.h * r.h / content));
        float frac = (float)(e->sy / eff_max);
        if (frac > 1) frac = 1;
        float ty = r.y + (r.h - th) * frac;
        cui_draw_rect(ui, (cui_rect){ r.x + r.w - KIT_SCROLLBAR_INSET - KIT_SCROLLBAR_THUMB, ty, KIT_SCROLLBAR_THUMB, th }, CUI_CORNERS(3),
                      kit_c(kit_alpha(e->scroll_hover ? p->scrollbar_active : p->scrollbar,
                                    (e->scroll_hover ? p->scrollbar_active : p->scrollbar).a * e->bar_opacity)));
    }
    if (e->max_sx > 0 && e->bar_opacity > 0) {   /* sideways */
        float track, th, thx;
        hbar_geom(r, e->gutter, e->text_w, e->max_sx, e->sx, &track, &th, &thx);
        kit_color c = e->hscroll_hover ? p->scrollbar_active : p->scrollbar;
        cui_draw_rect(ui, (cui_rect){ thx, r.y + r.h - KIT_SCROLLBAR_INSET - KIT_SCROLLBAR_THUMB, th, KIT_SCROLLBAR_THUMB }, CUI_CORNERS(3),
                      kit_c(kit_alpha(c, c.a * e->bar_opacity)));
    }
    cui_pop_clip(ui);
}

/* ---- the pointer ---- */

static size_t at_point(cui_ctx *ui, cui_vec2 m) {
    double y = m.y - D.area.y + D.sy;
    size_t total = yb_text_lines(D.text);
    long row = (long)floor(y / UI_CODE_LINE);
    if (row < 0) return 0;
    if ((size_t)row >= rows_total()) return yb_text_len(D.text);
    (void)total;
    return at_x(ui, line_of_row(row), (float)(m.x - (D.area.x + D.gutter + KIT_TEXT_PAD) + D.sx));
}

/* the pointer over a part that is clicked, not typed in: the gutter (numbers, fold arrows) and a
 * folded block's chip take the arrow; the text takes the I-beam */
static bool over_control(cui_ctx *ui, cui_rect area) {
    cui_vec2 m = cui_mouse_pos(ui);
    if (m.x < area.x + D.gutter) return true;
    for (int i = 0; i < D.nchip_hit; i++) {
        cui_rect c = D.chip_hit[i].r;
        if (m.x >= c.x && m.x < c.x + c.w && m.y >= c.y && m.y < c.y + c.h) return true;
    }
    return false;
}

static void pointer(cui_ctx *ui, cui_canvas_result r, bool over_bar) {
    cui_vec2 m = cui_mouse_pos(ui);
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    /* r.pressed holds while the button is down: a click acts once, on the frame it starts
     * (a fold arrow toggled every frame it was held, so it flickered and landed either way) */
    bool press_start = r.pressed && !D.press_held;
    D.press_held = r.pressed;
    if (press_start && !D.selecting && !D.bar_drag && !over_bar) {
        double now = cui_time(ui);
        D.clicks = now - D.last_click < 0.35 ? D.clicks + 1 : 1;
        D.last_click = now;
        for (int i = 0; i < D.nchip_hit; i++) {   /* a folded chip: the block opens */
            cui_rect c = D.chip_hit[i].r;
            if (m.x >= c.x && m.x < c.x + c.w && m.y >= c.y && m.y < c.y + c.h) { toggle_fold(D.chip_hit[i].line); return; }
        }
        if (m.x >= D.area.x + D.gutter - KIT_GUTTER_PADDING && m.x < D.area.x + D.gutter && m.y >= D.area.y) {   /* the fold arrows' column */
            bool pinned = false;
            for (int i = 0; i < D.nsticky_hit; i++) pinned |= m.y >= D.area.y + D.sticky_hit[i].y && m.y < D.area.y + D.sticky_hit[i].y + UI_CODE_LINE;
            long row = (long)floor((m.y - D.area.y + D.sy) / UI_CODE_LINE);
            if (!pinned && row >= 0 && (size_t)row < rows_total()) {
                int line = (int)line_of_row(row);
                if (fold_at(line) >= 0 || find_block(line) >= 0) { toggle_fold(line); return; }
            }
        }
        for (int i = 0; i < D.nsticky_hit; i++) {   /* a pinned row: to its line, with the rows above it still pinned (outer ones win) */
            float top = D.area.y + D.sticky_hit[i].y;
            if (m.y >= (top > D.area.y ? top : D.area.y) && m.y < top + UI_CODE_LINE) {
                size_t line = (size_t)D.sticky_hit[i].line;
                D.nex = 0;
                move_to(yb_text_line_start(D.text, line), false);
                D.sy = ((double)row_of(line) - i) * UI_CODE_LINE;
                if (D.sy < 0) D.sy = 0;
                D.want_x = -1;
                D.blink_t = now;
                return;
            }
        }
        size_t at = at_point(ui, m);
        bool extend = (cui_key_mods(ui) & CUI_MOD_SHIFT) != 0;
        if ((cui_key_mods(ui) & CUI_MOD_PRIMARY) && !extend && D.clicks == 1 && ed_follow_link(ui, at)) return;   /* ⌘-click: a link followed */
        if ((cui_key_mods(ui) & CUI_MOD_ALT) && D.clicks == 1 && D.nex < MAX_CURSORS) {   /* ⌥-click: one more caret */
            D.ex[D.nex++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
            D.anchor = D.caret = at;
            merge_cursors();
            D.blink_t = now;
            return;
        }
        if (!extend) D.nex = 0;   /* a plain click: one caret again */
        if (D.clicks == 2) { D.anchor = word_left(next_cp(at)); D.caret = word_right(at); }
        else if (D.clicks >= 3) {
            size_t line = yb_text_line_of(D.text, at);
            D.anchor = yb_text_line_start(D.text, line);
            D.caret = line + 1 < yb_text_lines(D.text) ? yb_text_line_start(D.text, line + 1) : yb_text_len(D.text);
        } else move_to(at, extend);
        D.selecting = true;
        D.want_x = -1;
        D.blink_t = now;
    } else if (D.selecting && down && D.clicks == 1) {
        D.caret = at_point(ui, m);
        if (m.y < D.area.y) D.sy -= UI_CODE_LINE;   /* drag past the edge: scroll */
        if (m.y > D.area.y + D.area.h) D.sy += UI_CODE_LINE;
        if (m.x > D.area.x + D.area.w) D.sx += 2 * D.cw;   /* and sideways */
        if (m.x < D.area.x + D.gutter && D.sx > 0) D.sx -= 2 * D.cw;
    }
    if (!down) D.selecting = false;
}

/* ---- the frame ---- */

/* a file tab was just activated: the editor takes the keyboard (Winc). Not in D,
 * which is cleared when the tab's document opens. */
static bool want_focus;

static void toggle_comment(void);
static void copy_selection(bool cut);
static bool frame_idle;
static cui_rect caret_seen;   /* where the caret was drawn last (window coordinates): a selection's translation by it */

/* translation-select.md SL1: the selection (the main one) translated in a popover by the caret */
static void translate_selection(cui_ctx *ui) {
    if (!has_selection()) return;
    size_t lo = D.caret < D.anchor ? D.caret : D.anchor, hi = D.caret < D.anchor ? D.anchor : D.caret;
    size_t n = hi - lo > YC_SELTR_IN + 4 ? YC_SELTR_IN + 4 : hi - lo;   /* (a few bytes more: it knows it was cut, at a character) */
    char *s = yb_text_dup(D.text, lo, n);
    ui_seltr_open(ui, s, n, caret_seen);
    free(s);
}   /* drawing a pane without the focus: no jumps, no keyboard */

/* the selection, with its file and lines, into a thread's composer (design 6): the selected thread
 * when it is on the file's folder, else the folder's newest; then that thread's tab (C: its page) */
static void editor_frame(cui_ctx *ui);

/* self test: the document an editor drew last, the frame, and its first line in view then */
/* the last few documents drawn (every pane draws its own), each with its frame and first line */
static struct { uint64_t frame; char path[512], first[256]; } drew[YC_EDITORS];
static int ndrew;

bool ui_editor_test_drew(cui_ctx *ui, const char *path, char *first, size_t cap) {
    for (int i = 0; i < ndrew; i++)
        if (!strcmp(drew[i].path, path)) {
            yb_snprintf(first, cap, "%s", drew[i].first);
            return drew[i].frame + 1 >= cui_frame_count(ui);
        }
    if (cap) first[0] = 0;
    return false;
}

/* each editor's wait for its document (a large file read, the text sent again): code placeholders from
 * 150 ms on, as the file tab shows while the file is on its way */
static double wait_since[YC_EDITORS];

static void editor_wait(cui_ctx *ui) {
    double *since = &wait_since[ed - eds];
    if (!*since) *since = KIT_AT_ONCE(cui_time(ui));   /* the pane has nothing else to show: at once */
    kit_skeleton_box(ui, "editor-wait", CUI_FILL, CUI_FILL, KIT_SKELETON_CODE, UI_CODE_LINE, *since);
}

/* the bar's "use the disk version": D's text becomes the disk's (undo goes back to the edits) */
static void take_disk(double now) {
    char *theirs = D.theirs;
    D.theirs = NULL;
    size_t a, b;
    yc_sync_apply(D.text, D.hist, theirs, strlen(theirs), DISK_ORIGIN, now, &D.anchor, &D.caret, &a, &b);
    yb_highlighter_invalidate_from(D.hl, 0);
    D.saved = yb_history_version(D.hist);
    free(D.base);
    D.base = theirs;
}

/* D's conflict with the disk: the disk's version (D.theirs) offered over unsaved edits that overlap it, or over
 * restored ones made before the file changed on disk */
void disk_bar(cui_ctx *ui) {
    if (!D.theirs) return;
    const kit_palette *p = kit_pal();
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_BAR_HEIGHT), .pad_x = 12, .gap = 8, .align = CUI_ALIGN_CENTER, .bg = kit_c(p->group_bg)) {
        kit_text(ui, D.theirs_restored ? TR(editor_conflict_restored) : TR(editor_conflict), .tone = KIT_TONE_WARNING, .fill = true, .nowrap = true);
        if (kit_button(ui, "Use the disk version", TR(editor_use_disk), KIT_BUTTON_NEUTRAL, true)) take_disk(cui_time(ui));
        if (kit_button(ui, "Keep mine", TR(editor_keep_mine), KIT_BUTTON_GHOST, true)) {
            yb_replace(&D.base, D.theirs);
            free(D.theirs);
            D.theirs = NULL;
            D.backed = 0;   /* backed up again: over the disk text it is now */
        }
    }
}

void ui_editor_view(cui_ctx *ui, int64_t root) {
    D.ui = ui;
    int got = doc_sync(root, M.files.path, YC_PRIO_VISIBLE);
    if (got <= 0) {
        if (got == 0) editor_wait(ui);
        return;
    }
    wait_since[ed - eds] = 0;
    frame_idle = false;
    editor_frame(ui);
}

/* the pane's document as it is, drawn without input, while the next file is on its way (held for a
 * moment, so switching files shows no empty frame); false when it has none */
bool ui_editor_view_held(cui_ctx *ui) {
    if (!D.text) return false;
    D.ui = ui;
    frame_idle = true;
    D.focused = D.was_focused = false;
    editor_frame(ui);
    frame_idle = false;
    return true;
}

void ui_editor_view_idle(cui_ctx *ui, const ui_tab *tab) {
    D.ui = ui;
    int got = doc_sync(tab->root, tab->path, YC_PRIO_VISIBLE);   /* every pane reads and follows its own file */
    if (got <= 0) {
        const char *slash = tab->path ? strrchr(tab->path, '/') : NULL;
        if (got == 0) { editor_wait(ui); return; }
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            kit_text(ui, slash ? slash + 1 : tab->path ? tab->path : "", .tone = KIT_TONE_DIM);
        }
        return;
    }
    wait_since[ed - eds] = 0;
    frame_idle = true;
    D.focused = D.was_focused = false;
    editor_frame(ui);
    frame_idle = false;
}

static void editor_frame(cui_ctx *ui) {
    read_line_forget();   /* edits since the last frame moved the lines */
    if (!D.text) return;
    static int selftest = -1;   /* U16: asked once, not each frame */
    if (selftest < 0) selftest = getenv("YCODE_SELFTEST") != NULL;
    if (selftest) {
        const char *path = D.path ? D.path : "";
        int at = 0;
        while (at < ndrew && strcmp(drew[at].path, path)) at++;
        if (at == ndrew) { if (ndrew < YC_EDITORS) ndrew++; else at = 0; }   /* one per pane, at most */
        drew[at].frame = cui_frame_count(ui);
        yb_snprintf(drew[at].path, sizeof drew[at].path, "%s", path);
        ui_editor_first_line(drew[at].first, sizeof drew[at].first);
    }
    backup_tick(cui_time(ui));
    const kit_palette *p = kit_pal();
    float size = UI_CODE_FONT, lh = UI_CODE_LINE;
    D.cw = cui_measure_text(ui, CUI_FONT_MONO, size, "M", 1).width;
    size_t total = yb_text_lines(D.text);
    int digits = 1;
    for (size_t v = total; v >= 10; v /= 10) digits++;
    float gutter = (float)(digits < 2 ? 2 : digits) * D.cw + 2 * KIT_GUTTER_PADDING;
    D.gutter = gutter;

    cui_id id = cui_make_id(ui, "editor");
    cui_id wid = cui_make_id(ui, "editor-wheel");
    cui_wheel_region(ui, wid, D.area);
    cui_vec2 wheel;
    if (cui_wheel_take(ui, wid, &wheel)) {
        float dx = wheel.x, dy = wheel.y;
        if ((cui_key_mods(ui) & CUI_MOD_SHIFT) && dx == 0) { dx = dy; dy = 0; }   /* ⇧ with a plain wheel: sideways */
        D.sy -= dy * lh * 2;
        D.sx -= dx * lh * 2;
    }
    refresh_blocks();
    ed_complete_frame();
    ed_links_frame();   /* a followed link's #anchor or #L12 for this file */
    if (M.files.goto_line > 0 && !frame_idle) {
        unfold_around((size_t)(M.files.goto_line - 1));
        D.sy = (double)row_of((size_t)(M.files.goto_line - 1)) * lh - D.area.h / 3;
        D.sy_slack = 0;
        size_t ls = yb_text_line_start(D.text, (size_t)(M.files.goto_line - 1)), le = yb_text_line_end(D.text, (size_t)(M.files.goto_line - 1));
        size_t a = ls + (size_t)M.files.goto_at < le ? ls + (size_t)M.files.goto_at : le;
        size_t b = a + (size_t)M.files.goto_len < le ? a + (size_t)M.files.goto_len : le;
        move_to(a, false);
        if (b > a) move_to(b, true);
        D.reveal = false;
        M.files.goto_line = M.files.goto_at = M.files.goto_len = 0;
    }
    /* a fold moving: advance before clamping scroll so the final frame commits its fold and slack in order */
    float fm_e = 0;
    if (D.fm.on) {
        double g = (cui_time(ui) - D.fm.t0) / FOLD_MOTION;
        if (g >= 1) fold_motion_end();
        else { fm_e = 1 - (float)((1 - g) * (1 - g) * (1 - g)); cui_request_wakeup(ui, 0); }
    }
    float view_h = D.area.h > 0 ? D.area.h : 600;
    size_t caret_line = yb_text_line_of(D.text, D.caret);
    if (hiding(caret_line) >= 0) unfold_around(caret_line);   /* a caret moved into a folded block (find, undo): it opens */
    for (int k = 0; k < D.nex; k++) {
        size_t l = yb_text_line_of(D.text, D.ex[k].caret);
        if (hiding(l) >= 0) unfold_around(l);
    }
    size_t rows = rows_total();
    float caret_x = x_in_line(ui, caret_line, D.caret);
    float text_w = text_view_w(D.area, gutter);
    if (caret_x + D.cw > D.wide) D.wide = caret_x + D.cw;   /* the caret's place is always in reach */
    if (D.reveal) {   /* keep the caret in view, both ways */
        double cy = (double)row_of(caret_line) * lh;
        if (cy < D.sy) D.sy = cy;
        if (cy + lh > D.sy + view_h) D.sy = cy + lh - view_h;
        if (D.area.w > 0) {
            double margin = 4 * D.cw < text_w / 4 ? 4 * D.cw : text_w / 4;   /* a few cells of what comes next */
            if (caret_x < D.sx + margin) D.sx = caret_x - margin;
            if (caret_x + D.cw > D.sx + text_w - margin) D.sx = caret_x + D.cw - text_w + margin;
        }
        D.reveal = false;
    }
    double max_sy = (double)rows * lh - view_h;   /* the last line at the bottom, not scrolled up past it */
    if (max_sy < 0) max_sy = 0;
    if (filtering()) D.sy_slack = 0;
    double slack_cap = (rows > 0 ? (double)(rows - 1) * lh : 0) - max_sy;   /* never leave the viewport empty */
    if (slack_cap < 0) slack_cap = 0;
    if (D.sy_slack > slack_cap) D.sy_slack = slack_cap;
    double eff_max_sy = max_sy + D.sy_slack;
    if (D.sy > eff_max_sy) D.sy = eff_max_sy;
    if (D.sy < 0) D.sy = 0;
    double slack_need = D.sy > max_sy ? D.sy - max_sy : 0;   /* ratchets down as the user scrolls up or unfolds */
    if (slack_need < D.sy_slack) D.sy_slack = slack_need;
    eff_max_sy = max_sy + D.sy_slack;
    float max_sx = D.wide - text_w > 0 ? D.wide - text_w : 0;
    if (D.sx > max_sx) D.sx = max_sx;
    if (D.sx < 0) D.sx = 0;

    cui_vec2 mouse = cui_mouse_pos(ui);
    bool over_bar = mouse.x >= D.area.x + D.area.w - KIT_SCROLLBAR_HIT && mouse.x < D.area.x + D.area.w && mouse.y >= D.area.y &&
                    mouse.y < D.area.y + D.area.h;
    bool over_hbar = max_sx > 0 && !over_bar && mouse.y >= D.area.y + D.area.h - KIT_SCROLLBAR_HIT && mouse.y < D.area.y + D.area.h &&
                     mouse.x >= D.area.x + gutter && mouse.x < D.area.x + D.area.w;
    if (cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
        if (!D.hbar_drag && !D.bar_drag && !D.selecting && over_hbar) { D.hbar_drag = true; D.hbar_grab = mouse.x; }
        if (D.hbar_drag) {
            float track, th, thx;
            hbar_geom(D.area, gutter, text_w, max_sx, D.sx, &track, &th, &thx);
            D.sx += (mouse.x - D.hbar_grab) * max_sx / fmaxf(1, track - th);
            D.hbar_grab = mouse.x;
            if (D.sx > max_sx) D.sx = max_sx;
            if (D.sx < 0) D.sx = 0;
        }
        if (!D.bar_drag && !D.hbar_drag && !D.selecting && over_bar && eff_max_sy > 0) { D.bar_drag = true; D.bar_grab = mouse.y; }
        if (D.bar_drag && D.area.h > 0 && eff_max_sy > 0) {
            double content = D.area.h + eff_max_sy;
            float th = fmaxf(24, (float)(D.area.h * D.area.h / content));
            D.sy += (mouse.y - D.bar_grab) * eff_max_sy / fmax(1, D.area.h - th);
            D.bar_grab = mouse.y;
            if (D.sy > eff_max_sy) D.sy = eff_max_sy;
            if (D.sy < 0) D.sy = 0;
            slack_need = D.sy > max_sy ? D.sy - max_sy : 0;
            if (slack_need < D.sy_slack) D.sy_slack = slack_need;
        }
    } else D.bar_drag = D.hbar_drag = false;

    int first = (int)(D.sy / lh);
    int count = (int)(view_h / lh) + 2 + (D.fm.on && D.fm.folding ? (D.fm.k < 400 ? D.fm.k : 400) : 0);
    if ((size_t)first + (size_t)count > rows) count = (int)(rows - (size_t)first);
    if (count < 0) count = 0;

    editor_paint e;
    memset(&e, 0, sizeof e);
    e.lines = cui_frame_alloc(ui, sizeof *e.lines * (size_t)(count ? count : 1));
    e.first = first;
    e.count = count;
    e.fm_line = -1;
    if (D.fm.on) {   /* folding: up by its lines as it goes; unfolding: from up there down */
        e.fm_line = D.fm.line;
        e.fm_dy = -(float)D.fm.k * lh * (D.fm.folding ? fm_e : 1 - fm_e);
        e.fm_clip_y = (float)((double)(row_of((size_t)D.fm.line) + 1) * lh - D.sy);
    }
    e.total = (int)rows;
    e.lh = lh;
    e.gutter_hover = mouse.x >= D.area.x && mouse.x < D.area.x + gutter && mouse.y >= D.area.y && mouse.y < D.area.y + D.area.h;
    e.cw = D.cw;
    e.doc = ed;
    e.gutter = gutter;
    e.size = size;
    e.sy = D.sy;
    e.sy_slack = D.sy_slack;
    e.sx = (float)D.sx;
    e.text_w = text_w;
    e.max_sx = max_sx;
    e.scroll_hover = over_bar || D.bar_drag;
    e.hscroll_hover = over_hbar || D.hbar_drag;
    {   /* Winc's overlay scrollbar (crates/winc-app/src/app/editor/scrollbar.rs, Apache-2.0):
         * shown while held, and 800 ms after a scroll; in over 150 ms, out over 300 ms */
        double now = cui_time(ui);
        static double last;
        float dt = last > 0 ? (float)(now - last) : 0;
        last = now;
        if (D.sy != D.sb_seen_sy || D.sx != D.sb_seen_sx) { D.sb_since = now; D.sb_seen_sy = D.sy; D.sb_seen_sx = D.sx; }
        bool show = e.scroll_hover || e.hscroll_hover || (D.sb_since > 0 && now < D.sb_since + 0.8);
        D.sb_opacity += show ? dt / 0.15f : -dt / 0.3f;
        if (D.sb_opacity < 0) D.sb_opacity = 0;
        if (D.sb_opacity > 1) D.sb_opacity = 1;
        if (show || D.sb_opacity > 0) cui_request_wakeup(ui, 1.0f / 60);
        e.bar_opacity = D.sb_opacity;
    }
    e.focused = D.was_focused;   /* D.focused is set again below, once the canvas is built */
    e.has_selection = D.caret != D.anchor;
    e.caret_line = (int)caret_line;
    e.pulse_first = e.pulse_last = -1;
    if (D.pulse.duration > 0 && !kit_clock_done(ui, D.pulse)) {
        e.pulse_first = (int)D.pulse_first;
        e.pulse_last = (int)D.pulse_last;
        e.pulse = 1 - kit_clock_linear(ui, D.pulse);
    }
    e.caret_x = caret_x;
    e.link_line = -1;
    if ((cui_key_mods(ui) & CUI_MOD_PRIMARY) && !frame_idle && mouse.x >= D.area.x + gutter && mouse.x < D.area.x + D.area.w &&
        mouse.y >= D.area.y && mouse.y < D.area.y + D.area.h && !D.selecting) {   /* ⌘ held over a link: underlined (last frame's layout) */
        size_t at = at_point(ui, mouse), ls = 0;
        yb_link k;
        if (ed_link_at(at, &k, &ls)) {
            size_t ln = yb_text_line_of(D.text, at);
            e.link_line = (int)ln;
            e.link_x0 = x_in_line(ui, ln, ls + k.start);
            e.link_x1 = x_in_line(ui, ln, ls + k.start + k.len);
        }
    }
    double now = cui_time(ui);
    {
        bool scrolled = D.sy != D.last_sy;
        D.last_sy = D.sy;
        /* the caret slides only where it is moved (keys, a click, a jump); moved by an edit (typing,
         * deleting, paste, undo) it is where the text is at once: sliding after the text, it sat on the
         * letter just typed or in the space just deleted, back and forth while typing */
        unsigned long hv = D.hist ? yb_history_version(D.hist) : 0;
        bool edited = hv != D.caret_hist;
        D.caret_hist = hv;
        float tx = gutter + KIT_TEXT_PAD + e.caret_x - (float)D.sx, ty = (float)((double)row_of(caret_line) * lh - D.sy);
        caret_target_y = ty;
        bool sliding = caret_advance(now, D.caret, tx, ty, scrolled, edited, &e.caret_px, &e.caret_py);
        caret_drawn_y = e.caret_py;
        if (sliding) {
            cui_request_wakeup(ui, 0);
            D.blink_t = now;   /* solid while it moves */
        }
    }
    static int pixel = -1;   /* (asked once) */
    if (pixel < 0) pixel = getenv("YCODE_SELFTEST_LAYOUTSHOTS") != NULL;   /* (LAYOUTSHOTS: tools/shot-diff.sh) */
    e.show_caret = fmod(now - D.blink_t, 2 * BLINK) < BLINK || pixel;   /* pixel shots: no blink phase */
    if (D.was_focused) {
        cui_request_wakeup(ui, (float)(BLINK - fmod(now - D.blink_t, BLINK)));
        int pc = 0;
        yb_snprintf(e.preedit, sizeof e.preedit, "%s", cui_preedit_text(ui, &pc));
        yb_snprintf(e.ghost, sizeof e.ghost, "%s", e.preedit[0] ? "" : D.ghost);
        float cy = D.area.y + (float)((double)row_of(caret_line) * lh - D.sy);
        caret_seen = (cui_rect){ D.area.x + gutter + KIT_TEXT_PAD + e.caret_x - (float)D.sx, cy, 2, lh };
        cui_set_text_input_rect(ui, caret_seen);
    }

    if (D.was_focused && !frame_idle && !e.ghost[0] && !e.preedit[0] && !has_selection() && !D.nex &&
        ed_blame_text(caret_line, e.blame, sizeof e.blame))   /* the caret line's blame, a few cells after its text */
        e.blame_x = x_in_line(ui, caret_line, line_end_at(caret_line)) + 4 * D.cw;

    yb_line_state st = { 0, 0, 0 };
    size_t first_line = line_of_row(first);
    if (total > HUGE_LINES) st = yb_highlighter_state_near(D.hl, read_line, D.text, first_line, LOOKBACK);
    else if (!yb_highlighter_state_at(D.hl, read_line, D.text, total, first_line, HIGHLIGHT_BUDGET, &st)) cui_request_wakeup(ui, 0);

    static uint32_t chars[YB_SYN_MAX_LINE_CHARS + 2], offsets[YB_SYN_MAX_LINE_CHARS + 3];
    static yb_token toks[1024];
    size_t sf = sel_from(), stt = sel_to();
    size_t brace_a = 0, brace_b = 0;
    bool have_brace = !has_selection() && matching_bracket(&brace_a, &brace_b);
    size_t prev_ln = first_line;
    const ui_marks *marks = D.map ? NULL : model_marks(D.root, D.path, frame_idle ? YC_PRIO_BACKGROUND : YC_PRIO_VISIBLE);
    static const ui_marks no_marks = { NULL, 0 };
    if (!marks) marks = &no_marks;   /* a mapped file (over EDIT_MAX): too large to be marked */
    int lnsp;
    const yb_problem *lsp = ed_problems(&lnsp);   /* for the rows only: the find bar collects the analysis below, which may free it */
    for (int i = 0; i < count; i++) {
        size_t ln = line_of_row(first + i);
        if (ln != prev_ln + (i ? 1 : 0) && total <= HUGE_LINES)   /* after a folded block: the state where this line starts */
            yb_highlighter_state_at(D.hl, read_line, D.text, total, ln, HIGHLIGHT_BUDGET, &st);
        prev_ln = ln;
        const char *bytes;
        size_t len;
        read_line(D.text, ln, &bytes, &len);
        if (len && bytes[len - 1] == '\r') len--;
        size_t nc = yb_syn_decode(bytes, len, chars, offsets, YB_SYN_MAX_LINE_CHARS + 1);
        size_t ntok = 0;
        yb_line_state next = st;
        if (nc <= YB_SYN_MAX_LINE_CHARS) {
            yb_syn_line(D.lang, chars, nc, st, toks, 1024, &ntok);
            next = yb_syn_scan(D.lang, chars, nc, st);
        }
        drawn_line *dl = &e.lines[i];
        build_line(dl, bytes, len, toks, ntok, offsets, p);
        if (dl->len * D.cw > D.wide - D.cw) {   /* maybe wider than any seen yet (CJK is wider than a cell, so measured) */
            float w = cui_measure_text(ui, CUI_FONT_MONO, size, dl->text, dl->len).width + D.cw;
            if (w > D.wide) D.wide = w;
        }
        dl->line = (int)ln;
        dl->bookmark = D.bm && yb_bookmarks_has(D.bm, ln);
        dl->folded = fold_at((int)ln) >= 0;
        dl->foldable = dl->folded || find_block((int)ln) >= 0;
        st = next;
        {   /* this pane's file's changed lines (sorted by first, model.c): the last starting at or before this one (U16) */
            int lo = 0, hi = marks->n;
            while (lo < hi) { int mid = (lo + hi) / 2; if (marks->m[mid].first <= (int)ln) lo = mid + 1; else hi = mid; }
            if (lo > 0 && (int)ln <= marks->m[lo - 1].last) dl->mark = marks->m[lo - 1].color == 3 ? 2 : 1;
        }
        dl->sel_x1 = -1;
        dl->nm = 0;
        dl->nb = 0;
        if (have_brace)
            for (int k = 0; k < 2; k++) {
                size_t at = k ? brace_b : brace_a;
                if (yb_text_line_of(D.text, at) != ln) continue;
                dl->bx[dl->nb] = x_in_line(ui, ln, at);
                dl->bw[dl->nb] = x_in_line(ui, ln, at + 1) - dl->bx[dl->nb];
                dl->nb++;
            }
        dl->np = 0;   /* lint: the problems of this line (sorted by line: a binary search for its first) */
        dl->pdot = -1;
        if (lnsp) {
            int lo = 0, hi = lnsp;
            while (lo < hi) { int mid = (lo + hi) / 2; if (lsp[mid].line < ln) lo = mid + 1; else hi = mid; }
            size_t ls = yb_text_line_start(D.text, ln), le = yb_text_line_end(D.text, ln);
            for (int k = lo; k < lnsp && lsp[k].line == ln; k++) {
                const yb_problem *pr = &lsp[k];
                if (pr->level > YB_PROB_HINT) continue;   /* TODOs: the list's, not drawn */
                if (pr->level <= YB_PROB_WARNING && (dl->pdot < 0 || pr->level < dl->pdot)) dl->pdot = pr->level;   /* (a hint: no dot) */
                if (dl->np == 4) continue;
                size_t a = ls + pr->col < le ? ls + pr->col : le, b = pr->len ? (a + pr->len < le ? a + pr->len : le) : le;
                dl->px0[dl->np] = x_in_line(ui, ln, a);
                dl->px1[dl->np] = b > a ? x_in_line(ui, ln, b) : dl->px0[dl->np] + D.cw;   /* at the end: a cell wide */
                dl->plevel[dl->np++] = pr->level;
            }
        }
        if (FD.open && FD.n) {   /* the matches that start on this line */
            size_t ls = yb_text_line_start(D.text, ln), le = yb_text_line_end(D.text, ln);
            int lo = 0, hi = FD.n;
            while (lo < hi) { int mid = (lo + hi) / 2; if (FD.at[mid] < ls) lo = mid + 1; else hi = mid; }
            for (int k = lo; k < FD.n && FD.at[k] < le && dl->nm < 16; k++) {
                size_t end = FD.at[k] + FD.len[k] < le ? FD.at[k] + FD.len[k] : le;
                dl->mx0[dl->nm] = x_in_line(ui, ln, FD.at[k]);
                dl->mx1[dl->nm] = x_in_line(ui, ln, end);
                dl->mcur[dl->nm] = k == FD.cur;
                dl->nm++;
            }
        }
        if (stt > sf) {
            size_t ls = yb_text_line_start(D.text, ln), le = yb_text_line_end(D.text, ln);
            if (sf <= le && stt >= ls && !(stt == ls && sf < ls)) {
                size_t a = sf > ls ? sf : ls, b = stt < le ? stt : le;
                dl->sel_x0 = x_in_line(ui, ln, a);
                dl->sel_x1 = x_in_line(ui, ln, b) + (stt > le ? D.cw / 2 : 0);   /* the line break, when selected */
            }
        }
        dl->nxs = dl->nxc = 0;
        for (int k = 0; k < D.nex; k++) {   /* the other carets and their selections */
            const struct ed_cursor *c = &D.ex[k];
            size_t lo = c->caret < c->anchor ? c->caret : c->anchor, hi = c->caret < c->anchor ? c->anchor : c->caret;
            size_t ls = yb_text_line_start(D.text, ln), le = yb_text_line_end(D.text, ln);
            if (hi > lo && lo <= le && hi >= ls && !(hi == ls && lo < ls) && dl->nxs < 8) {
                size_t a = lo > ls ? lo : ls, b = hi < le ? hi : le;
                dl->xs0[dl->nxs] = x_in_line(ui, ln, a);
                dl->xs1[dl->nxs++] = x_in_line(ui, ln, b) + (hi > le ? D.cw / 2 : 0);
            }
            if (yb_text_line_of(D.text, c->caret) == ln && dl->nxc < 8) dl->xc[dl->nxc++] = x_in_line(ui, ln, c->caret);
        }
    }
    /* ---- sticky lines: the first lines of the blocks the top of the view is in ---- */
    {
        const yb_fold *folds = D.blk;
        int nfolds = D.nblk;
        bool has_blocks = D.nblk > 0 && ui_pref(PREF_STICKY);   /* Editor > Sticky Scroll */
        int max = (int)(view_h / lh) * 2 / 5;
        if (max > 5) max = 5;
        double scroll = D.sy / lh;
        drawn_line *sticky = cui_frame_alloc(ui, sizeof *sticky * 5);   /* painted at the frame's end, maybe after another pane's */
        e.sticky = sticky;
        for (int n = 0; has_blocks && n < max && D.sy > 0; n++) {
            if ((size_t)(first + n) >= rows) break;
            int line = (int)line_of_row(first + n), k = 0, pick = -1;
            for (int i = 0; i < nfolds && folds[i].start < line; i++)   /* the enclosing blocks, outermost first */
                if (folds[i].end >= line) { if (k == n) { pick = i; break; } k++; }
            if (pick < 0) break;
            float natural = (float)n * lh, y = (float)((row_of((size_t)folds[pick].end) - scroll) * lh);   /* its last row on screen */
            if (y > natural) y = natural;
            if (y + lh <= 0) break;
            /* the line, colored from its state */
            size_t ln = (size_t)folds[pick].start;
            yb_line_state lst = { 0, 0, 0 };
            if (total <= HUGE_LINES) yb_highlighter_state_at(D.hl, read_line, D.text, total, ln, HIGHLIGHT_BUDGET, &lst);
            const char *bytes;
            size_t len;
            read_line(D.text, ln, &bytes, &len);
            if (len && bytes[len - 1] == '\r') len--;
            size_t nc = yb_syn_decode(bytes, len, chars, offsets, YB_SYN_MAX_LINE_CHARS + 1), ntok = 0;
            if (nc <= YB_SYN_MAX_LINE_CHARS) yb_syn_line(D.lang, chars, nc, lst, toks, 1024, &ntok);
            build_line(&sticky[e.nsticky], bytes, len, toks, ntok, offsets, p);
            e.sticky_line[e.nsticky] = (int)ln;
            e.sticky_y[e.nsticky] = y;
            e.nsticky++;
            if (y < natural) break;   /* pushed up by its block's end: nothing pinned under it */
        }
        D.nsticky_hit = e.nsticky;
        for (int i = 0; i < e.nsticky; i++) { D.sticky_hit[i].line = e.sticky_line[i]; D.sticky_hit[i].y = e.sticky_y[i]; }
        sticky_seen[0] = 0;
        for (int i = 0; i < e.nsticky; i++) {
            size_t l = strlen(sticky_seen);
            yb_snprintf(sticky_seen + l, sizeof sticky_seen - l, "%s%d", i ? "," : "", e.sticky_line[i]);
        }
    }
    disk_bar(ui);
    if (FD.open) { ed_an_collect(); find_update_frame(); }
    cui_canvas_result r;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        id = cui_make_id(ui, "editor");   /* the canvas's own id: the stack box may scope ids */
        r = cui_canvas_ex(ui, "editor", CUI_FILL, CUI_FILL, paint_editor, &e, sizeof e, &(cui_canvas_opts){ .focusable = true, .component_input = true });
        if (!frame_idle) kit_context_menu(ui, "editor-menu") {   /* Winc's editor_menu, then the agent and the comment */
            menu_frame = cui_frame_count(ui);
            bool editable = !D.read_only, marked = line_bookmarked();
            if (kit_menu_item(ui, TR(cmd_definition), .keys = UI_K_DEFINITION)) ui_nav_find(ui, false);
            if (kit_menu_item(ui, TR(cmd_usages), .keys = UI_K_USAGES)) ui_nav_find(ui, true);
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TR(editor_add_bookmark), .keys = UI_K_BOOKMARK, .disabled = marked)) toggle_bookmark();
            if (kit_menu_item(ui, TR(editor_remove_bookmark), .keys = UI_K_BOOKMARK, .disabled = !marked)) toggle_bookmark();
            if (kit_menu_item(ui, TR(editor_bookmarks), .keys = UI_K_BOOKMARKS)) ui_picker_open_query(ui, "*");
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TR(cmd_format), .keys = UI_K_FORMAT, .disabled = !editable)) format_doc();
            bool any = false;   /* lint step 2: the problems shown, into the composer */
            int nsp;
            const yb_problem *sp = ed_problems(&nsp);
            for (int k = 0; k < nsp && !any; k++) any = sp[k].level <= YB_PROB_WARNING;
            if (kit_menu_item(ui, TR(editor_fix), .disabled = !any)) ed_fix_problems();
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TR(cmd_cut), .keys = UI_K_CUT, .disabled = !editable)) copy_selection(true);
            if (kit_menu_item(ui, TR(cmd_copy), .keys = UI_K_COPY)) copy_selection(false);
            if (kit_menu_item(ui, TR(cmd_paste), .keys = UI_K_PASTE, .disabled = !editable)) paste(ui);
            if (kit_menu_item(ui, TR(cmd_copy_reference), .keys = UI_K_COPY_REFERENCE)) copy_reference();
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TR(editor_ask), .disabled = !has_selection())) ask_agent();
            if (kit_menu_item(ui, TR(cmd_translate_selection), .keys = UI_K_TRANSLATE_SEL, .disabled = !has_selection())) translate_selection(ui);
            if (kit_menu_item(ui, TR(cmd_comment), .keys = UI_K_COMMENT, .disabled = !editable)) toggle_comment();
            bool blocks = D.lang && D.lang->block_comments && D.lang->block_comments[0].open;
            if (kit_menu_item(ui, TR(cmd_block_comment), .keys = UI_K_BLOCK_COMMENT, .disabled = !editable || !blocks)) ed_block_comment();
        }
        if (FD.open) find_bar(ui, id);
    }
    if (!frame_idle && (r.pressed || want_focus)) { cui_request_component_focus(ui, id); want_focus = false; D.blink_t = cui_time(ui); }
    static int test_focus = -1;   /* (asked once) */
    if (test_focus < 0) test_focus = getenv("YCODE_SELFTEST_FOCUS") != NULL;
    D.focused = cui_focused_id(ui) == id && (cui_window_focused(ui) || test_focus);   /* hidden test windows have no focus */
    if (r.hovered) cui_set_cursor(ui, e.link_line >= 0 ? CUI_CURSOR_HAND : over_bar || over_hbar || over_control(ui, r.rect) ? CUI_CURSOR_ARROW : CUI_CURSOR_TEXT);
    D.area = r.rect;
    pointer(ui, r, over_bar || over_hbar || D.hbar_drag);
    int nsp;
    const yb_problem *sp = ed_problems(&nsp);
    if (r.hovered && nsp && !D.selecting) {   /* lint: the problem under the pointer opens its hover card */
        size_t at = at_point(ui, cui_mouse_pos(ui));
        size_t ln = yb_text_line_of(D.text, at), col = at - yb_text_line_start(D.text, ln);
        for (int k = 0; k < nsp; k++) {
            const yb_problem *pr = &sp[k];
            if (pr->line != ln || pr->level > YB_PROB_HINT) continue;
            size_t end = pr->len ? pr->col + pr->len : (size_t)-1;
            if (col + 1 < pr->col || col > end) continue;
            hover_pr = *pr;   /* a copy: the lint may replace the problems while the card is up */
            hover_span = problem_span(ui, pr);
            hover_have = true;
            cui_popover_open(ui, "lint-card");
            break;
        }
    }
    if (hover_have) problem_card(ui);
    card_open = cui_popover_is_open(ui, "lint-card");
    if (!frame_idle) ed_suggest_frame(ui);   /* the completion list (suggest.c) */
}

/* where the text's byte `at` is drawn, in window coordinates: a caret-wide rectangle on its row (last frame's layout) */
cui_rect ed_text_rect(cui_ctx *ui, size_t at) {
    size_t ln = yb_text_line_of(D.text, at);
    float x = D.area.x + D.gutter + KIT_TEXT_PAD - (float)D.sx + x_in_line(ui, ln, at);
    float y = D.area.y + (float)((double)row_of(ln) * UI_CODE_LINE - D.sy);
    return (cui_rect){ x, y, 2, UI_CODE_LINE };
}

bool ui_editor_shows(void) { return D.text != NULL; }
/* the editor can show this file now: it is open, or parked (put away when another tab came to the front) */
/* the file's text as last read or saved, of the document open or parked for it: NULL none (a mapped one) */
const char *ui_editor_base(int64_t root, const char *path) {
    if (!path) return NULL;
    if (D.text && D.root == root && D.path && !strcmp(D.path, path)) return D.base;
    for (int i = 0; i < nparked; i++)
        if (parked[i].root == root && parked[i].path && !strcmp(parked[i].path, path)) return parked[i].base;
    return NULL;
}

#define FLAT_MAX (4u << 20)   /* larger: no live text for a preview (it shows the disk's) */
static uint64_t flat_serial;

static const char *doc_flat(ed_doc *d, size_t *len, uint64_t *key) {
    if (!d->text || d->map) return NULL;
    size_t n = yb_text_len(d->text);
    if (n > FLAT_MAX) return NULL;
    unsigned long v = d->hist ? yb_history_version(d->hist) : 0;
    if (!d->flat || d->flat_ver != v || d->flat_len != n) {
        free(d->flat);
        d->flat = yb_text_dup(d->text, 0, n);
        d->flat_len = n;
        d->flat_ver = v;
        d->flat_key = ++flat_serial | (1ull << 62);   /* apart from the file copies' versions */
    }
    *len = d->flat_len;
    *key = d->flat_key;
    return d->flat;
}

const char *ui_editor_live_text(int64_t root, const char *path, size_t *len, uint64_t *key) {
    if (!path) return NULL;
    for (int i = -1; i < YC_EDITORS; i++) {   /* this pane's editor first, then the others */
        ed_doc *d = i < 0 ? ed : &eds[i];
        if (d->text && d->root == root && d->path && !strcmp(d->path, path)) return doc_flat(d, len, key);
    }
    for (int i = 0; i < nparked; i++)
        if (parked[i].root == root && parked[i].path && !strcmp(parked[i].path, path)) return doc_flat(&parked[i], len, key);
    return NULL;
}

bool ui_editor_has(int64_t root, const char *path) {
    if (!path) return false;
    if (D.text && D.root == root && D.path && !strcmp(D.path, path)) return true;
    for (int i = 0; i < nparked; i++)
        if (parked[i].root == root && parked[i].path && !strcmp(parked[i].path, path)) return true;
    return false;
}
void ui_editor_focus_next(void) { want_focus = true; }

/* the caret's line and column (characters, from 1), what is selected, the line ending and the indent */
bool ui_editor_status(ui_doc_status *s) {
    memset(s, 0, sizeof *s);
    if (!D.text) return false;
    size_t line = yb_text_line_of(D.text, D.caret), ls = yb_text_line_start(D.text, line);
    /* the caches below are keyed by the document's id with its text: a text's address alone may be a closed file's,
     * since freed and given to the next one */
    uint64_t uid = ed_doc_uid();
    static uint64_t col_uid;
    static const yb_text *col_text;   /* U16: the column counted again only when the text, its version or the caret moved */
    static unsigned long col_ver;
    static size_t col_caret;
    static int col;
    unsigned long ver = D.hist ? yb_history_version(D.hist) : 0;
    if (col_uid != uid || col_text != D.text || col_ver != ver || col_caret != D.caret) {
        col_uid = uid; col_text = D.text; col_ver = ver; col_caret = D.caret;
        char *head = yb_text_dup(D.text, ls, D.caret - ls);
        col = 0;
        for (const unsigned char *p = (const unsigned char *)head; *p; p++) col += (*p & 0xC0) != 0x80;
        free(head);
    }
    s->line = (int)line + 1;
    s->col = col + 1;
    s->selected = D.caret > D.anchor ? D.caret - D.anchor : D.anchor - D.caret;
    s->read_only = D.read_only || D.locked;
    s->can_lock = !D.read_only;   /* read only by its own state (too large): no switch */
    s->generated = D.generated;   /* P5a: shown locked, why in its tip */
    int nsp;   /* fetched here, not a pointer kept from the editor's build: that one may be freed since (see ed_problems) */
    const yb_problem *sp = ed_problems(&nsp);
    for (int k = 0; k < nsp; k++) { s->errors += sp[k].level == YB_PROB_ERROR; s->warnings += sp[k].level == YB_PROB_WARNING; }
    /* the line ending and the indent: worked out when the file opens (as Winc does), not on each key */
    static uint64_t seen_uid;
    static const yb_text *seen_text;
    static bool crlf;
    static int found;
    const yb_language *lang0 = D.path ? ui_syn_detect(D.path) : NULL;
    if (seen_uid != uid || seen_text != D.text) {
        seen_uid = uid; seen_text = D.text;
        size_t n = yb_text_lines(D.text), lines = n < 2000 ? n : 2000;
        crlf = false;
        for (size_t i = 0; i < lines && !crlf; i++) {
            size_t a = yb_text_line_start(D.text, i), b = yb_text_line_end(D.text, i);
            if (b > a && yb_text_byte(D.text, b - 1) == '\r') crlf = true;
        }
        found = yb_indent_detect(D.text);   /* else the language's unit (Winc's Document::indent) */
        if (!found) {
            const char *unit = lang0 && lang0->indent_unit ? lang0->indent_unit : "    ";
            size_t un = strlen(unit);
            found = unit[0] == '\t' ? -1 : (int)(un < 1 ? 1 : un > 8 ? 8 : un);
        }
    }
    s->crlf = crlf;
    s->tabs = found < 0;
    s->indent = found < 0 ? 4 : found;
    const yb_language *lang = D.path ? ui_syn_detect(D.path) : NULL;
    s->language = lang ? lang->name : TR(editor_plain_text);
    return true;
}

/* the open document's symbols, worked out again when its text changes; NULL with *n 0 when none */
const yb_symbol *ui_editor_symbols(int *n) {   /* U12: the document's own, from the analysis thread for a large text */
    *n = 0;
    if (!D.text) return NULL;
    ed_an_collect();
    ed_an_want(true);
    *n = D.nsyms;
    return D.syms;
}

/* the name at or just before the caret (the document's language's rule), its language and the path */
bool ui_editor_name_at_caret(char *out, size_t cap, const yb_language **lang, const char **path) {
    if (!D.text || !D.path) return false;
    const yb_language *l = ui_syn_detect(D.path);
    size_t line = yb_text_line_of(D.text, D.caret), ls = yb_text_line_start(D.text, line), le = yb_text_line_end(D.text, line);
    char *s = yb_text_dup(D.text, ls, le - ls);
    size_t a, b;
    bool ok = yb_syn_name_range(l, s, le - ls, D.caret - ls, &a, &b) && b - a < cap;
    if (ok) { memcpy(out, s + a, b - a); out[b - a] = 0; }
    free(s);
    if (lang) *lang = l;
    if (path) *path = D.path;
    return ok;
}

/* self test: the caret at a line and byte */
void ui_editor_test_caret(int line, int col) {
    if (!D.text || line < 0 || (size_t)line >= yb_text_lines(D.text)) return;
    D.caret = D.anchor = yb_text_line_start(D.text, (size_t)line) + (size_t)col;
}

/* self test: the view scrolled so line (from 0) is at the top; the lines pinned last frame, "a,b" */
void ui_editor_test_scroll(int line) { D.sy = (double)line * UI_CODE_LINE; D.sy_slack = 0; }
/* self test: the caret brought into view on the next frame (as a key would) */
void ui_editor_test_reveal(void) { D.reveal = true; }
/* self test: the view, as last built: scrolled down and sideways, the text's width and height in
 * view, the primary caret's x (from the text's left edge); false no document */
bool ui_editor_test_view(double *sy, double *sx, float *text_w, float *view_h, float *caret_x) {
    if (!D.text || !D.ui) return false;
    *sy = D.sy;
    *sx = D.sx;
    *text_w = text_view_w(D.area, D.gutter);
    *view_h = D.area.h;
    *caret_x = x_in_line(D.ui, yb_text_line_of(D.text, D.caret), D.caret);
    return true;
}

/* split view's scroll sync (mdpreview.c), on this pane's editor: the line at the view's top, with
 * the part of it scrolled past (from 0; -1 no document); and the view moved to put a line there
 * (clamped when it is next built) */
double ui_editor_top_line(void) {
    if (!D.text || D.map) return -1;
    double r = D.sy / UI_CODE_LINE;
    long row = (long)floor(r);
    return (double)line_of_row(row) + (r - (double)row);
}

void ui_editor_scroll_line(double line) {
    if (!D.text || D.map || line < 0) return;
    size_t last = yb_text_lines(D.text) - 1, l = (size_t)line;
    if (l > last) l = last;
    D.sy = ((double)row_of(l) + (line - (double)(size_t)line)) * UI_CODE_LINE;
    D.sy_slack = 0;
    D.last_sy = D.sy;   /* not a scroll the caret's slide follows */
}
const char *ui_editor_sticky(void) { return sticky_seen; }

void ui_editor_test_ask(void) { ask_agent(); }

/* a command from the palette, on the focused pane's document; false when there is none */
bool ui_editor_run(int what) {
    if (!D.text) return false;
    switch (what) {
    case ED_SAVE: save(); break;
    case ED_FIND: find_open(false); break;
    case ED_REPLACE: find_open(true); break;
    case ED_COMMENT: toggle_comment(); break;
    case ED_FOLD: fold_caret(true); break;
    case ED_UNFOLD: fold_caret(false); break;
    case ED_DEFINITION: ui_nav_find(D.ui, false); break;
    case ED_USAGES: ui_nav_find(D.ui, true); break;
    case ED_SELECT_NEXT: add_next_occurrence(); break;
    case ED_BOOKMARK: toggle_bookmark(); break;
    case ED_FORMAT: format_doc(); break;
    case ED_COPY_REFERENCE: copy_reference(); break;
    default: return false;
    }
    D.reveal = true;
    ui_editor_focus_next();
    return true;
}

/* self test: where the caret was drawn last frame and where it is going, y from the canvas top */
void ui_editor_caret_drawn(float *drawn, float *target) { *drawn = caret_drawn_y; *target = caret_target_y; }

/* self test: ⌥⌘[ or ⌥⌘] at the caret; rows on screen; the down arrow */
void ui_editor_test_fold(bool fold) { fold_caret(fold); fold_motion_end(); }   /* at once, as the tests expect */
/* self test: a fold as ⌥⌘[ makes it, moving; whether one is moving */
void ui_editor_test_fold_moving(bool fold) { fold_caret(fold); }
bool ui_editor_test_fold_motion(void) { return D.fm.on; }
int ui_editor_rows(void) { return D.text ? (int)rows_total() : 0; }
void ui_editor_test_down(cui_ctx *ui) { ed_action a = { CUI_KEY_DOWN, false, false, false, NULL, 0 }; apply_all(ui, &a, -1); }

/* self test: carets added below (n), text typed at all; ⌘D times, then text; undo */
void ui_editor_test_carets_below(cui_ctx *ui, int n) { for (int i = 0; i < n; i++) add_cursor_vertical(ui, 1); }
void ui_editor_test_select_next(int times) { for (int i = 0; i < times; i++) add_next_occurrence(); }
bool ui_editor_test_key(cui_ctx *ui, int key, int mods) {   /* a key as the window gives it (the editor's handling, its focus taken) */
    if (!D.text) return false;
    bool was = D.focused;
    D.focused = true;
    cui_input_event ev;
    memset(&ev, 0, sizeof ev);
    ev.kind = CUI_INPUT_KEY;
    ev.key = (cui_key)key;
    ev.mods = mods;
    ev.down = true;
    bool used = editor_input(ui, &ev);
    D.focused = was;
    return used;
}
bool ui_editor_test_char(cui_ctx *ui, const char *s) {   /* typed text as the window gives it, a character at a time */
    if (!D.text) return false;
    bool was = D.focused;
    D.focused = true;
    for (const char *p = s; *p; p++) {
        char one[2] = { *p, 0 };
        cui_input_event ev;
        memset(&ev, 0, sizeof ev);
        ev.kind = CUI_INPUT_TEXT;
        ev.text = one;
        editor_input(ui, &ev);
    }
    D.focused = was;
    return true;
}
void ui_editor_test_type(cui_ctx *ui, const char *s) { ed_action a = { 0, false, false, false, s, strlen(s) }; apply_all(ui, &a, YB_EDIT_TYPING); ed_suggest_typed(); }
void ui_editor_test_undo_one(void) { D.nex = 0; undo(false); }
bool ui_editor_test_disk_bar(void) { return D.text && D.theirs; }
void ui_editor_test_use_disk(void) { if (D.text && D.theirs) take_disk(D.ui ? cui_time(D.ui) : 0); }
int ui_editor_carets(void) { return D.text ? 1 + D.nex : 0; }

/* self test: ⌘/ on the caret's line; the bracket pair at the caret (-1 none) */
void ui_editor_test_comment(void) { if (D.text) toggle_comment(); }
bool ui_editor_test_bracket(long *a, long *b) {
    size_t x, y;
    if (!D.text || !matching_bracket(&x, &y)) return false;
    *a = (long)x;
    *b = (long)y;
    return true;
}

/* the whole text, malloc'd; NULL with no document */
char *ui_editor_text(size_t *n) {
    if (!D.text) return NULL;
    *n = yb_text_len(D.text);
    return yb_text_dup(D.text, 0, *n);
}

int ui_editor_caret_line(void) { return D.text ? (int)yb_text_line_of(D.text, D.caret) : -1; }

void ui_editor_toggle_lock(void) { if (D.text && !D.read_only) D.locked = !D.locked; }
bool ui_editor_focused(void) { return D.text && D.focused; }
int ui_editor_caret_paints(void) { return caret_paints; }
/* self test: a selection from (line, column) to (line, column), from 0 */
void ui_editor_test_select(int l0, int c0, int l1, int c1) {
    if (!D.text) return;
    D.anchor = yb_text_line_start(D.text, (size_t)l0) + (size_t)c0;
    D.caret = yb_text_line_start(D.text, (size_t)l1) + (size_t)c1;
}
/* self test: the middle of a line's fold arrow, in the window; false when the line is not on screen */
bool ui_editor_test_fold_point(int line, float *x, float *y) {
    if (!D.text || line < 0 || (size_t)line >= yb_text_lines(D.text) || hiding((size_t)line) >= 0) return false;
    *x = D.area.x + D.gutter - KIT_GUTTER_PADDING / 2;
    *y = (float)(D.area.y + (double)row_of((size_t)line) * UI_CODE_LINE - D.sy + UI_CODE_LINE / 2);
    return *y > D.area.y && *y < D.area.y + D.area.h;
}
int ui_editor_lines(void) { return D.text ? (int)yb_text_lines(D.text) : 0; }

/* the first line in view, for the self test */
void ui_editor_first_line(char *out, size_t cap) {
    out[0] = 0;
    if (!D.text || !cap) return;
    size_t line = line_of_row((long)(D.sy / UI_CODE_LINE)), s = yb_text_line_start(D.text, line), e = yb_text_line_end(D.text, line);
    size_t n = e - s < cap - 1 ? e - s : cap - 1;
    out[yb_text_read(D.text, s, n, out)] = 0;
}

/* for the self test: the open text holds s, and undoing the last step takes it out again (then redone) */
bool ui_editor_has_text(const char *s) {
    if (!D.text) return false;
    char *all = yb_text_dup(D.text, 0, yb_text_len(D.text));
    bool in = strstr(all, s) != NULL;
    free(all);
    if (!in) return false;
    size_t a, c;
    long long origin = 0;
    if (!yb_history_undo(D.hist, D.text, &a, &c, &origin) || origin != DISK_ORIGIN) return false;
    all = yb_text_dup(D.text, 0, yb_text_len(D.text));
    bool gone = strstr(all, s) == NULL;
    free(all);
    yb_history_redo(D.hist, D.text, &a, &c, &origin);
    return gone;
}

/* for the self test: find, replace every match, report how many were found and remain */
/* self test: the find bar open on a query, its filter on or off */
long ui_editor_find_runs(void) { return ed_find_runs; }
int ui_editor_problems(const yb_problem **out) { int n; *out = ed_problems(&n); return n; }   /* the open file's, as shown; borrowed (ed_problems) */
const char *ui_editor_problem_text(const yb_problem *pr) { return ed_problem_text(pr); }
void ui_editor_test_next_problem(void) { problem_step(1); }   /* self test: F8 */
bool ui_editor_test_fix(void) { return ed_fix_problems(); }   /* self test: the menu's "Fix the problems" */   /* self test (U12): searches run */

void ui_editor_test_filter(const char *q, bool only) {
    find_open(false);
    yb_snprintf(FD.query, sizeof FD.query, "%s", q);
    FD.only = only;
    find_update();
}

void ui_editor_test_find(const char *q, const char *repl, int *found, int *left) {
    find_open(true);
    yb_snprintf(FD.query, sizeof FD.query, "%s", q);
    yb_snprintf(FD.repl, sizeof FD.repl, "%s", repl);
    FD.flags = getenv("YCODE_SELFTEST_FIND_REGEX") ? YB_SEARCH_REGEX : 0;   /* the toggles a test sets */
    find_update();
    *found = FD.n;
    replace_all();
    *left = FD.n;
}

/* self test FINDBIG: the bar open on q as typing it would leave it (searched the frame's way); its count, a search out */
void ui_editor_test_find_frame(const char *q) { FD.open = true; yb_snprintf(FD.query, sizeof FD.query, "%s", q); }
int ui_editor_test_find_count(bool *out) { *out = FD.pend_gen != 0; return FD.last_text == D.text && !strcmp(FD.last, FD.query) ? FD.n : -1; }

void ui_editor_test_find_open(const char *q) {   /* bench typefind: the find bar open on q (nothing replaced) */
    find_open(true);
    yb_snprintf(FD.query, sizeof FD.query, "%s", q);
    find_update();
}

void ui_editor_test_undo(void) { if (D.text) undo(false); }

/* self test: the selection is exactly s */
bool ui_editor_selection_is(const char *s) {
    if (!D.text || D.caret == D.anchor) return false;
    size_t a = D.caret < D.anchor ? D.caret : D.anchor, b = D.caret < D.anchor ? D.anchor : D.caret;
    char *sel = yb_text_dup(D.text, a, b - a);
    bool same = !strcmp(sel, s);
    free(sel);
    return same;
}

bool ui_editor_contains(const char *s) {
    if (!D.text) return false;
    char *all = yb_text_dup(D.text, 0, yb_text_len(D.text));
    bool in = strstr(all, s) != NULL;
    free(all);
    return in;
}

/* for the self test: type text at the end of line `line` and save */
/* self test (A3): the park area this small; an edit typed at a line's end, not saved */
int ui_editor_test_park_max(int n) {
    park_max = n < 0 ? 0 : n > MAX_PARKED ? MAX_PARKED : n;
    int d = parked_dropped;
    parked_dropped = 0;
    return d;
}
void ui_editor_test_insert(int line, const char *text) {
    if (!D.text) return;
    move_to(line_end_at((size_t)line), false);
    insert(text, strlen(text), YB_EDIT_TYPING);
}

void ui_editor_test_edit(int line, const char *text) {
    if (!D.text) return;
    move_to(line_end_at((size_t)line), false);
    insert(text, strlen(text), YB_EDIT_TYPING);
    save();
}

/* EV_FORMATTED: the formatter's text becomes the document's, as one edit (undo goes back) */
void ui_editor_formatted(int64_t root, int seq, const char *path, const char *text, const char *err) {
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS; i++) {
        ed = &eds[i];
        if (!D.text || !seq || D.format_seq != seq || D.root != root || !D.path || !path || strcmp(D.path, path)) continue;
        D.format_seq = 0;
        if (!text) { yb_replace(&M.toast_text, err ? err : TR(editor_format_failed)); M.toast_tone = err && !strncmp(err, YC_T("core-no-formatter"), strlen(YC_T("core-no-formatter"))) ? 0 : 2;
 }
        else if (yb_history_version(D.hist) != D.format_ver) { yb_replace(&M.toast_text, TR(editor_format_stale)); M.toast_tone = 0; }
        else {
            size_t a, b;
            if (!yc_sync_apply(D.text, D.hist, text, strlen(text), 0, D.ui ? cui_time(D.ui) : 0, &D.anchor, &D.caret, &a, &b)) {
                yb_replace(&M.toast_text, TR(editor_formatted_already));

                M.toast_tone = 0;
            }
        }
    }
    ed = was;
}

/* the open document's bookmarks (lines from 0, in order), for the bookmarks list */
int ui_editor_bookmarks(const size_t **lines) {
    *lines = D.bm ? D.bm->lines : NULL;
    return D.text && D.bm ? D.bm->n : 0;
}

/* a line's text, its indent left out, for a list (cut to fit) */
void ui_editor_line_text(size_t line, char *out, size_t cap) {
    out[0] = 0;
    if (!D.text || !cap) return;
    size_t a = yb_text_line_start(D.text, line), b = yb_text_line_end(D.text, line);
    while (a < b && (yb_text_byte(D.text, a) == ' ' || yb_text_byte(D.text, a) == '\t')) a++;
    size_t n = yb_text_read(D.text, a, b - a < cap - 1 ? b - a : cap - 1, out);
    while (n && (out[n - 1] == '\r' || out[n - 1] == ' ')) n--;
    out[n] = 0;
}

/* self test: the context menu was built this frame or the last */
bool ui_editor_test_menu_open(cui_ctx *ui) { return menu_frame && menu_frame + 1 >= cui_frame_count(ui); }

/* self test: the caret to a line (from 0) and a bookmark toggled there */
bool ui_editor_test_bookmark(size_t line) { if (!D.text) return false; D.anchor = D.caret = yb_text_line_start(D.text, line); toggle_bookmark(); return line_bookmarked(); }
void ui_editor_test_format(void) { format_doc(); }
