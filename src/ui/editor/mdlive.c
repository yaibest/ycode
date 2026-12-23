/* The Markdown preview edited as it looks (docs/design/editor/markdown-live.md): the document is the editor's (its undo,
 * clipboard, saving, backups: ykit/editor.h's kit_editor_doc_*), what is shown is the preview's (mdpreview.c), laid out
 * again from the text each frame; here the caret between them: clicks, arrows, typed text, the scroll that follows.
 *
 * A key comes between frames, when the latest layout is known: it acts at once when it can be answered from it. When it
 * cannot (its place is not in view, or the text changed since), it waits in a queue for the next frame, what comes after
 * it too, so the order is kept; after WAIT_FRAMES it acts on the text alone. */
#include "ui/ui_internal.h"
#include "ui/editor/mdview.h"
#include "ui/lang/tr.h"
#include "base/app.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define LIVE_MAX (1u << 20)     /* a longer text is only shown (a click says so) */
#define QUEUE 64                /* keys waiting for a layout; past it they act on the text alone */
#define WAIT_FRAMES 4
#define SETTLE 0.3f              /* seconds after a click its marks show */
#define FOLLOW_MARGIN 28.0f     /* the caret kept this far from the view's edges: about a line */

typedef struct { int key, mods; char text[64]; } live_key;

static struct {
    bool can, on, focused;                  /* this frame's preview can be edited; it has the caret */
    int64_t root;
    char path[1024];               /* the file being edited, "" none: its document is opened each frame */
    uint64_t frame;                /* the frame its preview was drawn last */
    const char *text; size_t len;  /* what is built this frame (borrowed for the build) */
    unsigned long shown_ver;       /* the document's version that was laid out last, and whose marks were shown in it */
    long shown_reveal;
    bool upstream;                 /* the caret at a wrapped row's end */
    float want_x;                  /* up and down keep it (window coordinates), < 0 none */
    long reveal;                   /* whose marks show: held while the button is down; -1 none */
    double settle;                 /* after a click: until then too, so the second click of a double one finds the same place */
    bool over;                     /* the pointer is over the text */
    bool held, follow;             /* selecting with the pointer; the view goes to the caret */
    int clicks;
    size_t word_a, word_b;         /* what a double or triple click took, extended by a drag */
    cui_md_edit edit;
    cui_id scope;                  /* the preview's own id scope: its scroll area is asked about in it */
    char preedit[256];
    live_key q[QUEUE];
    int nq, waited;
    struct { int kind; size_t at, to; bool flag; int cmd; char lang[64]; } later;   /* until the document is open: 1 a caret at `at` (selected to `to`), 2 a task's box, 3 a command there, 4 a fence's language */
    int page; bool page_extend; float page_x, page_y;   /* Page Up or Down: the caret goes to this point once the scrolled view is laid out (page: frames till then; keys wait) */
    bool too_large_told, refocus;
    float seen_y;
    bool seen;                     /* (self test) the caret is in view */
} LV = { .want_x = -1, .reveal = -1 };

static bool window_focused(cui_ctx *ui) {
    static int test_focus = -1;   /* (asked once: a hidden test window has no focus) */
    if (test_focus < 0) test_focus = yb_app_env("SELFTEST_FOCUS") != NULL;
    return cui_window_focused(ui) || test_focus;
}

static bool live_doc(kit_editor_doc_info *d) {   /* the pane's document is the one shown */
    int64_t root;
    const char *p = kit_editor_doc_path(&root);
    return p && LV.path[0] && root == LV.root && !strcmp(p, LV.path) && kit_editor_doc(d);
}

bool md_live_can(void) { return LV.can; }
bool md_live_steady(size_t from, size_t to) {
    kit_editor_doc_info d;
    return md_live_on() && LV.seen && !LV.follow && live_doc(&d) && d.caret >= from && (d.caret < to || to == LV.len);
}
bool md_live_focused(void) { return md_live_on() && LV.focused; }
bool md_live_on(void) { return LV.can && LV.on; }
bool md_live_over(void) { return LV.can && LV.over; }
bool md_live_held(void) { return LV.held; }
bool md_live_caret(size_t *at) {
    kit_editor_doc_info d;
    if (!md_live_on() || !(LV.focused || md_tools_busy()) || !live_doc(&d) || !d.editable) return false;
    *at = d.caret;
    return true;
}
void md_live_do(cui_ctx *ui, size_t at, int cmd, const char *lang) {
    if (!LV.can || LV.len > LIVE_MAX) return;
    LV.on = true;
    LV.later.kind = lang ? 4 : 3;
    LV.later.at = at;
    LV.later.cmd = cmd;
    yb_snprintf(LV.later.lang, sizeof LV.later.lang, "%s", lang ? lang : "");
    LV.refocus = true;
    cui_request_redraw(ui);
}

void md_live_wrote(void) {
    if (!LV.on) return;
    LV.upstream = false;
    LV.want_x = -1;
    LV.follow = true;
}

void md_live_refocus(void) { LV.refocus = LV.on; }

/* ---- the layout, asked across the sections ---- */

static bool sec_get(int i, md_place *s) { return i >= 0 && md_section_at(i, s) && s->to >= s->from; }

static bool place_caret(cui_ctx *ui, size_t at, bool upstream, cui_rect *r) {   /* where an offset is drawn; false: not in view */
    md_place s;
    if (!sec_get(md_section_of(at), &s)) return false;
    cui_push_id_scope(ui, s.scope);
    bool ok = cui_markdown_caret(ui, s.id, (int)(at - s.from), upstream, r);
    cui_pop_id(ui);
    return ok;
}

bool md_live_where(cui_ctx *ui, size_t at, cui_rect *r) { return place_caret(ui, at, false, r); }

static bool place_hit(cui_ctx *ui, cui_vec2 at, size_t *off, bool *upstream) {   /* the offset nearest to a point */
    int best = -1;
    float bd = 1e30f;
    md_place s;
    for (int i = 0; i < md_sections(); i++) {
        if (!sec_get(i, &s)) continue;
        cui_push_id_scope(ui, s.scope);
        cui_md_pos p;
        cui_rect r = cui_get_rect(ui, cui_make_id(ui, s.id));
        float d = at.y < r.y ? r.y - at.y : at.y > r.y + r.h ? at.y - r.y - r.h : 0;
        if (d < bd && r.h > 0 && cui_markdown_hit(ui, s.id, at, &p)) { bd = d; best = i; *off = s.from + (size_t)p.offset; *upstream = p.upstream; }
        cui_pop_id(ui);
        if (best >= 0 && r.y > at.y + bd) break;
    }
    return best >= 0;
}

size_t md_live_from(size_t at) {
    kit_editor_doc_info d;
    md_place s;
    if (!LV.on || !LV.can || !live_doc(&d) || LV.shown_ver != d.version || !sec_get(md_section_of(at), &s)) return 0;
    return s.from;
}

enum { AT_NONE, AT_OK, AT_WAIT };   /* no such place; found; it is not laid out where it can be asked about (yet) */

static int place_stop(cui_ctx *ui, size_t at, int dir, size_t *out) {   /* the next place for the caret, before or after */
    int i = md_section_of(at);
    md_place s;
    if (!sec_get(i, &s)) return AT_NONE;
    cui_rect r;
    cui_push_id_scope(ui, s.scope);
    bool known = cui_markdown_caret(ui, s.id, 0, false, &r);
    int o = known ? cui_markdown_stop(ui, s.id, (int)(at - s.from), dir) : -1;
    cui_pop_id(ui);
    if (!known) return AT_WAIT;
    if (o >= 0) { *out = s.from + (size_t)o; return AT_OK; }
    for (i += dir; sec_get(i, &s); i += dir) {
        if (s.to == s.from) continue;
        cui_push_id_scope(ui, s.scope);
        o = cui_markdown_stop(ui, s.id, dir > 0 ? 0 : (int)(s.to - s.from), 0);
        cui_pop_id(ui);
        if (o < 0) return AT_WAIT;
        *out = s.from + (size_t)o;
        return AT_OK;
    }
    return AT_NONE;
}

static int place_row(cui_ctx *ui, size_t at, bool upstream, bool down, float x, size_t *out, bool *out_up) {
    int i = md_section_of(at), dir = down ? 1 : -1;
    md_place s;
    if (!sec_get(i, &s)) return AT_NONE;
    cui_rect r;
    cui_md_pos p;
    cui_push_id_scope(ui, s.scope);
    bool known = cui_markdown_caret(ui, s.id, 0, false, &r), ok = known && cui_markdown_row(ui, s.id, (int)(at - s.from), upstream, down, x, &p);
    cui_pop_id(ui);
    if (!known) return AT_WAIT;
    for (i += dir; !ok && sec_get(i, &s); i += dir) {
        if (s.to == s.from) continue;
        cui_push_id_scope(ui, s.scope);
        ok = cui_markdown_row(ui, s.id, -1, false, down, x, &p);
        cui_pop_id(ui);
        if (!ok) return AT_WAIT;
    }
    if (!ok) return AT_NONE;
    *out = s.from + (size_t)p.offset;
    *out_up = p.upstream;
    return AT_OK;
}

static int place_edge(cui_ctx *ui, size_t at, bool upstream, bool end, size_t *out, bool *out_up) {
    md_place s;
    if (!sec_get(md_section_of(at), &s)) return AT_NONE;
    cui_md_pos p;
    cui_push_id_scope(ui, s.scope);
    bool ok = cui_markdown_row_edge(ui, s.id, (int)(at - s.from), upstream, end, &p);
    cui_pop_id(ui);
    if (!ok) return AT_WAIT;
    *out = s.from + (size_t)p.offset;
    *out_up = p.upstream;
    return AT_OK;
}

/* ---- the caret ---- */

static void caret_set(size_t at, bool extend, bool upstream) {
    kit_editor_doc_info d;
    if (!live_doc(&d)) return;
    kit_editor_doc_select(extend ? d.anchor : at, at);
    LV.upstream = upstream;
    LV.follow = true;
}

static bool edit_text(size_t at, size_t del, const char *s, size_t n, size_t caret, bool typing) {
    if (!kit_editor_doc_replace(at, del, s, n, caret, caret, typing)) return false;
    LV.upstream = false;
    LV.want_x = -1;
    LV.follow = true;
    return true;
}

static size_t lo(const kit_editor_doc_info *d) { return d->caret < d->anchor ? d->caret : d->anchor; }
static size_t hi(const kit_editor_doc_info *d) { return d->caret < d->anchor ? d->anchor : d->caret; }

static size_t text_end(void) {   /* the last place for the caret: the file's final line break is not shown */
    const yb_text *t = kit_editor_doc_text();
    size_t n = t ? yb_text_len(t) : 0;
    if (n > 1 && yb_text_byte(t, n - 1) == '\n') {
        size_t k = n - 1 - (yb_text_byte(t, n - 2) == '\r');
        if (k) return k;
    }
    return n;
}

static void live_stop(void) {   /* only shown again */
    LV.on = LV.held = LV.follow = false;
    LV.page = 0;
    LV.nq = 0;
    LV.reveal = -1;
}

/* ---- keys ---- */

enum { KEY_USED, KEY_PASS, KEY_WAIT };

static bool pass_key(cui_ctx *ui, const live_key *k) {   /* the editor's own handling of it */
    cui_input_event e;
    memset(&e, 0, sizeof e);
    e.kind = k->key ? CUI_INPUT_KEY : CUI_INPUT_TEXT;
    e.key = (cui_key)k->key;
    e.mods = k->mods;
    e.down = true;
    e.text = k->key ? NULL : k->text;
    return kit_editor_doc_pass(ui, &e);
}

/* one key or typed text. now: act on the text alone where the layout cannot be asked */
static int key_do(cui_ctx *ui, const live_key *k, bool now) {
    kit_editor_doc_info d;
    if (!live_doc(&d)) return KEY_USED;
    if (LV.page && !now) return KEY_WAIT;
    if (k->key && md_insert_key(k->key, k->mods)) return KEY_USED;
    if (!k->key) {
        if (!now && LV.shown_ver != d.version && !k->text[1] && strchr(" `~|", k->text[0])) return KEY_WAIT;   /* the rules ask where the section starts */
        if (md_write_typed(k->text)) return KEY_USED;
        edit_text(lo(&d), hi(&d) - lo(&d), k->text, strlen(k->text), lo(&d) + strlen(k->text), true);
        md_insert_typed(k->text);
        return KEY_USED;
    }
    bool cmd = k->mods & (CUI_MOD_SUPER | CUI_MOD_CTRL), shift = k->mods & CUI_MOD_SHIFT, alt = k->mods & CUI_MOD_ALT;
    LV.settle = 0;
    bool fresh = LV.shown_ver == d.version && LV.shown_reveal == (long)d.caret;   /* the layout is of this text, with the caret's marks */
    size_t at = d.caret;
    bool up = false;
    int got = fresh ? AT_OK : AT_WAIT;
    switch (k->key) {
    case CUI_KEY_LEFT: case CUI_KEY_RIGHT: {
        bool right = k->key == CUI_KEY_RIGHT;
        if (alt) { LV.want_x = -1; LV.upstream = false; LV.follow = true; return KEY_PASS; }   /* by words: the editor's */
        if (!cmd && !shift && d.caret != d.anchor) { caret_set(right ? hi(&d) : lo(&d), false, false); LV.want_x = -1; return KEY_USED; }
        if (got == AT_OK) got = cmd ? place_edge(ui, d.caret, LV.upstream, right, &at, &up) : place_stop(ui, d.caret, right ? 1 : -1, &at);
        break;
    }
    case CUI_KEY_HOME: case CUI_KEY_END:
        if (cmd) at = k->key == CUI_KEY_END ? text_end() : 0;
        else if (got == AT_OK) got = place_edge(ui, d.caret, LV.upstream, k->key == CUI_KEY_END, &at, &up);
        if (cmd) got = AT_OK;
        break;
    case CUI_KEY_UP: case CUI_KEY_DOWN: {
        bool down = k->key == CUI_KEY_DOWN;
        if (alt) return KEY_USED;   /* (the editor's carets above and below: one here) */
        if (cmd) { at = down ? text_end() : 0; got = AT_OK; LV.want_x = -1; break; }
        cui_rect r;
        if (got == AT_OK && LV.want_x < 0) {
            if (place_caret(ui, d.caret, LV.upstream, &r)) LV.want_x = r.x;
            else got = AT_WAIT;
        }
        if (got == AT_OK) got = place_row(ui, d.caret, LV.upstream, down, LV.want_x, &at, &up);
        if (got == AT_NONE && down && !shift && md_write_append()) return KEY_USED;
        if (got == AT_NONE) { at = down ? text_end() : 0; if (down && at < d.caret) at = d.caret; got = AT_OK; }   /* past the first or last row: the text's end */
        if (got == AT_OK) { caret_set(at, shift, up); return KEY_USED; }
        break;
    }
    case CUI_KEY_PAGE_UP: case CUI_KEY_PAGE_DOWN: {
        cui_rect r;
        if (got == AT_OK && !place_caret(ui, d.caret, LV.upstream, &r)) got = AT_WAIT;
        if (got == AT_OK) {
            cui_push_id_scope(ui, LV.scope);
            cui_scroll_info si = cui_scroll_get(ui, "md-preview");
            float page = si.view_h - 40 > 40 ? si.view_h - 40 : 40, max = si.content_h - si.view_h, y = si.y + (k->key == CUI_KEY_PAGE_DOWN ? page : -page);
            if (LV.want_x < 0) LV.want_x = r.x;
            if (y < 0 || y > max) {   /* no page left: the text's end */
                cui_pop_id(ui);
                caret_set(k->key == CUI_KEY_PAGE_DOWN ? text_end() : 0, shift, false);
                return KEY_USED;
            }
            cui_scroll_jump(ui, "md-preview", y);
            cui_pop_id(ui);
            LV.page = 2;
            LV.page_extend = shift;
            LV.page_x = LV.want_x;
            LV.page_y = r.y + r.h / 2;
            LV.follow = false;
            return KEY_USED;
        }
        if (now) return KEY_USED;
        break;
    }
    case CUI_KEY_ESCAPE:
        if (d.caret != d.anchor) kit_editor_doc_select(d.caret, d.caret);
        else live_stop();
        return KEY_USED;
    default: {
        if (!now && LV.shown_ver != d.version && (k->key == CUI_KEY_ENTER || k->key == CUI_KEY_TAB || k->key == CUI_KEY_BACKSPACE || k->key == CUI_KEY_DELETE)) return KEY_WAIT;
        if (md_write_key(k->key, k->mods)) return KEY_USED;
        int w = md_write_command(k->key, k->mods);
        if (w >= 0) { ui_md_run(w); return KEY_USED; }
        static const int BY_VIEW[] = { UI_K_FIND, UI_K_REPLACE }, NOT_HERE[] = { UI_K_FOLD, UI_K_UNFOLD, UI_K_SELECT_NEXT, UI_K_RENAME, UI_K_SUGGEST };
        int c = ui_key_match(k->mods, (cui_key)k->key, BY_VIEW, 2);
        if (c != UI_K_NONE) {   /* the find bar is the editor's: the source is shown for it */
            ui_tab *tab = ui_tab_active();
            if (tab && tab->kind == TAB_FILE) { tab->mode = FILE_MODE_SOURCE; kit_editor_run(c == UI_K_FIND ? KIT_EDR_FIND : KIT_EDR_REPLACE); live_stop(); }
            return KEY_USED;
        }
        if (ui_key_match(k->mods, (cui_key)k->key, NOT_HERE, 5) != UI_K_NONE) return KEY_USED;
        if (ui_key_match(k->mods, (cui_key)k->key, (const int[]){ UI_K_PASTE }, 1) != UI_K_NONE && md_paste(ui)) return KEY_USED;
        LV.upstream = false;
        LV.want_x = -1;
        LV.follow = ui_key_match(k->mods, (cui_key)k->key, (const int[]){ UI_K_SELECT_ALL }, 1) == UI_K_NONE;
        return KEY_PASS;
    }
    }
    if (got == AT_WAIT && !now) return KEY_WAIT;
    LV.want_x = -1;
    if (got == AT_WAIT) return KEY_PASS;   /* on the text alone: the editor's own */
    if (got == AT_OK) caret_set(at, shift, up);
    else if (!shift && d.caret != d.anchor) caret_set(d.caret, false, false);
    return KEY_USED;
}

static bool live_keys(cui_ctx *ui, const cui_input_event *e) {   /* the editor asks first (kit_editor_doc_keys) */
    live_key k;
    memset(&k, 0, sizeof k);
    if (e->kind == CUI_INPUT_TEXT && e->text) {
        if ((unsigned char)e->text[0] < 0x20 || e->text[0] == 0x7F) return true;   /* controls come as keys */
        if (strlen(e->text) >= sizeof k.text) {   /* a dictated sentence: whole, at once */
            kit_editor_doc_info d;
            if (live_doc(&d)) edit_text(lo(&d), hi(&d) - lo(&d), e->text, strlen(e->text), lo(&d) + strlen(e->text), false);
            return true;
        }
        yb_snprintf(k.text, sizeof k.text, "%s", e->text);
    } else if (e->kind == CUI_INPUT_KEY && e->down && e->key != CUI_KEY_NONE) {
        k.key = e->key;
        k.mods = e->mods;
    } else return false;
    if (!LV.nq) {
        int r = key_do(ui, &k, false);
        if (r != KEY_WAIT) return r == KEY_USED;
    } else if (LV.nq == QUEUE) return key_do(ui, &k, true) == KEY_USED;
    if (LV.nq && k.key && (k.mods & (CUI_MOD_SUPER | CUI_MOD_CTRL))) {   /* a command behind keys that wait: they act now, it is the editor's or the window's */
        for (int i = 0; i < LV.nq; i++) if (key_do(ui, &LV.q[i], true) == KEY_PASS) pass_key(ui, &LV.q[i]);
        LV.nq = 0;
        return key_do(ui, &k, true) == KEY_USED;
    }
    LV.q[LV.nq++] = k;
    LV.follow = true;   /* what it waits for comes into view */
    cui_request_redraw(ui);
    return true;
}

/* ---- the pointer ---- */

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

static int char_class(const char *s, size_t len, size_t at) {   /* as the editor's words: blank, letters, other, a line's end */
    if (at >= len) return 3;
    unsigned char b = (unsigned char)s[at];
    if (b == '\n' || b == '\r') return 3;
    if (b == ' ' || b == '\t') return 0;
    return (b >= '0' && b <= '9') || ((b | 32) >= 'a' && (b | 32) <= 'z') || b == '_' || b >= 0x80 ? 1 : 2;
}

static void word_around(const char *s, size_t len, size_t at, size_t *a, size_t *b) {
    int k = char_class(s, len, at);
    if ((k == 3 || k == 0) && at && char_class(s, len, at - 1) != 3) k = char_class(s, len, --at);
    *a = *b = at;
    if (k == 3) return;
    while (*a && char_class(s, len, *a - 1) == k) --*a;
    while (*b < len && char_class(s, len, *b) == k) ++*b;
}

static bool line_ends_block(const char *s, size_t n) {   /* a line that is no part of the paragraph before it */
    size_t i = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i == n || s[i] == '\r' || s[i] == '#' || s[i] == '>' || s[i] == '|') return true;
    if (n - i >= 3 && (!strncmp(s + i, "```", 3) || !strncmp(s + i, "~~~", 3))) return true;
    if ((s[i] == '-' || s[i] == '*' || s[i] == '+') && i + 1 < n && s[i + 1] == ' ') return true;
    size_t d = i;
    while (d < n && s[d] >= '0' && s[d] <= '9') d++;
    return d > i && d + 1 < n && (s[d] == '.' || s[d] == ')') && s[d + 1] == ' ';
}

static void block_around(cui_ctx *ui, const char *s, size_t len, size_t at, size_t *a, size_t *b) {   /* the paragraph: its lines in the source */
    size_t from = at, to = at;
    while (from && s[from - 1] != '\n') from--;
    while (to < len && s[to] != '\n') to++;
    while (from && !line_ends_block(s + from, to - from)) {
        size_t p = from - 1;
        while (p && s[p - 1] != '\n') p--;
        size_t e = p;
        while (e < from - 1 && (s[e] == ' ' || s[e] == '\t' || s[e] == '\r')) e++;
        if (e == from - 1 || (line_ends_block(s + p, from - 1 - p) && (s[e] == '#' || s[e] == '|' || s[e] == '`' || s[e] == '~'))) break;
        to = to > from - 1 ? to : from - 1;
        from = p;
    }
    while (to < len) {
        size_t n = to + 1, e = n;
        while (e < len && s[e] != '\n') e++;
        if (n >= len || line_ends_block(s + n, e - n)) break;
        to = e;
    }
    *b = to;
    md_place p;   /* its start: past a mark that is not shown ("- ", "> ", "#") */
    if (sec_get(md_section_of(from), &p)) {
        cui_push_id_scope(ui, p.scope);
        int o = cui_markdown_stop(ui, p.id, (int)(from - p.from), 0);
        cui_pop_id(ui);
        if (o >= 0 && p.from + (size_t)o <= to) from = p.from + (size_t)o;
    }
    *a = from;
}

void md_live_pointer(cui_ctx *ui, const md_view *v, const cui_text_pointer *p, cui_id id) {
    if (LV.refocus) { LV.refocus = false; cui_request_component_focus(ui, id); cui_request_redraw(ui); }
    LV.focused = LV.on && p->focused;
    LV.over = p->over;
    if (!LV.can) return;
    kit_editor_doc_info d;
    bool open = live_doc(&d), extend = (cui_key_mods(ui) & CUI_MOD_SHIFT) != 0, up = false;
    size_t at = 0;
    if (p->right && LV.on && open && place_hit(ui, p->at, &at, &up) && (at < lo(&d) || at > hi(&d) || lo(&d) == hi(&d))) caret_set(at, false, up);
    if (p->pressed && place_hit(ui, p->at, &at, &up)) {
        if (LV.len > LIVE_MAX) {
            if (!LV.too_large_told) { LV.too_large_told = true; yb_replace(&M.toast_text, TR(md_live_too_large)); M.toast_tone = 0; }
            return;
        }
        if (!LV.on) LV.reveal = -1;
        LV.on = LV.held = true;
        LV.clicks = p->clicks;
        LV.want_x = -1;
        LV.nq = 0;
        size_t a = at, b = at;
        if (p->clicks == 2) word_around(LV.text, LV.len, at, &a, &b);
        else if (p->clicks >= 3) block_around(ui, LV.text, LV.len, at, &a, &b);
        LV.word_a = a;
        LV.word_b = b;
        if (!open) { LV.later.kind = 1; LV.later.at = b; LV.later.to = a; cui_request_redraw(ui); return; }
        kit_editor_doc_select(extend && p->clicks == 1 ? d.anchor : a, b);
        LV.upstream = p->clicks == 1 && up;
        LV.follow = false;
    } else if (LV.held && p->held && open) {
        float over = p->at.y < v->view.y + 8 ? p->at.y - v->view.y - 8 : p->at.y > v->view.y + v->view.h - 8 ? p->at.y - v->view.y - v->view.h + 8 : 0;
        cui_vec2 m = { p->at.x, clampf(p->at.y, v->view.y + 8, v->view.y + v->view.h - 8) };
        if (over != 0) {   /* past an edge: the text comes along, faster further out */
            float y = v->si.y + clampf(over * 0.35f, -24.0f, 24.0f), max = v->si.content_h - v->si.view_h;
            cui_push_id_scope(ui, LV.scope);
            cui_scroll_jump(ui, "md-preview", y < 0 ? 0 : y > max ? fmaxf(max, 0) : y);
            cui_pop_id(ui);
            cui_request_wakeup(ui, 1.0f / 60);
        }
        if (place_hit(ui, m, &at, &up)) {
            if (LV.clicks == 1) { if (at != d.caret) kit_editor_doc_select(d.anchor, at); LV.upstream = up; }
            else if (LV.clicks == 2) {   /* by words, the first one always in it */
                size_t a, b;
                word_around(LV.text, LV.len, at, &a, &b);
                if (a < LV.word_a) kit_editor_doc_select(LV.word_b, a);
                else kit_editor_doc_select(LV.word_a, b > LV.word_b ? b : LV.word_b);
            }
        }
    }
    if (!p->held && LV.held) { LV.held = false; LV.settle = cui_time(ui) + SETTLE; cui_request_wakeup(ui, SETTLE); md_insert_selected(); }
    LV.focused = LV.on && p->focused;
    if (LV.focused && open && window_focused(ui)) kit_editor_doc_keys(live_keys);
}

void md_live_task(cui_ctx *ui, size_t offset, bool checked) {
    kit_editor_doc_info d;
    if (!live_doc(&d)) { LV.later.kind = 2; LV.later.at = offset; LV.later.flag = checked; cui_request_redraw(ui); return; }
    char *was = kit_editor_doc_copy(offset ? offset - 1 : 0, 3);   /* still a box: "[ ]" */
    if (was && offset && was[0] == '[' && was[1] && was[2] == ']') kit_editor_doc_replace(offset, 1, checked ? "x" : " ", 1, d.anchor, d.caret, false);
    free(was);
}

/* ---- the frame ---- */

/* the view moved so the caret is seen, a line from its edges; true: it is (or cannot be told) */
static bool follow_caret(cui_ctx *ui, const md_view *v, size_t at) {
    cui_rect r;
    float y = v->si.y, h = v->view.h;
    if (h <= 0) return false;
    float m = h > 4 * FOLLOW_MARGIN ? FOLLOW_MARGIN : h / 4;
    bool seen = place_caret(ui, at, LV.upstream, &r);
    if (seen) {
        if (r.y < v->view.y + m) y -= v->view.y + m - r.y;
        else if (r.y + r.h > v->view.y + h - m) y += r.y + r.h - (v->view.y + h - m);
        if (r.h > h - 2 * m) y = v->si.y;   /* a tall picture: left where it is */
    } else {   /* not laid out in view: its section, and about how far down it */
        md_place s;
        if (!sec_get(md_section_of(at), &s) || s.h <= 0) return false;
        float down = s.to > s.from ? (float)(at - s.from) / (float)(s.to - s.from) * s.h : 0;
        y = s.y + down - h / 2;
    }
    float max = v->si.content_h - h;
    if (y > max) y = max;
    if (y < 0) y = 0;
    if (fabsf(y - v->si.y) > 0.5f) {
        cui_scroll_jump(ui, "md-preview", y);
        cui_request_redraw(ui);
    }
    return seen;
}

/* the document is there: what a click or a box waited for, the keys that waited, in order. Before the text is taken for this
 * frame: the layout asked is the last one's */
static void waiting_do(cui_ctx *ui) {
    int kind = LV.later.kind;
    LV.later.kind = 0;
    if (kind == 1) { kit_editor_doc_select(LV.later.to, LV.later.at); LV.upstream = false; }
    if (kind == 2) md_live_task(ui, LV.later.at, LV.later.flag);
    if (kind == 3) { kit_editor_doc_select(LV.later.at, LV.later.at); LV.upstream = false; ui_md_run(LV.later.cmd); }
    if (kind == 4) { md_write_language(LV.later.at, LV.later.lang); md_live_refocus(); }
    if (md_paste_waiting()) md_paste_frame(ui);
    if (!LV.on) return;
    if (LV.page && --LV.page == 0) {   /* after a page: the caret at the same place of the view */
        size_t at;
        bool up;
        float want = LV.want_x;
        if (place_hit(ui, (cui_vec2){ LV.page_x, LV.page_y }, &at, &up)) caret_set(at, LV.page_extend, up);
        LV.want_x = want;
    }
    if (LV.page) { cui_request_redraw(ui); return; }
    while (LV.nq) {
        live_key k = LV.q[0];
        int r = key_do(ui, &k, LV.waited >= WAIT_FRAMES);
        if (r == KEY_WAIT) { LV.waited++; cui_request_redraw(ui); break; }
        if (r == KEY_PASS) pass_key(ui, &k);
        LV.waited = 0;
        if (LV.nq) memmove(LV.q, LV.q + 1, sizeof LV.q[0] * (size_t)(--LV.nq));   /* (Esc: none left) */
    }
}

/* before the preview takes its text: whether it can be edited, and its document brought up to date when it is being */
void ui_mdlive_sync(cui_ctx *ui, int64_t root, const char *path, bool can) {
    bool same = LV.root == root && !strcmp(LV.path, path ? path : "") && LV.frame + 1 >= cui_frame_count(ui);
    if (!same) {   /* another file, or back after another tab: shown as it is, no caret */
        LV.on = LV.held = LV.follow = false;
    LV.page = 0;
        LV.nq = LV.later.kind = 0;
        LV.reveal = -1;
        LV.want_x = -1;
        LV.too_large_told = false;
        LV.root = root;
        yb_snprintf(LV.path, sizeof LV.path, "%s", path ? path : "");
    }
    LV.frame = cui_frame_count(ui);
    LV.can = can && path && strlen(path) < sizeof LV.path && ui_pref(PREF_MD_LIVE);
    if (!LV.can) { LV.on = false; return; }
    if (!LV.on && !LV.later.kind) return;
    int got = kit_editor_doc_open(ui, root, path);
    if (got < 0) { live_stop(); LV.later.kind = 0; }
    if (got > 0) waiting_do(ui);
}

void md_live_begin(cui_ctx *ui, const md_view *v, const char *text, size_t len) {
    LV.text = text;
    LV.len = len;
    LV.scope = cui_id_scope_now(ui);
    kit_editor_doc_info d;
    if (!live_doc(&d)) { if (LV.on || LV.later.kind) cui_request_redraw(ui); return; }
    if (!LV.on) { LV.reveal = -1; return; }
    double now = cui_time(ui);
    if (!LV.held && now >= LV.settle) LV.reveal = LV.focused || md_tools_busy() ? (long)d.caret : -1;   /* held: as before the press, so nothing moves under the pointer */
    else if (!LV.held) cui_request_wakeup(ui, (float)(LV.settle - now) + 0.001f);
    if (LV.follow) {
        if (LV.shown_ver != d.version) cui_request_redraw(ui);   /* once this text is laid out */
        else if (follow_caret(ui, v, d.caret)) LV.follow = false;
    }
}

const cui_md_edit *md_live_edit(cui_ctx *ui, size_t from, size_t to) {
    if (!LV.can) return NULL;
    LV.edit = (cui_md_edit){ .caret = -1, .reveal = -1 };
    kit_editor_doc_info d;
    if (!LV.on || !live_doc(&d)) return &LV.edit;
    bool here = d.caret >= from && (d.caret < to || (d.caret == to && to == LV.len));
    if (here) {
        LV.edit.caret = (int)(d.caret - from);
        LV.edit.upstream = LV.upstream;
        LV.edit.focused = LV.focused && window_focused(ui);
        if (LV.focused) {
            int pc = 0;
            yb_snprintf(LV.preedit, sizeof LV.preedit, "%s", cui_preedit_text(ui, &pc));
            if (LV.preedit[0] && d.editable) { LV.edit.preedit = LV.preedit; LV.edit.preedit_caret = pc; }
        }
    }
    if (LV.reveal >= 0 && (size_t)LV.reveal >= from && ((size_t)LV.reveal < to || (size_t)LV.reveal == LV.len)) LV.edit.reveal = (int)((size_t)LV.reveal - from);
    size_t a = lo(&d) > from ? lo(&d) : from, b = hi(&d) < to ? hi(&d) : to;
    if (a < b) { LV.edit.sel_from = (int)(a - from); LV.edit.sel_to = (int)(b - from); }
    return &LV.edit;
}

/* the text is built: the menu of a right click on it (the last component: the text) */
void md_live_after(cui_ctx *ui, const md_view *v) {
    kit_editor_doc_info d;
    if (!LV.can || !live_doc(&d)) { LV.shown_ver = 0; return; }
    LV.shown_ver = d.version;
    LV.shown_reveal = LV.reveal;
    if (!LV.on) return;
    cui_rect r;
    LV.seen_y = r.y = 0;
    LV.seen = place_caret(ui, d.caret, LV.upstream, &r) && r.y >= v->view.y - 1 && r.y + r.h <= v->view.y + v->view.h + 1;
    LV.seen_y = r.y;
    md_insert_view(ui, v->view);
    kit_context_menu(ui, "md-menu") {
        kit_editor_doc_menu(ui, md_paste);
        if (kit_menu_item(ui, TR(md_copy_plain), .disabled = d.caret == d.anchor)) md_write_copy_plain(ui);
        if (d.editable) md_write_menu(ui);
    }
}

/* ---- self test ---- */
bool ui_mdlive_test(ui_mdlive_state *s) {
    kit_editor_doc_info d;
    memset(s, 0, sizeof *s);
    s->on = LV.on;
    s->focused = LV.focused;
    s->waiting = LV.nq;
    if (!live_doc(&d)) return false;
    s->caret = d.caret;
    s->anchor = d.anchor;
    s->len = d.len;
    s->seen = LV.seen;
    s->y = LV.seen_y;
    s->fresh = LV.shown_ver == d.version;
    return true;
}
void ui_mdlive_test_start(size_t at) { LV.later.kind = 1; LV.later.at = LV.later.to = at; LV.on = LV.follow = true; }
void ui_mdlive_test_type(cui_ctx *ui, const char *s) { live_key k = { 0, 0, "" }; yb_snprintf(k.text, sizeof k.text, "%s", s); key_do(ui, &k, true); }
void ui_mdlive_test_keyboard(void) { if (LV.on && LV.focused) kit_editor_doc_keys(live_keys); }
void ui_mdlive_test_reset(void) { live_stop(); LV.later.kind = 0; }
bool ui_mdlive_test_where(cui_ctx *ui, size_t at, cui_rect *r) { return place_caret(ui, at, false, r); }
