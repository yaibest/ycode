/* A pattern is compiled to a small program (Thompson's construction, as in
 * Russ Cox's "Regular Expression Matching: the Virtual Machine Approach")
 * and run on all positions at once, so a match never backtracks. */
#include "text/regex.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RE_MAX_PATTERN 512

enum { OP_CHAR, OP_ANY, OP_CLASS, OP_SPLIT, OP_JMP, OP_BOL, OP_EOL, OP_MATCH };

typedef struct {
    uint8_t op, c;
    int x, y;        /* OP_SPLIT: both; OP_JMP: x; OP_CLASS: x is the class */
} re_inst;

typedef struct { uint8_t bits[32]; } re_class;

struct yc_regex {
    re_inst *prog;
    int n, cap;
    re_class *classes;
    int nclasses, cap_classes;
};

typedef struct {
    yc_regex *re;
    const char *p;
    bool lua, bad;
    int depth;
} re_parse;

static int emit(yc_regex *re, int op, int c, int x, int y) {
    if (re->n == re->cap) {
        re->cap = re->cap ? re->cap * 2 : 32;
        re->prog = realloc(re->prog, sizeof *re->prog * (size_t)re->cap);
    }
    re->prog[re->n] = (re_inst){ (uint8_t)op, (uint8_t)c, x, y };
    return re->n++;
}

static int new_class(yc_regex *re) {
    if (re->nclasses == re->cap_classes) {
        re->cap_classes = re->cap_classes ? re->cap_classes * 2 : 8;
        re->classes = realloc(re->classes, sizeof *re->classes * (size_t)re->cap_classes);
    }
    memset(&re->classes[re->nclasses], 0, sizeof *re->classes);
    return re->nclasses++;
}

static void set_bit(re_class *k, int c) { k->bits[c >> 3] |= (uint8_t)(1 << (c & 7)); }
static bool has_bit(const re_class *k, int c) { return k->bits[c >> 3] & (1 << (c & 7)); }

/* \d \w \s and Lua's %a %d %l %u %s %w %x %p; false when e names no class */
static bool named_class(re_class *k, int e, bool lua) {
    int lower = e | 0x20;
    bool neg = e >= 'A' && e <= 'Z';
    re_class t;
    memset(&t, 0, sizeof t);
    switch (lower) {
    case 'd': for (int c = '0'; c <= '9'; c++) set_bit(&t, c); break;
    case 'w': for (int c = 0; c < 128; c++) if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c == '_' && !lua)) set_bit(&t, c); break;
    case 's': set_bit(&t, ' '); set_bit(&t, '\t'); set_bit(&t, '\n'); set_bit(&t, '\r'); set_bit(&t, '\f'); set_bit(&t, '\v'); break;
    case 'a': if (!lua) return false; for (int c = 0; c < 128; c++) if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) set_bit(&t, c); break;
    case 'l': if (!lua) return false; for (int c = 'a'; c <= 'z'; c++) set_bit(&t, c); break;
    case 'u': if (!lua) return false; for (int c = 'A'; c <= 'Z'; c++) set_bit(&t, c); break;
    case 'x': if (!lua) return false; for (int c = 0; c < 128; c++) if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) set_bit(&t, c); break;
    case 'p': if (!lua) return false; for (int c = 33; c < 127; c++) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) set_bit(&t, c); break;
    default: return false;
    }
    for (int i = 0; i < 32; i++) k->bits[i] |= neg ? (uint8_t)~t.bits[i] : t.bits[i];
    return true;
}

static int esc_char(re_parse *P) { return P->lua ? '%' : '\\'; }

/* [...] after the [ */
static int parse_class(re_parse *P) {
    yc_regex *re = P->re;
    int k = new_class(re);
    re_class set;
    memset(&set, 0, sizeof set);
    bool neg = *P->p == '^';
    if (neg) P->p++;
    bool first = true;
    while (*P->p && (*P->p != ']' || first)) {
        int c = (unsigned char)*P->p++;
        first = false;
        if (c == esc_char(P) && *P->p) {
            int e = (unsigned char)*P->p++;
            if (named_class(&set, e, P->lua)) continue;
            c = e;
        }
        if (*P->p == '-' && P->p[1] && P->p[1] != ']') {
            P->p++;
            int hi = (unsigned char)*P->p++;
            if (hi == esc_char(P) && *P->p) hi = (unsigned char)*P->p++;
            for (int x = c; x <= hi; x++) set_bit(&set, x);
            continue;
        }
        set_bit(&set, c);
    }
    if (*P->p != ']') { P->bad = true; return k; }
    P->p++;
    for (int i = 0; i < 32; i++) re->classes[k].bits[i] = neg ? (uint8_t)~set.bits[i] : set.bits[i];
    return k;
}

static void parse_alt(re_parse *P);

/* one atom; returns false at the end of a sequence */
static bool parse_atom(re_parse *P) {
    yc_regex *re = P->re;
    int c = (unsigned char)*P->p;
    if (!c || c == '|' || (c == ')' && !P->lua)) return false;
    P->p++;
    if (c == '(' && !P->lua) {
        if (P->p[0] == '?' && P->p[1] == ':') P->p += 2;   /* no captures, so (?:...) is (...) */
        if (++P->depth > 32) { P->bad = true; return false; }
        parse_alt(P);
        P->depth--;
        if (*P->p != ')') { P->bad = true; return false; }
        P->p++;
    } else if (c == '[') {
        emit(re, OP_CLASS, 0, parse_class(P), 0);
    } else if (c == '.') {
        emit(re, OP_ANY, 0, 0, 0);
    } else if (c == '^') {
        emit(re, OP_BOL, 0, 0, 0);
    } else if (c == '$' && (!*P->p || *P->p == '|' || *P->p == ')')) {
        emit(re, OP_EOL, 0, 0, 0);
    } else if (c == esc_char(P) && *P->p) {
        int e = (unsigned char)*P->p++;
        int k = new_class(re);
        if (named_class(&re->classes[k], e, P->lua)) emit(re, OP_CLASS, 0, k, 0);
        else { re->nclasses--; emit(re, OP_CHAR, e, 0, 0); }
    } else {
        emit(re, OP_CHAR, c, 0, 0);
    }
    return true;
}

/* moves the instructions from `from` on up by `by`, fixing their jumps */
static void shift(yc_regex *re, int from, int by) {
    for (int k = 0; k < by; k++) emit(re, OP_MATCH, 0, 0, 0);
    memmove(&re->prog[from + by], &re->prog[from], sizeof *re->prog * (size_t)(re->n - by - from));
    for (int i = from + by; i < re->n; i++)
        if (re->prog[i].op == OP_SPLIT || re->prog[i].op == OP_JMP) {
            if (re->prog[i].x >= from) re->prog[i].x += by;
            if (re->prog[i].op == OP_SPLIT && re->prog[i].y >= from) re->prog[i].y += by;
        }
}

static void parse_seq(re_parse *P) {
    yc_regex *re = P->re;
    for (;;) {
        int start = re->n;
        if (!parse_atom(P) || P->bad) return;
        int q = (unsigned char)*P->p;
        bool lua_lazy = P->lua && q == '-';
        if (q != '*' && q != '+' && q != '?' && !lua_lazy) continue;
        if (re->n == start) { P->p++; continue; }   /* an empty group: nothing to repeat, the quantifier is dropped */
        if (re->prog[start].op == OP_BOL || re->prog[start].op == OP_EOL) continue;   /* nothing to repeat */
        P->p++;
        if (q == '*' || lua_lazy) {          /* L1: split L2, L3; L2: atom; jmp L1; L3: */
            shift(re, start, 1);
            emit(re, OP_JMP, 0, start, 0);
            re->prog[start] = (re_inst){ OP_SPLIT, 0, start + 1, re->n };
        } else if (q == '+') {               /* L1: atom; split L1, L3; L3: */
            emit(re, OP_SPLIT, 0, start, re->n + 1);
        } else {                             /* split L1, L2; L1: atom; L2: */
            shift(re, start, 1);
            re->prog[start] = (re_inst){ OP_SPLIT, 0, start + 1, re->n };
        }
    }
}

static void parse_alt(re_parse *P) {
    yc_regex *re = P->re;
    int start = re->n;
    parse_seq(P);
    while (!P->bad && *P->p == '|' && !P->lua) {
        P->p++;
        /* split L1, L2; L1: left; jmp L3; L2: right; L3: */
        shift(re, start, 1);
        int jmp = emit(re, OP_JMP, 0, 0, 0);
        re->prog[start] = (re_inst){ OP_SPLIT, 0, start + 1, re->n };
        parse_seq(P);
        re->prog[jmp].x = re->n;
    }
}

yc_regex *yc_regex_new(const char *pattern, bool lua) {
    if (!pattern || strlen(pattern) > RE_MAX_PATTERN) return NULL;
    yc_regex *re = calloc(1, sizeof *re);
    re_parse P = { re, pattern, lua, false, 0 };
    parse_alt(&P);
    if (!P.bad && *P.p) P.bad = true;   /* an unmatched ) */
    if (P.bad) { yc_regex_free(re); return NULL; }
    emit(re, OP_MATCH, 0, 0, 0);
    return re;
}

void yc_regex_free(yc_regex *re) {
    if (!re) return;
    free(re->prog);
    free(re->classes);
    free(re);
}

/* ---- running ---- */

typedef struct { int *pc; int n; } re_list;

/* adds the thread at pc, following jumps and anchors; mark[pc] == gen means it is in l already */
static void add(const yc_regex *re, re_list *l, unsigned *mark, unsigned gen, int pc, size_t at, size_t n) {
    if (mark[pc] == gen) return;
    mark[pc] = gen;
    const re_inst *in = &re->prog[pc];
    switch (in->op) {
    case OP_JMP: add(re, l, mark, gen, in->x, at, n); return;
    case OP_SPLIT: add(re, l, mark, gen, in->x, at, n); add(re, l, mark, gen, in->y, at, n); return;
    case OP_BOL: if (at == 0) add(re, l, mark, gen, pc + 1, at, n); return;
    case OP_EOL: if (at == n) add(re, l, mark, gen, pc + 1, at, n); return;
    default: l->pc[l->n++] = pc; return;
    }
}

bool yc_regex_search(const yc_regex *re, const char *s, size_t n) {
    if (!re) return false;
    int *buf = malloc(sizeof(int) * (size_t)re->n * 2);
    unsigned *mark = calloc((size_t)re->n, sizeof *mark);
    unsigned gen = 1;
    re_list cur = { buf, 0 }, next = { buf + re->n, 0 };
    add(re, &cur, mark, gen, 0, 0, n);
    bool found = false;
    for (size_t at = 0; !found; at++) {
        for (int i = 0; i < cur.n && !found; i++) found = re->prog[cur.pc[i]].op == OP_MATCH;
        if (found || at >= n) break;
        int c = (unsigned char)s[at];
        next.n = 0;
        gen++;
        for (int i = 0; i < cur.n; i++) {
            const re_inst *in = &re->prog[cur.pc[i]];
            bool step = (in->op == OP_CHAR && c == in->c) || (in->op == OP_ANY && c != '\n') ||
                        (in->op == OP_CLASS && has_bit(&re->classes[in->x], c));
            if (step) add(re, &next, mark, gen, cur.pc[i] + 1, at + 1, n);
        }
        add(re, &next, mark, gen, 0, at + 1, n);   /* a match may start at the next byte too */
        re_list t = cur; cur = next; next = t;
    }
    free(buf);
    free(mark);
    return found;
}
