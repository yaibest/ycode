/* Syntax colors for CUI: the lexer's tokens (syntax/) as byte ranges of the
 * text, each of the 21 token kinds as a CUI kind of its own, whose colors
 * look.c sets from the palette's tok[] (Y1, docs/design/editor/custom-syntax.md):
 * a theme may color each kind; one it does not takes the theme color it
 * shares, as Winc's Palette::token has it (theme.c). The ten kinds CUI's own
 * highlighter makes carry the kinds of the same name (builtin: TYPE, decorator:
 * PREPROC, property: CONSTANT); the others take CUI's finer kinds. */
#include "syntax/syntax.h"
#include "ui/ui_internal.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

/* ---- Y5: the UI's language set (usersyntax.c builds it). Threads that lex off the UI thread (the editor's analysis,
 * a large diff's colors) hold the set their languages come from until they are done with them; a set replaced while
 * held is retired and goes with its last holder. cur and the retired sets with their counts are the only shared state
 * here, under syn_lock (the UI thread and those threads); nothing is called, freed or allocated while it is held. ---- */

#define SYN_RETIRED_MAX 4   /* sets replaced while still held; past it a new set waits (usersyntax.c tries each frame) */

static uv_mutex_t syn_lock;
static uv_once_t syn_once = UV_ONCE_INIT;
static struct {
    struct { yb_syn_set *s; int refs; } cur, retired[SYN_RETIRED_MAX];
    int nretired;
} SY;

static void syn_init(void) { uv_mutex_init(&syn_lock); }

const yb_syn_set *ui_syn_set(void) { return SY.cur.s ? SY.cur.s : yb_syn_builtin(); }   /* (the UI thread's: only it changes cur) */

const yb_syn_set *ui_syn_hold(void) {
    uv_once(&syn_once, syn_init);
    uv_mutex_lock(&syn_lock);
    const yb_syn_set *s = SY.cur.s;
    if (s) SY.cur.refs++;
    uv_mutex_unlock(&syn_lock);
    return s ? s : yb_syn_builtin();
}

void ui_syn_drop(const yb_syn_set *s) {
    if (!s || s == yb_syn_builtin()) return;
    uv_once(&syn_once, syn_init);
    yb_syn_set *gone = NULL;
    uv_mutex_lock(&syn_lock);
    if (s == SY.cur.s) SY.cur.refs--;
    else
        for (int i = 0; i < SY.nretired; i++)
            if (SY.retired[i].s == s && --SY.retired[i].refs == 0) {
                gone = SY.retired[i].s;
                SY.retired[i] = SY.retired[--SY.nretired];
                break;
            }
    uv_mutex_unlock(&syn_lock);
    yb_syn_set_free(gone);   /* (after the lock) */
}

/* s becomes the set. The one it replaces is retired at once (a holder's drop finds it there), held once more for the UI
 * thread, which drops it (ui_syn_drop) when nothing of its own points into it any more. False when SYN_RETIRED_MAX are
 * still held: nothing changed. */
bool ui_syn_put(yb_syn_set *s, yb_syn_set **old) {
    uv_once(&syn_once, syn_init);
    uv_mutex_lock(&syn_lock);
    bool room = !SY.cur.s || SY.nretired < SYN_RETIRED_MAX;
    *old = room ? SY.cur.s : NULL;
    if (room && SY.cur.s) { SY.retired[SY.nretired].s = SY.cur.s; SY.retired[SY.nretired++].refs = SY.cur.refs + 1; }
    if (room) { SY.cur.s = s; SY.cur.refs = 0; }
    uv_mutex_unlock(&syn_lock);
    return room;
}

int ui_syn_retired(void) {
    uv_once(&syn_once, syn_init);
    uv_mutex_lock(&syn_lock);
    int n = SY.nretired;
    uv_mutex_unlock(&syn_lock);
    return n;
}

const yb_language *ui_syn_detect(const char *path) { return yb_syn_set_detect(ui_syn_set(), path, NULL); }

typedef char ui_syn_token_colors_check[KIT_TOKEN_COLORS == YB_TOK_COUNT ? 1 : -1];

/* yb_tok_kind -> CUI's kind, one each (in yb_tok_kind's order) */
static const cui_syntax_kind ui_tok_kind[YB_TOK_COUNT] = {
    CUI_SYNTAX_TEXT, CUI_SYNTAX_KEYWORD, CUI_SYNTAX_BUILTIN, CUI_SYNTAX_TYPE, CUI_SYNTAX_STRING, CUI_SYNTAX_ESCAPE,
    CUI_SYNTAX_NUMBER, CUI_SYNTAX_COMMENT, CUI_SYNTAX_FUNCTION, CUI_SYNTAX_PREPROC, CUI_SYNTAX_CONSTANT, CUI_SYNTAX_VARIABLE,
    CUI_SYNTAX_TAG, CUI_SYNTAX_ATTRIBUTE, CUI_SYNTAX_HEADING, CUI_SYNTAX_EMPHASIS, CUI_SYNTAX_STRONG, CUI_SYNTAX_LINK,
    CUI_SYNTAX_INSERTED, CUI_SYNTAX_DELETED, CUI_SYNTAX_WARNING };

static cui_syntax_kind cui_kind(int k) { return k > 0 && k < YB_TOK_COUNT ? ui_tok_kind[k] : CUI_SYNTAX_TEXT; }

void ui_syntax_colors(cui_theme *t, const kit_palette *p) {
    for (int k = 0; k < YB_TOK_COUNT; k++) t->syntax[ui_tok_kind[k]] = kit_c(p->tok[k]);
    t->syntax[CUI_SYNTAX_PUNCT] = kit_c(p->error);   /* (none of ours: CUI's own highlighter's punctuation never shows here) */
}

cui_color ui_syntax_kind_color(const kit_palette *p, cui_syntax_kind k) {
    for (int i = 0; i < YB_TOK_COUNT; i++)
        if (ui_tok_kind[i] == k) return kit_c(p->tok[i]);
    return k == CUI_SYNTAX_PUNCT ? kit_c(p->error) : kit_c(p->tok[YB_TOK_TEXT]);
}

const yb_language *ui_syntax_for_path(const char *path, const char *text) {
    const char *slash = path ? strrchr(path, '/') : NULL;
    const char *name = slash ? slash + 1 : path ? path : "";
    char first[256];
    size_t n = 0;
    while (text && text[n] && text[n] != '\n' && n + 1 < sizeof first) { first[n] = text[n]; n++; }
    first[n] = 0;
    return yb_syn_set_detect(ui_syn_set(), name, first);   /* (Y4: the person's languages first) */
}

const yb_language *ui_syntax_for_fence(const char *lang) {
    uint32_t info[64];
    size_t n = yb_syn_decode(lang ? lang : "", lang ? strlen(lang) : 0, info, NULL, 64);
    int i = yb_syn_set_fence_language(ui_syn_set(), info, n);
    return i >= 0 ? yb_syn_set_at(ui_syn_set(), i) : NULL;
}

struct ui_syn_scratch { uint32_t chars[YB_SYN_MAX_LINE_CHARS + 2], offsets[YB_SYN_MAX_LINE_CHARS + 3]; yb_token toks[2048]; };

ui_syn_scratch *ui_syn_scratch_new(void) {
    ui_syn_scratch *s = malloc(sizeof *s);
    if (!s) abort();   /* small (100 KB): fatal when it fails */
    return s;
}

cui_syntax_span *ui_syntax_spans(const yb_language *l, const char *text, size_t len, int *count) {
    static ui_syn_scratch *ui_own;   /* the UI thread's */
    if (!ui_own) ui_own = ui_syn_scratch_new();
    return ui_syntax_spans_with(l, text, len, count, ui_own);
}

cui_syntax_span *ui_syntax_spans_with(const yb_language *l, const char *text, size_t len, int *count, ui_syn_scratch *scr) {
    *count = 0;
    if (!text || yb_syn_is_plain(l)) return NULL;
    uint32_t *chars = scr->chars, *offsets = scr->offsets;
    yb_token *toks = scr->toks;
    cui_syntax_span *out = NULL;
    int n = 0, cap = 0;
    yb_line_state st = { 0, 0, 0 };
    for (size_t at = 0; at < len;) {
        const char *nl = memchr(text + at, '\n', len - at);
        size_t end = nl ? (size_t)(nl - text) : len, ll = end - at;
        if (ll && text[at + ll - 1] == '\r') ll--;
        size_t nc = yb_syn_decode(text + at, ll, chars, offsets, YB_SYN_MAX_LINE_CHARS + 1);
        if (nc <= YB_SYN_MAX_LINE_CHARS) {   /* longer lines keep their state and stay plain */
            size_t ntok = 0;
            /* the next line starts where the state-only scan says, as Winc's highlighter has it */
            yb_syn_line(l, chars, nc, st, toks, 2048, &ntok);
            yb_line_state next = yb_syn_scan(l, chars, nc, st);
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
