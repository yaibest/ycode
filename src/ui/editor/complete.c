/* Lint step 5's two editor helpers (docs/design/editor/lint.md, "顺带的两个小功能"):
 *   rename in the block   F2 (UI_K_RENAME): the name at the caret selected at each of its uses in the innermost block
 *                         around it (yc_usage_occurrences, yc_usages): typing changes them together. A name not inside
 *                         a block (the top level) is not done: other files may use it
 *   word completion       the setting editor.wordComplete (off): the caret at a line's end after a word of 2 or more
 *                         characters: the most frequent longer word of this file with that start shown after it, dim;
 *                         Tab takes it, Esc puts it away. Words: the analysis's (ED_WANT_WORDS), with the blocks: on the
 *                         analysis thread past AN_INLINE */
#include "base/util.h"
#include "ui/editor/editor_internal.h"
#include "syntax/definition.h"
#include <stdlib.h>
#include <string.h>

#define WORDS_MAX 20000          /* distinct words kept a document; past it the rest not offered */
#define WORD_MIN 3
#define WORD_MAXLEN 64
#define TABLE_MAX (1u << 15)     /* the counting table's slots at most (a power of two, above WORDS_MAX); a small text's fewer */
#define SCAN_MAX 4000            /* matches of a start looked at for the most frequent */

static bool wordc(unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c >= 0x80; }

/* ---- the words (any thread: no CUI) ---- */
typedef struct { uint32_t off, len, count, hash; } slot;
typedef struct { const char *s; uint32_t len, count; } entry;   /* (its own text pointer: no statics, any thread) */
static int word_cmp(const void *a, const void *b) {
    const entry *x = a, *y = b;
    size_t n = x->len < y->len ? x->len : y->len;
    int c = memcmp(x->s, y->s, n);
    return c ? c : (int)x->len - (int)y->len;
}

void ed_words_build(const char *text, size_t n, ed_words *w) {
    memset(w, 0, sizeof *w);
    uint32_t table = 1024;   /* a word is 3 bytes and a break at least: n / 4 of them at most, the table under half full */
    while (table < TABLE_MAX && table < n / 2) table <<= 1;
    int most = WORDS_MAX < (int)(table / 4 * 3) ? WORDS_MAX : (int)(table / 4 * 3);
    slot *t = calloc(table, sizeof *t);
    if (!t) abort();   /* small: fatal when it fails */
    int used = 0;
    for (size_t i = 0; i < n;) {
        if (!wordc((unsigned char)text[i]) || (text[i] >= '0' && text[i] <= '9')) { i++; continue; }
        size_t b = i;
        while (i < n && wordc((unsigned char)text[i])) i++;
        size_t len = i - b;
        if (len < WORD_MIN || len > WORD_MAXLEN) continue;
        uint32_t h = 2166136261u;
        for (size_t k = b; k < i; k++) h = (h ^ (unsigned char)text[k]) * 16777619u;
        for (uint32_t s = h & (table - 1);; s = (s + 1) & (table - 1)) {
            if (!t[s].len) {
                if (used >= most) break;
                t[s] = (slot){ (uint32_t)b, (uint32_t)len, 1, h };
                used++;
                break;
            }
            if (t[s].hash == h && t[s].len == len && !memcmp(text + t[s].off, text + b, len)) { t[s].count++; break; }
        }
    }
    entry *order = malloc(sizeof *order * (size_t)(used ? used : 1));
    if (!order) abort();
    int k = 0;
    size_t bytes = 0;
    for (uint32_t s = 0; s < table; s++) if (t[s].len) { order[k++] = (entry){ text + t[s].off, t[s].len, t[s].count }; bytes += t[s].len + 1; }
    yc_qsort(order, (size_t)k, sizeof *order, word_cmp);
    w->blob = malloc(bytes ? bytes : 1);
    w->off = malloc(sizeof *w->off * (size_t)(k ? k : 1));
    w->count = malloc(sizeof *w->count * (size_t)(k ? k : 1));
    if (!w->blob || !w->off || !w->count) abort();
    size_t at = 0;
    for (int i = 0; i < k; i++) {
        const entry *s = &order[i];
        w->off[i] = (uint32_t)at;
        w->count[i] = s->count;
        memcpy(w->blob + at, s->s, s->len);
        at += s->len;
        w->blob[at++] = 0;
    }
    w->n = k;
    free(order);
    free(t);
}

void ed_words_free(ed_words *w) { free(w->blob); free(w->off); free(w->count); memset(w, 0, sizeof *w); }

/* the most frequent word longer than the prefix starting with it; NULL none */
const char *ed_words_best(const ed_words *w, const char *prefix, size_t pn) {
    int lo = 0, hi = w->n;
    while (lo < hi) {   /* the first word >= prefix */
        int mid = (lo + hi) / 2;
        if (strncmp(w->blob + w->off[mid], prefix, pn) < 0) lo = mid + 1; else hi = mid;
    }
    const char *best = NULL;
    uint32_t most = 0;
    for (int i = lo, seen = 0; i < w->n && seen < SCAN_MAX; i++, seen++) {
        const char *s = w->blob + w->off[i];
        if (strncmp(s, prefix, pn)) break;
        if (s[pn] && w->count[i] > most) { most = w->count[i]; best = s; }
    }
    return best;
}

/* ---- in the editor (the UI thread) ---- */
/* the ghost for this frame: D.ghost ("" none) */
void ed_complete_frame(void) {
    D.ghost[0] = 0;
    bool focused = D.focused || getenv("YCODE_SELFTEST_FOCUS");   /* (a hidden test window's editor has no keyboard) */
    if (!ui_pref(PREF_WORD_COMPLETE) || !D.text || !focused || D.read_only || D.nex || D.caret != D.anchor || !D.words.n) return;
    if (D.ghost_off == D.caret + 1 || ed_suggest_shown()) return;   /* Esc put it away here; the completion list is up */
    size_t line = yc_text_line_of(D.text, D.caret), le = yc_text_line_end(D.text, line);
    if (D.caret != le) return;   /* (the line's end only: it does not cover text after it) */
    size_t ls = yc_text_line_start(D.text, line), b = D.caret;
    while (b > ls && D.caret - b < WORD_MAXLEN && wordc(yc_text_byte(D.text, b - 1))) b--;
    if (D.caret - b < 2 || (b > ls && wordc(yc_text_byte(D.text, b - 1)))) return;
    char prefix[WORD_MAXLEN + 1];
    size_t pn = D.caret - b;
    for (size_t i = 0; i < pn; i++) prefix[i] = (char)yc_text_byte(D.text, b + i);
    prefix[pn] = 0;
    if (prefix[0] >= '0' && prefix[0] <= '9') return;
    const char *best = ed_words_best(&D.words, prefix, pn);
    if (best) yc_snprintf(D.ghost, sizeof D.ghost, "%s", best + pn);
}

bool ed_complete_key(cui_ctx *ui, int key) {   /* Tab takes the ghost, Esc puts it away; true: used */
    if (!D.ghost[0]) return false;
    if (key == CUI_KEY_TAB) {
        ed_action act = { 0, false, false, false, D.ghost, strlen(D.ghost) };
        apply_all(ui, &act, YC_EDIT_TYPING);
        D.ghost[0] = 0;
        return true;
    }
    if (key == CUI_KEY_ESCAPE) { D.ghost_off = D.caret + 1; D.ghost[0] = 0; return true; }
    return false;
}

/* F2: each use of the name at the caret inside its innermost block, selected (the caret's one the primary) */
int ed_rename_in_block(void) {
    if (!D.text || !D.lang) return 0;
    size_t total = yc_text_len(D.text), a = D.caret, b = D.caret;
    while (a > 0 && wordc(yc_text_byte(D.text, a - 1))) a--;
    while (b < total && wordc(yc_text_byte(D.text, b))) b++;
    if (b <= a || b - a > 200) return 0;
    char name[201];
    for (size_t i = a; i < b; i++) name[i - a] = (char)yc_text_byte(D.text, i);
    name[b - a] = 0;
    int line = (int)yc_text_line_of(D.text, a), in = -1;
    for (int i = 0; i < D.nblk; i++)   /* the innermost block around the line (not one it starts) */
        if (D.blk[i].start < line && D.blk[i].end >= line && (in < 0 || D.blk[i].start > D.blk[in].start)) in = i;
    if (in < 0) return 0;   /* the top level: not done */
    yc_usage_filter *u = yc_usage_filter_new(name, D.lang);
    if (!u) return 0;
    size_t n = 0;
    char *text = ui_editor_text(&n);
    int *ls, *cs, k = yc_usage_occurrences(u, text, n, &ls, &cs);
    bool *ok = malloc(sizeof(bool) * (size_t)(k ? k : 1));
    if (!ok) abort();
    yc_usages(u, D.lang, text, n, ls, cs, k, ok);
    int got = 0;
    D.nex = 0;
    for (int i = 0; i < k; i++) {
        if (!ok[i] || ls[i] < D.blk[in].start || ls[i] > D.blk[in].end) continue;
        size_t at = yc_text_line_start(D.text, (size_t)ls[i]) + (size_t)cs[i];
        if (at == a) { D.anchor = a; D.caret = b; got++; continue; }
        if (D.nex >= MAX_CURSORS) continue;
        D.ex[D.nex++] = (struct ed_cursor){ at, at + (b - a), -1 };
        got++;
    }
    if (!got) { D.nex = 0; }
    else if (D.caret != b) { D.anchor = a; D.caret = b; }   /* (the caret's own was not among them: selected anyway) */
    free(ok); free(ls); free(cs);
    free(text);
    yc_usage_filter_free(u);
    D.reveal = true;
    return got;
}

/* self test */
bool ui_editor_test_editable(void) {   /* (split panes: ren.py's editor, whichever pane it is in, made the current one) */
    for (int i = 0; i < YC_EDITORS; i++)
        if (eds[i].text && eds[i].hist && eds[i].path && strstr(eds[i].path, "ren.py")) { ed = &eds[i]; return true; }
    return false;
}
int ui_editor_test_rename(void) { return ed_rename_in_block(); }
bool ui_editor_test_use(const char *name) {   /* the editor whose path ends with name, whichever pane, made the current one */
    size_t nl = strlen(name);
    for (int i = 0; i < YC_EDITORS; i++) {
        const char *p = eds[i].path;
        size_t pl = p ? strlen(p) : 0;
        if (eds[i].text && eds[i].hist && pl >= nl && !strcmp(p + pl - nl, name)) { ed = &eds[i]; return true; }
    }
    return false;
}
void ui_editor_test_one_caret(void) { D.nex = 0; D.anchor = D.caret; }
/* self test (Y5): the language of the editor whose path ends with name, its id ("" none), and whether word is one of its keywords */
const char *ui_editor_test_lang(const char *name, const char *word, bool *keyword) {
    *keyword = false;
    if (!ui_editor_test_use(name) || !D.lang) return "";
    for (const char *const *k = D.lang->keywords; k && *k; k++) if (!strcmp(*k, word)) *keyword = true;
    return D.lang->id;
}
const char *ui_editor_test_ghost(void) { return ui_editor_test_editable() ? D.ghost : ""; }
bool ui_editor_test_tab(cui_ctx *ui) { return ui_editor_test_editable() && ed_complete_key(ui, CUI_KEY_TAB); }
