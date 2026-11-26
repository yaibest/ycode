/* Regular expressions with capture groups (rx.h): the pattern is parsed to a
 * tree, compiled to a small program and run as a Pike VM (Russ Cox, "Regular
 * Expression Matching: the Virtual Machine Approach"): every thread steps
 * over the subject together, each carrying its group positions, in priority
 * order, so the first to match is the leftmost-first match and nothing ever
 * backtracks. */
#include "text/rx.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RX_MAX_PATTERN 16384   /* go to definition joins Winc's forms into one */
#define RX_MAX_PROG 200000
#define RX_MAX_DEPTH 64
#define RX_MAX_REPEAT 100

/* ---- the tree ---- */

enum { N_EMPTY, N_CHAR, N_CLASS, N_ANY, N_BOL, N_EOL, N_WORDB, N_NWORDB, N_CAT, N_ALT, N_GROUP, N_REP };

typedef struct { uint8_t bits[32]; } rx_set;

typedef struct rx_node {
    int kind;
    int c;                       /* N_CHAR */
    int set;                     /* N_CLASS: index in sets */
    int group;                   /* N_GROUP: the number, -1 not capturing */
    int min, max;                /* N_REP: max -1 unbounded */
    bool lazy;
    struct rx_node **kids;       /* N_CAT, N_ALT; N_GROUP and N_REP: kids[0] */
    int nkids, capkids;
} rx_node;

enum { I_CHAR, I_CLASS, I_ANY, I_SPLIT, I_JMP, I_SAVE, I_BOL, I_EOL, I_WORDB, I_NWORDB, I_MATCH };

typedef struct { uint8_t op, c; int x, y; } rx_inst;   /* I_SPLIT: x first; I_CLASS: x the set; I_SAVE: x the slot */

struct yc_rx {
    rx_inst *prog;
    int n, cap;
    rx_set *sets;
    int nsets, capsets;
    int groups;                  /* the whole match included */
    char names[YC_RX_GROUPS][32];
};

typedef struct {
    yc_rx *rx;
    const char *p, *end;
    bool fold, bad;
    int depth;
    rx_node **all;               /* every node, freed together */
    int nall, capall;
} rx_parse;

static void set_bit(rx_set *k, int c) { k->bits[c >> 3] |= (uint8_t)(1 << (c & 7)); }
static bool has_bit(const rx_set *k, int c) { return (k->bits[c >> 3] >> (c & 7)) & 1; }

static bool is_word(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80; }

static rx_node *node(rx_parse *P, int kind) {
    rx_node *n = calloc(1, sizeof *n);
    n->kind = kind;
    n->group = -1;
    if (P->nall == P->capall) { P->capall = P->capall ? P->capall * 2 : 32; P->all = realloc(P->all, sizeof *P->all * (size_t)P->capall); }
    P->all[P->nall++] = n;
    return n;
}

static void add_kid(rx_node *n, rx_node *k) {
    if (n->nkids == n->capkids) { n->capkids = n->capkids ? n->capkids * 2 : 4; n->kids = realloc(n->kids, sizeof *n->kids * (size_t)n->capkids); }
    n->kids[n->nkids++] = k;
}

static int new_set(yc_rx *rx) {
    if (rx->nsets == rx->capsets) { rx->capsets = rx->capsets ? rx->capsets * 2 : 8; rx->sets = realloc(rx->sets, sizeof *rx->sets * (size_t)rx->capsets); }
    memset(&rx->sets[rx->nsets], 0, sizeof *rx->sets);
    return rx->nsets++;
}

/* \d \w \s and their capitals into k; false when e names none */
static bool named_set(rx_set *k, int e) {
    rx_set t;
    memset(&t, 0, sizeof t);
    switch (e | 0x20) {
    case 'd': for (int c = '0'; c <= '9'; c++) set_bit(&t, c); break;
    case 'w': for (int c = 0; c < 256; c++) if (is_word(c)) set_bit(&t, c); break;
    case 's': set_bit(&t, ' '); set_bit(&t, '\t'); set_bit(&t, '\n'); set_bit(&t, '\r'); set_bit(&t, '\f'); set_bit(&t, '\v'); break;
    default: return false;
    }
    bool neg = e >= 'A' && e <= 'Z';
    for (int i = 0; i < 32; i++) k->bits[i] |= neg ? (uint8_t)~t.bits[i] : t.bits[i];
    return true;
}

static int escaped_char(int e) {
    switch (e) {
    case 't': return '\t';
    case 'n': return '\n';
    case 'r': return '\r';
    case 'f': return '\f';
    case 'v': return '\v';
    case '0': return 0;
    default: return e;
    }
}

static bool more(rx_parse *P) { return P->p < P->end; }

/* one item of a class: a byte (*c) or a named set merged into k; false at the end */
static bool class_item(rx_parse *P, rx_set *k, int *c, bool *named) {
    if (!more(P)) { P->bad = true; return false; }
    *named = false;
    int ch = (unsigned char)*P->p++;
    if (ch == '\\') {
        if (!more(P)) { P->bad = true; return false; }
        int e = (unsigned char)*P->p++;
        if (named_set(k, e)) { *named = true; return true; }
        ch = escaped_char(e);
    }
    *c = ch;
    return true;
}

/* [...] after the [ : items, ranges, \d \w \s, a leading ^, and "--" then what is taken away */
static int parse_class(rx_parse *P) {
    rx_set set, minus;
    memset(&set, 0, sizeof set);
    memset(&minus, 0, sizeof minus);
    bool neg = false, subtract = false;
    if (more(P) && *P->p == '^') { neg = true; P->p++; }
    bool first = true;
    while (more(P) && (*P->p != ']' || first)) {
        first = false;
        if (P->p + 1 < P->end && P->p[0] == '-' && P->p[1] == '-' && !subtract) { P->p += 2; subtract = true; continue; }
        rx_set *into = subtract ? &minus : &set;
        int a = 0;
        bool named;
        if (!class_item(P, into, &a, &named)) break;
        if (named) continue;
        if (P->p + 1 < P->end && P->p[0] == '-' && P->p[1] != ']' && P->p[1] != '-') {
            P->p++;
            int b = 0;
            bool nb;
            if (!class_item(P, into, &b, &nb) || nb || b < a) { P->bad = true; break; }
            for (int c = a; c <= b; c++) set_bit(into, c);
        } else set_bit(into, a);
    }
    if (!more(P)) { P->bad = true; return -1; }
    P->p++;   /* the ] */
    int k = new_set(P->rx);
    rx_set *out = &P->rx->sets[k];
    for (int i = 0; i < 32; i++) {
        uint8_t b = (uint8_t)(set.bits[i] & ~minus.bits[i]);
        out->bits[i] = neg ? (uint8_t)~b : b;
    }
    if (P->fold)
        for (int c = 'a'; c <= 'z'; c++)
            if (has_bit(out, c) || has_bit(out, c - 32)) { set_bit(out, c); set_bit(out, c - 32); }
    return k;
}

static rx_node *parse_alt(rx_parse *P);

static rx_node *char_node(rx_parse *P, int c) {
    if (P->fold && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
        rx_node *n = node(P, N_CLASS);
        n->set = new_set(P->rx);
        set_bit(&P->rx->sets[n->set], c | 0x20);
        set_bit(&P->rx->sets[n->set], c & ~0x20);
        return n;
    }
    rx_node *n = node(P, N_CHAR);
    n->c = c;
    return n;
}

/* one atom; NULL at the end of a sequence */
static rx_node *parse_atom(rx_parse *P) {
    if (!more(P)) return NULL;
    int c = (unsigned char)*P->p;
    if (c == '|' || c == ')') return NULL;
    P->p++;
    switch (c) {
    case '(': {
        rx_node *g = node(P, N_GROUP);
        bool was_fold = P->fold;
        if (P->p + 1 < P->end && P->p[0] == '?' && P->p[1] == ':') P->p += 2;
        else if (P->p + 2 < P->end && P->p[0] == '?' && P->p[1] == 'i' && P->p[2] == ':') { P->p += 3; P->fold = true; }   /* (?i:...): folded inside */
        else if (P->p + 2 < P->end && P->p[0] == '?' && P->p[1] == 'P' && P->p[2] == '<') {
            P->p += 3;
            const char *name = P->p;
            while (more(P) && *P->p != '>') P->p++;
            if (!more(P) || P->rx->groups >= YC_RX_GROUPS) { P->bad = true; return NULL; }
            size_t len = (size_t)(P->p - name);
            if (len >= sizeof P->rx->names[0]) len = sizeof P->rx->names[0] - 1;
            memcpy(P->rx->names[P->rx->groups], name, len);
            P->rx->names[P->rx->groups][len] = 0;
            P->p++;
            g->group = P->rx->groups++;
        } else if (more(P) && *P->p == '?') { P->bad = true; return NULL; }   /* (?=, (?!, ...: not supported */
        else {
            if (P->rx->groups >= YC_RX_GROUPS) { P->bad = true; return NULL; }
            g->group = P->rx->groups++;
        }
        if (++P->depth > RX_MAX_DEPTH) { P->bad = true; return NULL; }
        add_kid(g, parse_alt(P));
        P->depth--;
        P->fold = was_fold;
        if (P->bad || !more(P) || *P->p != ')') { P->bad = true; return NULL; }
        P->p++;
        return g;
    }
    case '[': {
        rx_node *n = node(P, N_CLASS);
        n->set = parse_class(P);
        return P->bad ? NULL : n;
    }
    case '.': return node(P, N_ANY);
    case '^': return node(P, N_BOL);
    case '$': return node(P, N_EOL);
    case '\\': {
        if (!more(P)) { P->bad = true; return NULL; }
        int e = (unsigned char)*P->p++;
        if (e == 'b') return node(P, N_WORDB);
        if (e == 'B') return node(P, N_NWORDB);
        rx_set t;
        memset(&t, 0, sizeof t);
        if (named_set(&t, e)) {
            rx_node *n = node(P, N_CLASS);
            n->set = new_set(P->rx);
            P->rx->sets[n->set] = t;
            return n;
        }
        return char_node(P, escaped_char(e));
    }
    default: return char_node(P, c);
    }
}

/* {m}, {m,}, {m,n}; false (and p unmoved) when what follows is not one */
static bool parse_count(rx_parse *P, int *min, int *max) {
    const char *q = P->p + 1;
    int a = 0, b, digits = 0;
    while (q < P->end && *q >= '0' && *q <= '9' && digits < 4) a = a * 10 + (*q++ - '0'), digits++;
    if (!digits) return false;
    b = a;
    if (q < P->end && *q == ',') {
        q++;
        b = -1;
        int d2 = 0, v = 0;
        while (q < P->end && *q >= '0' && *q <= '9' && d2 < 4) v = v * 10 + (*q++ - '0'), d2++;
        if (d2) b = v;
    }
    if (q >= P->end || *q != '}') return false;
    if (a > RX_MAX_REPEAT || (b >= 0 && (b > RX_MAX_REPEAT || b < a))) { P->bad = true; return false; }
    *min = a;
    *max = b;
    P->p = q + 1;
    return true;
}

static rx_node *parse_seq(rx_parse *P) {
    rx_node *cat = node(P, N_CAT);
    for (;;) {
        rx_node *a = parse_atom(P);
        if (!a || P->bad) break;
        for (;;) {   /* quantifiers, as many as follow */
            if (!more(P)) break;
            int q = (unsigned char)*P->p, min, max;
            if (q == '*') { min = 0; max = -1; P->p++; }
            else if (q == '+') { min = 1; max = -1; P->p++; }
            else if (q == '?') { min = 0; max = 1; P->p++; }
            else if (q == '{' && parse_count(P, &min, &max)) {}
            else break;
            if (P->bad) return cat;
            rx_node *r = node(P, N_REP);
            r->min = min;
            r->max = max;
            if (more(P) && *P->p == '?') { r->lazy = true; P->p++; }
            add_kid(r, a);
            a = r;
        }
        add_kid(cat, a);
    }
    return cat;
}

static rx_node *parse_alt(rx_parse *P) {
    rx_node *first = parse_seq(P);
    if (P->bad || !more(P) || *P->p != '|') return first;
    rx_node *alt = node(P, N_ALT);
    add_kid(alt, first);
    while (!P->bad && more(P) && *P->p == '|') {
        P->p++;
        add_kid(alt, parse_seq(P));
    }
    return alt;
}

/* ---- the program ---- */

static int emit(yc_rx *rx, int op, int c, int x, int y) {
    if (rx->n >= RX_MAX_PROG) return -1;
    if (rx->n == rx->cap) { rx->cap = rx->cap ? rx->cap * 2 : 64; rx->prog = realloc(rx->prog, sizeof *rx->prog * (size_t)rx->cap); }
    rx->prog[rx->n] = (rx_inst){ (uint8_t)op, (uint8_t)c, x, y };
    return rx->n++;
}

static bool compile(yc_rx *rx, const rx_node *n) {
    switch (n->kind) {
    case N_EMPTY: return true;
    case N_CHAR: return emit(rx, I_CHAR, n->c, 0, 0) >= 0;
    case N_CLASS: return emit(rx, I_CLASS, 0, n->set, 0) >= 0;
    case N_ANY: return emit(rx, I_ANY, 0, 0, 0) >= 0;
    case N_BOL: return emit(rx, I_BOL, 0, 0, 0) >= 0;
    case N_EOL: return emit(rx, I_EOL, 0, 0, 0) >= 0;
    case N_WORDB: return emit(rx, I_WORDB, 0, 0, 0) >= 0;
    case N_NWORDB: return emit(rx, I_NWORDB, 0, 0, 0) >= 0;
    case N_CAT:
        for (int i = 0; i < n->nkids; i++) if (!compile(rx, n->kids[i])) return false;
        return true;
    case N_ALT: {   /* split L1, next; L1: a; jmp end; next: split L2, ...; the last one plain */
        int jumps[256], nj = 0;
        for (int i = 0; i < n->nkids; i++) {
            int split = -1;
            if (i + 1 < n->nkids) { split = emit(rx, I_SPLIT, 0, 0, 0); if (split < 0) return false; rx->prog[split].x = rx->n; }
            if (!compile(rx, n->kids[i])) return false;
            if (i + 1 < n->nkids) {
                int j = emit(rx, I_JMP, 0, 0, 0);
                if (j < 0 || nj >= 256) return false;
                jumps[nj++] = j;
                rx->prog[split].y = rx->n;
            }
        }
        for (int i = 0; i < nj; i++) rx->prog[jumps[i]].x = rx->n;
        return true;
    }
    case N_GROUP:
        if (n->group >= 0 && emit(rx, I_SAVE, 0, 2 * n->group, 0) < 0) return false;
        if (!compile(rx, n->kids[0])) return false;
        return n->group < 0 || emit(rx, I_SAVE, 0, 2 * n->group + 1, 0) >= 0;
    case N_REP: {
        for (int i = 0; i < n->min; i++) if (!compile(rx, n->kids[0])) return false;
        if (n->max < 0) {   /* L: split body, out (lazy: out, body); body; jmp L; out: */
            int split = emit(rx, I_SPLIT, 0, 0, 0);
            if (split < 0) return false;
            int body = rx->n;
            if (!compile(rx, n->kids[0]) || emit(rx, I_JMP, 0, split, 0) < 0) return false;
            int out = rx->n;
            rx->prog[split].x = n->lazy ? out : body;
            rx->prog[split].y = n->lazy ? body : out;
            return true;
        }
        int splits[RX_MAX_REPEAT], ns = 0;
        for (int i = n->min; i < n->max; i++) {   /* each optional copy: split body, out */
            int split = emit(rx, I_SPLIT, 0, 0, 0);
            if (split < 0) return false;
            splits[ns++] = split;
            int body = rx->n;
            if (!compile(rx, n->kids[0])) return false;
            rx->prog[split].x = body;   /* the other branch set when out is known */
        }
        for (int i = 0; i < ns; i++) {
            int body = rx->prog[splits[i]].x;
            rx->prog[splits[i]].x = n->lazy ? rx->n : body;
            rx->prog[splits[i]].y = n->lazy ? body : rx->n;
        }
        return true;
    }
    }
    return false;
}

yc_rx *yc_rx_new(const char *pattern) {
    if (!pattern) return NULL;
    size_t len = strlen(pattern);
    if (len > RX_MAX_PATTERN) return NULL;
    yc_rx *rx = calloc(1, sizeof *rx);
    rx->groups = 1;
    rx_parse P = { rx, pattern, pattern + len, false, false, 0, NULL, 0, 0 };
    if (len >= 4 && !strncmp(pattern, "(?i)", 4)) { P.fold = true; P.p += 4; }
    rx_node *root = parse_alt(&P);
    if (!P.bad && more(&P)) P.bad = true;   /* an unmatched ) */
    bool ok = !P.bad && emit(rx, I_SAVE, 0, 0, 0) >= 0 && compile(rx, root) && emit(rx, I_SAVE, 0, 1, 0) >= 0 && emit(rx, I_MATCH, 0, 0, 0) >= 0;
    for (int i = 0; i < P.nall; i++) { free(P.all[i]->kids); free(P.all[i]); }
    free(P.all);
    if (!ok) { yc_rx_free(rx); return NULL; }
    return rx;
}

void yc_rx_free(yc_rx *rx) {
    if (!rx) return;
    free(rx->prog);
    free(rx->sets);
    free(rx);
}

int yc_rx_groups(const yc_rx *rx) { return rx ? rx->groups : 0; }

int yc_rx_group(const yc_rx *rx, const char *name) {
    if (!rx || !name) return -1;
    for (int g = 1; g < rx->groups; g++) if (!strcmp(rx->names[g], name)) return g;
    return -1;
}

/* ---- the VM ---- */

typedef struct {
    int *pc;
    long *caps;          /* nslots per thread */
    int n;
} rx_list;

typedef struct {
    const yc_rx *rx;
    const unsigned char *s;
    size_t n;
    int nslots;
    unsigned *mark;
    unsigned gen;
    int *stack_pc;       /* the threads still to follow: pc, and their slots */
    long *stack_caps;
} rx_vm;

static bool assert_ok(const rx_vm *v, int op, size_t at) {
    bool before = at > 0 && is_word(v->s[at - 1]), after = at < v->n && is_word(v->s[at]);
    switch (op) {
    case I_BOL: return at == 0;
    case I_EOL: return at == v->n;
    case I_WORDB: return before != after;
    case I_NWORDB: return before == after;
    default: return true;
    }
}

/* the thread at pc (slots caps) and every thread it leads to without consuming, in priority order */
static void add(rx_vm *v, rx_list *l, int pc0, const long *caps0, size_t at) {
    int sp = 0, ns = v->nslots;
    v->stack_pc[sp] = pc0;
    memcpy(v->stack_caps, caps0, sizeof(long) * (size_t)ns);
    sp++;
    while (sp > 0) {
        sp--;
        int pc = v->stack_pc[sp];
        long *caps = v->stack_caps + (size_t)sp * (size_t)ns;
        for (;;) {
            if (v->mark[pc] == v->gen) break;
            v->mark[pc] = v->gen;
            const rx_inst *in = &v->rx->prog[pc];
            if (in->op == I_JMP) { pc = in->x; continue; }
            if (in->op == I_SPLIT) {   /* x now, y after everything x leads to */
                v->stack_pc[sp] = in->y;
                memcpy(v->stack_caps + (size_t)sp * (size_t)ns, caps, sizeof(long) * (size_t)ns);
                long *mine = v->stack_caps + (size_t)(sp + 1) * (size_t)ns;
                memcpy(mine, caps, sizeof(long) * (size_t)ns);
                sp++;
                caps = mine;   /* the slot above: this thread's own while it runs */
                pc = in->x;
                continue;
            }
            if (in->op == I_SAVE) { if (in->x < ns) caps[in->x] = (long)at; pc++; continue; }
            if (in->op == I_BOL || in->op == I_EOL || in->op == I_WORDB || in->op == I_NWORDB) {
                if (!assert_ok(v, in->op, at)) break;
                pc++;
                continue;
            }
            /* a step that consumes, or the match: a thread of the list */
            l->pc[l->n] = pc;
            memcpy(l->caps + (size_t)l->n * (size_t)ns, caps, sizeof(long) * (size_t)ns);
            l->n++;
            break;
        }
    }
}

bool yc_rx_find(const yc_rx *rx, const char *s, size_t n, size_t from, yc_rx_match *m) {
    if (!rx || from > n) return false;
    int prog = rx->n, ns = 2 * rx->groups;
    rx_vm v = { rx, (const unsigned char *)s, n, ns, calloc((size_t)prog, sizeof(unsigned)), 0, NULL, NULL };
    v.stack_pc = malloc(sizeof(int) * (size_t)(prog + 2));
    v.stack_caps = malloc(sizeof(long) * (size_t)(prog + 2) * (size_t)ns);
    rx_list cur = { malloc(sizeof(int) * (size_t)prog), malloc(sizeof(long) * (size_t)prog * (size_t)ns), 0 };
    rx_list next = { malloc(sizeof(int) * (size_t)prog), malloc(sizeof(long) * (size_t)prog * (size_t)ns), 0 };
    long *start = malloc(sizeof(long) * (size_t)ns), best[2 * YC_RX_GROUPS];
    for (int i = 0; i < ns; i++) start[i] = -1;
    bool matched = false;
    v.gen = 1;
    for (size_t at = from;; at++) {
        if (!matched) add(&v, &cur, 0, start, at);   /* a match may begin here, after every thread begun earlier */
        v.gen++;   /* the next position's list */
        if (!cur.n) {   /* nothing alive: done once matched or at the end, else on to the next position */
            if (matched || at >= n) break;
            continue;
        }
        next.n = 0;
        int c = at < n ? v.s[at] : -1;
        for (int i = 0; i < cur.n; i++) {
            const rx_inst *in = &rx->prog[cur.pc[i]];
            long *caps = cur.caps + (size_t)i * (size_t)ns;
            if (in->op == I_MATCH) {   /* the best so far; the threads after it rank lower */
                memcpy(best, caps, sizeof(long) * (size_t)ns);
                matched = true;
                break;
            }
            bool step = c >= 0 && ((in->op == I_CHAR && c == in->c) || (in->op == I_ANY && c != '\n') ||
                                   (in->op == I_CLASS && has_bit(&rx->sets[in->x], c)));
            if (step) add(&v, &next, cur.pc[i] + 1, caps, at + 1);
        }
        rx_list t = cur; cur = next; next = t;
        if (at >= n) {   /* the threads that reached the end: one more look for a match */
            for (int i = 0; i < cur.n; i++)
                if (rx->prog[cur.pc[i]].op == I_MATCH) { memcpy(best, cur.caps + (size_t)i * (size_t)ns, sizeof(long) * (size_t)ns); matched = true; break; }
            break;
        }
    }
    if (matched && m) {
        for (int g = 0; g < YC_RX_GROUPS; g++) {
            m->start[g] = g < rx->groups ? best[2 * g] : -1;
            m->end[g] = g < rx->groups ? best[2 * g + 1] : -1;
            if (m->start[g] < 0 || m->end[g] < 0) m->start[g] = m->end[g] = -1;
        }
    }
    free(v.mark);
    free(v.stack_pc);
    free(v.stack_caps);
    free(cur.pc); free(cur.caps);
    free(next.pc); free(next.caps);
    free(start);
    return matched;
}
