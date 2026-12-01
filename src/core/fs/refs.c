/* Lint step 5 (docs/design/editor/lint.md): a file's relative references looked for on disk (checkers.h's
 * yc_check_refs): #include "./x", import './x' (extensions, index files, TypeScript's ./x.js for x.ts), Python's
 * from .mod import, Markdown links (the file, and an #anchor in another Markdown file: read, ANCHOR_FILES at most).
 * Reads files: RK_PROBLEMS's worker and the turn's check, never the loop. */
#include "core/fs/checkers.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REFS_MAX 512          /* references of a file looked at */
#define ANCHOR_FILES 20       /* other Markdown files read for their anchors */

static bool any_of(const char *base, const char *const *suffixes) {
    for (int i = 0; suffixes[i]; i++) {
        char *p = yc_printf("%s%s", base, suffixes[i]);
        bool there = yc_file_exists(p);
        free(p);
        if (there) return true;
    }
    return false;
}

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

static void url_decode(char *s) {
    char *o = s;
    for (char *p = s; *p; p++) {
        int hi, lo;
        if (*p == '%' && p[1] && p[2] && (hi = hexval(p[1])) >= 0 && (lo = hexval(p[2])) >= 0) { *o++ = (char)(hi * 16 + lo); p += 2; }
        else *o++ = *p;
    }
    *o = 0;
}

static bool module_there(const char *dir, const char *target) {
    char spec[512];
    snprintf(spec, sizeof spec, "%s", target);
    spec[strcspn(spec, "?#")] = 0;   /* (vite's ?raw) */
    char *base = yc_printf("%s/%s", dir, spec);
    static const char *const EXTS[] = { "", ".ts", ".tsx", ".d.ts", ".js", ".jsx", ".mjs", ".cjs", ".mts", ".cts", ".json", ".vue", ".svelte",
                                        "/index.ts", "/index.tsx", "/index.js", "/index.jsx", "/index.mjs", "/index.d.ts", NULL };
    bool there = any_of(base, EXTS);
    size_t n = strlen(base);   /* ESM in TypeScript: "./x.js" is x.ts */
    static const struct { const char *js; const char *const ts[3]; } SWAP[] = {
        { ".js", { ".ts", ".tsx", NULL } }, { ".jsx", { ".tsx", NULL } }, { ".mjs", { ".mts", NULL } }, { ".cjs", { ".cts", NULL } } };
    for (int i = 0; i < 4 && !there; i++) {
        size_t el = strlen(SWAP[i].js);
        if (n > el && !strcmp(base + n - el, SWAP[i].js)) {
            base[n - el] = 0;
            there = any_of(base, SWAP[i].ts);
            base[n - el] = SWAP[i].js[0];
        }
    }
    free(base);
    return there;
}

static bool pymod_there(const char *dir, const char *target) {
    size_t dots = 0;
    while (target[dots] == '.') dots++;
    char *base = yc_strdup(dir);
    for (size_t i = 1; i < dots; i++) { char *s = strrchr(base, '/'); if (s && s != base) *s = 0; }
    char *path = yc_printf("%s/%s", base, target + dots);
    for (char *p = path + strlen(base) + 1; *p; p++) if (*p == '.') *p = '/';
    static const char *const EXTS[] = { ".py", ".pyi", "/__init__.py", "", NULL };   /* ("": a namespace package's folder) */
    bool there = any_of(path, EXTS);
    free(base);
    free(path);
    return there;
}

int yc_check_refs(const char *root, const char *rel, const char *text, size_t len, const yc_language *lang, yc_problem *out, int cap) {
    yc_lint_ref *refs = malloc(sizeof *refs * REFS_MAX);
    if (!refs) abort();   /* small: fatal when it fails */
    int k = yc_lint_refs(text, len, lang, refs, REFS_MAX), n = 0, read = 0;
    char *dir = yc_printf("%s/%s", root, rel);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    for (int i = 0; i < k && n < cap; i++) {
        yc_lint_ref *r = &refs[i];
        bool there = true;
        const char *anchor = NULL;
        char target[512];
        snprintf(target, sizeof target, "%s", r->target);
        if (r->kind == YC_REF_FILE) { char *p = yc_printf("%s/%s", dir, target); there = yc_file_exists(p); free(p); }
        else if (r->kind == YC_REF_MODULE) there = module_there(dir, target);
        else if (r->kind == YC_REF_PYMOD) there = pymod_there(dir, target);
        else if (r->kind == YC_REF_LINK) {
            if (target[0] == '#') continue;   /* (in this file: yc_lint's) */
            char *hash = strchr(target, '#');
            if (hash) { *hash = 0; anchor = hash + 1; }
            target[strcspn(target, "?")] = 0;
            url_decode(target);
            if (!*target) continue;
            char *p = yc_printf("%s/%s", dir, target);
            there = yc_file_exists(p);
            size_t tl = strlen(target);
            bool md = (tl > 3 && !strcmp(target + tl - 3, ".md")) || (tl > 9 && !strcmp(target + tl - 9, ".markdown"));
            if (there && anchor && *anchor && md && read < ANCHOR_FILES) {
                read++;
                size_t ml = 0;
                char *mt = yc_read_file(p, YC_LINT_MAX_BYTES, &ml);
                if (mt && !yc_md_has_anchor(mt, ml, anchor)) {
                    yc_problem *q = &out[n++];
                    memset(q, 0, sizeof *q);
                    q->line = r->line; q->col = r->col; q->len = r->len; q->level = YC_PROB_WARNING; q->rule = YC_RULE_MISSING_ANCHOR;
                    snprintf(q->arg, sizeof q->arg, "#%s", anchor);
                }
                free(mt);
            }
            free(p);
        }
        if (!there && n < cap) {
            yc_problem *q = &out[n++];
            memset(q, 0, sizeof *q);
            q->line = r->line; q->col = r->col; q->len = r->len; q->level = YC_PROB_WARNING; q->rule = YC_RULE_MISSING_FILE;
            snprintf(q->arg, sizeof q->arg, "%s", r->target);
        }
    }
    free(dir);
    free(refs);
    return n;
}
