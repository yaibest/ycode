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

    /* translation-send.md TS3: a message already in the language it goes in is not translated */
#define NEEDS(lang, s) yc_send_needs_translation(lang, s, strlen(s))
    CHECK(!NEEDS("en", "Fix the failing test in src/core.c"));
    CHECK(NEEDS("en", "修复 src/core.c 里失败的测试"));
    CHECK(!NEEDS("en", "rename the label `保存` to Save"));             /* code is not words */
    CHECK(!NEEDS("en", "```\n// 注释\nint x;\n```\nwhy does this crash?"));
    CHECK(!NEEDS("en", "see https://例子.cn/页面 and @张三"));          /* a URL, a mention */
    CHECK(NEEDS("en", "Пожалуйста, исправь тест"));
    CHECK(NEEDS("en-GB", "café et 修复"));
    CHECK(!NEEDS("fr", "corrige le café"));
    CHECK(!NEEDS("en", "123 + 456 = ? 🙂 ..."));                      /* no letters at all */
    CHECK(!NEEDS("en", ""));
    CHECK(!NEEDS("zh-CN", "把 foo 改成 bar 并且跑一下测试"));
    CHECK(NEEDS("zh-CN", "rename foo to bar and run the tests"));
    CHECK(NEEDS("ja", "修复这个测试"));                                /* Han alone is not Japanese */
    CHECK(!NEEDS("ja", "このテストを直してください"));
    CHECK(!NEEDS("ko", "이 테스트를 고쳐 주세요"));
    CHECK(NEEDS("xx", "anything"));                                     /* a script not told apart: always */
    CHECK(!NEEDS("en", "`unclosed span with 中文"));                  /* (an unclosed span runs to the line's end) */
    CHECK(NEEDS("en", "\xff\xfe 中文 \xe4\xb8"));                      /* not UTF-8, a cut character: read past */
    CHECK(!yc_send_needs_translation("en", NULL, 0) && !yc_send_needs_translation(NULL, "x", 1));
#undef NEEDS
    /* the language that a text's letters say (what an item of the list has its account written in: lead/leadtext.c) */
    static const struct { const char *text, *is; } SEEN[] = {
        { "python3 notes.py list 打出来的最后多一行，说还有几条没做完", "Chinese" }, { "README 里加一节", "Chinese" }, { "修复这个测试", "Chinese" }, { "`make test` 失败了", "Chinese" },
        { "このテストを直してください", "Japanese" }, { "ログインできない", "Japanese" }, { "이 테스트를 고쳐 주세요", "Korean" },
        { "rename the label 保存 to 存储 wherever it is", NULL }, { "rename the label `保存` to Save", NULL }, { "Fix the failing test", NULL }, { "corrige le café", NULL },
        { "Пожалуйста, исправь тест", NULL },   /* (more than one language has these letters) */
        { "see https://例子.cn/页面 and @张三", NULL }, { "123 + 456 🙂", NULL }, { "", NULL }, { "\xe4\xb8", NULL } };
    for (size_t i = 0; i < sizeof SEEN / sizeof SEEN[0]; i++) {
        const char *is = yc_lang_seen(SEEN[i].text, strlen(SEEN[i].text));
        CHECK(SEEN[i].is ? is && !strcmp(is, SEEN[i].is) : !is);
    }
    CHECK(!yc_lang_seen(NULL, 0));
    /* TS6: the item's detail */
    char *d = yc_send_detail(YC_SEND_DONE, "en", "Fix it", 6, "claude-code", "haiku", NULL), *sent = NULL;
    CHECK(yc_send_state(d, strlen(d), &sent) == YC_SEND_DONE && sent && !strcmp(sent, "Fix it"));
    CHECK(strstr(d, "\"lang\":\"en\"") && strstr(d, "\"model\":\"haiku\""));
    free(sent);
    free(d);
    d = yc_send_detail(YC_SEND_FAILED, NULL, NULL, 0, NULL, NULL, "core-send-tr-stopped");
    CHECK(yc_send_state(d, strlen(d), &sent) == YC_SEND_FAILED && !sent && strstr(d, "core-send-tr-stopped"));
    free(d);
    d = yc_send_detail(YC_SEND_RUNNING, "en", "Fi", 2, NULL, NULL, NULL);
    CHECK(yc_send_state(d, strlen(d), &sent) == YC_SEND_RUNNING && !sent);   /* (the text only once it is done) */
    free(d);
    d = yc_send_detail(YC_SEND_DONE, "en", "ok \xe4\xb8", 5, NULL, NULL, NULL);   /* a piece that ends inside a character */
    CHECK(yc_send_state(d, strlen(d), &sent) == YC_SEND_DONE && sent && !memcmp(sent, "ok \xe4\xb8", 5));
    free(sent);
    free(d);
    CHECK(yc_send_state("{\"cmd\":{}}", 10, NULL) == -1);   /* a tool's detail */
    CHECK(yc_send_state("{\"send\":{\"state\":\"bogus\"}}", 26, NULL) == -1);
    CHECK(yc_send_state("{\"send\"", 7, NULL) == -1);
    CHECK(strstr(yc_send_system(), "[Image 1]") != NULL);
    /* translation-select.md SL3: a selection's key, the same on both sides; the text cut at YC_SELTR_IN (at a character) */
    char a[48], b[48];
    yc_seltr_path(a, sizeof a, "zh-CN", "hello", 5);
    CHECK(!strncmp(a, "zh-CN:", 6) && strlen(a) == 6 + 16);
    yc_seltr_path(b, sizeof b, "zh-CN", "hello", 5);
    CHECK(!strcmp(a, b));
    yc_seltr_path(b, sizeof b, "en", "hello", 5);
    CHECK(strcmp(a, b) && !strcmp(a + 6, b + 3));   /* (another language: another key, the same hash) */
    yc_seltr_path(b, sizeof b, "zh-CN", "hellO", 5);
    CHECK(strcmp(a, b));
    size_t sbig = YC_SELTR_IN + 100;
    char *sel_text = malloc(sbig);
    if (!sel_text) abort();
    memset(sel_text, 'x', sbig);
    memcpy(sel_text + YC_SELTR_IN - 1, "\xe4\xb8\xad", 3);   /* a character across the cut */
    char c1[48], c2[48];
    yc_seltr_path(c1, sizeof c1, "en", sel_text, sbig);
    yc_seltr_path(c2, sizeof c2, "en", sel_text, YC_SELTR_IN - 1);   /* what it is cut to: before that character */
    CHECK(!strcmp(c1, c2));
    free(sel_text);
}
