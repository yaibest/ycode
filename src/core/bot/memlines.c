/* A bot's MEMORY.md as lines (memlines.h; docs/design/bot/memory.md M1). Pure: no files, no clock (the date is the
 * caller's), no threads; fuzz_memlines, test_memlines. Bounded: YC_MEM_TEXT_MAX bytes and YC_MEM_FACTS_MAX facts are
 * read as facts, the rest kept as it is; pairing and lookups are linear in the facts (at most 2000 a side). */
#include "core/bot/memlines.h"
#include "base/util.h"
#include <yyjson.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifndef _MSC_VER
#ifdef _WIN32
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif
#endif

static const char *const KIND_WORDS[YC_MEM_KINDS] = { "", "Rule", "Prefers", "Decided", "Lesson", "Fact" };
#define MARK " \xc2\xb7 from: "   /* " · from: " */
#define MARK_LEN (sizeof MARK - 1)
#define SIM_TOKENS 128            /* words compared for an edit; past them not counted */

const char *yc_mem_kind_word(int kind) { return kind > 0 && kind < YC_MEM_KINDS ? KIND_WORDS[kind] : ""; }
bool yc_mem_owner_kind(int kind) { return kind == YC_MEM_RULE || kind == YC_MEM_PREFERS || kind == YC_MEM_DECIDED; }

static bool is_space(char c) { return c == ' ' || c == '\t'; }
static bool is_alnum(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* an untyped line that opens with a standing word reads as the owner's instruction (the words: data, English and Chinese) */
static const char *const STANDING_EN[] = { "always", "never", "don't", "dont", "don\xe2\x80\x99t", "do not", "must", "only", "stop", "from now on" };
static const char *const STANDING_ZH[] = { "\xe6\x80\xbb\xe6\x98\xaf", "\xe6\xb0\xb8\xe8\xbf\x9c", "\xe4\xb8\x8d\xe8\xa6\x81", "\xe5\x88\xab",
                                           "\xe5\xbf\x85\xe9\xa1\xbb", "\xe5\x8f\xaa", "\xe4\xbb\xa5\xe5\x90\x8e", "\xe4\xbb\x8e\xe7\x8e\xb0\xe5\x9c\xa8\xe8\xb5\xb7",
                                           "\xe4\xbb\x8a\xe5\x90\x8e", "\xe5\x8a\xa1\xe5\xbf\x85", "\xe7\xa6\x81\xe6\xad\xa2", "\xe4\xb8\x8d\xe8\xae\xb8",
                                           "\xe4\xb8\x80\xe5\xbe\x8b" };
/* 总是 永远 不要 别 必须 只 以后 从现在起 今后 务必 禁止 不许 一律 */

static bool standing(const char *p, const char *e) {
    while (p < e && (*p == '*' || *p == '_' || is_space(*p))) p++;
    if (e - p >= 7 && !strncasecmp(p, "please ", 7)) p += 7;
    else if (e - p >= 3 && !memcmp(p, "\xe8\xaf\xb7", 3)) p += 3;   /* 请 */
    while (p < e && (*p == '*' || *p == '_' || is_space(*p))) p++;
    for (size_t i = 0; i < sizeof STANDING_EN / sizeof *STANDING_EN; i++) {
        size_t k = strlen(STANDING_EN[i]);
        if ((size_t)(e - p) >= k && !strncasecmp(p, STANDING_EN[i], k) && (p + k == e || !is_alnum((unsigned char)p[k]))) return true;
    }
    for (size_t i = 0; i < sizeof STANDING_ZH / sizeof *STANDING_ZH; i++) {
        size_t k = strlen(STANDING_ZH[i]);
        if ((size_t)(e - p) >= k && !memcmp(p, STANDING_ZH[i], k)) return true;
    }
    return false;
}

static bool is_date(const char *p, const char *e) {
    if (e - p < 10) return false;
    for (int i = 0; i < 10; i++) {
        bool dash = i == 4 || i == 7;
        if (dash ? p[i] != '-' : !(p[i] >= '0' && p[i] <= '9')) return false;
    }
    return p + 10 == e || is_space(p[10]);
}

static void put_norm(yc_buf *b, const char *p, size_t n) {   /* spaces folded, ASCII in lower case */
    bool sp = false;
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (is_space(c)) { sp = b->len > 0; continue; }
        if (sp) { yc_buf_append(b, " ", 1); sp = false; }
        char l = lower(c);
        yc_buf_append(b, &l, 1);
    }
}

/* one line [s, e) of base as a fact; false when it is none */
static bool parse_line(const char *base, const char *s, const char *e, yc_mem_fact *f) {
    memset(f, 0, sizeof *f);
    if (e - s > YC_MEM_LINE_MAX) return false;
    const char *p = s;
    for (int k = 0; k < 8 && p < e && is_space(*p); k++) p++;
    if (p + 1 >= e || (*p != '-' && *p != '*' && *p != '+') || !is_space(p[1])) return false;
    p += 2;
    while (p < e && is_space(*p)) p++;
    f->head = (size_t)(p - base);
    if (is_date(p, e)) { f->dated = true; p += 10; while (p < e && is_space(*p)) p++; }
    f->body_at = (size_t)(p - base);
    const char *q = p;
    for (int k = 1; k < YC_MEM_KINDS; k++) {
        size_t wl = strlen(KIND_WORDS[k]);
        if ((size_t)(e - p) < wl || strncasecmp(p, KIND_WORDS[k], wl)) continue;
        const char *r = p + wl;
        const char *sc = NULL, *se = NULL;
        while (r < e && is_space(*r)) r++;
        if (r < e && *r == '(') {
            sc = r + 1;
            se = sc;
            while (se < e && *se != ')' && *se != '(' && se - sc <= YC_MEM_SCOPE_MAX) se++;
            if (se >= e || *se != ')' || se - sc > YC_MEM_SCOPE_MAX) continue;
            r = se + 1;
            while (r < e && is_space(*r)) r++;
        }
        if (r >= e || *r != ':') continue;
        f->kind = k;
        if (sc) {
            while (sc < se && is_space(*sc)) sc++;
            while (se > sc && is_space(se[-1])) se--;
            f->scope_at = (size_t)(sc - base);
            f->scope_len = (size_t)(se - sc);
        }
        q = r + 1;
        break;
    }
    const char *te = e;
    for (const char *m = q; m + MARK_LEN <= e; m++)   /* its source mark: the last one */
        if (!memcmp(m, MARK, MARK_LEN)) { te = m; f->marked = true; }
    while (q < te && is_space(*q)) q++;
    while (te > q && (is_space(te[-1]) || te[-1] == '\r')) te--;
    if (q >= te) { memset(f, 0, sizeof *f); return false; }
    f->text_at = (size_t)(q - base);
    f->text_len = (size_t)(te - q);
    f->at = (size_t)(s - base);
    f->len = (size_t)(e - s);
    f->prot = yc_mem_owner_kind(f->kind) || (f->kind == YC_MEM_NONE && standing(q, te));
    yc_buf b = { 0 };
    if (f->kind) {
        yc_buf_puts(&b, KIND_WORDS[f->kind]);
        b.p[0] = lower(b.p[0]);
        if (f->scope_len) { yc_buf_puts(&b, "("); put_norm(&b, base + f->scope_at, f->scope_len); yc_buf_puts(&b, ")"); }
        yc_buf_puts(&b, ": ");
    }
    put_norm(&b, q, (size_t)(te - q));
    f->key = yc_buf_take(&b);
    yc_buf_free(&b);
    return true;
}

static bool fence(const char *s, const char *e) {
    const char *p = s;
    for (int k = 0; k < 3 && p < e && *p == ' '; k++) p++;
    return e - p >= 3 && (!memcmp(p, "```", 3) || !memcmp(p, "~~~", 3));
}

void yc_mem_parse(const char *text, size_t n, yc_mem_facts *out) {
    memset(out, 0, sizeof *out);
    if (!text) return;
    int cap = 0;
    bool in_fence = false;
    for (size_t at = 0; at < n;) {
        const char *s = text + at, *nl = memchr(s, '\n', n - at), *e = nl ? nl : text + n;
        size_t next = (size_t)(e - text) + (nl ? 1 : 0);
        if (fence(s, e)) in_fence = !in_fence;
        else if (!in_fence) {
            if ((size_t)(e - text) > YC_MEM_TEXT_MAX || out->n == YC_MEM_FACTS_MAX) {
                yc_mem_fact probe;
                if (parse_line(text, s, e, &probe)) { out->more = true; free(probe.key); }
            } else {
                if (out->n == cap) {
                    cap = cap ? cap * 2 : 32;
                    if (cap > YC_MEM_FACTS_MAX) cap = YC_MEM_FACTS_MAX;
                    yc_mem_fact *g = realloc(out->f, sizeof *g * (size_t)cap);
                    if (!g) abort();
                    out->f = g;
                }
                if (parse_line(text, s, e, &out->f[out->n])) out->n++;
            }
        }
        at = next;
    }
}

void yc_mem_facts_free(yc_mem_facts *fs) {
    for (int i = 0; i < fs->n; i++) free(fs->f[i].key);
    free(fs->f);
    memset(fs, 0, sizeof *fs);
}

char *yc_mem_key_of(const char *line, size_t n) {
    char *with = NULL;
    const char *p = line;
    size_t k = 0;
    while (k < n && is_space(p[k])) k++;
    if (!(k + 1 < n && (p[k] == '-' || p[k] == '*' || p[k] == '+') && is_space(p[k + 1]))) { with = yc_printf("- %.*s", (int)n, line); p = with; n = strlen(with); }
    const char *nl = memchr(p, '\n', n);
    yc_mem_fact f;
    char *key = parse_line(p, p, nl ? nl : p + n, &f) ? f.key : NULL;
    free(with);
    return key;
}

static int find_key(const yc_mem_facts *fs, const char *key) {
    for (int i = 0; key && i < fs->n; i++) if (!strcmp(fs->f[i].key, key)) return i;
    return -1;
}

/* ---- likeness: an edit is a line gone and one come of the same kind and scope that share half their words ---- */
static int tokens(const char *p, size_t n, uint32_t *out) {
    int k = 0;
    for (size_t i = 0; i < n && k < SIM_TOKENS;) {
        unsigned char c = (unsigned char)p[i];
        uint32_t h = 2166136261u;
        if (is_alnum(c)) {
            while (i < n && is_alnum((unsigned char)p[i])) { h = (h ^ (unsigned char)lower(p[i])) * 16777619u; i++; }
        } else if (c >= 0x80) {
            size_t len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
            for (size_t j = 0; j < len && i < n; j++, i++) h = (h ^ (unsigned char)p[i]) * 16777619u;
        } else { i++; continue; }
        bool seen = false;
        for (int j = 0; j < k && !seen; j++) seen = out[j] == h;
        if (!seen) out[k++] = h;
    }
    return k;
}

static bool alike(const char *ta, const yc_mem_fact *a, const char *tb, const yc_mem_fact *b) {
    if (a->kind != b->kind || a->scope_len != b->scope_len || (a->scope_len && strncasecmp(ta + a->scope_at, tb + b->scope_at, a->scope_len))) return false;
    uint32_t x[SIM_TOKENS], y[SIM_TOKENS];
    int nx = tokens(ta + a->text_at, a->text_len, x), ny = tokens(tb + b->text_at, b->text_len, y), common = 0;
    for (int i = 0; i < nx; i++)
        for (int j = 0; j < ny; j++) if (x[i] == y[j]) { common++; break; }
    int most = nx > ny ? nx : ny;   /* (two words at least in common: "auto fact" is not an edit of "merged fact") */
    return most > 0 && common * 2 >= most && (common >= 2 || most == 1);
}

/* the line a fact's text is on, with its date and mark filled in as asked (malloc'd) */
static char *filled(const char *text, const yc_mem_fact *f, const char *date, const char *from) {
    yc_buf b = { 0 };
    const char *s = text + f->at;
    size_t len = f->len;
    while (len && s[len - 1] == '\r') len--;
    bool add_date = !f->dated && date && *date;
    bool add_from = !f->marked && from && *from;
    if (add_date) {
        yc_buf_append(&b, s, f->head - f->at);
        yc_buf_puts(&b, date);
        yc_buf_puts(&b, " ");
        yc_buf_append(&b, text + f->head, len - (f->head - f->at));
    } else yc_buf_append(&b, s, len);
    if (add_from) {
        while (b.len && is_space(b.p[b.len - 1])) b.len--;
        yc_buf_puts(&b, MARK);
        for (const char *c = from; *c; c++) if (*c != '\n' && *c != '\r') yc_buf_append(&b, c, 1);
    }
    char *out = yc_buf_take(&b);
    yc_buf_free(&b);
    return out;
}

static void line_to(yc_buf *b, const char *s, size_t n) {   /* a line into a buffer of lines (its \r dropped) */
    while (n && s[n - 1] == '\r') n--;
    yc_buf_append(b, s, n);
    yc_buf_puts(b, "\n");
}

/* the non-blank line before `at` in text ([*s, *e)), false when it is the first */
static bool anchor_of(const char *text, size_t at, const char **as, size_t *an) {
    size_t e = at;
    while (e > 0) {
        size_t end = e - 1;   /* the newline before the line at e */
        size_t st = end;
        while (st > 0 && text[st - 1] != '\n') st--;
        size_t len = end - st;
        while (len && (text[st + len - 1] == '\r' || is_space(text[st + len - 1]))) len--;
        size_t k = 0;
        while (k < len && is_space(text[st + k])) k++;
        if (len > k) { *as = text + st; *an = len; return true; }
        e = st;
    }
    return false;
}

static bool same_line(const char *a, size_t an, const char *b, size_t bn) {
    while (an && (a[an - 1] == '\r' || is_space(a[an - 1]))) an--;
    while (bn && (b[bn - 1] == '\r' || is_space(b[bn - 1]))) bn--;
    return an == bn && !memcmp(a, b, an);
}

typedef struct { int r; const char *as; size_t an; bool has_anchor, placed; } back_line;

void yc_mem_reconcile(const char *record, size_t rn, const char *file, size_t fn, const yc_mem_turn *turn, yc_mem_result *out) {
    memset(out, 0, sizeof *out);
    if (!record || !file) return;   /* (no record yet: the file as it is) */
    yc_mem_facts R, F;
    yc_mem_parse(record, rn, &R);
    yc_mem_parse(file, fn, &F);
    bool owner = turn && turn->owner;
    const char *from = turn && !owner ? turn->from : NULL, *date = turn ? turn->date : NULL;
    /* per fact of F: 0 kept as it is, 1 new kept (filled), 2 new kept out (pending) */
    char *fate = calloc((size_t)F.n + 1, 1), *gone = calloc((size_t)R.n + 1, 1);
    int *pair = malloc(sizeof(int) * ((size_t)R.n + 1));
    back_line *back = calloc((size_t)R.n + 1, sizeof *back);
    if (!fate || !gone || !pair || !back) abort();
    int nback = 0;
    for (int j = 0; j < F.n; j++) {
        if (find_key(&R, F.f[j].key) >= 0) continue;
        fate[j] = 1;
        if (!owner && turn && turn->guard) {   /* M4: a tidy-up took it out lately: kept out (archived), not an edit of anything */
            char *g = yc_printf("\n%s\n", F.f[j].key);
            if (strstr(turn->guard, g)) fate[j] = 3;
            free(g);
        }
    }
    for (int i = 0; i < R.n; i++) {
        pair[i] = -1;
        if (find_key(&F, R.f[i].key) >= 0) continue;
        if (find_key(&R, R.f[i].key) != i) continue;   /* (a fact twice: once) */
        gone[i] = 1;
        for (int j = 0; j < F.n && pair[i] < 0; j++) {
            if (fate[j] != 1) continue;
            bool taken = false;
            for (int k = 0; k < i && !taken; k++) taken = pair[k] == j;
            if (!taken && alike(record, &R.f[i], file, &F.f[j])) pair[i] = j;
        }
    }
    for (int i = 0; i < R.n; i++) {
        if (!gone[i]) continue;
        int j = pair[i];
        bool edit = j >= 0 && (owner || (!R.f[i].prot && !F.f[j].prot));   /* (its new words the owner's kind: asked about, the old kept) */
        if (j >= 0 && !edit) fate[j] = 2;   /* a protected line changed in a turn not the owner's: kept, the new words asked about */
        if (edit) { line_to(&out->removed, record + R.f[i].at, R.f[i].len); out->nremoved++; continue; }
        back[nback].r = i;
        back[nback].has_anchor = anchor_of(record, R.f[i].at, &back[nback].as, &back[nback].an);
        nback++;
        line_to(&out->restored, record + R.f[i].at, R.f[i].len);
        out->nrestored++;
    }
    for (int j = 0; j < F.n; j++) if (fate[j] == 1 && !owner && F.f[j].prot) fate[j] = 2;   /* the owner's kinds, from someone else */
    /* the file again: the new lines filled in or left out, the lost ones back after the line they followed */
    yc_buf b = { 0 };
    int fi = 0;
    bool in_fence = false;   /* (a lost line never goes inside a code fence: it would stop being a fact) */
    for (int k = 0; k < nback; k++)
        if (!back[k].has_anchor) { line_to(&b, record + R.f[back[k].r].at, R.f[back[k].r].len); back[k].placed = true; }
    for (size_t at = 0; at < fn;) {
        const char *s = file + at, *nl = memchr(s, '\n', fn - at), *e = nl ? nl : file + fn;
        size_t next = (size_t)(e - file) + (nl ? 1 : 0);
        while (fi < F.n && F.f[fi].at < at) fi++;
        int j = fi < F.n && F.f[fi].at == at ? fi : -1;
        if (j >= 0 && fate[j] == 3) {
            line_to(&out->archived, file + F.f[j].at, F.f[j].len);
            out->narchived++;
            at = next;
            continue;
        }
        if (j >= 0 && fate[j] == 2) {
            char *l = filled(file, &F.f[j], date, turn ? turn->from : NULL);
            line_to(&out->pending, l, strlen(l));
            out->npending++;
            free(l);
            at = next;
            continue;
        }
        if (j >= 0 && fate[j] == 1) {
            char *l = filled(file, &F.f[j], date, from);
            line_to(&b, l, strlen(l));
            line_to(&out->added, l, strlen(l));
            out->nadded++;
            free(l);
        } else {
            yc_buf_append(&b, s, (size_t)(e - s));
            if (nl) yc_buf_puts(&b, "\n");
        }
        if (fence(s, e)) in_fence = !in_fence;
        const char *cur = s;
        size_t curn = (size_t)(e - s);
        for (bool moved = !in_fence; moved;) {   /* the lost lines that followed this one (and each other) */
            moved = false;
            for (int k = 0; k < nback; k++) {
                if (back[k].placed || !same_line(back[k].as, back[k].an, cur, curn)) continue;
                if (b.len && b.p[b.len - 1] != '\n') yc_buf_puts(&b, "\n");
                const yc_mem_fact *rf = &R.f[back[k].r];
                line_to(&b, record + rf->at, rf->len);
                back[k].placed = true;
                cur = record + rf->at;
                curn = rf->len;
                moved = true;
                break;
            }
        }
        at = next;
    }
    for (int k = 0; k < nback; k++)
        if (!back[k].placed) {
            if (b.len && b.p[b.len - 1] != '\n') yc_buf_puts(&b, "\n");
            if (in_fence) { yc_buf_puts(&b, "```\n"); in_fence = false; }   /* (a fence left open: closed first) */
            line_to(&b, record + R.f[back[k].r].at, R.f[back[k].r].len);
        }
    if (b.len != fn || (fn && memcmp(b.p, file, fn))) out->file = yc_buf_take(&b);
    else if (!fn && b.len) out->file = yc_buf_take(&b);
    yc_buf_free(&b);
    free(fate); free(gone); free(pair); free(back);
    yc_mem_facts_free(&R);
    yc_mem_facts_free(&F);
}

void yc_mem_result_free(yc_mem_result *r) {
    free(r->file);
    yc_buf_free(&r->added); yc_buf_free(&r->removed); yc_buf_free(&r->pending); yc_buf_free(&r->restored); yc_buf_free(&r->archived);
    memset(r, 0, sizeof *r);
}

void yc_mem_diff(const char *a, size_t an, const char *b, size_t bn, yc_buf *added, yc_buf *removed, int *nadded, int *nremoved) {
    yc_mem_facts A, B;
    yc_mem_parse(a, an, &A);
    yc_mem_parse(b, bn, &B);
    *nadded = *nremoved = 0;
    for (int j = 0; j < B.n; j++) if (find_key(&A, B.f[j].key) < 0 && find_key(&B, B.f[j].key) == j) { line_to(added, b + B.f[j].at, B.f[j].len); (*nadded)++; }
    for (int i = 0; i < A.n; i++) if (find_key(&B, A.f[i].key) < 0 && find_key(&A, A.f[i].key) == i) { line_to(removed, a + A.f[i].at, A.f[i].len); (*nremoved)++; }
    yc_mem_facts_free(&A);
    yc_mem_facts_free(&B);
}

/* ---- the edits of the tools and the window ---- */
static char *splice(const char *text, size_t n, size_t at, size_t cut, const char *put) {   /* [at, at+cut) replaced */
    yc_buf b = { 0 };
    yc_buf_append(&b, text, at);
    if (put) yc_buf_puts(&b, put);
    yc_buf_append(&b, text + at + cut, n - at - cut);
    char *s = yc_buf_take(&b);
    yc_buf_free(&b);
    return s ? s : yc_strdup("");
}

static size_t line_end(const char *text, size_t n, const yc_mem_fact *f) {   /* past its newline */
    size_t e = f->at + f->len;
    return e < n && text[e] == '\n' ? e + 1 : e;
}

char *yc_mem_add(const char *text, size_t n, const char *line) {
    if (!line || !*line || strchr(line, '\n')) return NULL;
    yc_mem_facts fs;
    yc_mem_parse(text, n, &fs);
    char *key = yc_mem_key_of(line, strlen(line));
    bool there = key && find_key(&fs, key) >= 0;
    free(key);
    char *out = NULL;
    if (!there) {
        size_t at = fs.n ? line_end(text, n, &fs.f[fs.n - 1]) : n;
        bool nl_before = at > 0 && text[at - 1] != '\n', open = false;
        for (size_t k = 0; !fs.n && k < n;) {   /* at the end: a fence left open is closed first */
            const char *ls = text + k, *nl = memchr(ls, '\n', n - k), *le = nl ? nl : text + n;
            if (fence(ls, le)) open = !open;
            k = (size_t)(le - text) + (nl ? 1 : 0);
        }
        char *put = yc_printf("%s%s%s\n", nl_before ? "\n" : "", open ? "```\n" : "", line);
        out = splice(text ? text : "", n, at, 0, put);
        free(put);
    }
    yc_mem_facts_free(&fs);
    return out;
}

char *yc_mem_forget(const char *text, size_t n, const char *query, bool may_protected, int *why) {
    *why = 1;
    if (!query || !*query) return NULL;
    yc_mem_facts fs;
    yc_mem_parse(text, n, &fs);
    char *key = yc_mem_key_of(query, strlen(query));
    int at = find_key(&fs, key);
    if (at < 0 && key) {   /* its words inside one fact's: that one, when only one has them */
        int hits = 0;
        for (int i = 0; i < fs.n; i++) if (strstr(fs.f[i].key, key)) { if (!hits) at = i; hits++; }
        if (hits > 1) { *why = 3; at = -1; }
    }
    free(key);
    char *out = NULL;
    if (at >= 0 && fs.f[at].prot && !may_protected) *why = 2;
    else if (at >= 0) { *why = 0; out = splice(text, n, fs.f[at].at, line_end(text, n, &fs.f[at]) - fs.f[at].at, NULL); }
    yc_mem_facts_free(&fs);
    return out;
}

char *yc_mem_replace(const char *text, size_t n, const char *key, const char *line) {
    if (!key || !line || strchr(line, '\n')) return NULL;
    yc_mem_facts fs;
    yc_mem_parse(text, n, &fs);
    int at = find_key(&fs, key);
    char *out = NULL;
    if (at >= 0) {
        if (*line) out = splice(text, n, fs.f[at].at, fs.f[at].len, line);
        else out = splice(text, n, fs.f[at].at, line_end(text, n, &fs.f[at]) - fs.f[at].at, NULL);
    }
    yc_mem_facts_free(&fs);
    return out;
}

char *yc_mem_undo(const char *text, size_t n, const char *added, const char *removed) {
    char *cur = yc_strndup(text ? text : "", n);
    bool changed = false;
    for (const char *p = added; p && *p;) {   /* what the change added, out when still there */
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char *key = yc_mem_key_of(p, len);
        char *next = key ? yc_mem_replace(cur, strlen(cur), key, "") : NULL;
        if (next) { free(cur); cur = next; changed = true; }
        free(key);
        p = nl ? nl + 1 : p + len;
    }
    for (const char *p = removed; p && *p;) {   /* what it took out, back when gone */
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char *line = yc_strndup(p, len);
        char *next = yc_mem_add(cur, strlen(cur), line);
        if (next) { free(cur); cur = next; changed = true; }
        free(line);
        p = nl ? nl + 1 : p + len;
    }
    if (!changed) { free(cur); return NULL; }
    return cur;
}

char *yc_mem_line(int kind, const char *scope, const char *body, const char *date, const char *from) {
    if (!body || kind < 0 || kind >= YC_MEM_KINDS) return NULL;
    while (is_space(*body)) body++;
    size_t bn = strlen(body);
    while (bn && is_space(body[bn - 1])) bn--;
    if (!bn || memchr(body, '\n', bn) || memchr(body, '\r', bn)) return NULL;
    bool sc = kind && scope && *scope;
    if (sc && (strlen(scope) > YC_MEM_SCOPE_MAX || strpbrk(scope, "()\n\r"))) return NULL;
    if (from && strpbrk(from, "\n\r")) return NULL;
    char *line = yc_printf("- %s%s%s%s%s%s%s%.*s%s%s", date && *date ? date : "", date && *date ? " " : "", kind ? KIND_WORDS[kind] : "",
                           sc ? "(" : "", sc ? scope : "", sc ? ")" : "", kind ? ": " : "", (int)bn, body, from && *from ? MARK : "", from && *from ? from : "");
    char *key = yc_mem_key_of(line, strlen(line));
    if (!key || strlen(line) > YC_MEM_LINE_MAX) { free(key); free(line); return NULL; }
    free(key);
    return line;
}

/* ---- M4: tidying up ---- */
void yc_mem_tidy_list(const char *text, size_t n, yc_buf *shown, yc_buf *keys, int *count) {
    yc_mem_facts fs;
    yc_mem_parse(text, n, &fs);
    *count = 0;
    for (int i = 0; i < fs.n; i++) {
        if (find_key(&fs, fs.f[i].key) != i) continue;   /* (a fact twice: once) */
        char *num = yc_printf("%s%d. ", fs.f[i].prot ? "* " : "", ++*count);
        yc_buf_puts(shown, num);
        free(num);
        yc_buf_append(shown, text + fs.f[i].body_at, fs.f[i].at + fs.f[i].len - fs.f[i].body_at);
        if (shown->len && shown->p[shown->len - 1] == '\r') shown->len--;
        yc_buf_puts(shown, "\n");
        yc_buf_puts(keys, fs.f[i].key);
        yc_buf_puts(keys, "\n");
    }
    yc_mem_facts_free(&fs);
}

bool yc_mem_tidy_ops(const char *answer, size_t n, int count, int *drop, int *ndrop, yc_buf *adds, int *nadd, const char *date) {
    *ndrop = *nadd = 0;
    for (size_t at = 0; answer && at < n; at++) {
        if (answer[at] != '{') continue;
        yyjson_read_err e;
        yyjson_doc *d = yyjson_read_opts((char *)answer + at, n - at, YYJSON_READ_STOP_WHEN_DONE, NULL, &e);
        yyjson_val *o = yyjson_doc_get_root(d);
        if (!yyjson_is_obj(o) || (!yyjson_obj_get(o, "drop") && !yyjson_obj_get(o, "add"))) { yyjson_doc_free(d); continue; }
        size_t i, m;
        yyjson_val *v;
        yyjson_arr_foreach(yyjson_obj_get(o, "drop"), i, m, v) {
            int64_t k = yyjson_get_sint(v);
            if (!yyjson_is_int(v) || k < 1 || k > count || *ndrop == YC_MEM_TIDY_DROPS) continue;
            bool seen = false;
            for (int j = 0; j < *ndrop && !seen; j++) seen = drop[j] == (int)k;
            if (!seen) drop[(*ndrop)++] = (int)k;
        }
        yyjson_arr_foreach(yyjson_obj_get(o, "add"), i, m, v) {
            const char *s = yyjson_get_str(v);
            if (!s || *nadd == YC_MEM_TIDY_ADDS || strchr(s, '\n')) continue;
            char *line = yc_printf("- %s%s%s", date && *date ? date : "", date && *date ? " " : "", s);
            yc_mem_fact f;
            bool ok = strlen(line) <= YC_MEM_LINE_MAX && parse_line(line, line, line + strlen(line), &f);
            if (ok) {
                ok = !f.prot && !f.marked && (f.kind == YC_MEM_FACT || f.kind == YC_MEM_LESSON || f.kind == YC_MEM_NONE);
                free(f.key);
            }
            if (ok) { yc_buf_puts(adds, line); yc_buf_puts(adds, "\n"); (*nadd)++; }
            free(line);
        }
        yyjson_doc_free(d);
        return true;
    }
    return false;
}
