/* The completion list's pure part (syntax/suggest.c): any bytes as a line of a language the first byte picks, the
 * caret anywhere in it (the second byte), then as a whole file for its habits and as a heading for its anchor. The
 * context's strings ended, its start not past the caret. */
#include "syntax/suggest.h"
#include "syntax/editing.h"
#include "syntax/syntax.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 2) return 0;
    static const char *const names[] = { "a.c", "a.cpp", "a.h", "a.m", "a.js", "a.ts", "a.py", "a.rs", "a.go", "a.txt",
                                         "a.lua", "a.tsx", "a.md", "a.json", "a.sh", "a.rb" };
    const yc_language *lang = yc_syn_detect(names[data[0] % 16]);
    const char *text = (const char *)data + 2;
    size_t n = size - 2, caret = n ? (size_t)data[1] * n / 255 : 0;
    yc_suggest_ctx c;
    if (yc_suggest_context(text, n, caret, lang, &c)) {
        if (c.kind < YC_SUG_WORD || c.kind > YC_SUG_ANCHOR || c.start > caret) abort();
        if (!memchr(c.dir, 0, sizeof c.dir) || !memchr(c.prefix, 0, sizeof c.prefix)) abort();
        if (c.start + strlen(c.prefix) != caret) abort();
    }
    yc_suggest_habits h;
    yc_suggest_habits_of(text, n, lang, &h);
    if (h.nincludes < 0 || h.nincludes > YC_SUG_HABIT_INCLUDES) abort();
    for (int i = 0; i < h.nincludes; i++) if (!memchr(h.includes[i], 0, sizeof h.includes[i])) abort();
    yc_link k;   /* the link at the caret: inside the line, its target ended; split, joined, its candidates ended */
    if (yc_link_at(text, n, caret, lang, &k)) {
        if (k.kind < YC_LINK_URL || k.kind > YC_LINK_PATH || k.start > n || k.start + k.len > n || !memchr(k.target, 0, sizeof k.target)) abort();
        char path[YC_SUG_PATH_MAX], anchor[128], joined[YC_SUG_PATH_MAX];
        yc_link_split(k.target, path, sizeof path, anchor, sizeof anchor);
        if (!memchr(path, 0, sizeof path) || !memchr(anchor, 0, sizeof anchor)) abort();
        if (yc_path_join(joined, sizeof joined, "src/a", path) && !memchr(joined, 0, sizeof joined)) abort();
        static char cands[YC_REF_CANDIDATES][YC_SUG_PATH_MAX];
        int nc = yc_ref_candidates(k.style, "src/a", k.target, cands, YC_REF_CANDIDATES);
        if (nc < 0 || nc > YC_REF_CANDIDATES) abort();
        for (int i = 0; i < nc; i++) if (!memchr(cands[i], 0, sizeof cands[i])) abort();
    }
    /* typing (syntax/editing.c): a pair for each bracket and quote, Return's plan: within its room, its marker in the line */
    static const char typed[] = "()[]{}\"'`";
    for (int i = 0; typed[i]; i++) {
        char close = 0;
        int what = yc_pair_typed(typed[i], text, n, caret, lang, &close);
        if (what < YC_PAIR_PLAIN || what > YC_PAIR_OVER || (what == YC_PAIR_OPEN && !close)) abort();
    }
    (void)yc_pair_empty(text, n, caret, lang);
    yc_enter e;
    yc_enter_plan(text, n, caret, lang, data[1] & 1, &e);
    if (!memchr(e.prefix, 0, sizeof e.prefix) || !memchr(e.close, 0, sizeof e.close)) abort();
    if (e.end && (e.end_from > n || e.end_from + e.end_len > n)) abort();
    char head[256], slug[64];
    size_t hn = n < sizeof head - 1 ? n : sizeof head - 1;
    memcpy(head, text, hn);
    head[hn] = 0;
    size_t sn = yc_md_slug(head, slug, sizeof slug);
    if (sn >= sizeof slug || slug[sn]) abort();
    return 0;
}
