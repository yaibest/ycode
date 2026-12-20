/* Lint step 5 (docs/design/editor/lint.md): a file's relative references looked for on disk (checkers.h's
 * yc_check_refs): #include "./x", import './x' (extensions, index files, TypeScript's ./x.js for x.ts), Python's
 * from .mod import, Markdown links (the file, and an #anchor in another Markdown file: read, ANCHOR_FILES at most).
 * Reads files: RK_PROBLEMS's worker and the turn's check, never the loop. */
#include "core/fs/checkers.h"
#include "base/util.h"
#include "os/fs.h"
#include "syntax/suggest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REFS_MAX 512          /* references of a file looked at */
#define ANCHOR_FILES 20       /* other Markdown files read for their anchors */

/* one of the places the reference may be (syntax/suggest.c's, as the editor follows it) is there */
static bool candidate_there(int style, const char *dir, const char *target) {
    char (*c)[YB_SUG_PATH_MAX] = malloc(sizeof *c * YB_REF_CANDIDATES);
    if (!c) abort();   /* small: fatal when it fails */
    int n = yb_ref_candidates(style, dir, target, c, YB_REF_CANDIDATES);
    bool there = false;
    for (int i = 0; i < n && !there; i++) there = yb_fs_exists(c[i]);
    free(c);
    return there;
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

int yc_check_refs(const char *root, const char *rel, const char *text, size_t len, const yb_language *lang, yb_problem *out, int cap) {
    yb_lint_ref *refs = malloc(sizeof *refs * REFS_MAX);
    if (!refs) abort();   /* small: fatal when it fails */
    int k = yb_lint_refs(text, len, lang, refs, REFS_MAX), n = 0, read = 0;
    char *dir = yb_printf("%s/%s", root, rel);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    for (int i = 0; i < k && n < cap; i++) {
        yb_lint_ref *r = &refs[i];
        bool there = true;
        const char *anchor = NULL;
        char target[512];
        yb_snprintf(target, sizeof target, "%s", r->target);
        if (r->kind == YB_REF_FILE) { char *p = yb_printf("%s/%s", dir, target); there = yb_fs_exists(p); free(p); }
        else if (r->kind == YB_REF_MODULE) there = candidate_there(YB_PATH_MODULE, dir, target);
        else if (r->kind == YB_REF_PYMOD) there = candidate_there(YB_PATH_PYMOD, dir, target);
        else if (r->kind == YB_REF_LINK) {
            if (target[0] == '#') continue;   /* (in this file: yb_lint's) */
            char *hash = strchr(target, '#');
            if (hash) { *hash = 0; anchor = hash + 1; }
            target[strcspn(target, "?")] = 0;
            url_decode(target);
            if (!*target) continue;
            char *p = yb_printf("%s/%s", dir, target);
            there = yb_fs_exists(p);
            size_t tl = strlen(target);
            bool md = (tl > 3 && !strcmp(target + tl - 3, ".md")) || (tl > 9 && !strcmp(target + tl - 9, ".markdown"));
            if (there && anchor && *anchor && md && read < ANCHOR_FILES) {
                read++;
                size_t ml = 0;
                char *mt = yb_fs_read(p, YB_LINT_MAX_BYTES, &ml);
                if (mt && !yb_md_has_anchor(mt, ml, anchor)) {
                    yb_problem *q = &out[n++];
                    memset(q, 0, sizeof *q);
                    q->line = r->line; q->col = r->col; q->len = r->len; q->level = YB_PROB_WARNING; q->rule = YB_RULE_MISSING_ANCHOR;
                    yb_snprintf(q->arg, sizeof q->arg, "#%s", anchor);
                }
                free(mt);
            }
            free(p);
        }
        if (!there && n < cap) {
            yb_problem *q = &out[n++];
            memset(q, 0, sizeof *q);
            q->line = r->line; q->col = r->col; q->len = r->len; q->level = YB_PROB_WARNING; q->rule = YB_RULE_MISSING_FILE;
            yb_snprintf(q->arg, sizeof q->arg, "%s", r->target);
        }
    }
    free(dir);
    free(refs);
    return n;
}
