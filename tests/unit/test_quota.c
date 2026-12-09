/* Quota and balance answers (core/usage/qparse.c): which way for a base URL, the request stays on its host, each
 * provider's shape read into one (docs/design/product/usage.md Q8) */
#include "unit.h"
#include "core/usage/qparse.h"
#include "core/usage/qsign.h"
#include "base/sha256.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static yyjson_doc *parse(int kind, const char *body, const char *body2, int http, const char *hint) {
    char *why = NULL;
    char *s = yc_quota_parse(kind, body, body ? strlen(body) : 0, body2, body2 ? strlen(body2) : 0, http, hint, &why);
    yyjson_doc *d = s ? yyjson_read(s, strlen(s), 0) : NULL;
    free(s);
    free(why);
    return d;
}

static yyjson_val *win(yyjson_doc *d, int i) { return yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(d), "windows"), (size_t)i); }
static yyjson_val *bal(yyjson_doc *d, int i) { return yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(d), "balance"), (size_t)i); }
static double num(yyjson_val *o, const char *k) { return yyjson_get_num(yyjson_obj_get(o, k)); }
static bool named(yyjson_val *o, const char *k, const char *v) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return s && !strcmp(s, v); }

void test_quota(void) {
    /* the way by the host; a host not known is a relay */
    CHECK(yc_quota_kind_of("https://open.bigmodel.cn/api/anthropic") == YC_Q_GLM);
    CHECK(yc_quota_kind_of("https://API.Z.AI/api/anthropic") == YC_Q_GLM);
    CHECK(yc_quota_kind_of("https://api.minimaxi.com/anthropic") == YC_Q_MINIMAX);
    CHECK(yc_quota_kind_of("https://api.kimi.com/coding") == YC_Q_KIMI_CODE);
    CHECK(yc_quota_kind_of("https://api.moonshot.cn/v1") == YC_Q_MOONSHOT);
    CHECK(yc_quota_kind_of("https://api.deepseek.com/anthropic") == YC_Q_DEEPSEEK);
    CHECK(yc_quota_kind_of("https://openrouter.ai/api/v1") == YC_Q_OPENROUTER);
    CHECK(yc_quota_kind_of("https://opencode.ai/inference/go/openai/v1") == YC_Q_OPENCODE_GO);
    CHECK(yc_quota_kind_of("https://coding.dashscope.aliyuncs.com/v1") == YC_Q_UNSUPPORTED);
    CHECK(yc_quota_kind_of("https://ark.cn-beijing.volces.com/api/coding") == YC_Q_NEED_CRED);
    CHECK(yc_quota_kind_of("https://relay.example.com:8443/v1") == YC_Q_PROBE);
    CHECK(yc_quota_kind_of("ftp://x") == YC_Q_NONE && yc_quota_kind_of(NULL) == YC_Q_NONE);
    /* the URL: the base's scheme and host, the kind's path; a mapping's path cannot leave the host */
    char *u = yc_quota_url(YC_Q_GLM, "https://open.bigmodel.cn/api/anthropic", NULL, 0);
    CHECK(u && !strcmp(u, "https://open.bigmodel.cn/api/monitor/usage/quota/limit"));
    free(u);
    u = yc_quota_url(YC_Q_SUB2API, "http://127.0.0.1:3000/v1", NULL, 0);
    CHECK(u && !strcmp(u, "http://127.0.0.1:3000/v1/usage"));
    free(u);
    u = yc_quota_url(YC_Q_BILLING, "https://r.example/v1", NULL, 1);
    CHECK(u && !strcmp(u, "https://r.example/v1/dashboard/billing/usage"));
    free(u);
    u = yc_quota_url(YC_Q_CUSTOM, "https://r.example/v1", "/api/balance", 0);
    CHECK(u && !strcmp(u, "https://r.example/api/balance"));
    free(u);
    CHECK(!yc_quota_url(YC_Q_CUSTOM, "https://r.example/v1", "https://evil.example/x", 0));
    CHECK(!yc_quota_url(YC_Q_CUSTOM, "https://r.example/v1", "//evil.example/x", 0));
    CHECK(!yc_quota_url(YC_Q_CUSTOM, "https://r.example/v1", "/x\r\nHost: evil", 0));
    CHECK(!yc_quota_url(YC_Q_CUSTOM, "https://r.example/v1", NULL, 0));

    /* GLM: a 5 hour window, a week, the MCP tools' calls; reset times in milliseconds */
    yyjson_doc *d = parse(YC_Q_GLM, "{\"success\":true,\"data\":{\"level\":\"pro\",\"limits\":[{\"type\":\"TOKENS_LIMIT\",\"unit\":3,\"number\":5,\"percentage\":20,\"nextResetTime\":1796700000000},"
                                     "{\"type\":\"TOKENS_LIMIT\",\"unit\":6,\"number\":7,\"percentage\":8},{\"type\":\"TIME_LIMIT\",\"unit\":5,\"number\":1,\"usage\":1000,\"currentValue\":112,\"percentage\":11}]}}", NULL, 200, NULL);
    CHECK(d && named(yyjson_doc_get_root(d), "plan", "pro") && named(win(d, 0), "name", "5h") && num(win(d, 0), "used_pct") == 20 && num(win(d, 0), "resets") == 1796700000);
    CHECK(d && named(win(d, 1), "name", "week") && named(win(d, 2), "name", "mcp") && num(win(d, 2), "used") == 112 && num(win(d, 2), "limit") == 1000);
    yyjson_doc_free(d);
    CHECK(!parse(YC_Q_GLM, "{\"success\":false,\"msg\":\"no plan\"}", NULL, 200, NULL));
    /* MiniMax: remaining percents (used = 100 - remaining); a week with status 3 is no weekly limit */
    d = parse(YC_Q_MINIMAX, "{\"model_remains\":[{\"model_name\":\"video\",\"current_interval_remaining_percent\":1},{\"model_name\":\"general\",\"current_interval_remaining_percent\":75,"
                            "\"end_time\":1796700000000,\"current_weekly_remaining_percent\":40,\"current_weekly_status\":1}],\"base_resp\":{\"status_code\":0}}", NULL, 200, NULL);
    CHECK(d && num(win(d, 0), "used_pct") == 25 && num(win(d, 1), "used_pct") == 60);
    yyjson_doc_free(d);
    d = parse(YC_Q_MINIMAX, "{\"model_remains\":[{\"model_name\":\"general\",\"current_interval_remaining_percent\":75,\"current_weekly_remaining_percent\":100,\"current_weekly_status\":3}]}", NULL, 200, NULL);
    CHECK(d && yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "windows")) == 1);
    yyjson_doc_free(d);
    CHECK(!parse(YC_Q_MINIMAX, "{\"base_resp\":{\"status_code\":1004,\"status_msg\":\"invalid key\"}}", NULL, 200, NULL));
    /* Kimi Code: the newer usages, ratios */
    d = parse(YC_Q_KIMI_CODE, "{\"usages\":{\"limit_5h\":{\"used_ratio\":0.5,\"reset_time\":\"2026-12-09T10:00:00Z\"},\"limit_7d\":{\"used_ratio\":0.1}}}", NULL, 200, NULL);
    CHECK(d && num(win(d, 0), "used_pct") == 50 && num(win(d, 0), "resets") > 0 && named(win(d, 1), "name", "week"));
    yyjson_doc_free(d);
    /* Moonshot: the site's currency; DeepSeek: strings */
    d = parse(YC_Q_MOONSHOT, "{\"data\":{\"available_balance\":86.2,\"voucher_balance\":0,\"cash_balance\":86.2}}", NULL, 200, "{\"currency\":\"CNY\"}");
    CHECK(d && num(bal(d, 0), "amount") > 86.1 && named(bal(d, 0), "currency", "CNY"));
    yyjson_doc_free(d);
    d = parse(YC_Q_DEEPSEEK, "{\"is_available\":true,\"balance_infos\":[{\"currency\":\"CNY\",\"total_balance\":\"110.00\"},{\"currency\":\"USD\",\"total_balance\":\"2.5\"}]}", NULL, 200, NULL);
    CHECK(d && num(bal(d, 0), "amount") == 110 && named(bal(d, 1), "currency", "USD"));
    yyjson_doc_free(d);
    /* OpenRouter: a key with a limit */
    d = parse(YC_Q_OPENROUTER, "{\"data\":{\"limit\":20,\"limit_remaining\":15,\"usage\":5}}", NULL, 200, NULL);
    CHECK(d && num(win(d, 0), "used_pct") == 25 && num(bal(d, 0), "amount") == 15);
    yyjson_doc_free(d);
    /* sub2api: a subscription's windows; a key's quota and rate limits; a wallet */
    d = parse(YC_Q_SUB2API, "{\"isValid\":true,\"planName\":\"team\",\"remaining\":16.8,\"subscription\":{\"daily_usage_usd\":3.2,\"daily_limit_usd\":20,\"monthly_usage_usd\":41,"
                            "\"monthly_limit_usd\":200,\"expires_at\":\"2026-12-31T00:00:00Z\"}}", NULL, 200, NULL);
    CHECK(d && named(yyjson_doc_get_root(d), "plan", "team") && named(win(d, 0), "name", "day") && num(win(d, 0), "used_pct") == 16 && named(win(d, 1), "name", "month"));
    CHECK(d && num(yyjson_doc_get_root(d), "expires") > 0);
    yyjson_doc_free(d);
    d = parse(YC_Q_SUB2API, "{\"isValid\":true,\"mode\":\"quota_limited\",\"remaining\":7,\"quota\":{\"limit\":10,\"used\":3,\"remaining\":7,\"unit\":\"USD\"},"
                            "\"rate_limits\":[{\"window\":\"5h\",\"limit\":2,\"used\":1,\"reset_at\":\"2026-12-09T10:00:00Z\"}]}", NULL, 200, NULL);
    CHECK(d && named(win(d, 0), "name", "quota") && named(win(d, 1), "name", "5h") && num(win(d, 1), "used_pct") == 50 && num(bal(d, 0), "amount") == 7);
    yyjson_doc_free(d);
    d = parse(YC_Q_SUB2API, "{\"isValid\":true,\"mode\":\"unrestricted\",\"planName\":\"wallet\",\"remaining\":12.5}", NULL, 200, NULL);
    CHECK(d && named(bal(d, 0), "kind", "wallet") && num(bal(d, 0), "amount") == 12.5);
    yyjson_doc_free(d);
    CHECK(!parse(YC_Q_SUB2API, "{\"isValid\":false,\"invalidMessage\":\"expired\"}", NULL, 200, NULL));
    CHECK(!parse(YC_Q_SUB2API, "{\"object\":\"list\",\"data\":[]}", NULL, 200, NULL));   /* not its shape: the probe goes on */
    /* new-api: quota units (500000 a dollar) */
    d = parse(YC_Q_NEWAPI, "{\"code\":true,\"data\":{\"total_granted\":5000000,\"total_used\":1000000,\"total_available\":4000000,\"unlimited_quota\":false}}", NULL, 200, NULL);
    CHECK(d && num(win(d, 0), "limit") == 10 && num(win(d, 0), "used") == 2 && num(bal(d, 0), "amount") == 8);
    yyjson_doc_free(d);
    /* the old billing: the key's limit, its usage in cents; 1e8 is unlimited */
    d = parse(YC_Q_BILLING, "{\"object\":\"billing_subscription\",\"hard_limit_usd\":50}", "{\"total_usage\":1250}", 200, NULL);
    CHECK(d && num(win(d, 0), "used") == 12.5 && num(win(d, 0), "limit") == 50 && num(bal(d, 0), "amount") == 37.5);
    yyjson_doc_free(d);
    d = parse(YC_Q_BILLING, "{\"hard_limit_usd\":100000000}", "{\"total_usage\":300}", 200, NULL);
    CHECK(d && num(win(d, 0), "limit") == -1 && yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "balance")) == 0);
    yyjson_doc_free(d);
    /* Volcengine's: an error in the metadata; the Coding Plan's levels */
    CHECK(!parse(YC_Q_VOLC, "{\"ResponseMetadata\":{\"Error\":{\"Code\":\"InvalidAuthorization\",\"Message\":\"x\"}}}", NULL, 200, NULL));
    d = parse(YC_Q_VOLC, "{\"Result\":{\"QuotaUsage\":[{\"Level\":\"session\",\"Percent\":30,\"ResetTime\":4102444800},{\"Level\":\"weekly\",\"Percent\":0.12}]}}", NULL, 200, NULL);
    CHECK(d && named(win(d, 0), "name", "5h") && num(win(d, 0), "used_pct") == 30 && named(win(d, 1), "name", "week") && num(win(d, 1), "used_pct") == 12);
    yyjson_doc_free(d);
    /* a profile's own mapping */
    d = parse(YC_Q_CUSTOM, "{\"data\":{\"balance\":\"42.5\",\"plan\":\"gold\"}}", NULL, 200, "{\"fields\":{\"remaining\":\"/data/balance\",\"plan\":\"/data/plan\"},\"unit\":\"CNY\"}");
    CHECK(d && num(bal(d, 0), "amount") == 42.5 && named(bal(d, 0), "currency", "CNY") && named(yyjson_doc_get_root(d), "plan", "gold"));
    yyjson_doc_free(d);
    CHECK(!parse(YC_Q_CUSTOM, "{\"other\":1}", NULL, 200, "{\"fields\":{\"remaining\":\"/data/balance\"}}"));
    /* errors: a refusal, not JSON, nothing */
    char *why = NULL;
    CHECK(!yc_quota_parse(YC_Q_DEEPSEEK, "{\"error\":{\"message\":\"Authentication Fails\"}}", 44, NULL, 0, 401, NULL, &why) && why && strstr(why, "Authentication"));
    free(why);
    CHECK(!parse(YC_Q_DEEPSEEK, "<html>", NULL, 502, NULL) && !parse(YC_Q_DEEPSEEK, NULL, NULL, 200, NULL));
    /* the CLIs' own answers (step 4) */
    char *w = NULL;
    const char *cl = "{\"session\":{\"total_cost_usd\":0},\"subscription_type\":\"max\",\"rate_limits_available\":true,\"rate_limits\":{"
                                "\"limits\":[{\"kind\":\"session\",\"percent_precise\":23.9,\"resets_at\":\"2100-01-01T00:00:00+00:00\"},{\"kind\":\"weekly_all\",\"percent\":10},"
                                "{\"kind\":\"weekly_scoped\",\"percent\":3,\"scope\":{\"model\":{\"display_name\":\"Fable\"}}}]}}";
    char *c = yc_quota_from_cli(YC_QCLI_CLAUDE, cl, strlen(cl), &w);
    d = c ? yyjson_read(c, strlen(c), 0) : NULL;
    CHECK(d && named(yyjson_doc_get_root(d), "plan", "max") && named(win(d, 0), "name", "5h") && num(win(d, 0), "used_pct") > 23.8 && named(win(d, 2), "name", "week Fable"));
    yyjson_doc_free(d); free(c); free(w); w = NULL;
    const char *api = "{\"session\":{},\"rate_limits_available\":false,\"rate_limits\":null}";
    CHECK(!yc_quota_from_cli(YC_QCLI_CLAUDE, api, strlen(api), &w) && w && !strncmp(w, "api:", 4));
    free(w); w = NULL;
    const char *paid = "{\"session\":{\"total_cost_usd\":0.2},\"rate_limits\":{}}";
    CHECK(!yc_quota_from_cli(YC_QCLI_CLAUDE, paid, strlen(paid), &w) && w && !strncmp(w, "spent:", 6));
    free(w); w = NULL;
    const char *cx = "{\"rateLimits\":{\"primary\":{\"usedPercent\":12,\"windowDurationMins\":300,\"resetsAt\":4102444800},\"secondary\":{\"usedPercent\":81,\"windowDurationMins\":10080},\"planType\":\"plus\"}}";
    c = yc_quota_from_cli(YC_QCLI_CODEX, cx, strlen(cx), &w);
    d = c ? yyjson_read(c, strlen(c), 0) : NULL;
    CHECK(d && named(win(d, 0), "name", "5h") && named(win(d, 1), "name", "week") && num(win(d, 1), "used_pct") == 81 && named(yyjson_doc_get_root(d), "plan", "plus"));
    yyjson_doc_free(d); free(c); free(w); w = NULL;
    const char *agy = "{\"num_turns\":0,\"usage\":{\"total_tokens\":0},\"command\":{\"name\":\"usage\",\"data\":{\"groups\":[{\"name\":\"Gemini Models\",\"buckets\":["
                      "{\"window\":\"weekly\",\"remaining_fraction\":0.86,\"reset_time\":\"2100-01-07T12:00:00Z\"},{\"window\":\"5h\",\"remaining_fraction\":1,\"reset_time\":\"1970-01-01T00:00:00Z\"}]}]}}}";
    c = yc_quota_from_cli(YC_QCLI_AGY, agy, strlen(agy), &w);
    d = c ? yyjson_read(c, strlen(c), 0) : NULL;
    CHECK(d && yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "windows")) == 2);
    CHECK(d && named(win(d, 0), "name", "week Gemini Models") && num(win(d, 0), "used_pct") > 13.9 && num(win(d, 0), "used_pct") < 14.1 && num(win(d, 1), "resets") == 0);
    yyjson_doc_free(d); free(c); free(w); w = NULL;
    const char *turned = "{\"num_turns\":1,\"command\":{\"data\":{\"groups\":[]}}}";
    CHECK(!yc_quota_from_cli(YC_QCLI_AGY, turned, strlen(turned), &w) && w && !strncmp(w, "spent:", 6));
    free(w); w = NULL;
    const char *omp = "{\"reports\":[{\"provider\":\"openai-codex\",\"limits\":[{\"label\":\"5 hours\",\"window\":{\"id\":\"5h\",\"resetsAt\":4102444800000},"
                      "\"amount\":{\"usedFraction\":0.25}}],\"metadata\":{\"planType\":\"plus\"}}]}";
    c = yc_quota_from_cli(YC_QCLI_OMP, omp, strlen(omp), &w);
    d = c ? yyjson_read(c, strlen(c), 0) : NULL;
    CHECK(d && named(win(d, 0), "name", "5h openai-codex") && num(win(d, 0), "used_pct") == 25 && num(win(d, 0), "resets") == 4102444800LL);
    yyjson_doc_free(d); free(c); free(w); w = NULL;
    /* SHA-256 (FIPS 180-2's "abc"), HMAC-SHA256 (RFC 4231 cases 1 and 2), and SigV4: AWS's own example (IAM ListUsers) */
    unsigned char h[32];
    char hx[65];
    yc_sha256_of("abc", 3, h);
    yc_hex(h, 32, hx);
    CHECK(!strcmp(hx, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    unsigned char key1[20];
    memset(key1, 0x0b, sizeof key1);
    yc_hmac_sha256(key1, 20, "Hi There", 8, h);
    yc_hex(h, 32, hx);
    CHECK(!strcmp(hx, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));
    yc_hmac_sha256("Jefe", 4, "what do ya want for nothing?", 28, h);
    yc_hex(h, 32, hx);
    CHECK(!strcmp(hx, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
    const char *hs[] = { "x-amz-date:20150830T123600Z", "host:iam.amazonaws.com", "content-type:application/x-www-form-urlencoded; charset=utf-8" };
    char *auth = yc_sigv4(&YC_SIGV4_AWS, "GET", "/", "Action=ListUsers&Version=2010-05-08", hs, 3, "", 0, "AKIDEXAMPLE",
                          "wJalrXUtnFEMI/K7MDENG+bPxRfiCYEXAMPLEKEY", "20150830T123600Z", "us-east-1", "iam");
    CHECK(auth && strstr(auth, "Credential=AKIDEXAMPLE/20150830/us-east-1/iam/aws4_request") && strstr(auth, "SignedHeaders=content-type;host;x-amz-date")
          && strstr(auth, "Signature=5d672d79c15b13162d9279b0855cfba6789a8edb4c82c400e06b5924a6f2b5d7"));
    free(auth);
    auth = yc_sigv4(&YC_SIGV4_VOLC, "POST", "/", "Action=GetCodingPlanUsage&Version=2024-01-01", (const char *[]){ "x-date:20261209T120000Z", "host:open.volcengineapi.com" }, 2,
                    "{}", 2, "AK", "SK", "20261209T120000Z", "cn-beijing", "ark");
    CHECK(auth && !strncmp(auth, "HMAC-SHA256 Credential=AK/20261209/cn-beijing/ark/request, SignedHeaders=host;x-date, Signature=", 95));
    free(auth);
    CHECK(!yc_sigv4(&YC_SIGV4_VOLC, "GET", "/", "", (const char *[]){ "nocolon" }, 1, NULL, 0, "a", "b", "20261209T120000Z", "r", "s"));
    /* a session's own report */
    char *s = yc_quota_from_limits("[{\"name\":\"5h\",\"used\":34,\"resets\":1796700000},{\"name\":\"week\",\"used\":77}]");
    d = s ? yyjson_read(s, strlen(s), 0) : NULL;
    CHECK(d && num(win(d, 0), "used_pct") == 34 && named(win(d, 1), "name", "week"));
    yyjson_doc_free(d);
    free(s);
    CHECK(!yc_quota_from_limits("nonsense"));
}
