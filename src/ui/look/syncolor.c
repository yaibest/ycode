/* Syntax colors for CUI: the lexer's tokens (syntax/) as byte ranges of the
 * text with one of CUI's ten kinds, whose colors look.c sets from the theme.
 *
 * Winc's 21 token kinds take its 9 theme colors (crates/winc-app/src/theme.rs,
 * Palette::token, https://github.com/DEEIX-AI/Winc, Apache-2.0); CUI's kinds
 * carry them: TEXT text, KEYWORD keyword (also tags, strong), TYPE builtin
 * (also types, emphasis), STRING string (also inserted), NUMBER number (also
 * escapes, warnings), COMMENT comment, FUNCTION function (also links), PREPROC
 * decorator (also headings), CONSTANT property (also variables, attributes)
 * and PUNCT, which only deleted lines use, the error color. */
#include "syntax/syntax.h"
#include "ui/ui_internal.h"
#include <stdlib.h>
#include <string.h>

static cui_syntax_kind cui_kind(int k) {
    switch (k) {
    case YC_TOK_KEYWORD: case YC_TOK_TAG: case YC_TOK_STRONG: return CUI_SYNTAX_KEYWORD;
    case YC_TOK_BUILTIN: case YC_TOK_TYPE: case YC_TOK_EMPHASIS: return CUI_SYNTAX_TYPE;
    case YC_TOK_STRING: case YC_TOK_INSERTED: return CUI_SYNTAX_STRING;
    case YC_TOK_NUMBER: case YC_TOK_ESCAPE: case YC_TOK_WARNING: return CUI_SYNTAX_NUMBER;
    case YC_TOK_COMMENT: return CUI_SYNTAX_COMMENT;
    case YC_TOK_FUNCTION: case YC_TOK_LINK: return CUI_SYNTAX_FUNCTION;
    case YC_TOK_DECORATOR: case YC_TOK_HEADING: return CUI_SYNTAX_PREPROC;
    case YC_TOK_PROPERTY: case YC_TOK_VARIABLE: case YC_TOK_ATTRIBUTE: return CUI_SYNTAX_CONSTANT;
    case YC_TOK_DELETED: return CUI_SYNTAX_PUNCT;
    default: return CUI_SYNTAX_TEXT;
    }
}

void ui_syntax_colors(cui_theme *t, const yc_palette *p) {
    t->syntax[CUI_SYNTAX_TEXT] = ui_c(p->syntax[YC_SC_TEXT]);
    t->syntax[CUI_SYNTAX_KEYWORD] = ui_c(p->syntax[YC_SC_KEYWORD]);
    t->syntax[CUI_SYNTAX_TYPE] = ui_c(p->syntax[YC_SC_BUILTIN]);
    t->syntax[CUI_SYNTAX_STRING] = ui_c(p->syntax[YC_SC_STRING]);
    t->syntax[CUI_SYNTAX_NUMBER] = ui_c(p->syntax[YC_SC_NUMBER]);
    t->syntax[CUI_SYNTAX_COMMENT] = ui_c(p->syntax[YC_SC_COMMENT]);
    t->syntax[CUI_SYNTAX_FUNCTION] = ui_c(p->syntax[YC_SC_FUNCTION]);
    t->syntax[CUI_SYNTAX_PREPROC] = ui_c(p->syntax[YC_SC_DECORATOR]);
    t->syntax[CUI_SYNTAX_PUNCT] = ui_c(p->error);
    t->syntax[CUI_SYNTAX_CONSTANT] = ui_c(p->syntax[YC_SC_PROPERTY]);
}

const yc_language *ui_syntax_for_path(const char *path, const char *text) {
    const char *slash = path ? strrchr(path, '/') : NULL;
    const char *name = slash ? slash + 1 : path ? path : "";
    char first[256];
    size_t n = 0;
    while (text && text[n] && text[n] != '\n' && n + 1 < sizeof first) { first[n] = text[n]; n++; }
    first[n] = 0;
    return yc_syn_detect_first_line(name, first);
}

const yc_language *ui_syntax_for_fence(const char *lang) {
    uint32_t info[64];
    size_t n = yc_syn_decode(lang ? lang : "", lang ? strlen(lang) : 0, info, NULL, 64);
    int i = yc_syn_fence_language(info, n);
    return i >= 0 ? yc_syn_language_at(i) : NULL;
}

struct ui_syn_scratch { uint32_t chars[YC_SYN_MAX_LINE_CHARS + 2], offsets[YC_SYN_MAX_LINE_CHARS + 3]; yc_token toks[2048]; };

ui_syn_scratch *ui_syn_scratch_new(void) {
    ui_syn_scratch *s = malloc(sizeof *s);
    if (!s) abort();   /* small (100 KB): fatal when it fails */
    return s;
}

cui_syntax_span *ui_syntax_spans(const yc_language *l, const char *text, size_t len, int *count) {
    static ui_syn_scratch *ui_own;   /* the UI thread's */
    if (!ui_own) ui_own = ui_syn_scratch_new();
    return ui_syntax_spans_with(l, text, len, count, ui_own);
}

cui_syntax_span *ui_syntax_spans_with(const yc_language *l, const char *text, size_t len, int *count, ui_syn_scratch *scr) {
    *count = 0;
    if (!l || !text || l == yc_syn_plain()) return NULL;
    uint32_t *chars = scr->chars, *offsets = scr->offsets;
    yc_token *toks = scr->toks;
    cui_syntax_span *out = NULL;
    int n = 0, cap = 0;
    yc_line_state st = { 0, 0, 0 };
    for (size_t at = 0; at < len;) {
        const char *nl = memchr(text + at, '\n', len - at);
        size_t end = nl ? (size_t)(nl - text) : len, ll = end - at;
        if (ll && text[at + ll - 1] == '\r') ll--;
        size_t nc = yc_syn_decode(text + at, ll, chars, offsets, YC_SYN_MAX_LINE_CHARS + 1);
        if (nc <= YC_SYN_MAX_LINE_CHARS) {   /* longer lines keep their state and stay plain */
            size_t ntok = 0;
            /* the next line starts where the state-only scan says, as Winc's highlighter has it */
            yc_syn_line(l, chars, nc, st, toks, 2048, &ntok);
            yc_line_state next = yc_syn_scan(l, chars, nc, st);
            for (size_t k = 0; k < ntok; k++) {
                cui_syntax_kind kind = cui_kind(toks[k].kind);
                if (kind == CUI_SYNTAX_TEXT) continue;
                int s = (int)(at + offsets[toks[k].start]), e = (int)(at + offsets[toks[k].end]);
                if (n && out[n - 1].start + out[n - 1].len > s) s = out[n - 1].start + out[n - 1].len;   /* keep them apart */
                if (e <= s) continue;
                if (n == cap) { cap = cap ? cap * 2 : 256; out = realloc(out, sizeof *out * (size_t)cap); if (!out) abort(); }
                out[n++] = (cui_syntax_span){ s, e - s, kind };
            }
            st = next;
        }
        at = nl ? end + 1 : len;
    }
    *count = n;
    return out;
}
