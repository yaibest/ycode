/* Typing helpers (editing.h), from the caret's line alone:
 *   pairs    ( [ { open a pair when what follows is a space, the line's end or a closer (VS Code's autoCloseBefore);
 *            a quote too, when the language has that kind of string (' only where it is a string, ` in Markdown), not
 *            after a letter (don't) nor inside a string or a comment. A closer typed before the same closer goes over
 *            it. Backspace between an empty pair takes both
 *   Return   the indent one more after an opener at the line's end (and Python's :); "{|}" split over three lines; a
 *            line comment continued (// #, a doc comment's * lines), an empty one ended; a Markdown list item, a quote,
 *            a task continued (a number one more), an empty one ended */
#include "syntax/editing.h"
#include "base/util.h"   /* yc_snprintf */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool space(char c) { return c == ' ' || c == '\t'; }
static bool wordc(unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
static bool is_md(const yc_language *l) { return l && (l->markdown || (l->id && !strcmp(l->id, "markdown"))); }
static bool has_at(const char *s, size_t n, size_t i, const char *w) { size_t k = strlen(w); return i + k <= n && !memcmp(s + i, w, k); }

static char closer_of(char c) { return c == '(' ? ')' : c == '[' ? ']' : c == '{' ? '}' : 0; }

static bool quote_ok(char q, const yc_language *l) {
    if (!l) return false;
    if (q == '"') return l->double_quote_string && !is_md(l);
    if (q == '\'') return l->single_quote_string && !l->apostrophes && !is_md(l);
    if (q == '`') return l->backtick_string || is_md(l);
    return false;
}

/* where the caret is in its line: inside a string (its quote), a comment */
static void state_at(const char *line, size_t col, const yc_language *l, char *in_string, bool *in_comment) {
    *in_string = 0;
    *in_comment = false;
    char q = 0;
    for (size_t i = 0; l && i < col; i++) {
        char c = line[i];
        if (q) {
            if (c == '\\' && l->escape_char) { i++; continue; }
            if (c == q) q = 0;
            continue;
        }
        bool lc = false;
        for (const char *const *p = l->line_comments; p && *p && !lc; p++) lc = has_at(line, col, i, *p);
        if (lc && !is_md(l)) { *in_comment = true; return; }
        const yc_comment_pair *bc = NULL;
        for (const yc_comment_pair *p = l->block_comments; p && p->open && !bc; p++) if (has_at(line, col, i, p->open)) bc = p;
        if (bc && !is_md(l)) {
            size_t k = i + strlen(bc->open);
            while (k < col && !has_at(line, col, k, bc->close)) k++;
            if (k >= col) { *in_comment = true; return; }
            i = k + strlen(bc->close) - 1;
            continue;
        }
        if ((c == '"' || c == '\'' || c == '`') && quote_ok(c, l)) q = c;
    }
    *in_string = q;
}

/* what may follow an opened pair: nothing, a space, a closer or a separator */
static bool closes_before(const char *line, size_t n, size_t col) {
    if (col >= n) return true;
    return strchr(" \t)]};,:.>", line[col]) != NULL;
}

int yc_pair_typed(char c, const char *line, size_t n, size_t col, const yc_language *lang, char *close) {
    *close = 0;
    if (col > n) col = n;
    bool quote = c == '"' || c == '\'' || c == '`';
    if (!quote && !closer_of(c) && c != ')' && c != ']' && c != '}') return YC_PAIR_PLAIN;
    if (quote && !quote_ok(c, lang)) return YC_PAIR_PLAIN;
    if ((c == ')' || c == ']' || c == '}' || quote) && col < n && line[col] == c) return YC_PAIR_OVER;
    if (c == ')' || c == ']' || c == '}') return YC_PAIR_PLAIN;
    char in_string;
    bool in_comment;
    state_at(line, col, lang, &in_string, &in_comment);
    if (in_string || in_comment) return YC_PAIR_PLAIN;
    if (!closes_before(line, n, col)) return YC_PAIR_PLAIN;
    if (quote && col > 0 && (wordc((unsigned char)line[col - 1]) || line[col - 1] == c)) return YC_PAIR_PLAIN;   /* don't, a string's end */
    *close = quote ? c : closer_of(c);
    return YC_PAIR_OPEN;
}

char yc_pair_closer(char c, const yc_language *lang) {
    if (closer_of(c)) return closer_of(c);
    if ((c == '"' || c == '\'' || c == '`') && quote_ok(c, lang)) return c;
    return 0;
}

bool yc_pair_empty(const char *line, size_t n, size_t col, const yc_language *lang) {
    if (col == 0 || col >= n) return false;
    char o = line[col - 1], cl = line[col];
    if (closer_of(o)) return closer_of(o) == cl;
    return (o == '"' || o == '\'' || o == '`') && o == cl && quote_ok(o, lang);
}

/* ---- Return ---- */
static void set_end(yc_enter *out, size_t from, size_t len) { out->end = true; out->end_from = from; out->end_len = len; }

/* a Markdown list item, quote or task at the line's start (after its indent at i): the marker's length, 0 none; next
 * gets the next line's marker ("- ", "3. " after "2. ", "- [ ] " after a task, "> ") */
static size_t md_marker(const char *line, size_t n, size_t i, char *next, size_t cap) {
    if (i < n && line[i] == '>') {   /* a quote ("> > " nested kept whole) */
        size_t k = i;
        while (k < n && (line[k] == '>' || line[k] == ' ')) k++;
        yc_snprintf(next, cap, "%.*s", (int)(k - i), line + i);
        return k - i;
    }
    if (i + 1 < n && strchr("-*+", line[i]) && line[i + 1] == ' ') {
        size_t k = i + 2;
        if (has_at(line, n, k, "[ ] ") || has_at(line, n, k, "[x] ") || has_at(line, n, k, "[X] ")) {
            yc_snprintf(next, cap, "%c [ ] ", line[i]);
            return k + 4 - i;
        }
        yc_snprintf(next, cap, "%c ", line[i]);
        return k - i;
    }
    size_t d = i;
    while (d < n && d - i < 9 && line[d] >= '0' && line[d] <= '9') d++;
    if (d > i && d + 1 < n && (line[d] == '.' || line[d] == ')') && line[d + 1] == ' ') {
        long v = strtol(line + i, NULL, 10);   /* (9 digits at most: no overflow) */
        yc_snprintf(next, cap, "%ld%c ", v + 1, line[d]);
        return d + 2 - i;
    }
    return 0;
}

void yc_enter_plan(const char *line, size_t n, size_t col, const yc_language *lang, bool comments, yc_enter *out) {
    memset(out, 0, sizeof *out);
    if (col > n) col = n;
    size_t ind = 0;
    while (ind < n && space(line[ind])) ind++;
    size_t b = col;   /* the text before the caret, trimmed */
    while (b > ind && space(line[b - 1])) b--;
    size_t a = col;   /* and after it */
    while (a < n && space(line[a])) a++;
    bool after_empty = a == n;
    if (is_md(lang)) {   /* a list item, a quote, a task */
        char next[YC_ENTER_PREFIX];
        size_t m = md_marker(line, n, ind, next, sizeof next);
        if (m && col >= ind + m) {
            if (ind + m >= n && after_empty) set_end(out, ind, m);   /* an empty item: the list ends */
            else yc_snprintf(out->prefix, sizeof out->prefix, "%s", next);
            return;
        }
        return;
    }
    char in_string;
    bool in_comment;
    state_at(line, col, lang, &in_string, &in_comment);
    /* comments: a doc comment's lines, then line comments */
    const yc_comment_pair *bc = lang && lang->block_comments && lang->block_comments[0].open && !strcmp(lang->block_comments[0].open, "/*")
                              ? &lang->block_comments[0] : NULL;
    if (bc && in_comment) {
        bool closed_after = false;
        for (size_t k = col; k + 1 < n && !closed_after; k++) closed_after = line[k] == '*' && line[k + 1] == '/';
        if (has_at(line, n, ind, "/*") && !closed_after) {   /* a block or doc comment opened on this line */
            yc_snprintf(out->prefix, sizeof out->prefix, " * ");
            bool open_only = b >= ind + 2 && b <= ind + 3 && (b == ind + 2 || line[ind + 2] == '*');
            if (open_only && after_empty) yc_snprintf(out->close, sizeof out->close, " */");
            return;
        }
    }
    if (bc && !in_string && ind < n && line[ind] == '*' && !has_at(line, n, ind, "*/") && col > ind) {   /* a star line of a block comment */
        bool closes = false;
        for (size_t k = ind; k + 1 < n && !closes; k++) closes = line[k] == '*' && line[k + 1] == '/';
        if (!closes) { yc_snprintf(out->prefix, sizeof out->prefix, "* "); return; }
    }
    if (comments && in_comment && lang && lang->line_comments) {
        for (const char *const *p = lang->line_comments; *p; p++) {
            size_t pl = strlen(*p);
            if (!has_at(line, n, ind, *p) || col < ind + pl) continue;
            if (!strcmp(*p, "#") && has_at(line, n, ind, "#!")) return;   /* a #! line */
            size_t e = ind + pl;
            while (e < n && (line[e] == (*p)[pl - 1] && pl <= 2 && e - ind < 3)) e++;   /* "///", "##" kept whole */
            size_t mark = e;
            while (e < n && space(line[e]) && e - mark < 4) e++;
            if (e >= n && after_empty) { set_end(out, ind, n - ind); return; }   /* an empty comment line: ends */
            if (e - ind + 1 >= sizeof out->prefix) return;
            yc_snprintf(out->prefix, sizeof out->prefix, "%.*s%s", (int)(e - ind), line + ind, e == mark ? " " : "");
            return;
        }
    }
    if (in_comment || in_string) return;
    char last = b > ind ? line[b - 1] : 0;
    if (last && closer_of(last)) {
        out->indent = true;
        out->split = a < n && line[a] == closer_of(last);
        return;
    }
    if (last == ':' && lang && lang->id && !strcmp(lang->id, "python")) out->indent = true;
}
