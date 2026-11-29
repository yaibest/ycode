/* A provider's model list (core/agent/providers.c): the shapes APIs answer with, and where a base URL's list is. */
#include "unit.h"
#include "core/core_internal.h"
#include <stdlib.h>
#include <string.h>

static bool urls_are(const char *base, const char *const *want, int nwant) {
    char *u[5];
    int n = yc_models_urls(base, NULL, u, 5);
    bool ok = n == nwant;
    for (int i = 0; i < n; i++) { ok = ok && !strcmp(u[i], want[i]); free(u[i]); }
    return ok;
}

void test_models(void) {
    const char *oa = "{\"data\":[{\"id\":\"deepseek-v4-pro\"},{\"id\":\"deepseek-v4-flash\"},{\"id\":\"deepseek-v4-pro\"}]}";
    char *s = yc_models_parse(oa, strlen(oa));
    CHECK(s && !strcmp(s, "[{\"value\":\"deepseek-v4-pro\",\"name\":\"deepseek-v4-pro\"},{\"value\":\"deepseek-v4-flash\",\"name\":\"deepseek-v4-flash\"}]"));
    free(s);
    const char *anth = "{\"data\":[{\"type\":\"model\",\"id\":\"claude-opus-5-5\",\"display_name\":\"Claude Opus 5.5\"}]}";
    s = yc_models_parse(anth, strlen(anth));
    CHECK(s && strstr(s, "\"value\":\"claude-opus-5-5\",\"name\":\"Claude Opus 5.5\""));
    free(s);
    const char *google = "{\"models\":[{\"name\":\"models/gemini-3-pro\",\"displayName\":\"Gemini 3 Pro\"}]}";
    s = yc_models_parse(google, strlen(google));
    CHECK(s && strstr(s, "\"value\":\"gemini-3-pro\",\"name\":\"Gemini 3 Pro\""));
    free(s);
    s = yc_models_parse("[\"a\",\"b\"]", 9);
    CHECK(s && strstr(s, "\"value\":\"a\"") && strstr(s, "\"value\":\"b\""));
    free(s);
    CHECK(yc_models_parse("{\"error\":\"no\"}", 14) == NULL);
    CHECK(yc_models_parse("<html>", 6) == NULL);

    CHECK(urls_are("https://api.deepseek.com", (const char *const[]){ "https://api.deepseek.com/v1/models", "https://api.deepseek.com/models" }, 2));
    CHECK(urls_are("https://api.moonshot.cn/v1/", (const char *const[]){ "https://api.moonshot.cn/v1/models" }, 1));
    CHECK(urls_are("https://api.deepseek.com/anthropic", (const char *const[]){ "https://api.deepseek.com/anthropic/v1/models",
                   "https://api.deepseek.com/anthropic/models", "https://api.deepseek.com/v1/models" }, 3));
    CHECK(urls_are("https://dashscope.aliyuncs.com/apps/anthropic", (const char *const[]){ "https://dashscope.aliyuncs.com/apps/anthropic/v1/models",
                   "https://dashscope.aliyuncs.com/apps/anthropic/models", "https://dashscope.aliyuncs.com/compatible-mode/v1/models" }, 3));
    char *one[5];
    CHECK(yc_models_urls("https://x", "https://y/list", one, 5) == 1 && !strcmp(one[0], "https://y/list"));
    free(one[0]);
}
