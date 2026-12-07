/* A code block in the conversation (design 6): the editor's code, 12 on 18,
 * on group_bg with a radius of 8, 12 in from its edges; a copy button of 24 at
 * the top right while the pointer is over it. Colors come from the lexer, kept
 * by the language and a hash of the code (model_code_spans), so a block is
 * colored once. A block longer than fold lines shows that many and a row to
 * show the rest (tool output folds at 12). Lines wider than the block are cut. */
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
    for (int i = 0; i < len; i++) key = (key ^ (uint8_t)code[i]) * 1099511628211ull;
    return key;
}

/* the lexer's spans for a fenced block's code, made once */
const cui_syntax_span *ui_code_spans(const char *lang, const char *code, int len, int *count) {
    *count = 0;
    if (!lang || !strcmp(lang, "text")) return NULL;
    uint64_t key = code_key(lang, code, len);
    const cui_syntax_span *spans = NULL;
    if (model_code_spans(key, &spans, count)) return spans;
    int n = 0;
    cui_syntax_span *s = ui_syntax_spans(ui_syntax_for_fence(lang), code, (size_t)len, &n);
    model_code_store(key, s, n);
    if (model_code_spans(key, &spans, count)) return spans;
    return NULL;
}

static cui_color kind_color(const yc_palette *p, cui_syntax_kind k) {
    switch (k) {
    case CUI_SYNTAX_KEYWORD: return ui_c(p->syntax[YC_SC_KEYWORD]);
    case CUI_SYNTAX_TYPE: return ui_c(p->syntax[YC_SC_BUILTIN]);
    case CUI_SYNTAX_STRING: return ui_c(p->syntax[YC_SC_STRING]);
    case CUI_SYNTAX_NUMBER: return ui_c(p->syntax[YC_SC_NUMBER]);
    case CUI_SYNTAX_COMMENT: return ui_c(p->syntax[YC_SC_COMMENT]);
    case CUI_SYNTAX_FUNCTION: return ui_c(p->syntax[YC_SC_FUNCTION]);
    case CUI_SYNTAX_PREPROC: return ui_c(p->syntax[YC_SC_DECORATOR]);
    case CUI_SYNTAX_PUNCT: return ui_c(p->error);
    case CUI_SYNTAX_CONSTANT: return ui_c(p->syntax[YC_SC_PROPERTY]);
    default: return ui_c(p->syntax[YC_SC_TEXT]);
    }
}

typedef struct {
    const char *code;            /* frame memory */
    int len, shown;              /* bytes; lines drawn */
    const cui_syntax_span *spans;
    int nspans;
    bool hovered, copy_hovered;
    cui_id id;                   /* its canvas: the selection's bands over it (cui_selectable_bands) */
} code_paint;

#define CODE_SEL_BANDS 256   /* bands drawn in one block; CUI keeps as many (CUI__SEL_BANDS), more lines copy but show none */

static void paint_code(cui_ctx *ui, cui_rect r, void *user) {
    const code_paint *c = user;
    const yc_palette *p = ui_pal();
    cui_draw_rect(ui, r, CUI_CORNERS(8), ui_c(p->group_bg));
    cui_rect bands[CODE_SEL_BANDS];
    cui_color band_c;
    int nb = cui_selectable_bands(ui, c->id, bands, CODE_SEL_BANDS, &band_c);   /* selected in the conversation: under the text */
    for (int i = 0; i < nb; i++) cui_draw_rect(ui, bands[i], CUI_CORNERS(2), band_c);
    cui_push_clip(ui, (cui_rect){ r.x + CODE_PAD, r.y, r.w - 2 * CODE_PAD, r.h });
    float space = cui_measure_text(ui, CUI_FONT_MONO, CODE_SIZE, " ", 1).width;
    int line = 0, k = 0;
    for (int at = 0; at <= c->len && line < c->shown; line++) {
        int end = at;
        while (end < c->len && c->code[end] != '\n') end++;
        float y = r.y + CODE_PAD - 3 + (float)line * CODE_LINE, x = r.x + CODE_PAD, top = ui_line_top(ui, CUI_FONT_MONO, CODE_SIZE, y, CODE_LINE);
        for (int i = at; i < end;) {   /* runs of one color: the span over i, or plain text up to the next span */
            while (k < c->nspans && c->spans[k].start + c->spans[k].len <= i) k++;
            bool in = k < c->nspans && c->spans[k].start <= i;
            int stop = in ? c->spans[k].start + c->spans[k].len : k < c->nspans ? c->spans[k].start : end;
            if (stop > end) stop = end;
            if (stop <= i) stop = i + 1;
            cui_color col = in ? kind_color(p, c->spans[k].kind) : ui_c(p->syntax[YC_SC_TEXT]);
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
    if (c->hovered) {   /* the copy button, top right */
        cui_rect b = { r.x + r.w - 6 - COPY_BUTTON, r.y + 6, COPY_BUTTON, COPY_BUTTON };
        cui_draw_rect(ui, b, CUI_CORNERS(UI_RADIUS_ROW), ui_c(c->copy_hovered ? p->hover : p->group_bg));
        cui_draw_icon(ui, CUI_ICON_COPY, b, 14, ui_c(c->copy_hovered ? p->text : p->text_muted));
    }
}

/* the lines shown, to the selectable scope around (the conversation's): selected and copied with the text
 * around them. Each line's width as painted (tabs four spaces); the copy keeps the tabs */
#define CODE_SEL_LINES 512   /* lines given at most a frame; a longer block's rest is left out of a selection */
static void code_lines(cui_ctx *ui, const code_paint *c) {
    cui_selectable_line lines[CODE_SEL_LINES];
    int n = 0;
    float space = cui_measure_text(ui, CUI_FONT_MONO, CODE_SIZE, " ", 1).width;
    for (int at = 0; at <= c->len && n < c->shown && n < CODE_SEL_LINES;) {
        int end = at;
        while (end < c->len && c->code[end] != '\n') end++;
        int len = end - at;
        if (len && c->code[end - 1] == '\r') len--;
        float w = 0;
        for (int j = at, s = at; j <= at + len; j++)
            if (j == at + len || c->code[j] == '\t') {
                if (j > s) w += cui_measure_text(ui, CUI_FONT_MONO, CODE_SIZE, c->code + s, j - s).width;
                if (j < at + len) w += 4 * space;
                s = j + 1;
            }
        lines[n] = (cui_selectable_line){ CODE_PAD, CODE_PAD - 3 + (float)n * CODE_LINE, w, CODE_LINE, c->code + at, len };
        n++;
        at = end + 1;
    }
    cui_selectable_lines(ui, lines, n, CUI_FONT_MONO, CODE_SIZE);
}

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
    cp.code = cui_frame_alloc(ui, (size_t)len + 1);
    memcpy((char *)cp.code, code, (size_t)len);
    ((char *)cp.code)[len] = 0;
    cp.len = len;
    cp.shown = folded ? fold : lines;
    cp.spans = ui_code_spans(lang, code, len, &cp.nspans);
    cp.hovered = ui_hovering(ui, id);
    cui_rect last = cui_get_rect(ui, cid);
    cui_vec2 m = cui_mouse_pos(ui);
    cp.copy_hovered = cp.hovered && m.x >= last.x + last.w - 6 - COPY_BUTTON && m.y < last.y + 6 + COPY_BUTTON;
    float h = (float)cp.shown * CODE_LINE + 2 * CODE_PAD - 6;
    cp.id = cid;
    cui_canvas_result r = ui_painted(ui, id, CUI_FILL, CUI_PX(h), paint_code, &cp, sizeof cp);
    code_lines(ui, &cp);
    if (r.clicked && cp.copy_hovered) {
        cui_set_clipboard_text(ui, cp.code);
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
    yc_snprintf(id, sizeof id, "code-%d", index);
    if (lang && !strcmp(lang, "mermaid") && ui_mermaid_view(ui, id, code, len, 0)) return true;   /* a diagram: drawn */
    ui_code_view(ui, id, lang, code, len, 0);
    return true;
}
