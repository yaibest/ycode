/* A text job's CLI output (core/agent/textparse.c; docs/design/agent/translation.md TR2): any bytes as lines of JSON, each
 * read as Claude Code's and as codex app-server's; the words given lie inside the message. And the bytes as a reply to
 * translate: the prompt has them inside its tags, cut at a character past YC_TRANSLATE_INPUT. */
#include "core/core_internal.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* the words given are readable to their end (ASan stops on a byte past what was read); none: no length */
static void inside(const char *t, size_t n) {
    if (!t) { if (n) abort(); return; }
    volatile unsigned sum = 0;
    for (size_t i = 0; i < n; i++) sum += (unsigned char)t[i];
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    const char *s = (const char *)data;
    for (size_t at = 0; at < size;) {
        const char *nl = memchr(s + at, '\n', size - at);
        size_t len = nl ? (size_t)(nl - (s + at)) : size - at;
        yyjson_doc *d = yyjson_read(s + at, len, 0);
        if (d) {
            const char *t = NULL;
            size_t n = 0;
            int k = yc_textjob_claude_msg(yyjson_doc_get_root(d), &t, &n);
            if (k < YC_TJ_NONE || k > YC_TJ_ERROR) abort();
            inside(t, n);
            k = yc_textjob_codex_msg(yyjson_doc_get_root(d), &t, &n);
            if (k < YC_TJ_NONE || k > YC_TJ_ERROR) abort();
            inside(t, n);
            yyjson_doc_free(d);
        }
        at += len + 1;
    }
    bool cut = false;
    char *p = yc_translate_prompt(size > 2 && data[0] == 'z' ? "zh-CN" : "en", s, size, &cut);
    if (!p || cut != (size > YC_TRANSLATE_INPUT) || !strstr(p, "<text>\n")) abort();
    free(p);
    (void)yc_translate_hash(s, size);
    /* translation-send.md TS3, TS6: the bytes as a message to send (any language's script), and as an item's detail */
    static const char *const langs[] = { "en", "zh-CN", "ja", "ko", "ru", "xx" };
    (void)yc_send_needs_translation(langs[size % 6], s, size);
    const char *seen = yc_lang_seen(s, size);   /* (a language it names is one whose letters are there) */
    if (seen && yc_send_needs_translation(!strcmp(seen, "Chinese") ? "zh" : !strcmp(seen, "Korean") ? "ko" : "ja", s, size)) abort();
    char *text = NULL;
    int st = yc_send_state(s, size, &text);
    if (st < -1 || st > YC_SEND_ORIGINAL || (text && st != YC_SEND_DONE)) abort();
    free(text);
    char *dt = yc_send_detail(YC_SEND_DONE, "en", s, size, NULL, NULL, NULL);
    if (yc_send_state(dt, strlen(dt), NULL) != YC_SEND_DONE) abort();
    free(dt);
    return 0;
}
