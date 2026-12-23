/* A code block in the conversation (design 6): the editor's code, 12 on 18,
 * on group_bg with a radius of 8, 12 in from its edges; a copy button of 24 at
 * the top right while the pointer is over it. Colors come from the lexer, kept
 * by the language and a hash of the code (model_code_spans), so a block is
 * colored once. A block longer than fold lines shows that many and a row to
 * show the rest (tool output folds at 12). Lines wider than the block scroll sideways in it (Shift and the wheel,
 * a trackpad); the copy button stays at its visible right. */
#include "ui/ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE_SIZE 12.0f
#define CODE_LINE 18.0f
#define CODE_PAD 12.0f
#define COPY_BUTTON 24.0f
#define MAX_UNFOLDED 64

static uint64_t code_key(const char *lang, const char *code, int len) {
    uint64_t key = 1469598103934665603ull;
    for (const char *p = lang; *p; p++) key = (key ^ (uint8_t)*p) * 1099511628211ull;
    key = (key ^ 0xFF) * 1099511628211ull;
    key = (key ^ yb_syn_set_version(ui_syn_set())) * 1099511628211ull;   /* Y5: a new language set colors it again */
    int i = 0;
    uint64_t h[4] = { key, key + 1, key + 2, key + 3 };   /* 32 bytes a step: each frame hashes every block near the view, a long one is 250 KB */
    for (; i + 32 <= len; i += 32) {
        uint64_t w[4];
        memcpy(w, code + i, 32);
        for (int k = 0; k < 4; k++) { h[k] = (h[k] ^ w[k]) * 0x9E3779B97F4A7C15ull; h[k] ^= h[k] >> 32; }
    }
    for (int k = 0; k < 4; k++) key = (key ^ h[k]) * 1099511628211ull;
    for (; i < len; i++) key = (key ^ (uint8_t)code[i]) * 1099511628211ull;
    return key;
}

/* the lexer's spans for a fenced block's code, made once */
static const cui_syntax_span *spans_of(uint64_t key, const char *lang, const char *code, int len, int *count) {
    *count = 0;
    if (!lang || !strcmp(lang, "text")) return NULL;
    const cui_syntax_span *spans = NULL;
    if (model_code_spans(key, &spans, count)) return spans;
    int n = 0;
    cui_syntax_span *s = ui_syntax_spans(ui_syntax_for_fence(lang), code, (size_t)len, &n);
    model_code_store(key, s, n);
    if (model_code_spans(key, &spans, count)) return spans;
    return NULL;
}

const cui_syntax_span *ui_code_spans(const char *lang, const char *code, int len, int *count) { return spans_of(code_key(lang ? lang : "", code, len), lang, code, len, count); }

typedef struct {
    const char *code;            /* frame memory */
    int len, shown;              /* bytes; lines drawn */
    const cui_syntax_span *spans;
    int nspans;
    bool hovered, copy_hovered;
    cui_id id;                   /* its canvas: the selection's bands over it (cui_selectable_bands) */
    float view_r;                /* the canvas's visible right edge, from its left (scrolled sideways: not its own right) */
} code_paint;

static int line_end(const char *code, int at, int len) {
    const char *nl = at < len ? memchr(code + at, '\n', (size_t)(len - at)) : NULL;
    return nl ? (int)(nl - code) : len;
}

#define CODE_SEL_BANDS 256   /* bands drawn in one block; CUI keeps as many (CUI__SEL_BANDS), more lines copy but show none */

static void paint_code(cui_ctx *ui, cui_rect r, void *user) {
    const code_paint *c = user;
    const kit_palette *p = kit_pal();   /* (the background: the box around the scroll area, rounded where it is seen) */
    cui_rect bands[CODE_SEL_BANDS];
    cui_color band_c;
    int nb = cui_selectable_bands(ui, c->id, bands, CODE_SEL_BANDS, &band_c);   /* selected in the conversation: under the text */
    for (int i = 0; i < nb; i++) cui_draw_rect(ui, bands[i], CUI_CORNERS(2), band_c);
    cui_push_clip(ui, (cui_rect){ r.x + CODE_PAD, r.y, r.w - 2 * CODE_PAD, r.h });
    float space = cui_measure_text(ui, CUI_FONT_MONO, CODE_SIZE, " ", 1).width;
    /* only the lines in the window (SC22): the ones above skipped, the spans from the first line's on */
    float seen_h = cui_viewport_size(ui).y;
    int line = 0, k = 0, at = 0, first = (int)((-r.y - CODE_PAD) / CODE_LINE) - 1;
    for (; line < first && line < c->shown && at <= c->len; line++) at = line_end(c->code, at, c->len) + 1;
    for (int lo = 0, hi = c->nspans; lo < hi;) {   /* the first span that ends past it */
        int mid = lo + (hi - lo) / 2;
        if (c->spans[mid].start + c->spans[mid].len <= at) lo = k = mid + 1; else hi = mid;
    }
    for (; at <= c->len && line < c->shown && r.y + (float)line * CODE_LINE < seen_h; line++) {
        int end = line_end(c->code, at, c->len);
        float y = r.y + CODE_PAD - 3 + (float)line * CODE_LINE, x = r.x + CODE_PAD, top = ui_line_top(ui, CUI_FONT_MONO, CODE_SIZE, y, CODE_LINE);
        for (int i = at; i < end;) {   /* runs of one color: the span over i, or plain text up to the next span */
            while (k < c->nspans && c->spans[k].start + c->spans[k].len <= i) k++;
            bool in = k < c->nspans && c->spans[k].start <= i;
            int stop = in ? c->spans[k].start + c->spans[k].len : k < c->nspans ? c->spans[k].start : end;
            if (stop > end) stop = end;
            if (stop <= i) stop = i + 1;
            cui_color col = in ? ui_syntax_kind_color(p, c->spans[k].kind) : kit_c(p->syntax[KIT_SC_TEXT]);
            for (int j = i; j < stop;) {   /* tabs as four spaces */
                if (c->code[j] == '\t') { x += 4 * space; j++; continue; }
                int run = j;
                while (run < stop && c->code[run] != '\t' && c->code[run] != '\r') run++;
                if (run > j) {
                    cui_draw_text(ui, CUI_FONT_MONO, CODE_SIZE, (cui_vec2){ x, top }, col, c->code + j, run - j);
                    x += cui_measure_text(ui, CUI_FONT_MONO, CODE_SIZE, c->code + j, run - j).width;
                }
                j = run < stop && c->code[run] == '\r' ? run + 1 : run;
            }
            i = stop;
        }
        at = end + 1;
    }
    cui_pop_clip(ui);
    if (c->hovered) {   /* the copy button, top right of what is in view */
        cui_rect b = { r.x + c->view_r - 6 - COPY_BUTTON, r.y + 6, COPY_BUTTON, COPY_BUTTON };
        cui_draw_rect(ui, b, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(c->copy_hovered ? p->hover : p->group_bg));
        cui_draw_icon(ui, CUI_ICON_COPY, b, 14, kit_c(c->copy_hovered ? p->text : p->text_muted));
    }
}

/* the lines shown, each's width as painted (tabs four spaces; the copy keeps the tabs), in frame memory: for the
 * selectable scope around (the conversation's, selected and copied with the text around them) and the block's width
 * (the widest). At most CODE_SEL_LINES: a longer block's rest is left out of a selection and of the width */
#define CODE_SEL_LINES 512

/* the widths measured, kept by the block's key (SC22: 512 lines measured each frame were most of a long block's cost):
 * CODE_WIDTHS blocks, 2 KB each at most; past it the one drawn longest ago goes */
#define CODE_WIDTHS 64
static struct { uint64_t key; float space; int n; float *w; unsigned used; } widths[CODE_WIDTHS];
static unsigned widths_clock;
static const float *widths_of(uint64_t key, float space, int n) {   /* space: a mono font changed measures again */
    for (int i = 0; i < CODE_WIDTHS; i++)
        if (widths[i].w && widths[i].key == key && widths[i].space == space && widths[i].n == n) { widths[i].used = ++widths_clock; return widths[i].w; }
    return NULL;
}
static void widths_keep(uint64_t key, float space, int n, const cui_selectable_line *lines) {
    int at = 0;
    for (int i = 1; i < CODE_WIDTHS; i++) if (widths[i].used < widths[at].used) at = i;
    float *w = realloc(widths[at].w, sizeof *w * (size_t)n);
    if (!w) abort();
    for (int i = 0; i < n; i++) w[i] = lines[i].w;
    widths[at].w = w; widths[at].key = key; widths[at].space = space; widths[at].n = n; widths[at].used = ++widths_clock;
}

static int code_lines(cui_ctx *ui, const code_paint *c, uint64_t key, cui_selectable_line **out, float *widest) {
    int most = c->shown > 0 && c->shown < CODE_SEL_LINES ? c->shown : CODE_SEL_LINES;   /* (the lines shown: frame memory for them only) */
    cui_selectable_line *lines = cui_frame_alloc(ui, sizeof *lines * (size_t)most);
    int n = 0;
    *widest = 0;
    float space = cui_measure_text(ui, CUI_FONT_MONO, CODE_SIZE, " ", 1).width;
    const float *known = widths_of(key, space, most);
    for (int at = 0; at <= c->len && n < c->shown && n < CODE_SEL_LINES;) {
        int end = line_end(c->code, at, c->len), len = end - at;
        if (len && c->code[end - 1] == '\r') len--;
        float w = known ? known[n] : 0;
        for (int j = at, s = at; !known && j <= at + len; j++)
            if (j == at + len || c->code[j] == '\t') {
                if (j > s) w += cui_measure_text(ui, CUI_FONT_MONO, CODE_SIZE, c->code + s, j - s).width;
                if (j < at + len) w += 4 * space;
                s = j + 1;
            }
        if (w > *widest) *widest = w;
        lines[n] = (cui_selectable_line){ CODE_PAD, CODE_PAD - 3 + (float)n * CODE_LINE, w, CODE_LINE, c->code + at, len };
        n++;
        at = end + 1;
    }
    if (!known && n == most) widths_keep(key, space, n, lines);
    *out = lines;
    return n;
}

static int test_wide;            /* self test: blocks drawn wider than their view since asked last */
static cui_rect test_view;        /* the last one's view */
static float test_x;              /* and how far it is scrolled sideways */
int ui_code_test_wide(cui_rect *view, float *x) { int n = test_wide; test_wide = 0; *view = test_view; *x = test_x; return n; }

/* which blocks show all their lines: by their ids */
static cui_id unfolded[MAX_UNFOLDED];
static int nunfolded;

static bool is_unfolded(cui_id id) {
    for (int i = 0; i < nunfolded; i++) if (unfolded[i] == id) return true;
    return false;
}

void ui_code_view(cui_ctx *ui, const char *id, const char *lang, const char *code, int len, int fold) {
    int lines = 1;
    for (int i = 0; i < len; i++) lines += code[i] == '\n';
    if (len && code[len - 1] == '\n') lines--;   /* a final line break makes no line */
    cui_id cid = cui_make_id(ui, id);
    bool folded = fold > 0 && lines > fold && !is_unfolded(cid);
    code_paint cp;
    memset(&cp, 0, sizeof cp);
    int all = len;
    if (folded) for (int k = 0, at = 0; k < fold; k++, at = len + 1) len = line_end(code, at, all);   /* only what shows is copied, colored, hashed */
    cp.code = cui_frame_alloc(ui, (size_t)len + 1);
    memcpy((char *)cp.code, code, (size_t)len);
    ((char *)cp.code)[len] = 0;
    cp.len = len;
    cp.shown = folded ? fold : lines;
    uint64_t key = code_key(lang ? lang : "", code, len);
    cp.spans = spans_of(key, lang, code, len, &cp.nspans);
    cp.hovered = kit_hovering(ui, id);
    cui_rect last = cui_get_rect(ui, cid);
    cui_vec2 m = cui_mouse_pos(ui);
    float h = (float)cp.shown * CODE_LINE + 2 * CODE_PAD - 6;
    cp.id = cid;
    cui_selectable_line *sel;
    float widest;
    int nsel = code_lines(ui, &cp, key, &sel, &widest);
    /* wider than the block: a sideways scroll area, the canvas as wide as its widest line (last frame's view says) */
    char sid[64];
    yb_snprintf(sid, sizeof sid, "%s-x", id);
    cui_scroll_info si = cui_scroll_get(ui, sid);
    float full = widest + 2 * CODE_PAD;
    bool wide = si.view_w > 0 && full > si.view_w + 0.5f;
    cp.view_r = si.view_w > 0 ? si.x + si.view_w : last.w;
    cp.copy_hovered = cp.hovered && m.x >= last.x + cp.view_r - 6 - COPY_BUTTON && m.y < last.y + 6 + COPY_BUTTON;
    if (wide) { test_wide++; test_view = (cui_rect){ last.x + si.x, last.y, si.view_w, h }; test_x = si.x; }
    cui_canvas_result r;
    memset(&r, 0, sizeof r);
    cui_box(ui, .width = CUI_FILL, .radius = 8, .bg = kit_c(kit_pal()->group_bg)) {
        cui_scroll(ui, .id = sid, .width = CUI_FILL, .height = CUI_PX(h), .horizontal = true) {
            r = kit_painted(ui, id, wide ? CUI_PX(full) : CUI_FILL, CUI_PX(h), paint_code, &cp, sizeof cp);
            cui_selectable_lines(ui, sel, nsel, CUI_FONT_MONO, CODE_SIZE);
        }
    }
    if (r.clicked && cp.copy_hovered) {
        char *whole = yb_strndup(code, (size_t)all);   /* (all of it, folded or not) */
        cui_set_clipboard_text(ui, whole);
        free(whole);
        kit_toast(ui, TR(common_copied), 1);
    }
    if (cp.copy_hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (folded) {
        char more[48];
        TRF(more, sizeof more, code_show_all, TN("n", lines));
        if (kit_button(ui, "show-all", more, KIT_BUTTON_GHOST, true)) {
            if (nunfolded == MAX_UNFOLDED) memmove(unfolded, unfolded + 1, --nunfolded * sizeof unfolded[0]);   /* full: the oldest folds again */
            unfolded[nunfolded++] = cid;
        }
    } else if (fold > 0 && lines > fold) {   /* opened: and back */
        if (kit_button(ui, "show-less", TR(code_show_less), KIT_BUTTON_GHOST, true))
            for (int i = 0; i < nunfolded; i++)
                if (unfolded[i] == cid) { memmove(unfolded + i, unfolded + i + 1, (size_t)(--nunfolded - i) * sizeof unfolded[0]); break; }
    }
}

/* cui_markdown's code_block: every fenced block of an answer drawn as above */
bool ui_markdown_code(cui_ctx *ui, void *user, const char *lang, const char *code, int len, int index) {
    (void)user;
    char id[24];
    yb_snprintf(id, sizeof id, "code-%d", index);
    if (lang && !strcmp(lang, "mermaid") && ui_mermaid_view(ui, id, code, len, 0)) return true;   /* a diagram: drawn */
    ui_code_view(ui, id, lang, code, len, 0);
    return true;
}
