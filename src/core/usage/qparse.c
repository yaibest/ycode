/* Quota and balance answers read into one shape (qparse.h). The shapes, and which provider says what, are
 * docs/design/product/usage.md Q8; each reader takes what it knows and leaves the rest (the shapes drift). Pure. */
#include "core/usage/qparse.h"
#include "core/usage/uparse.h"   /* yc_uparse_time */
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <yyjson.h>

#define WINDOWS_MAX 16
#define BALANCES_MAX 8
#define NEWAPI_UNIT 500000.0   /* new-api / one-api: this much quota is one US dollar */
#define UNLIMITED_USD 1e8      /* one-api's hard_limit_usd for a key without a limit */

const char *const YC_Q_NAMES[YC_Q_KINDS] = { "none", "glm", "minimax", "kimi-code", "moonshot", "deepseek", "openrouter", "opencode-go",
                                             "sub2api", "newapi", "billing", "custom", "probe", "unsupported", "need-cred", "volc" };

int yc_quota_kind_named(const char *name) {
    for (int k = 1; name && k < YC_Q_KINDS; k++) if (!strcmp(name, YC_Q_NAMES[k])) return k;
    return YC_Q_NONE;
}

/* "https://host:port/path" -> scheme and host in out ("https://host:port"); false when not http(s) */
static bool origin_of(const char *url, char *out, size_t cap, char *host, size_t hcap) {
    if (!url) return false;
    size_t skip = !strncasecmp(url, "https://", 8) ? 8 : !strncasecmp(url, "http://", 7) ? 7 : 0;
    if (!skip) return false;
    const char *end = url + skip;
    while (*end && *end != '/' && *end != '?' && *end != '#') end++;
    size_t n = (size_t)(end - url);
    if (n <= skip || n >= cap) return false;
    memcpy(out, url, n);
    out[n] = 0;
    if (host) {
        const char *h = url + skip, *c = memchr(h, ':', (size_t)(end - h));
        size_t hn = (size_t)((c ? c : end) - h);
        if (hn >= hcap) hn = hcap - 1;
        for (size_t i = 0; i < hn; i++) host[i] = (char)((h[i] >= 'A' && h[i] <= 'Z') ? h[i] + 32 : h[i]);
        host[hn] = 0;
    }
    return true;
}

static bool host_is(const char *host, const char *name) {   /* the name or a subdomain of it */
    size_t a = strlen(host), b = strlen(name);
    return a == b ? !strcmp(host, name) : a > b && host[a - b - 1] == '.' && !strcmp(host + a - b, name);
}

int yc_quota_kind_of(const char *base_url) {
    char origin[512], host[256];
    if (!origin_of(base_url, origin, sizeof origin, host, sizeof host)) return YC_Q_NONE;
    if (!strcmp(host, "open.bigmodel.cn") || !strcmp(host, "api.z.ai")) return YC_Q_GLM;
    if (!strcmp(host, "api.minimaxi.com") || !strcmp(host, "api.minimax.io")) return YC_Q_MINIMAX;
    if (!strcmp(host, "api.kimi.com")) return YC_Q_KIMI_CODE;
    if (!strcmp(host, "api.moonshot.cn") || !strcmp(host, "api.moonshot.ai")) return YC_Q_MOONSHOT;
    if (!strcmp(host, "api.deepseek.com")) return YC_Q_DEEPSEEK;
    if (!strcmp(host, "openrouter.ai")) return YC_Q_OPENROUTER;
    if (!strcmp(host, "opencode.ai")) return YC_Q_OPENCODE_GO;
    if (host_is(host, "dashscope.aliyuncs.com") || host_is(host, "dashscope-intl.aliyuncs.com")) return YC_Q_UNSUPPORTED;
    if (host_is(host, "volces.com")) return YC_Q_NEED_CRED;
    if (!strcmp(host, "api.anthropic.com") || !strcmp(host, "api.openai.com")) return YC_Q_UNSUPPORTED;   /* (no balance for a key) */
    return YC_Q_PROBE;
}

char *yc_quota_url(int kind, const char *base_url, const char *path, int second) {
    char origin[512];
    if (!origin_of(base_url, origin, sizeof origin, NULL, 0)) return NULL;
    const char *p = NULL;
    switch (kind) {
    case YC_Q_GLM: p = "/api/monitor/usage/quota/limit"; break;
    case YC_Q_MINIMAX: p = "/v1/api/openplatform/coding_plan/remains"; break;
    case YC_Q_KIMI_CODE: p = "/coding/v1/usages"; break;
    case YC_Q_MOONSHOT: p = "/v1/users/me/balance"; break;
    case YC_Q_DEEPSEEK: p = "/user/balance"; break;
    case YC_Q_OPENROUTER: p = "/api/v1/key"; break;
    case YC_Q_OPENCODE_GO: p = "/zen/go/v1/usage"; break;
    case YC_Q_SUB2API: p = "/v1/usage"; break;
    case YC_Q_NEWAPI: p = "/api/usage/token/"; break;
    case YC_Q_BILLING: p = second ? "/v1/dashboard/billing/usage" : "/v1/dashboard/billing/subscription"; break;
    case YC_Q_CUSTOM: p = path; break;
    default: return NULL;
    }
    if (!p || p[0] != '/' || strstr(p, "//") || strchr(p, '\n') || strchr(p, '\r') || strchr(p, ' ')) return NULL;   /* only a path: the host stays the profile's */
    return yc_printf("%s%s", origin, p);
}

/* ---- reading ---- */

static double num_of(yyjson_val *v) {   /* a number, or a number in a string; NaN-free; -1 none */
    if (yyjson_is_num(v)) { double d = yyjson_get_num(v); return d == d && d > -1e15 && d < 1e15 ? d : -1; }
    if (yyjson_is_str(v)) {
        char *end = NULL;
        double d = strtod(yyjson_get_str(v), &end);
        return end && end != yyjson_get_str(v) && d == d && d > -1e15 && d < 1e15 ? d : -1;
    }
    return -1;
}

static int int_of(yyjson_val *v) {   /* a small count (a unit, a number of hours): clamped before it becomes an int */
    double d = num_of(v);
    return d < -1000000 ? -1 : d > 1000000 ? 1000000 : (int)d;
}

static long long time_of(yyjson_val *v) {   /* Unix seconds from seconds, milliseconds or ISO 8601; 0 none */
    if (yyjson_is_str(v)) {
        const char *s = yyjson_get_str(v);
        long long t = yc_uparse_time(s, strlen(s));
        if (t > 0) return t;
    }
    double d = num_of(v);
    if (d <= 0) return 0;
    if (d > 1e11) d /= 1000;
    return d < 1e11 ? (long long)d : 0;
}

static const char *str_of(yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return s && *s ? s : NULL; }

typedef struct {
    yyjson_mut_doc *d;
    yyjson_mut_val *root, *windows, *balance;
    int nw, nb;
} out;

static void out_begin(out *o, int kind) {
    o->d = yyjson_mut_doc_new(NULL);
    o->root = yyjson_mut_obj(o->d);
    yyjson_mut_doc_set_root(o->d, o->root);
    yyjson_mut_obj_add_str(o->d, o->root, "kind", YC_Q_NAMES[kind]);
    o->windows = yyjson_mut_arr(o->d);
    o->balance = yyjson_mut_arr(o->d);
    o->nw = o->nb = 0;
}

static void put_window(out *o, const char *name, double used_pct, double used, double limit, const char *unit, long long resets) {
    if (o->nw >= WINDOWS_MAX || !name) return;
    if (used_pct < 0 && used >= 0 && limit > 0) used_pct = used * 100.0 / limit;
    if (used_pct > 1000) used_pct = 1000;
    if (used_pct < 0 && used < 0) return;   /* nothing told about it */
    yyjson_mut_val *w = yyjson_mut_obj(o->d);
    yyjson_mut_obj_add_strcpy(o->d, w, "name", name);
    yyjson_mut_obj_add_real(o->d, w, "used_pct", used_pct);
    yyjson_mut_obj_add_real(o->d, w, "used", used);
    yyjson_mut_obj_add_real(o->d, w, "limit", limit);
    yyjson_mut_obj_add_strcpy(o->d, w, "unit", unit ? unit : "percent");
    yyjson_mut_obj_add_int(o->d, w, "resets", resets > 0 ? resets : 0);
    yyjson_mut_arr_append(o->windows, w);
    o->nw++;
}

static void put_balance(out *o, double amount, const char *currency, const char *kind) {
    if (o->nb >= BALANCES_MAX || amount < -1e12) return;
    yyjson_mut_val *b = yyjson_mut_obj(o->d);
    yyjson_mut_obj_add_real(o->d, b, "amount", amount);
    yyjson_mut_obj_add_strcpy(o->d, b, "currency", currency && *currency ? currency : "USD");
    yyjson_mut_obj_add_strcpy(o->d, b, "kind", kind ? kind : "cash");
    yyjson_mut_arr_append(o->balance, b);
    o->nb++;
}

static char *out_end(out *o, bool any) {
    yyjson_mut_obj_add_val(o->d, o->root, "windows", o->windows);
    yyjson_mut_obj_add_val(o->d, o->root, "balance", o->balance);
    char *s = any ? yyjson_mut_write(o->d, 0, NULL) : NULL;
    yyjson_mut_doc_free(o->d);
    return s;
}

static void why_text(char **why, const char *text, size_t n) {   /* a provider's message: a line, cut */
    if (!why) return;
    free(*why);
    if (n > 200) n = yc_utf8_cut(text, n, 200);
    char *s = yc_strndup(text, n);
    for (char *p = s; *p; p++) if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    *why = s;
}

/* GLM: data.limits [{type, unit, number, percentage, currentValue, usage, remaining, nextResetTime}], data.level */
static bool read_glm(out *o, yyjson_val *root, char **why) {
    yyjson_val *ok = yyjson_obj_get(root, "success"), *data = yyjson_obj_get(root, "data");
    if (yyjson_is_bool(ok) && !yyjson_get_bool(ok)) { const char *m = str_of(root, "msg"); if (m) why_text(why, m, strlen(m)); return false; }
    yyjson_val *limits = yyjson_obj_get(data, "limits"), *l;
    if (!yyjson_is_arr(limits)) return false;
    if (str_of(data, "level")) yyjson_mut_obj_add_strcpy(o->d, o->root, "plan", str_of(data, "level"));
    size_t i, n;
    yyjson_arr_foreach(limits, i, n, l) {
        const char *type = str_of(l, "type");
        int unit = int_of(yyjson_obj_get(l, "unit")), number = int_of(yyjson_obj_get(l, "number"));
        double pct = num_of(yyjson_obj_get(l, "percentage"));
        long long resets = time_of(yyjson_obj_get(l, "nextResetTime"));
        if (type && !strcmp(type, "TIME_LIMIT")) {   /* MCP tools' calls */
            double used = num_of(yyjson_obj_get(l, "currentValue")), cap = num_of(yyjson_obj_get(l, "usage"));
            double left = num_of(yyjson_obj_get(l, "remaining"));
            if (cap <= 0 && used >= 0 && left >= 0) cap = used + left;
            put_window(o, "mcp", pct, used, cap, "times", resets);
            continue;
        }
        char name[24];
        if (unit == 3) { if (number == 5 || number <= 0) yc_snprintf(name, sizeof name, "5h"); else yc_snprintf(name, sizeof name, "%dh", number); }
        else if (unit == 6) yc_snprintf(name, sizeof name, "%s", number >= 28 ? "month" : number == 1 || number == 7 ? "week" : "day");
        else if (unit == 5) yc_snprintf(name, sizeof name, "%dmin", number > 0 ? number : 1);
        else yc_snprintf(name, sizeof name, "%s", type ? type : "limit");
        put_window(o, name, pct, -1, -1, NULL, resets);
    }
    return true;
}

/* MiniMax: model_remains [{model_name, current_interval_remaining_percent, end_time, current_weekly_*}] (remaining) */
static bool read_minimax(out *o, yyjson_val *root, char **why) {
    yyjson_val *br = yyjson_obj_get(root, "base_resp");
    if (num_of(yyjson_obj_get(br, "status_code")) > 0) { const char *m = str_of(br, "status_msg"); if (m) why_text(why, m, strlen(m)); return false; }
    yyjson_val *arr = yyjson_obj_get(root, "model_remains"), *m, *pick = NULL;
    if (!yyjson_is_arr(arr)) return false;
    size_t i, n;
    yyjson_arr_foreach(arr, i, n, m) {
        const char *name = str_of(m, "model_name");
        if (name && !strcmp(name, "general")) { pick = m; break; }
        if (!pick && (!name || !strstr(name, "video"))) pick = m;
    }
    if (!pick) return true;
    double left = num_of(yyjson_obj_get(pick, "current_interval_remaining_percent"));
    if (left >= 0) put_window(o, "5h", 100 - left, -1, -1, NULL, time_of(yyjson_obj_get(pick, "end_time")));
    double wleft = num_of(yyjson_obj_get(pick, "current_weekly_remaining_percent"));
    if (wleft >= 0 && num_of(yyjson_obj_get(pick, "current_weekly_status")) != 3)
        put_window(o, "week", 100 - wleft, -1, -1, NULL, time_of(yyjson_obj_get(pick, "weekly_end_time")));
    return true;
}

static void kimi_window(out *o, const char *name, yyjson_val *w) {
    double ratio = num_of(yyjson_obj_get(w, "used_ratio"));
    long long resets = time_of(yyjson_obj_get(w, "reset_time"));
    if (!resets) resets = time_of(yyjson_obj_get(w, "resetTime"));
    if (ratio >= 0) { put_window(o, name, ratio <= 1 ? ratio * 100 : ratio, -1, -1, NULL, resets); return; }
    double limit = num_of(yyjson_obj_get(w, "limit")), left = num_of(yyjson_obj_get(w, "remaining"));
    if (limit > 0 && left >= 0) put_window(o, name, -1, limit - left, limit, "requests", resets);
}

/* Kimi Code: usages {limit_5h, limit_7d, limit_month_total, ...} {used_ratio, reset_time}; or limits [] .detail; or usage {} */
static bool read_kimi(out *o, yyjson_val *root) {
    yyjson_val *u = yyjson_obj_get(root, "usages"), *l = yyjson_obj_get(root, "limits"), *one = yyjson_obj_get(root, "usage");
    if (yyjson_is_obj(u)) {
        static const struct { const char *key, *name; } W[] = { { "limit_5h", "5h" }, { "limit_7d", "week" }, { "limit_month_total", "month" }, { "limit_month_code", "month code" } };
        for (size_t k = 0; k < sizeof W / sizeof W[0]; k++) if (yyjson_is_obj(yyjson_obj_get(u, W[k].key))) kimi_window(o, W[k].name, yyjson_obj_get(u, W[k].key));
        return true;
    }
    if (yyjson_is_arr(l)) {
        size_t i, n;
        yyjson_val *e;
        yyjson_arr_foreach(l, i, n, e) kimi_window(o, i ? "week" : "5h", yyjson_is_obj(yyjson_obj_get(e, "detail")) ? yyjson_obj_get(e, "detail") : e);
        return true;
    }
    if (yyjson_is_obj(one)) { kimi_window(o, "plan", one); return true; }
    return false;
}

/* Moonshot: data {available_balance, voucher_balance, cash_balance}; the currency by the site (hint) */
static bool read_moonshot(out *o, yyjson_val *root, yyjson_val *hint) {
    yyjson_val *d = yyjson_obj_get(root, "data");
    double avail = num_of(yyjson_obj_get(d, "available_balance"));
    if (avail < -1e9 || !yyjson_is_obj(d)) return false;
    const char *cur = str_of(hint, "currency");
    put_balance(o, avail, cur ? cur : "CNY", "cash");
    double voucher = num_of(yyjson_obj_get(d, "voucher_balance"));
    if (voucher > 0) put_balance(o, voucher, cur ? cur : "CNY", "voucher");
    return true;
}

/* DeepSeek: balance_infos [{currency, total_balance (a string), granted_balance, topped_up_balance}] */
static bool read_deepseek(out *o, yyjson_val *root) {
    yyjson_val *arr = yyjson_obj_get(root, "balance_infos"), *b;
    if (!yyjson_is_arr(arr)) return false;
    size_t i, n;
    yyjson_arr_foreach(arr, i, n, b) put_balance(o, num_of(yyjson_obj_get(b, "total_balance")), str_of(b, "currency"), "cash");
    return true;
}

/* OpenRouter: data {limit, limit_remaining, usage, usage_monthly, ...} (US dollars) */
static bool read_openrouter(out *o, yyjson_val *root) {
    yyjson_val *d = yyjson_obj_get(root, "data");
    if (!yyjson_is_obj(d)) return false;
    double limit = num_of(yyjson_obj_get(d, "limit")), usage = num_of(yyjson_obj_get(d, "usage")), left = num_of(yyjson_obj_get(d, "limit_remaining"));
    if (limit > 0) put_window(o, "limit", -1, usage, limit, "USD", time_of(yyjson_obj_get(d, "limit_reset")));
    if (left >= 0 && limit > 0) put_balance(o, left, "USD", "limit");
    double month = num_of(yyjson_obj_get(d, "usage_monthly"));
    if (limit <= 0 && month >= 0) put_window(o, "month", -1, month, -1, "USD", 0);
    return true;
}

/* OpenCode Go: usage {rolling, weekly, monthly} {percent, resetsAt} */
static bool read_opencode(out *o, yyjson_val *root) {
    yyjson_val *u = yyjson_obj_get(root, "usage");
    if (!yyjson_is_obj(u)) return false;
    static const struct { const char *key, *name; } W[] = { { "rolling", "5h" }, { "weekly", "week" }, { "monthly", "month" } };
    for (size_t k = 0; k < sizeof W / sizeof W[0]; k++) {
        yyjson_val *w = yyjson_obj_get(u, W[k].key);
        if (yyjson_is_obj(w)) put_window(o, W[k].name, num_of(yyjson_obj_get(w, "percent")), -1, -1, NULL, time_of(yyjson_obj_get(w, "resetsAt")));
    }
    return true;
}

/* sub2api's /v1/usage: a key's quota and rate limits, a subscription's day / week / month, or a wallet */
static bool read_sub2api(out *o, yyjson_val *root, char **why) {
    if (!yyjson_is_obj(root)) return false;
    yyjson_val *valid = yyjson_obj_get(root, "isValid"), *quota = yyjson_obj_get(root, "quota"), *sub = yyjson_obj_get(root, "subscription");
    const char *mode = str_of(root, "mode");
    if (!mode && !yyjson_is_obj(quota) && !yyjson_is_obj(sub) && !yyjson_obj_get(root, "remaining") && !yyjson_obj_get(root, "planName")) return false;
    if (yyjson_is_bool(valid) && !yyjson_get_bool(valid)) {
        const char *m = str_of(root, "invalidMessage");
        why_text(why, m ? m : "the key is not valid", strlen(m ? m : "the key is not valid"));
        return false;
    }
    if (str_of(root, "planName")) yyjson_mut_obj_add_strcpy(o->d, o->root, "plan", str_of(root, "planName"));
    if (yyjson_is_obj(quota)) {
        double limit = num_of(yyjson_obj_get(quota, "limit")), used = num_of(yyjson_obj_get(quota, "used"));
        if (limit > 0) put_window(o, "quota", -1, used, limit, str_of(quota, "unit") ? str_of(quota, "unit") : "USD", 0);
    }
    yyjson_val *rl = yyjson_obj_get(root, "rate_limits"), *w;
    size_t i, n;
    yyjson_arr_foreach(rl, i, n, w) {
        const char *win = str_of(w, "window");
        const char *name = !win ? "limit" : !strcmp(win, "1d") ? "day" : !strcmp(win, "7d") ? "week" : !strcmp(win, "30d") ? "month" : win;
        put_window(o, name, -1, num_of(yyjson_obj_get(w, "used")), num_of(yyjson_obj_get(w, "limit")), "USD", time_of(yyjson_obj_get(w, "reset_at")));
    }
    if (yyjson_is_obj(sub)) {
        static const char *const P[] = { "daily", "weekly", "monthly" }, *const N[] = { "day", "week", "month" };
        for (int k = 0; k < 3; k++) {
            char a[32], b[32];
            yc_snprintf(a, sizeof a, "%s_usage_usd", P[k]);
            yc_snprintf(b, sizeof b, "%s_limit_usd", P[k]);
            double lim = num_of(yyjson_obj_get(sub, b));
            if (lim > 0) put_window(o, N[k], -1, num_of(yyjson_obj_get(sub, a)), lim, "USD", 0);
        }
        long long exp = time_of(yyjson_obj_get(sub, "expires_at"));
        if (exp) yyjson_mut_obj_add_int(o->d, o->root, "expires", exp);
    } else {
        double left = num_of(yyjson_obj_get(root, "remaining"));
        if (left >= 0 && !yyjson_is_obj(quota)) put_balance(o, left, "USD", "wallet");
        else if (left >= 0) put_balance(o, left, "USD", "quota");
    }
    long long exp = time_of(yyjson_obj_get(root, "expires_at"));
    if (exp && !yyjson_mut_obj_get(o->root, "expires")) yyjson_mut_obj_add_int(o->d, o->root, "expires", exp);
    return true;
}

/* new-api's /api/usage/token/: data {total_granted, total_used, total_available, unlimited_quota, expires_at, user_quota} */
static bool read_newapi(out *o, yyjson_val *root, char **why) {
    yyjson_val *d = yyjson_obj_get(root, "data"), *code = yyjson_obj_get(root, "code");
    if ((yyjson_is_bool(code) && !yyjson_get_bool(code)) || (yyjson_is_bool(yyjson_obj_get(root, "success")) && !yyjson_get_bool(yyjson_obj_get(root, "success")))) {
        const char *m = str_of(root, "message");
        if (m) why_text(why, m, strlen(m));
        return false;
    }
    if (!yyjson_is_obj(d) || num_of(yyjson_obj_get(d, "total_available")) < -1e12 || !yyjson_obj_get(d, "total_available")) return false;
    bool unlimited = yyjson_get_bool(yyjson_obj_get(d, "unlimited_quota"));
    double granted = num_of(yyjson_obj_get(d, "total_granted")), used = num_of(yyjson_obj_get(d, "total_used")), avail = num_of(yyjson_obj_get(d, "total_available"));
    if (!unlimited && granted > 0) put_window(o, "quota", -1, used / NEWAPI_UNIT, granted / NEWAPI_UNIT, "USD", 0);
    if (!unlimited) put_balance(o, avail / NEWAPI_UNIT, "USD", "quota");
    yyjson_val *uq = yyjson_obj_get(d, "user_quota");
    if (yyjson_is_obj(uq)) put_balance(o, num_of(yyjson_obj_get(uq, "total_available")) / NEWAPI_UNIT, "USD", "wallet");
    long long exp = time_of(yyjson_obj_get(d, "expires_at"));
    if (exp > 0) yyjson_mut_obj_add_int(o->d, o->root, "expires", exp);
    if (str_of(d, "name")) yyjson_mut_obj_add_strcpy(o->d, o->root, "plan", str_of(d, "name"));
    return true;
}

/* OpenAI's old billing, as one-api / new-api give it for a key: subscription {hard_limit_usd}, usage {total_usage} cents */
static bool read_billing(out *o, yyjson_val *sub, yyjson_val *use) {
    double limit = num_of(yyjson_obj_get(sub, "hard_limit_usd"));
    if (limit < 0) return false;
    double used = num_of(yyjson_obj_get(use, "total_usage"));
    if (used >= 0) used /= 100;
    if (limit >= UNLIMITED_USD) { if (used >= 0) put_window(o, "used", -1, used, -1, "USD", 0); return true; }
    put_window(o, "quota", -1, used, limit, "USD", 0);
    if (used >= 0) put_balance(o, limit - used, "USD", "quota");
    long long exp = time_of(yyjson_obj_get(sub, "access_until"));
    if (exp > 0) yyjson_mut_obj_add_int(o->d, o->root, "expires", exp);
    return true;
}

/* Volcengine's GetAFPUsage / GetCodingPlanUsage: an error in ResponseMetadata.Error (HTTP 200); the windows in Result's
 * arrays, each {Level | Window | Period, Percent | (Used, Quota), ResetTime} (the shapes said, not seen: read loosely) */
static bool read_volc(out *o, yyjson_val *root, char **why) {
    yyjson_val *er = yyjson_obj_get(yyjson_obj_get(root, "ResponseMetadata"), "Error");
    if (yyjson_is_obj(er)) {
        const char *code = str_of(er, "Code"), *m = str_of(er, "Message");
        char t[256];
        yc_snprintf(t, sizeof t, "%s%s%s", code ? code : "", code && m ? ": " : "", m ? m : "");
        why_text(why, t, strlen(t));
        return false;
    }
    yyjson_val *res = yyjson_obj_get(root, "Result"), *k, *v, *w;
    if (!yyjson_is_obj(res)) return false;
    size_t i, n, a, b;
    bool any = false;
    yyjson_obj_foreach(res, i, n, k, v) {
        if (!yyjson_is_arr(v)) continue;
        yyjson_arr_foreach(v, a, b, w) {
            const char *lv = str_of(w, "Level") ? str_of(w, "Level") : str_of(w, "Window") ? str_of(w, "Window") : str_of(w, "Period");
            char name[32];
            yc_snprintf(name, sizeof name, "%s", !lv ? "limit" : !strcasecmp(lv, "session") || !strcasecmp(lv, "5h") ? "5h"
                                             : !strcasecmp(lv, "weekly") || !strcasecmp(lv, "week") ? "week" : !strcasecmp(lv, "monthly") || !strcasecmp(lv, "month") ? "month"
                                             : !strcasecmp(lv, "daily") || !strcasecmp(lv, "day") ? "day" : lv);
            double pct = num_of(yyjson_obj_get(w, "Percent"));
            if (pct >= 0 && pct <= 1 && yyjson_is_real(yyjson_obj_get(w, "Percent"))) pct *= 100;   /* (a fraction) */
            double used = num_of(yyjson_obj_get(w, "Used")), quota = num_of(yyjson_obj_get(w, "Quota"));
            put_window(o, name, pct, used, quota, used >= 0 && quota > 0 ? "requests" : NULL, time_of(yyjson_obj_get(w, "ResetTime")));
            any = true;
        }
    }
    if (str_of(res, "PlanName")) yyjson_mut_obj_add_strcpy(o->d, o->root, "plan", str_of(res, "PlanName"));
    return any || yyjson_obj_size(res) > 0;
}

/* the profile's mapping: {"fields": {remaining, total, used, used_pct, resets, plan: JSON pointers}, "unit", "scale"} */
static bool read_custom(out *o, yyjson_val *root, yyjson_val *map) {
    yyjson_val *f = yyjson_obj_get(map, "fields");
    if (!yyjson_is_obj(f)) return false;
    double scale = num_of(yyjson_obj_get(map, "scale"));
    if (scale <= 0) scale = 1;
    const char *unit = str_of(map, "unit") ? str_of(map, "unit") : "USD";
#define AT(name) (str_of(f, name) && str_of(f, name)[0] == '/' ? yyjson_ptr_get(root, str_of(f, name)) : NULL)
    double remaining = num_of(AT("remaining")), total = num_of(AT("total")), used = num_of(AT("used")), pct = num_of(AT("used_pct"));
    long long resets = time_of(AT("resets"));
    yyjson_val *plan = AT("plan");
#undef AT
    if (remaining < 0 && total < 0 && used < 0 && pct < 0) return false;   /* the mapping finds nothing in it */
    if (used < 0 && total >= 0 && remaining >= 0) used = total - remaining;
    if (pct >= 0 || (used >= 0 && total > 0)) put_window(o, "quota", pct, used >= 0 ? used / scale : -1, total > 0 ? total / scale : -1, unit, resets);
    if (remaining >= 0) put_balance(o, remaining / scale, unit, "cash");
    if (yyjson_is_str(plan)) yyjson_mut_obj_add_strcpy(o->d, o->root, "plan", yyjson_get_str(plan));
    return true;
}

char *yc_quota_parse(int kind, const char *body, size_t n, const char *body2, size_t n2, int http, const char *mapping, char **why) {
    if (why) *why = NULL;
    yyjson_doc *d = body ? yyjson_read(body, n, 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d);
    if (http < 200 || http >= 300 || !yyjson_is_obj(root)) {
        const char *m = yyjson_is_obj(root) ? (str_of(root, "message") ? str_of(root, "message") : str_of(yyjson_obj_get(root, "error"), "message") ? str_of(yyjson_obj_get(root, "error"), "message") : str_of(root, "msg")) : NULL;
        if (m) why_text(why, m, strlen(m));
        else if (body && n) why_text(why, body, n);
        yyjson_doc_free(d);
        return NULL;
    }
    yyjson_doc *md = mapping ? yyjson_read(mapping, strlen(mapping), 0) : NULL, *d2 = body2 ? yyjson_read(body2, n2, 0) : NULL;
    out o;
    out_begin(&o, kind);
    bool ok = false;
    switch (kind) {
    case YC_Q_GLM: ok = read_glm(&o, root, why); break;
    case YC_Q_MINIMAX: ok = read_minimax(&o, root, why); break;
    case YC_Q_KIMI_CODE: ok = read_kimi(&o, root); break;
    case YC_Q_MOONSHOT: ok = read_moonshot(&o, root, yyjson_doc_get_root(md)); break;
    case YC_Q_DEEPSEEK: ok = read_deepseek(&o, root); break;
    case YC_Q_OPENROUTER: ok = read_openrouter(&o, root); break;
    case YC_Q_OPENCODE_GO: ok = read_opencode(&o, root); break;
    case YC_Q_SUB2API: ok = read_sub2api(&o, root, why); break;
    case YC_Q_NEWAPI: ok = read_newapi(&o, root, why); break;
    case YC_Q_BILLING: ok = read_billing(&o, root, yyjson_doc_get_root(d2)); break;
    case YC_Q_CUSTOM: ok = read_custom(&o, root, yyjson_doc_get_root(md)); break;
    case YC_Q_VOLC: ok = read_volc(&o, root, why); break;
    default: break;
    }
    yyjson_doc_free(d);
    yyjson_doc_free(d2);
    yyjson_doc_free(md);
    if (!ok && why && !*why) why_text(why, "the answer is not in the shape expected", 39);
    return out_end(&o, ok);
}

/* Claude Code's get_usage: rate_limits.limits [{kind, percent(_precise), resets_at, scope.model.display_name}], else the
 * older five_hour / seven_day / seven_day_opus / seven_day_sonnet {utilization, resets_at}; subscription_type; spend */
static bool from_claude(out *o, yyjson_val *r, char **why) {
    yyjson_val *sess = yyjson_obj_get(r, "session"), *rl = yyjson_obj_get(r, "rate_limits");
    if (num_of(yyjson_obj_get(sess, "total_cost_usd")) > 0) { why_text(why, "spent: get_usage cost money", 27); return false; }
    yyjson_val *avail = yyjson_obj_get(r, "rate_limits_available");
    if (yyjson_is_bool(avail) && !yyjson_get_bool(avail)) { why_text(why, "api: no plan's limits (an API key or another provider)", 55); return false; }
    if (!yyjson_is_obj(rl)) return false;
    if (str_of(r, "subscription_type")) yyjson_mut_obj_add_strcpy(o->d, o->root, "plan", str_of(r, "subscription_type"));
    yyjson_val *limits = yyjson_obj_get(rl, "limits"), *l;
    size_t i, n;
    if (yyjson_is_arr(limits) && yyjson_arr_size(limits)) {
        yyjson_arr_foreach(limits, i, n, l) {
            const char *kind = str_of(l, "kind"), *model = str_of(yyjson_obj_get(yyjson_obj_get(l, "scope"), "model"), "display_name");
            double pct = num_of(yyjson_obj_get(l, "percent_precise"));
            if (pct < 0) pct = num_of(yyjson_obj_get(l, "percent"));
            char name[96];
            if (kind && !strcmp(kind, "session")) yc_snprintf(name, sizeof name, "5h");
            else if (kind && !strcmp(kind, "weekly_all")) yc_snprintf(name, sizeof name, "week");
            else if (model) yc_snprintf(name, sizeof name, "week %s", model);
            else yc_snprintf(name, sizeof name, "%s", kind ? kind : "limit");
            put_window(o, name, pct, -1, -1, NULL, time_of(yyjson_obj_get(l, "resets_at")));
        }
    } else {
        static const struct { const char *key, *name; } W[] = { { "five_hour", "5h" }, { "seven_day", "week" }, { "seven_day_opus", "week Opus" }, { "seven_day_sonnet", "week Sonnet" } };
        for (size_t k = 0; k < sizeof W / sizeof W[0]; k++) {
            yyjson_val *w = yyjson_obj_get(rl, W[k].key);
            if (yyjson_is_obj(w)) put_window(o, W[k].name, num_of(yyjson_obj_get(w, "utilization")), -1, -1, NULL, time_of(yyjson_obj_get(w, "resets_at")));
        }
    }
    yyjson_val *spend = yyjson_obj_get(rl, "spend");   /* the extra usage beyond the plan, when it is on */
    if (yyjson_get_bool(yyjson_obj_get(spend, "enabled"))) {
        yyjson_val *used = yyjson_obj_get(spend, "used"), *lim = yyjson_obj_get(spend, "limit");
        double ex = num_of(yyjson_obj_get(used, "exponent"));
        double scale = 1;
        for (int k = 0; k < (int)ex && k < 6; k++) scale *= 10;
        double u = num_of(yyjson_obj_get(used, "amount_minor")), cap = num_of(yyjson_obj_get(lim, "amount_minor"));
        if (u >= 0) put_window(o, "extra", -1, u / scale, cap > 0 ? cap / scale : -1, str_of(used, "currency") ? str_of(used, "currency") : "USD", 0);
    }
    return true;
}

/* codex app-server's account/rateLimits/read: {rateLimits: {primary, secondary: {usedPercent, windowDurationMins, resetsAt}, planType}} */
static bool from_codex(out *o, yyjson_val *r) {
    yyjson_val *rl = yyjson_obj_get(r, "rateLimits");
    if (!yyjson_is_obj(rl)) rl = r;
    static const char *const SIDES[] = { "primary", "secondary" };
    bool any = false;
    for (int k = 0; k < 2; k++) {
        yyjson_val *w = yyjson_obj_get(rl, SIDES[k]);
        if (!yyjson_is_obj(w)) continue;
        int mins = int_of(yyjson_obj_get(w, "windowDurationMins"));
        char name[24];
        if (mins == 10080) yc_snprintf(name, sizeof name, "week");
        else if (mins == 300) yc_snprintf(name, sizeof name, "5h");
        else if (mins >= 1440 && mins % 1440 == 0) yc_snprintf(name, sizeof name, "%dd", mins / 1440);
        else if (mins >= 60) yc_snprintf(name, sizeof name, "%dh", mins / 60);
        else yc_snprintf(name, sizeof name, "%s", SIDES[k]);
        put_window(o, name, num_of(yyjson_obj_get(w, "usedPercent")), -1, -1, NULL, time_of(yyjson_obj_get(w, "resetsAt")));
        any = true;
    }
    const char *plan = str_of(rl, "planType") ? str_of(rl, "planType") : str_of(r, "planType");
    if (plan) yyjson_mut_obj_add_strcpy(o->d, o->root, "plan", plan);
    return any || yyjson_is_obj(yyjson_obj_get(r, "rateLimits"));
}

/* agy's /usage: command.data.groups [{name, buckets [{window: 5h|weekly, remaining_fraction, reset_time}]}]; its own
 * answer, not a turn (num_turns 0, no tokens): else "spent:" */
static bool from_agy(out *o, yyjson_val *r, char **why) {
    yyjson_val *u = yyjson_obj_get(r, "usage");
    if (num_of(yyjson_obj_get(r, "num_turns")) > 0 || num_of(yyjson_obj_get(u, "total_tokens")) > 0) { why_text(why, "spent: /usage made a turn", 25); return false; }
    yyjson_val *groups = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(r, "command"), "data"), "groups"), *g, *b;
    if (!yyjson_is_arr(groups)) return false;
    size_t i, n, j, m;
    yyjson_arr_foreach(groups, i, n, g) {
        const char *gname = str_of(g, "name");
        yyjson_arr_foreach(yyjson_obj_get(g, "buckets"), j, m, b) {
            const char *win = str_of(b, "window");
            double left = num_of(yyjson_obj_get(b, "remaining_fraction"));
            if (left < 0) continue;
            long long resets = time_of(yyjson_obj_get(b, "reset_time"));
            if (resets < 86400) resets = 0;   /* 1970: never used, no reset */
            char name[160];
            yc_snprintf(name, sizeof name, "%s%s%s", win && !strcmp(win, "weekly") ? "week" : win ? win : "limit", gname ? " " : "", gname ? gname : "");
            put_window(o, name, (1 - (left > 1 ? 1 : left)) * 100, -1, -1, NULL, resets);
        }
    }
    return true;
}

/* omp's usage --json: reports [{provider, limits [{label, window {id, resetsAt (ms)}, amount {usedFraction, used, limit, unit}}],
 * metadata.planType}]: each of its accounts */
static bool from_omp(out *o, yyjson_val *r) {
    yyjson_val *reports = yyjson_obj_get(r, "reports"), *rep, *l;
    if (!yyjson_is_arr(reports)) return false;
    size_t i, n, j, m;
    char plans[160] = "";
    yyjson_arr_foreach(reports, i, n, rep) {
        const char *prov = str_of(rep, "provider"), *plan = str_of(yyjson_obj_get(rep, "metadata"), "planType");
        if (plan && strlen(plans) + strlen(plan) + 8 < sizeof plans) yc_snprintf(plans + strlen(plans), sizeof plans - strlen(plans), "%s%s", plans[0] ? ", " : "", plan);
        yyjson_arr_foreach(yyjson_obj_get(rep, "limits"), j, m, l) {
            yyjson_val *w = yyjson_obj_get(l, "window"), *amt = yyjson_obj_get(l, "amount");
            const char *wid = str_of(w, "id"), *label = str_of(l, "label");
            double frac = num_of(yyjson_obj_get(amt, "usedFraction"));
            char name[160];
            yc_snprintf(name, sizeof name, "%s %s", wid && !strcmp(wid, "7d") ? "week" : wid ? wid : label ? label : "limit", prov ? prov : "");
            put_window(o, name, frac >= 0 ? frac * 100 : -1, -1, -1, NULL, time_of(yyjson_obj_get(w, "resetsAt")));
        }
    }
    if (plans[0]) yyjson_mut_obj_add_strcpy(o->d, o->root, "plan", plans);
    return true;
}

char *yc_quota_from_cli(int cli, const char *text, size_t n, char **why) {
    if (why) *why = NULL;
    yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
    yyjson_val *r = yyjson_doc_get_root(d);
    if (!yyjson_is_obj(r)) { yyjson_doc_free(d); if (why && !*why) why_text(why, "not JSON", 8); return NULL; }
    out o;
    out_begin(&o, YC_Q_NONE);
    yyjson_mut_obj_remove_key(o.root, "kind");
    yyjson_mut_obj_add_str(o.d, o.root, "kind", cli == YC_QCLI_CLAUDE ? "claude" : cli == YC_QCLI_CODEX ? "codex" : cli == YC_QCLI_AGY ? "agy" : "omp");
    bool ok = cli == YC_QCLI_CLAUDE ? from_claude(&o, r, why) : cli == YC_QCLI_CODEX ? from_codex(&o, r) : cli == YC_QCLI_AGY ? from_agy(&o, r, why)
            : cli == YC_QCLI_OMP ? from_omp(&o, r) : false;
    yyjson_doc_free(d);
    if (!ok && why && !*why) why_text(why, "the answer is not in the shape expected", 39);
    return out_end(&o, ok);
}

char *yc_quota_from_limits(const char *limits_json) {
    yyjson_doc *d = limits_json ? yyjson_read(limits_json, strlen(limits_json), 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d), *w;
    if (!yyjson_is_arr(arr)) { yyjson_doc_free(d); return NULL; }
    out o;
    out_begin(&o, YC_Q_NONE);
    size_t i, n;
    yyjson_arr_foreach(arr, i, n, w) {
        const char *name = str_of(w, "name");
        if (name) put_window(&o, name, num_of(yyjson_obj_get(w, "used")), -1, -1, NULL, time_of(yyjson_obj_get(w, "resets")));
    }
    yyjson_doc_free(d);
    return out_end(&o, true);
}
