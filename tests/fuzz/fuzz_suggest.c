/* The completion list's pure part (syntax/suggest.c): any bytes as a line of a language the first byte picks, the
 * caret anywhere in it (the second byte), then as a whole file for its habits and as a heading for its anchor. The
 * context's strings ended, its start not past the caret. */
#include "syntax/suggest.h"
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
    char head[256], slug[64];
    size_t hn = n < sizeof head - 1 ? n : sizeof head - 1;
    memcpy(head, text, hn);
    head[hn] = 0;
    size_t sn = yc_md_slug(head, slug, sizeof slug);
    if (sn >= sizeof slug || slug[sn]) abort();
    return 0;
}
