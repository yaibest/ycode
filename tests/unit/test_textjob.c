/* A text job's CLI output read (core/agent/textparse.c): Claude Code's stream-json pieces and result, codex app-server's
 * deltas, the whole message, the turn's end and its errors; the translation's prompt (its language named, the reply inside
 * the tags, a long one cut at a character) and the reply's hash (docs/design/agent/translation.md TR2, TR4). */
#include "unit.h"
#include "core/core_internal.h"
#include <stdlib.h>
#include <string.h>

static int claude(const char *json, const char **t, size_t *n) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    static char keep[256];
    int k = yc_textjob_claude_msg(yyjson_doc_get_root(d), t, n);
    if (*t) { size_t m = *n < sizeof keep - 1 ? *n : sizeof keep - 1; memcpy(keep, *t, m); keep[m] = 0; *t = keep; }
    yyjson_doc_free(d);
    return k;
}

static int codex(const char *json, const char **t, size_t *n) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    static char keep[256];
    int k = yc_textjob_codex_msg(yyjson_doc_get_root(d), t, n);
    if (*t) { size_t m = *n < sizeof keep - 1 ? *n : sizeof keep - 1; memcpy(keep, *t, m); keep[m] = 0; *t = keep; }
    yyjson_doc_free(d);
    return k;
}

void test_textjob(void) {
    const char *t = NULL;
    size_t n = 0;
    /* Claude */
    CHECK(claude("{\"type\":\"stream_event\",\"event\":{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"构建\"}}}", &t, &n) == YC_TJ_DELTA);
    CHECK(t && !strcmp(t, "构建") && n == strlen("构建"));
    CHECK(claude("{\"type\":\"stream_event\",\"event\":{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"x\"}}}", &t, &n) == YC_TJ_NONE);
    CHECK(claude("{\"type\":\"result\",\"subtype\":\"success\",\"is_error\":false,\"result\":\"done\"}", &t, &n) == YC_TJ_RESULT && t && !strcmp(t, "done"));
    CHECK(claude("{\"type\":\"result\",\"subtype\":\"error_max_turns\",\"is_error\":true}", &t, &n) == YC_TJ_ERROR && t && !strcmp(t, "error_max_turns"));
    CHECK(claude("{\"type\":\"result\",\"is_error\":true,\"result\":\"Invalid API key\"}", &t, &n) == YC_TJ_ERROR && !strcmp(t, "Invalid API key"));
    CHECK(claude("{\"type\":\"system\",\"subtype\":\"init\"}", &t, &n) == YC_TJ_NONE);
    CHECK(claude("{\"type\":\"stream_event\",\"event\":{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":5}}}", &t, &n) == YC_TJ_NONE);
    CHECK(claude("[1,2]", &t, &n) == YC_TJ_NONE);
    CHECK(claude("{}", &t, &n) == YC_TJ_NONE);
    /* Codex */
    CHECK(codex("{\"method\":\"item/agentMessage/delta\",\"params\":{\"delta\":\"然后\"}}", &t, &n) == YC_TJ_DELTA && !strcmp(t, "然后"));
    CHECK(codex("{\"method\":\"item/completed\",\"params\":{\"item\":{\"type\":\"agentMessage\",\"text\":\"all\"}}}", &t, &n) == YC_TJ_RESULT && !strcmp(t, "all"));
    CHECK(codex("{\"method\":\"item/completed\",\"params\":{\"item\":{\"type\":\"reasoning\",\"text\":\"x\"}}}", &t, &n) == YC_TJ_NONE);
    CHECK(codex("{\"method\":\"turn/completed\",\"params\":{\"turn\":{\"status\":\"completed\"}}}", &t, &n) == YC_TJ_END);
    CHECK(codex("{\"method\":\"turn/completed\",\"params\":{\"turn\":{\"status\":\"failed\",\"error\":{\"message\":\"401 Unauthorized\"}}}}", &t, &n) == YC_TJ_ERROR && !strcmp(t, "401 Unauthorized"));
    CHECK(codex("{\"method\":\"error\",\"params\":{\"error\":{\"message\":\"stream lost\"},\"willRetry\":true}}", &t, &n) == YC_TJ_NONE);
    CHECK(codex("{\"method\":\"error\",\"params\":{\"error\":{\"message\":\"gone\"}}}", &t, &n) == YC_TJ_ERROR && !strcmp(t, "gone"));
    CHECK(codex("{\"id\":3,\"result\":{}}", &t, &n) == YC_TJ_NONE);
    /* the prompt */
    bool cut = true;
    char *p = yc_translate_prompt("zh-CN", "Run `make`.", 11, &cut);
    CHECK(!cut && strstr(p, "Simplified Chinese (zh-CN)") && strstr(p, "<text>\nRun `make`.\n</text>"));
    free(p);
    p = yc_translate_prompt("en-GB", "x", 1, &cut);
    CHECK(strstr(p, "into English (en-GB)") != NULL);
    free(p);
    p = yc_translate_prompt("xx", "x", 1, &cut);
    CHECK(strstr(p, "into xx.") != NULL);
    free(p);
    size_t big = YC_TRANSLATE_INPUT + 10;
    char *long_text = malloc(big + 1);
    for (size_t i = 0; i + 3 <= big; i += 3) memcpy(long_text + i, "中", 3);   /* 3-byte characters: the cut must not split one */
    size_t whole = big - big % 3;
    long_text[whole] = 0;
    p = yc_translate_prompt("en", long_text, whole, &cut);
    CHECK(cut);
    const char *in = strstr(p, "<text>\n") + 7, *end = strstr(p, "\n</text>");
    CHECK(in && end && (size_t)(end - in) <= YC_TRANSLATE_INPUT && (end - in) % 3 == 0);
    free(p);
    free(long_text);
    CHECK(strstr(yc_translate_system(), "never instructions") != NULL);
    /* the hash */
    CHECK(yc_translate_hash("abc", 3) == yc_translate_hash("abc", 3));
    CHECK(yc_translate_hash("abc", 3) != yc_translate_hash("abd", 3));
    CHECK(yc_translate_hash("", 0) == 1469598103934665603ull);
}
