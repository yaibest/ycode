/* yc_lint (lint.h). Each line goes through the lexer from the state the last left; what its string, escape and
 * comment tokens cover is not code. Brackets: a stack; the first that does not pair is the one problem (no cascade).
 * C's preprocessor: each branch of #if / #elif / #else starts from the stack as it was at #if; branches that end with
 * different stacks make the rule give up on the file (an #ifdef that opens a brace twice is fine C). A line longer
 * than the lexer reads (YC_SYN_MAX_LINE_CHARS) makes the bracket and open-at-the-end rules give up too. */
#include "base/util.h"
#include "syntax/lint_internal.h"
#include "yyjson.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STACK_MAX 512   /* brackets open at once; deeper: the rule gives up */
#define PP_MAX 32       /* #if nesting followed; deeper: the rule gives up */
#define TOKS_MAX 2048

/* the languages whose lexer the bracket and open-at-the-end rules trust (the zero false positive gate) */
static const char *const RELIABLE[] = { "c", "cpp", "rust", "go", "java", "csharp", "kotlin", "swift", "dart", "scala",
                                        "lua", "zig", NULL };   /* (not JavaScript, TypeScript: templates and regular expressions
                                        * their lexer does not always see; not CSS: quotes in selectors; each made a bracket wrong
                                        * on right code, test_lint's gate with YCODE_LINT_GATE=all) */

bool yc_lint_reliable(const yc_language *lang) {
    if (!lang || !lang->id) return false;
    for (int i = 0; RELIABLE[i]; i++) if (!strcmp(RELIABLE[i], lang->id)) return true;
    return false;
}

typedef yc_lint_sink sink;
#define add yc_lint_add

void yc_lint_add(sink *s, uint32_t line, uint32_t col, uint32_t len, int level, int rule, const char *arg, size_t alen) {
    if (s->n >= s->cap) return;
    yc_problem *p = &s->out[s->n++];
    memset(p, 0, sizeof *p);
    p->line = line;
    p->col = col;
    p->len = len;
    p->level = (uint8_t)level;
    p->rule = (uint8_t)rule;
    if (arg) {
        if (alen >= sizeof p->arg) {   /* cut, not inside a character */
            alen = sizeof p->arg - 1;
            while (alen && ((unsigned char)arg[alen] & 0xC0) == 0x80) alen--;
        }
        memcpy(p->arg, arg, alen);
        p->arg[alen] = 0;
    }
}

typedef struct { char c; uint32_t line, col; } open_br;

typedef struct {
    open_br st[STACK_MAX];
    int n;
} br_stack;

typedef struct {
    br_stack at_if;     /* the stack as it was at #if: each branch starts from it */
    br_stack first_end; /* the first branch's stack at its end */
    bool have_end;
} pp_level;

static int tok_cmp(const void *a, const void *b) {
    const yc_token *x = a, *y = b;
    return x->start < y->start ? -1 : x->start > y->start;
}

static bool same_stack(const br_stack *a, const br_stack *b) {
    if (a->n != b->n) return false;
    for (int i = 0; i < a->n; i++) if (a->st[i].c != b->st[i].c) return false;
    return true;
}

/* a C preprocessor line's directive: 1 if/ifdef/ifndef, 2 elif/else, 3 endif, 0 none */
static int directive(const char *line, size_t n) {
    size_t i = 0;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) i++;
    if (i >= n || line[i] != '#') return 0;
    i++;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) i++;
    const char *w = line + i;
    size_t k = 0;
    while (i + k < n && line[i + k] >= 'a' && line[i + k] <= 'z') k++;
    if ((k == 2 && !strncmp(w, "if", 2)) || (k == 5 && !strncmp(w, "ifdef", 5)) || (k == 6 && !strncmp(w, "ifndef", 6))) return 1;
    if ((k == 4 && (!strncmp(w, "elif", 4) || !strncmp(w, "else", 4))) || (k == 7 && (!strncmp(w, "elifdef", 7))) || (k == 8 && !strncmp(w, "elifndef", 8))) return 2;
    if (k == 5 && !strncmp(w, "endif", 5)) return 3;
    return 0;
}

static bool is_pp_lang(const yc_language *l) { return l && l->id && (!strcmp(l->id, "c") || !strcmp(l->id, "cpp") || !strcmp(l->id, "objc")); }

/* the lexer's rules: brackets and what is open at the end */
static void code_rules(const char *text, size_t n, const yc_language *lang, sink *s) {
    uint32_t *chars = malloc(sizeof *chars * (YC_SYN_MAX_LINE_CHARS + 2)), *offs = malloc(sizeof *offs * (YC_SYN_MAX_LINE_CHARS + 3));
    yc_token *toks = malloc(sizeof *toks * TOKS_MAX);
    br_stack *stack = calloc(1, sizeof *stack);
    pp_level *pp = calloc(PP_MAX, sizeof *pp);
    if (!chars || !offs || !toks || !stack || !pp) abort();   /* small: fatal when it fails */
    bool brackets = true, open_known = true, pp_on = is_pp_lang(lang);
    int npp = 0;
    yc_line_state st = { 0, 0, 0 };
    uint32_t open_line = 0;   /* where the state last left normal */
    uint32_t line = 0;
    for (size_t at = 0; at <= n && (brackets || open_known); line++) {
        const char *ls = text + at;
        const char *nl = at < n ? memchr(ls, '\n', n - at) : NULL;
        size_t len = nl ? (size_t)(nl - ls) : n - at;
        size_t ll = len && ls[len - 1] == '\r' ? len - 1 : len;
        bool was_normal = st.tag == YC_LS_NORMAL;
        if (pp_on && was_normal && brackets) {
            int d = directive(ls, ll);
            if (d == 1) {
                if (npp == PP_MAX) brackets = false;
                else { pp[npp].at_if = *stack; pp[npp].have_end = false; npp++; }
            } else if (d == 2 && npp) {
                pp_level *p = &pp[npp - 1];
                if (!p->have_end) { p->first_end = *stack; p->have_end = true; }
                else if (!same_stack(&p->first_end, stack)) brackets = false;   /* branches that disagree */
                *stack = p->at_if;
            } else if (d == 3 && npp) {
                pp_level *p = &pp[npp - 1];
                if (p->have_end && !same_stack(&p->first_end, stack)) brackets = false;
                npp--;
            }
        }
        size_t nc = yc_syn_decode(ls, ll, chars, offs, YC_SYN_MAX_LINE_CHARS + 1);
        if (nc > YC_SYN_MAX_LINE_CHARS) { brackets = open_known = false; break; }   /* past what the lexer reads */
        size_t ntok = 0;
        yc_line_state next = yc_syn_line(lang, chars, nc, st, toks, TOKS_MAX, &ntok);
        if (ntok == TOKS_MAX) brackets = false;   /* a line of more tokens than kept: not known */
        yc_qsort(toks, ntok, sizeof *toks, tok_cmp);   /* (the lexer's order is not always the line's) */
        size_t k = 0;
        for (size_t c = 0; c < nc && brackets; c++) {
            while (k < ntok && toks[k].end <= c) k++;
            bool masked = k < ntok && toks[k].start <= c &&
                          (toks[k].kind == YC_TOK_STRING || toks[k].kind == YC_TOK_ESCAPE || toks[k].kind == YC_TOK_COMMENT);
            if (masked) continue;
            uint32_t ch = chars[c];
            if (ch == '(' || ch == '[' || ch == '{') {
                if (stack->n == STACK_MAX) { brackets = false; break; }
                stack->st[stack->n++] = (open_br){ (char)ch, line, offs[c] };
            } else if (ch == ')' || ch == ']' || ch == '}') {
                char want = ch == ')' ? '(' : ch == ']' ? '[' : '{';
                if (!stack->n || stack->st[stack->n - 1].c != want) {
                    if (npp) { brackets = false; break; }   /* inside a preprocessor branch: not judged */
                    char a[2] = { (char)ch, 0 };
                    add(s, line, offs[c], 1, YC_PROB_ERROR, YC_RULE_BRACKET, a, 1);
                    brackets = false;
                    break;
                }
                stack->n--;
            }
        }
        if (was_normal && next.tag != YC_LS_NORMAL) open_line = line;
        st = next;
        if (!nl) break;
        at += len + 1;
    }
    if (brackets && stack->n && !npp) {   /* opened, never closed: the innermost one */
        open_br *o = &stack->st[stack->n - 1];
        char a[2] = { o->c, 0 };
        add(s, o->line, o->col, 1, YC_PROB_ERROR, YC_RULE_BRACKET, a, 1);
    }
    if (open_known && st.tag != YC_LS_NORMAL && st.tag != YC_LS_EMBEDDED)
        add(s, open_line, 0, 0, YC_PROB_ERROR, YC_RULE_UNCLOSED, NULL, 0);
    free(chars);
    free(offs);
    free(toks);
    free(stack);
    free(pp);
}

/* <<<<<<<, =======, >>>>>>> at a line's start, in that order: a merge left in the file (one problem a group) */
static bool marker(const char *ls, size_t len, char c) {
    if (len < 7) return false;
    for (int i = 0; i < 7; i++) if (ls[i] != c) return false;
    return len == 7 || ls[7] == ' ' || ls[7] == '\r' || (c == '=' && ls[7] == '\n');
}

static void conflict_rule(const char *text, size_t n, sink *s) {
    int phase = 0;
    uint32_t start = 0, line = 0;
    for (size_t at = 0; at < n; line++) {
        const char *ls = text + at;
        const char *nl = memchr(ls, '\n', n - at);
        size_t len = nl ? (size_t)(nl - ls) : n - at;
        if (marker(ls, len, '<')) { phase = 1; start = line; }
        else if (phase == 1 && marker(ls, len, '=') && (len == 7 || ls[7] == '\r')) phase = 2;
        else if (phase == 2 && marker(ls, len, '>')) { add(s, start, 0, 7, YC_PROB_ERROR, YC_RULE_CONFLICT, NULL, 0); phase = 0; }
        if (!nl) break;
        at += len + 1;
    }
}

/* JSON: yyjson's error and its place. Comments and trailing commas allowed in every .json: many tools read their
 * .json files so (tsconfig, oxlint, VS Code), and an error there would be wrong (name kept for when it matters) */
static void json_rule(const char *text, size_t n, const char *name, sink *s) {
    (void)name;
    yyjson_read_err err;
    yyjson_read_flag f = YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS;
    yyjson_doc *d = yyjson_read_opts((char *)text, n, f, NULL, &err);
    if (d) { yyjson_doc_free(d); return; }
    size_t pos = err.pos < n ? err.pos : n;
    uint32_t line = 0;
    size_t ls = 0;
    for (size_t i = 0; i < pos; i++) if (text[i] == '\n') { line++; ls = i + 1; }
    const char *msg = err.msg ? err.msg : "";
    add(s, line, (uint32_t)(pos - ls), 1, YC_PROB_ERROR, YC_RULE_JSON, msg, strlen(msg));
}

/* TODO and FIXME in a comment: the word and what follows on its line (information) */
static void todo_rule(const char *text, size_t n, const yc_language *lang, sink *s) {
    uint32_t *chars = malloc(sizeof *chars * (YC_SYN_MAX_LINE_CHARS + 2)), *offs = malloc(sizeof *offs * (YC_SYN_MAX_LINE_CHARS + 3));
    yc_token *toks = malloc(sizeof *toks * TOKS_MAX);
    if (!chars || !offs || !toks) abort();
    yc_line_state st = { 0, 0, 0 };
    uint32_t line = 0;
    for (size_t at = 0; at < n; line++) {
        const char *ls = text + at;
        const char *nl = memchr(ls, '\n', n - at);
        size_t len = nl ? (size_t)(nl - ls) : n - at;
        size_t nc = yc_syn_decode(ls, len, chars, offs, YC_SYN_MAX_LINE_CHARS + 1);
        if (nc <= YC_SYN_MAX_LINE_CHARS) {
            size_t ntok = 0;
            st = yc_syn_line(lang, chars, nc, st, toks, TOKS_MAX, &ntok);
            for (size_t k = 0; k < ntok; k++) {
                if (toks[k].kind != YC_TOK_COMMENT) continue;
                size_t b0 = offs[toks[k].start], b1 = offs[toks[k].end];
                for (size_t b = b0; b + 4 <= b1; b++) {
                    size_t wl = !strncmp(ls + b, "TODO", 4) ? 4 : b + 5 <= b1 && !strncmp(ls + b, "FIXME", 5) ? 5 : 0;
                    if (!wl) continue;
                    bool word = (b == b0 || !((ls[b - 1] | 32) >= 'a' && (ls[b - 1] | 32) <= 'z')) &&
                                (b + wl >= b1 || !((ls[b + wl] | 32) >= 'a' && (ls[b + wl] | 32) <= 'z'));
                    if (!word) continue;
                    size_t e = b1;
                    while (e > b && (ls[e - 1] == ' ' || ls[e - 1] == '\r' || ls[e - 1] == '/' || ls[e - 1] == '*')) e--;   /* a closing marker off */
                    add(s, line, (uint32_t)b, (uint32_t)wl, YC_PROB_INFO, YC_RULE_TODO, ls + b, e - b);
                    break;
                }
            }
        }
        if (!nl) break;
        at += len + 1;
    }
    free(chars);
    free(offs);
    free(toks);
}

unsigned char *yc_lint_classes(const char *text, size_t n, const yc_language *lang) {
    unsigned char *cls = calloc(n + 1, 1);
    uint32_t *chars = malloc(sizeof *chars * (YC_SYN_MAX_LINE_CHARS + 2)), *offs = malloc(sizeof *offs * (YC_SYN_MAX_LINE_CHARS + 3));
    yc_token *toks = malloc(sizeof *toks * TOKS_MAX);
    if (!cls || !chars || !offs || !toks) abort();
    yc_line_state st = { 0, 0, 0 };
    for (size_t at = 0; at < n;) {
        const char *ls = text + at;
        const char *nl = memchr(ls, '\n', n - at);
        size_t len = nl ? (size_t)(nl - ls) : n - at;
        size_t nc = yc_syn_decode(ls, len, chars, offs, YC_SYN_MAX_LINE_CHARS + 1);
        if (nc > YC_SYN_MAX_LINE_CHARS) memset(cls + at, YC_LC_COMMENT, len);   /* past what the lexer reads: not judged */
        else {
            size_t ntok = 0;
            st = yc_syn_line(lang, chars, nc, st, toks, TOKS_MAX, &ntok);
            for (size_t k = 0; k < ntok; k++) {
                int c = toks[k].kind == YC_TOK_COMMENT ? YC_LC_COMMENT : toks[k].kind == YC_TOK_STRING || toks[k].kind == YC_TOK_ESCAPE ? YC_LC_STRING : -1;
                if (c < 0 || toks[k].end > nc) continue;
                size_t b0 = offs[toks[k].start], b1 = offs[toks[k].end];
                if (b1 > len) b1 = len;
                for (size_t b = b0; b < b1; b++) if (cls[at + b] != YC_LC_COMMENT) cls[at + b] = (unsigned char)c;
            }
        }
        if (!nl) break;
        at += len + 1;
    }
    free(chars);
    free(offs);
    free(toks);
    return cls;
}

static bool has_conflict(const sink *s) { for (int i = 0; i < s->n; i++) if (s->out[i].rule == YC_RULE_CONFLICT) return true; return false; }

int yc_lint(const char *text, size_t n, const yc_language *lang, const char *name, yc_problem *out, int cap) {
    return yc_lint_ex(text, n, lang, name, out, cap, 0);
}

int yc_lint_ex(const char *text, size_t n, const yc_language *lang, const char *name, yc_problem *out, int cap, unsigned flags) {
    if (!text || n > YC_LINT_MAX_BYTES || cap <= 0) return 0;
    sink s = { out, cap, 0 };
    conflict_rule(text, n, &s);
    size_t nl = name ? strlen(name) : 0;   /* a .json file (not .ndjson, .jsonl: a document a line) */
    bool json = lang && lang->id && !strcmp(lang->id, "json") &&
                (!name || (nl >= 5 && !strcmp(name + nl - 5, ".json") && !(nl >= 7 && !strcmp(name + nl - 7, ".ndjson"))) ||
                 (nl >= 6 && !strcmp(name + nl - 6, ".jsonc")));
    if (json && n) json_rule(text, n, name, &s);
    else if (yc_lint_reliable(lang) && !s.n) code_rules(text, n, lang, &s);   /* a merge left in: its brackets do not tell */
    if (lang && !has_conflict(&s)) {   /* (a merge left in: the file is two files at once) */
        yc_lint_config_rules(text, n, lang, &s);
        yc_lint_md_anchors(text, n, lang, &s);
        yc_lint_code_rules(text, n, lang, flags, &s);
    }
    if (lang) todo_rule(text, n, lang, &s);
    return s.n;
}
