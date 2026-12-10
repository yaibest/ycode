/* RK_PROBLEMS (checkers.h): the file read (at most YC_LINT_MAX_BYTES), ycode's checks, then the first installed checker
 * for its extension, YC_CHK_SECONDS at most (the BULK lane's task: the pool). A line the checker has an error on keeps
 * only the checker's (it knows the language better). The blob: "line \t col \t len \t level \t rule \t source \t text",
 * a problem a line, sorted by line. */
#include "base/util.h"
#include "core/core_internal.h"
#include "core/fs/checkers.h"
#include "core/res.h"
#include "os/env.h"
#include "os/proc.h"
#include "syntax/syntax.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHK_PROBLEMS 200   /* a file's problems sent; past them the rest left */

/* python3 -c: a syntax error as "line:col: error: what" (ast.parse only: the file is not run) */
static const char PY_AST[] =
    "import ast,sys\n"
    "try:\n"
    "    ast.parse(open(sys.argv[1],'rb').read(), sys.argv[1])\n"
    "except SyntaxError as e:\n"
    "    print('%s:%d:%d: error: %s' % (sys.argv[1], e.lineno or 1, e.offset or 1, e.msg))\n";

typedef struct { const char *exts, *name, *args[6]; int kind; } checker;

/* the first installed one of an extension's wins; %s: the file's absolute path */
static const checker CHECKERS[] = {
    { " py pyi ", "ruff", { "check", "--output-format=concise", "--no-cache", "--quiet", "%s" }, YC_CHK_GCC },
    { " py pyi ", "python3", { "-I", "-c", PY_AST, "%s" }, YC_CHK_GCC },
#ifdef _WIN32
    { " py pyi ", "python", { "-I", "-c", PY_AST, "%s" }, YC_CHK_GCC },   /* (its usual name there) */
#endif
    { " js mjs cjs ", "node", { "--check", "%s" }, YC_CHK_NODE },
    { " sh bash ", "shellcheck", { "-f", "gcc", "%s" }, YC_CHK_GCC },
    { " sh bash ", "bash", { "-n", "%s" }, YC_CHK_BASHN },
    { " go ", "gofmt", { "-e", "-l", "%s" }, YC_CHK_GCC },
};

static bool has_ext(const char *list, const char *path) {
    const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
    if (!dot || (slash && dot < slash) || !dot[1]) return false;
    char want[24];
    int n = yc_snprintf(want, sizeof want, " %s ", dot + 1);
    return n > 0 && n < (int)sizeof want && strstr(list, want) != NULL;
}

static void set_text(yc_problem *p, const char *s, size_t n) {
    while (n && (s[n - 1] == '\r' || s[n - 1] == ' ')) n--;
    if (n >= sizeof p->arg) { n = sizeof p->arg - 1; while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--; }
    for (size_t i = 0; i < n; i++) p->arg[i] = s[i] == '\t' ? ' ' : s[i];
    p->arg[n] = 0;
}

static long num_at(const char *s, const char *end, const char **after) {   /* digits, -1 none */
    long v = 0;
    const char *p = s;
    while (p < end && *p >= '0' && *p <= '9' && v < 100000000) v = v * 10 + (*p++ - '0');
    *after = p;
    return p == s ? -1 : v;
}

/* "path:line:col: level: message" (col and level optional), a problem a line; other lines skipped */
static int parse_gcc(const char *out, size_t n, const char *source, yc_problem *p, int cap) {
    int k = 0;
    for (size_t at = 0; at < n && k < cap;) {
        const char *ls = out + at, *nl = memchr(ls, '\n', n - at), *le = nl ? nl : out + n;
        at = (size_t)(le - out) + 1;
        const char *c = ls;   /* the ":line:" after the path (a Windows path's "C:" is not it: digits must follow) */
        long line = -1, col = 0;
        const char *rest = NULL;
        for (const char *q = ls; q < le; q++) {
            if (*q != ':') continue;
            const char *a;
            long v = num_at(q + 1, le, &a);
            if (v > 0 && a < le && *a == ':') {
                line = v;
                c = a + 1;
                const char *b;
                long w = num_at(c, le, &b);
                if (w > 0 && b < le && *b == ':') { col = w; c = b + 1; }
                rest = c;
                break;
            }
        }
        if (line < 1 || !rest) continue;
        while (rest < le && *rest == ' ') rest++;
        int level = YC_PROB_WARNING;
        static const struct { const char *w; int level; } L[] = { { "error:", YC_PROB_ERROR }, { "fatal error:", YC_PROB_ERROR },
                                                                  { "warning:", YC_PROB_WARNING }, { "note:", YC_PROB_HINT }, { "info:", YC_PROB_INFO } };
        for (size_t i = 0; i < sizeof L / sizeof L[0]; i++) {
            size_t wl = strlen(L[i].w);
            if ((size_t)(le - rest) >= wl && !strncmp(rest, L[i].w, wl)) { level = L[i].level; rest += wl; break; }
        }
        while (rest < le && *rest == ' ') rest++;
        if (((size_t)(le - rest) >= 11 && !strncmp(rest, "SyntaxError", 11)) || ((size_t)(le - rest) >= 15 && !strncmp(rest, "invalid-syntax:", 15)))
            level = YC_PROB_ERROR;   /* ruff's syntax errors (older "SyntaxError", 0.15 "invalid-syntax:"): no "error:" word */
        yc_problem *pr = &p[k++];
        memset(pr, 0, sizeof *pr);
        pr->line = (uint32_t)(line - 1);
        pr->col = col > 0 ? (uint32_t)(col - 1) : 0;
        pr->level = (uint8_t)level;
        pr->rule = YC_RULE_TOOL;
        set_text(pr, rest, (size_t)(le - rest));
        yc_snprintf(pr->source, sizeof pr->source, "%s", source ? source : "");
    }
    return k;
}

/* node --check: "path:LINE" on a line, then the line, a caret, and "SyntaxError: what" */
static int parse_node(const char *out, size_t n, const char *source, yc_problem *p, int cap) {
    long line = -1;
    for (size_t at = 0; at < n && cap > 0;) {
        const char *ls = out + at, *nl = memchr(ls, '\n', n - at), *le = nl ? nl : out + n;
        at = (size_t)(le - out) + 1;
        if (line < 0) {
            const char *colon = NULL;
            for (const char *q = le; q > ls; q--) if (q[-1] == ':') { colon = q - 1; break; }
            const char *a;
            long v = colon ? num_at(colon + 1, le, &a) : -1;
            if (v > 0 && a == le) line = v;
            continue;
        }
        const char *e = NULL;
        for (const char *q = ls; q + 6 <= le && !e; q++) if (!strncmp(q, "Error:", 6)) e = q + 6;
        if (!e) continue;
        while (e < le && *e == ' ') e++;
        memset(p, 0, sizeof *p);
        p->line = (uint32_t)(line - 1);
        p->level = YC_PROB_ERROR;
        p->rule = YC_RULE_TOOL;
        set_text(p, e, (size_t)(le - e));
        yc_snprintf(p->source, sizeof p->source, "%s", source ? source : "");
        return 1;
    }
    return 0;
}

/* bash -n: "path: line N: what" */
static int parse_bashn(const char *out, size_t n, const char *source, yc_problem *p, int cap) {
    int k = 0;
    for (size_t at = 0; at < n && k < cap;) {
        const char *ls = out + at, *nl = memchr(ls, '\n', n - at), *le = nl ? nl : out + n;
        at = (size_t)(le - out) + 1;
        const char *m = NULL;
        for (const char *q = ls; q + 7 <= le && !m; q++) if (!strncmp(q, ": line ", 7)) m = q + 7;
        if (!m) continue;
        const char *a;
        long v = num_at(m, le, &a);
        if (v < 1 || a >= le || *a != ':') continue;
        a++;
        while (a < le && *a == ' ') a++;
        yc_problem *pr = &p[k++];
        memset(pr, 0, sizeof *pr);
        pr->line = (uint32_t)(v - 1);
        pr->level = YC_PROB_ERROR;
        pr->rule = YC_RULE_TOOL;
        set_text(pr, a, (size_t)(le - a));
        yc_snprintf(pr->source, sizeof pr->source, "%s", source ? source : "");
    }
    return k;
}

int yc_checker_parse(int kind, const char *out, size_t n, const char *source, yc_problem *p, int cap) {
    if (!out || cap <= 0) return 0;
    switch (kind) {
    case YC_CHK_NODE: return parse_node(out, n, source, p, cap);
    case YC_CHK_BASHN: return parse_bashn(out, n, source, p, cap);
    default: return parse_gcc(out, n, source, p, cap);
    }
}

static int line_cmp(const void *a, const void *b) {
    const yc_problem *x = a, *y = b;
    return x->line != y->line ? (x->line < y->line ? -1 : 1) : (x->col < y->col ? -1 : x->col > y->col);
}

/* RK_PROBLEMS: key.id the root, key.path the file */
char *yc_res_problems(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    const char *rel = key.path ? key.path : "";
    if (!*rel || rel[0] == '/' || strstr(rel, "..")) { *err = yc_strdup(YC_T("core-outside")); return NULL; }
    char *path = yc_printf("%s/%s", root, rel);
    size_t len = 0;
    char *text = yc_read_file(path, YC_LINT_MAX_BYTES, &len);
    yc_problem *p = calloc(CHK_PROBLEMS, sizeof *p);
    if (!p) abort();   /* small: fatal when it fails */
    int k = 0;
    if (text && !memchr(text, 0, len < 8000 ? len : 8000)) {   /* text, not a binary file */
        const yc_syn_set *syn = yc_core_syn_hold();   /* Y5: lang is used only until the drop below */
        const yc_language *lang = yc_syn_set_detect(syn, rel, NULL);
        bool tools = !extra || extra[0] != '0', hints = extra && extra[0] && extra[1] == '1';   /* editor.problemTools, .problemHints, read on the loop (res.c) */
        int own = yc_lint_ex(text, len, lang, rel, p, CHK_PROBLEMS, hints ? YC_LINT_HINTS : 0);
        own += yc_check_refs(root, rel, text, len, lang, p + own, CHK_PROBLEMS - own);   /* (step 5: on disk) */
        yc_core_syn_drop(syn);
        for (size_t c = 0; tools && c < sizeof CHECKERS / sizeof CHECKERS[0]; c++) {
            if (!has_ext(CHECKERS[c].exts, rel)) continue;
            char *exe = yc_env_which(CHECKERS[c].name);
#ifdef _WIN32
            /* the Store's stand-ins (App Execution Aliases in WindowsApps) for a Python that is not installed: run, they
             * offer the Store and check nothing */
            if (exe && !strncmp(CHECKERS[c].name, "python", 6) && strstr(exe, "WindowsApps")) { free(exe); exe = NULL; }
#endif
            if (!exe) continue;
            free(exe);
            char *argv[8] = { (char *)CHECKERS[c].name };
            int a = 1;
            for (int i = 0; i < 6 && CHECKERS[c].args[i]; i++) argv[a++] = !strcmp(CHECKERS[c].args[i], "%s") ? path : (char *)CHECKERS[c].args[i];
            argv[a] = NULL;
            char *out = NULL;
            yc_run_limits was = yc_run_limit(YC_CHK_SECONDS, NULL);
            yc_run_limit(YC_CHK_SECONDS, was.cancel);
            yc_run_merged(root, argv, &out, YC_CHK_OUT_MAX);   /* its exit status says little: its words say */
            yc_run_limit_restore(was);
            yc_problem tool[64];
            int t = out ? yc_checker_parse(CHECKERS[c].kind, out, strlen(out), CHECKERS[c].name, tool, 64) : 0;
            free(out);
            int w = 0;   /* ycode's errors on a line the tool has one on: the tool's kept */
            for (int i = 0; i < own; i++) {
                bool dup = false;
                for (int j = 0; j < t && !dup; j++) dup = tool[j].line == p[i].line && tool[j].level == YC_PROB_ERROR && p[i].level == YC_PROB_ERROR;
                if (!dup) p[w++] = p[i];
            }
            own = w;
            for (int j = 0; j < t && own < CHK_PROBLEMS; j++) p[own++] = tool[j];
            break;   /* the first installed one only */
        }
        k = own;
        yc_qsort(p, (size_t)k, sizeof *p, line_cmp);
    }
    free(text);
    free(path);
    yc_buf b = { 0 };
    for (int i = 0; i < k; i++) {
        char *row = yc_printf("%u\t%u\t%u\t%d\t%d\t%s\t%s\n", p[i].line, p[i].col, p[i].len, p[i].level, p[i].rule, p[i].source, p[i].arg);
        yc_buf_puts(&b, row);
        free(row);
    }
    free(p);
    *n = b.len;
    char *r = b.len ? yc_buf_take(&b) : yc_strdup("");
    yc_buf_free(&b);
    return r;
}
