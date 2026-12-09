/* A plan's quota or an account's balance, as a provider's API tells it (docs/design/product/usage.md Q8, Q9): which way
 * to ask for a profile's base URL, the request's URL (always the base URL's own host), and each answer's shape read
 * into one. Pure: no I/O (fuzz_quota).
 *
 * The one shape (JSON): {"kind", "plan", "windows": [{id, name, used_pct, used, limit, unit, resets}],
 *                        "balance": [{amount, currency, kind}], "expires"}
 * used_pct 0..100 (-1 not told), used / limit in unit (-1 not told), resets and expires Unix seconds (0 not told).
 * name: "5h", "day", "week", "month", "mcp" or the provider's own word. */
#ifndef YC_QPARSE_H
#define YC_QPARSE_H

#include <stdbool.h>
#include <stddef.h>

enum {
    YC_Q_NONE = 0,     /* nothing to ask (a subscription CLI: its own report, step 4) */
    YC_Q_GLM,          /* open.bigmodel.cn, api.z.ai: /api/monitor/usage/quota/limit */
    YC_Q_MINIMAX,      /* api.minimaxi.com, api.minimax.io: /v1/api/openplatform/coding_plan/remains */
    YC_Q_KIMI_CODE,    /* api.kimi.com: /coding/v1/usages */
    YC_Q_MOONSHOT,     /* api.moonshot.cn / .ai: /v1/users/me/balance */
    YC_Q_DEEPSEEK,     /* api.deepseek.com: /user/balance */
    YC_Q_OPENROUTER,   /* openrouter.ai: /api/v1/key */
    YC_Q_OPENCODE_GO,  /* opencode.ai: /zen/go/v1/usage */
    YC_Q_SUB2API,      /* a relay: /v1/usage */
    YC_Q_NEWAPI,       /* a relay: /api/usage/token/ */
    YC_Q_BILLING,      /* a relay (one-api, new-api): /v1/dashboard/billing/subscription, then /usage */
    YC_Q_CUSTOM,       /* the profile's own mapping (agents.json "quota") */
    YC_Q_PROBE,        /* a relay not known yet: SUB2API, NEWAPI, BILLING tried in turn */
    YC_Q_UNSUPPORTED,  /* a provider with no way to ask with a key (Bailian's coding plan) */
    YC_Q_NEED_CRED,    /* asked with another credential, not given (Volcengine's AK/SK) */
    YC_Q_VOLC,         /* Volcengine Ark's plans: its control plane (open.volcengineapi.com) with an AK/SK signature (step 5) */
    YC_Q_KINDS
};
extern const char *const YC_Q_NAMES[YC_Q_KINDS];   /* "none", "glm", ... (what "kind" says) */
int yc_quota_kind_named(const char *name);         /* YC_Q_*, YC_Q_NONE when not one */

/* the way for a base URL ("https://open.bigmodel.cn/api/anthropic"): by its host; a host not known is a relay (PROBE) */
int yc_quota_kind_of(const char *base_url);

/* The request's URL for a kind (the base URL's scheme and host, the kind's path; BILLING's second: its usage), malloc'd;
 * NULL when the kind has none or the base URL is not http(s). path: CUSTOM's (from the mapping) */
char *yc_quota_url(int kind, const char *base_url, const char *path, int second);

/* The answer read into the one shape (malloc'd JSON); NULL when it is not one of the kind's (*why: a reason in English
 * for the log, a provider's own message when it said one). body2: BILLING's second answer. mapping: CUSTOM's
 * {"fields": {...}, "unit", "scale"} (agents.json). http: the status. */
char *yc_quota_parse(int kind, const char *body, size_t n, const char *body2, size_t n2, int http, const char *mapping, char **why);

/* A CLI's own answer (step 4, usage.md Q7) into the one shape; NULL and *why: not one, or nothing to show. *why starts
 * "api:" when the account has no plan's windows (an API key), "spent:" when the CLI spent tokens to answer (its way of
 * asking is not used again: the guard), else it is a reason for the log.
 *   claude: get_usage's response (control_response.response.response)
 *   codex:  account/rateLimits/read's result
 *   agy:    `agy -p /usage --output-format json`'s output
 *   omp:    `omp usage --json`'s output */
enum { YC_QCLI_NONE = 0, YC_QCLI_CLAUDE, YC_QCLI_CODEX, YC_QCLI_AGY, YC_QCLI_OMP };
char *yc_quota_from_cli(int cli, const char *text, size_t n, char **why);

/* a session's own report (yc_ev_limits' JSON [{name, used, resets}]) into the one shape */
char *yc_quota_from_limits(const char *limits_json);

#endif
