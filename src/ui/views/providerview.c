/* The settings window's Accounts page (research/ycode-多账号与多供应商设计.html 7): a card for each provider, the
 * subscriptions the CLIs log in to (Claude Code's, Codex's) and the APIs; and, for an API, the dialog (research/ycode-多账号与多供应商设计.html 7): the list, and the dialog
 * that adds or changes one: which CLI runs it (Claude Code speaks Anthropic's Messages API, Codex OpenAI's), a preset
 * that fills the URL (endpoints from Cindy's model registry) or a relay's own, the key, the models the API lists
 * (CMD_PROVIDER_MODELS) ticked, any by its id. Saved whole into agents.json by the core (CMD_AGENT_ACCOUNT, i1 2). */
#include "ui/ui_internal.h"
#include <yyjson.h>
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* name, its Anthropic-compatible endpoint (Claude Code), its OpenAI-compatible one (Codex), and whether that one
 * speaks only Chat Completions; NULL: none of that kind */
typedef struct { const char *name, *anthropic, *openai; bool chat_only; } preset;
static const preset PRESETS[] = {
    { NULL, NULL, NULL, false },   /* custom / relay */
    { "DeepSeek", "https://api.deepseek.com/anthropic", "https://api.deepseek.com", false },
    { "Kimi (moonshot.cn)", "https://api.moonshot.cn/anthropic", "https://api.moonshot.cn/v1", false },
    { "Kimi (moonshot.ai)", "https://api.moonshot.ai/anthropic", "https://api.moonshot.ai/v1", false },
    { "Kimi Code", "https://api.kimi.com/coding", "https://api.kimi.com/coding/v1", false },
    { "GLM (bigmodel.cn)", "https://open.bigmodel.cn/api/anthropic", "https://open.bigmodel.cn/api/coding/paas/v4", true },
    { "GLM (z.ai)", "https://api.z.ai/api/anthropic", "https://api.z.ai/api/v1", false },
    { "MiniMax (minimaxi.com)", "https://api.minimaxi.com/anthropic", "https://api.minimaxi.com/v1", false },
    { "MiniMax (minimax.io)", "https://api.minimax.io/anthropic", "https://api.minimax.io/v1", false },
    { "Qwen (Bailian)", "https://dashscope.aliyuncs.com/apps/anthropic", "https://dashscope.aliyuncs.com/compatible-mode/v1", false },
    { "Qwen (Model Studio intl)", "https://dashscope-intl.aliyuncs.com/apps/anthropic", "https://dashscope-intl.aliyuncs.com/compatible-mode/v1", false },
    { "Qwen Coding Plan", "https://coding.dashscope.aliyuncs.com/apps/anthropic", "https://coding.dashscope.aliyuncs.com/v1", true },
    { "Volcengine Coding Plan", "https://ark.cn-beijing.volces.com/api/coding", "https://ark.cn-beijing.volces.com/api/coding/v3", false },
    { "Xiaomi MiMo", "https://api.xiaomimimo.com/anthropic", "https://api.xiaomimimo.com/v1", false },
    { "OpenRouter", "https://openrouter.ai/api", "https://openrouter.ai/api/v1", false },
    { "Vercel AI Gateway", "https://ai-gateway.vercel.sh", "https://ai-gateway.vercel.sh/v1", false },
    { "Groq", NULL, "https://api.groq.com/openai/v1", false },
    { "LiteLLM (local)", "http://127.0.0.1:4000", "http://127.0.0.1:4000/v1", false },
    { "LM Studio (local)", NULL, "http://127.0.0.1:1234/v1", false },
};
#define NPRESETS ((int)(sizeof PRESETS / sizeof PRESETS[0]))
static const char *const CLIS[] = { "claude-code", "codex-cli" };
#define LIST_MAX 2000     /* models in the dialog's list (the API's and the ones added); more are left out */
#define ROW_H 28.0f

typedef struct { char *value, *name; bool on; } model_row;

static struct {
    bool open;
    char id[96];          /* the profile changed; empty: a new one */
    char base[96];        /* the agent it is a profile of when it is not one of CLIS (edited as it is; self tests) */
    char provider[96];    /* whose API, saved with it: the preset's name, else what it had */
    char key_hint[96];
    char models_url[512];
    int cli, preset, wire;   /* cli: 0 Claude Code, 1 Codex, 2 asked directly only (api-client.md AP3); wire: 0 responses, 1 chat */
    int api;              /* cli 2: 0 Chat Completions, 1 Anthropic's Messages */
    bool lan;             /* allow_lan_http: http to a private network (network.md N5) */
    char name[96], url[512], key[512], query[96], add[160];
    model_row *rows;
    int nrows;
    int64_t seq, asked;   /* the request in flight, 0 none; the last asked */
    char status[400];
    int filter;           /* the list: 0 all, 1 only the ticked ones */
    int tab;              /* a narrow window's: 0 the connection, 1 the models */
    bool add_open;        /* the little dialog that adds a model by its id */
    char add_name[160];
    /* batch 13: how its quota is asked (agents.json's "quota", "quota_cred"; docs/usage.md) */
    int qsrc;             /* QSRC_* index */
    char qpath[256], qheader[256], qremain[128], qtotal[128], qused[128], qunit[16];
    char cred_a[256], cred_b[256];   /* AK and SK, or new-api's access token and user id; empty: the saved one kept */
    bool qcred_set;
    int64_t qseq;         /* the test in flight, 0 none */
    char qresult[400];
    int qtone;
} P;

/* the quota's sources: by the address, off, one of the known APIs, a mapping of its own (qparse.c's names) */
static const char *const QSRC[] = { "auto", "off", "glm", "minimax", "kimi-code", "moonshot", "deepseek", "openrouter", "opencode-go", "sub2api",
                                    "newapi", "billing", "custom" };
static const char *const QSRC_NAMES[] = { NULL, NULL, "GLM", "MiniMax", "Kimi Code", "Moonshot (Kimi)", "DeepSeek", "OpenRouter", "OpenCode Go",
                                          "sub2api", "new-api", "one-api (billing)", NULL };
#define NQSRC ((int)(sizeof QSRC / sizeof QSRC[0]))
enum { QSRC_AUTO = 0, QSRC_OFF = 1, QSRC_NEWAPI = 10, QSRC_CUSTOM = 12 };

static const char *qsrc_name(int k) { return k == QSRC_AUTO ? TR(provider_quota_auto) : k == QSRC_OFF ? TR(provider_quota_off) : k == QSRC_CUSTOM ? TR(provider_quota_custom) : QSRC_NAMES[k]; }
static bool volc_url(void) { return strstr(P.url, "volces.com") != NULL; }

/* the profile's "quota" read into the form */
static void quota_from(const char *json) {
    P.qsrc = QSRC_AUTO;
    P.qpath[0] = P.qheader[0] = P.qremain[0] = P.qtotal[0] = P.qused[0] = P.qunit[0] = 0;
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d), *f = yyjson_obj_get(o, "fields");
    const char *k = yyjson_get_str(yyjson_obj_get(o, "kind"));
    for (int i = 0; k && i < NQSRC; i++) if (!strcmp(k, QSRC[i])) P.qsrc = i;
#define TAKE(dst, v) yb_snprintf(dst, sizeof dst, "%s", (v) ? (v) : "")
    TAKE(P.qpath, yyjson_get_str(yyjson_obj_get(o, "path")));
    TAKE(P.qheader, yyjson_get_str(yyjson_obj_get(o, "header")));
    TAKE(P.qunit, yyjson_get_str(yyjson_obj_get(o, "unit")));
    TAKE(P.qremain, yyjson_get_str(yyjson_obj_get(f, "remaining")));
    TAKE(P.qtotal, yyjson_get_str(yyjson_obj_get(f, "total")));
    TAKE(P.qused, yyjson_get_str(yyjson_obj_get(f, "used")));
#undef TAKE
    yyjson_doc_free(d);
}

/* the form's quota into an entry: "quota" always (auto too: a change back from another is said), "quota_cred" when typed */
static void quota_to(yyjson_mut_doc *d, yyjson_mut_val *o) {
    yyjson_mut_val *q = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, q, "kind", QSRC[P.qsrc]);
    if (P.qsrc == QSRC_CUSTOM) {
        yyjson_mut_obj_add_strcpy(d, q, "path", P.qpath);
        if (P.qheader[0]) yyjson_mut_obj_add_strcpy(d, q, "header", P.qheader);
        if (P.qunit[0]) yyjson_mut_obj_add_strcpy(d, q, "unit", P.qunit);
        yyjson_mut_val *f = yyjson_mut_obj(d);
        if (P.qremain[0]) yyjson_mut_obj_add_strcpy(d, f, "remaining", P.qremain);
        if (P.qtotal[0]) yyjson_mut_obj_add_strcpy(d, f, "total", P.qtotal);
        if (P.qused[0]) yyjson_mut_obj_add_strcpy(d, f, "used", P.qused);
        yyjson_mut_obj_add_val(d, q, "fields", f);
    }
    yyjson_mut_obj_add_val(d, o, "quota", q);
    if (P.cred_a[0] || P.cred_b[0]) {
        yyjson_mut_doc *cd = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *c = yyjson_mut_obj(cd);
        yyjson_mut_doc_set_root(cd, c);
        bool volc = volc_url();
        yyjson_mut_obj_add_strcpy(cd, c, volc ? "ak" : "access_token", P.cred_a);
        yyjson_mut_obj_add_strcpy(cd, c, volc ? "sk" : "user_id", P.cred_b);
        char *t = yyjson_mut_write(cd, 0, NULL);
        yyjson_mut_doc_free(cd);
        if (t) { yyjson_mut_obj_add_strcpy(d, o, "quota_cred", t); memset(t, 0, strlen(t)); free(t); }
    }
}

static void rows_clear(void) {
    for (int i = 0; i < P.nrows; i++) { free(P.rows[i].value); free(P.rows[i].name); }
    free(P.rows);
    P.rows = NULL;
    P.nrows = 0;
}

static model_row *row_find(const char *value) {
    for (int i = 0; i < P.nrows; i++) if (!strcmp(P.rows[i].value, value)) return &P.rows[i];
    return NULL;
}

static model_row *row_add(const char *value, const char *name, bool on) {
    model_row *r = row_find(value);
    if (r) { if (on) r->on = true; return r; }
    if (P.nrows == LIST_MAX) return NULL;
    P.rows = realloc(P.rows, sizeof *P.rows * (size_t)(P.nrows + 1));
    if (!P.rows) abort();
    r = &P.rows[P.nrows++];
    r->value = yb_strdup(value);
    r->name = yb_strdup(name && *name ? name : value);
    r->on = on;
    return r;
}

static void rows_from_json(const char *json, bool on) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) {
        const char *v = yyjson_get_str(yyjson_obj_get(x, "value")), *nm = yyjson_get_str(yyjson_obj_get(x, "name"));
        if (v) row_add(v, nm, on);
    }
    yyjson_doc_free(d);
}

static int picked(void) {
    int n = 0;
    for (int i = 0; i < P.nrows; i++) n += P.rows[i].on;
    return n;
}

/* whether the URL asked for is an OpenAI-style one (Codex, or a direct one on Chat Completions) */
static bool openai_side(void) { return P.cli == 1 || (P.cli == 2 && P.api == 0); }

/* the preset's endpoint for the CLI chosen, into the URL; its name when the name is empty or another preset's */
static void apply_preset(int k, bool name_too) {
    const preset *p = &PRESETS[k];
    const char *url = openai_side() ? p->openai : p->anthropic;
    if (url) yb_snprintf(P.url, sizeof P.url, "%s", url);
    if (P.cli == 1) P.wire = p->chat_only;
    bool was_preset = !P.name[0];
    for (int i = 1; i < NPRESETS && !was_preset; i++) was_preset = !strcmp(P.name, PRESETS[i].name);
    if (name_too && p->name && was_preset) yb_snprintf(P.name, sizeof P.name, "%s", p->name);
}

void ui_provider_open(const char *id) {
    memset(P.id, 0, sizeof P.id);
    P.base[0] = P.provider[0] = 0;
    P.key_hint[0] = P.models_url[0] = P.name[0] = P.url[0] = P.key[0] = P.query[0] = P.add[0] = P.status[0] = 0;
    P.cli = P.preset = P.wire = P.tab = P.filter = P.api = 0;
    P.lan = false;
    P.seq = 0;
    quota_from(NULL);
    memset(P.cred_a, 0, sizeof P.cred_a);
    memset(P.cred_b, 0, sizeof P.cred_b);
    P.qcred_set = false;
    P.qseq = 0;
    P.qresult[0] = 0;
    rows_clear();
    const ui_agent *a = id ? model_agent(id) : NULL;
    for (int i = 0; id && !a && i < M.ndirect; i++) if (!strcmp(M.direct[i].id, id)) a = &M.direct[i];   /* (one asked directly only) */
    if (a) {   /* its fields as they are; the key stays in the core (left empty, it is kept) */
        yb_snprintf(P.id, sizeof P.id, "%s", a->id);
        yb_snprintf(P.name, sizeof P.name, "%s", a->name ? a->name : "");
        yb_snprintf(P.url, sizeof P.url, "%s", a->url ? a->url : "");
        yb_snprintf(P.key_hint, sizeof P.key_hint, "%s", a->key_hint ? a->key_hint : "");
        yb_snprintf(P.models_url, sizeof P.models_url, "%s", a->models_url ? a->models_url : "");
        P.cli = a->api ? 2 : a->base && !strcmp(a->base, CLIS[1]);
        P.api = a->api && !strcmp(a->api, "messages");
        P.lan = a->allow_lan;
        if (a->base && strcmp(a->base, CLIS[0]) && strcmp(a->base, CLIS[1])) yb_snprintf(P.base, sizeof P.base, "%s", a->base);
        yb_snprintf(P.provider, sizeof P.provider, "%s", a->provider ? a->provider : "");
        P.wire = a->wire && !strcmp(a->wire, "chat");
        quota_from(a->quota);
        P.qcred_set = a->quota_cred_set;
        for (int k = 1; k < NPRESETS; k++) {
            const char *u = openai_side() ? PRESETS[k].openai : PRESETS[k].anthropic;
            if (u && !strcmp(u, P.url)) P.preset = k;
        }
        rows_from_json(a->models, true);
    }
    P.open = true;
}

static void fetch(void) {
    static int64_t seqs;
    P.seq = P.asked = ++seqs;
    yb_snprintf(P.status, sizeof P.status, "%s", TR(provider_fetching));
    ui_fetch_provider_models(P.seq, P.url, P.key, P.id[0] ? P.id : NULL, P.models_url[0] ? P.models_url : NULL);
}

/* the answer to the last request, once */
static void take_answer(void) {
    const ui_provider_models *r = &M.provider_models;
    if (!P.seq || r->seq != P.seq) return;
    P.seq = 0;
    if (!r->ok) { yb_snprintf(P.status, sizeof P.status, "%s", r->error ? r->error : "?"); return; }
    int before = P.nrows;
    rows_from_json(r->json, false);
    TRF(P.status, sizeof P.status, provider_fetched, TN("n", P.nrows - before + picked()));
}

static bool matches(const model_row *r, const char *q) {
    if (!q[0]) return true;
    for (const char *s = r->value; *s; s++) {
        size_t i = 0;
        while (q[i] && s[i] && tolower((unsigned char)s[i]) == tolower((unsigned char)q[i])) i++;
        if (!q[i]) return true;
    }
    return false;
}

static void save(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    if (P.id[0]) yyjson_mut_obj_add_strcpy(d, o, "id", P.id);
    yyjson_mut_obj_add_strcpy(d, o, "name", P.name);
    if (P.cli == 2) yyjson_mut_obj_add_str(d, o, "api", P.api ? "messages" : "chat");   /* AP3: no CLI, asked directly only */
    else yyjson_mut_obj_add_strcpy(d, o, "base", P.base[0] ? P.base : CLIS[P.cli]);
    yyjson_mut_obj_add_strcpy(d, o, "url", P.url);
    if (P.key[0]) yyjson_mut_obj_add_strcpy(d, o, "key", P.key);
    if (P.cli == 1) yyjson_mut_obj_add_str(d, o, "wire", P.wire ? "chat" : "responses");
    if (P.lan) yyjson_mut_obj_add_bool(d, o, "allow_lan_http", true);
    if (P.models_url[0]) yyjson_mut_obj_add_strcpy(d, o, "models_url", P.models_url);
    const char *provider = P.preset ? PRESETS[P.preset].name : P.provider;
    if (provider && *provider) yyjson_mut_obj_add_strcpy(d, o, "provider", provider);
    yyjson_mut_val *ms = yyjson_mut_arr(d);
    for (int i = 0; i < P.nrows; i++) {
        if (!P.rows[i].on) continue;
        yyjson_mut_val *m = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, m, "value", P.rows[i].value);
        yyjson_mut_obj_add_strcpy(d, m, "name", P.rows[i].name);
        yyjson_mut_arr_append(ms, m);
    }
    yyjson_mut_obj_add_val(d, o, "models", ms);
    quota_to(d, o);
    yyjson_mut_doc_set_root(d, o);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, json, NULL, 2, 0);
    memset(P.cred_a, 0, sizeof P.cred_a);
    memset(P.cred_b, 0, sizeof P.cred_b);
    free(json);
    memset(P.key, 0, sizeof P.key);   /* not kept in the window once sent */
}

static void label(cui_ctx *ui, const char *text) { kit_text(ui, text, .small = true, .tone = KIT_TONE_DIM); }

static bool test_presets;   /* self test: the preset menu opens */
void ui_provider_test_presets(void) { test_presets = true; }

/* the quota (batch 13): its source, a mapping's fields, another credential (Volcengine's AK/SK, new-api's user), "Test":
 * the form as it is asked once (CMD_QUOTA_TEST), nothing saved */
static void quota_test(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    if (P.id[0]) yyjson_mut_obj_add_strcpy(d, o, "id", P.id);
    yyjson_mut_obj_add_strcpy(d, o, "url", P.url);
    if (P.key[0]) yyjson_mut_obj_add_strcpy(d, o, "key", P.key);
    quota_to(d, o);
    yyjson_mut_doc_set_root(d, o);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    static int64_t seq;
    P.qseq = ++seq;
    yb_snprintf(P.qresult, sizeof P.qresult, "%s", TR(provider_quota_testing));
    P.qtone = KIT_TONE_DIM;
    ui_cmd(CMD_QUOTA_TEST, 0, 0, json, NULL, 0, (int)P.qseq);
    if (json) { memset(json, 0, strlen(json)); free(json); }
}

void ui_provider_quota_answer(int64_t seq, bool ok, const char *s1, const char *s2) {
    if (seq != P.qseq) return;   /* (an older test's) */
    P.qseq = 0;
    if (ok) {
        char sum[300];
        ui_quota_summary_of(s1, s1 ? strlen(s1) : 0, sum, sizeof sum);
        if (sum[0]) TRF(P.qresult, sizeof P.qresult, provider_quota_ok, TS("text", sum));
        else yb_snprintf(P.qresult, sizeof P.qresult, "%s", TR(provider_quota_nothing));
        P.qtone = KIT_TONE_ADDED;
        return;
    }
    const char *k = s1 ? s1 : "";
    const char *t = s2 ? s2 : "";
    if (!strcmp(k, "auth")) TRF(P.qresult, sizeof P.qresult, usage_quota_auth, TS("text", t));
    else if (!strcmp(k, "unsupported")) yb_snprintf(P.qresult, sizeof P.qresult, "%s", TR(usage_quota_unsupported));
    else if (!strcmp(k, "need_cred")) TRF(P.qresult, sizeof P.qresult, usage_quota_need_cred, TS("text", t));
    else if (!strcmp(k, "shape")) TRF(P.qresult, sizeof P.qresult, usage_quota_shape, TS("text", t));
    else TRF(P.qresult, sizeof P.qresult, usage_quota_failed, TS("text", t));
    P.qtone = KIT_TONE_WARNING;
}

static void quota_input(cui_ctx *ui, const char *id, const char *title, char *buf, size_t cap, bool secret, const char *placeholder) {
    cui_column(ui, .width = CUI_FILL, .gap = 4) {
        label(ui, title);
        kit_input(ui, id, buf, cap, .framed = true, .password = secret, .placeholder = placeholder);
    }
}

static void quota_fields(cui_ctx *ui) {
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        label(ui, TR(provider_quota));
        kit_select_field(ui, "provider-quota", qsrc_name(P.qsrc)) {
            for (int k = 0; k < NQSRC; k++) {
                cui_push_id_int(ui, k);
                if (k == 2 || k == QSRC_CUSTOM) kit_menu_separator(ui);
                if (kit_menu_item(ui, qsrc_name(k), .checked = k == P.qsrc)) P.qsrc = k;
                cui_pop_id(ui);
            }
        }
    }
    if (P.qsrc == QSRC_CUSTOM) {
        quota_input(ui, "provider-qpath", TR(provider_quota_path), P.qpath, sizeof P.qpath, false, "/api/balance");
        quota_input(ui, "provider-qheader", TR(provider_quota_header), P.qheader, sizeof P.qheader, false, "Authorization: Bearer ${KEY}");
        quota_input(ui, "provider-qremain", TR(provider_quota_remaining), P.qremain, sizeof P.qremain, false, "/data/balance");
        quota_input(ui, "provider-qtotal", TR(provider_quota_total), P.qtotal, sizeof P.qtotal, false, "/data/total");
        quota_input(ui, "provider-qused", TR(provider_quota_used), P.qused, sizeof P.qused, false, "/data/used");
        quota_input(ui, "provider-qunit", TR(provider_quota_unit), P.qunit, sizeof P.qunit, false, "USD");
    }
    bool volc = volc_url(), newapi = P.qsrc == QSRC_NEWAPI;
    if (P.qsrc != QSRC_OFF && (volc || newapi)) {   /* another credential: the control plane's AK/SK, the relay's user */
        const char *kept = P.qcred_set ? TR(provider_quota_cred_kept) : NULL;
        quota_input(ui, "provider-cred-a", volc ? TR(provider_quota_ak) : TR(provider_quota_token), P.cred_a, sizeof P.cred_a, true, kept);
        quota_input(ui, "provider-cred-b", volc ? TR(provider_quota_sk) : TR(provider_quota_user), P.cred_b, sizeof P.cred_b, volc, kept);
    }
    if (P.qsrc != QSRC_OFF) cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (kit_button(ui, "provider-quota-test", TR(provider_quota_test), KIT_BUTTON_NEUTRAL, P.url[0] && !P.qseq)) quota_test();
        if (P.qresult[0]) kit_text(ui, P.qresult, .small = true, .tone = P.qtone, .fill = true);
    }
}

void ui_provider_test_quota(int source, const char *cred_a, const char *cred_b) {
    if (source >= 0 && source < NQSRC) P.qsrc = source;
    yb_snprintf(P.cred_a, sizeof P.cred_a, "%s", cred_a ? cred_a : "");
    yb_snprintf(P.cred_b, sizeof P.cred_b, "%s", cred_b ? cred_b : "");
}

int ui_provider_test_quota_run(char *out, size_t cap) {
    static bool asked;
    if (!asked) { asked = true; quota_test(); return 0; }
    if (P.qseq) return 0;
    asked = false;
    yb_snprintf(out, cap, "%s", P.qresult);
    return P.qtone == KIT_TONE_ADDED ? 1 : 2;
}

/* the connection, a form: which CLI, the preset, name, URL, key, Codex's wire API */
static void connection_fields(cui_ctx *ui) {
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        label(ui, TR(provider_cli));
        const char *clis[3] = { model_agent(CLIS[0]) ? model_agent(CLIS[0])->name : "Claude Code",
                                model_agent(CLIS[1]) ? model_agent(CLIS[1])->name : "Codex", TR(provider_direct_only) };
        if (kit_segmented(ui, "provider-cli", clis, 3, &P.cli) && P.preset) apply_preset(P.preset, false);
        if (P.cli == 2) kit_text(ui, TR(provider_direct_only_desc), .small = true, .tone = KIT_TONE_DIM);
    }
    if (P.cli == 2) cui_column(ui, .width = CUI_FILL, .gap = 6) {   /* which protocol it speaks */
        label(ui, TR(provider_api));
        const char *apis[2] = { "Chat Completions", "Anthropic Messages" };
        if (kit_segmented(ui, "provider-api", apis, 2, &P.api) && P.preset) apply_preset(P.preset, false);
    }
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        label(ui, TR(provider_preset));
        if (test_presets) { cui_popover_open(ui, "provider-preset-menu"); test_presets = false; }
        kit_select_field(ui, "provider-preset", P.preset ? PRESETS[P.preset].name : TR(provider_preset_custom)) {
            for (int k = 0; k < NPRESETS; k++) {
                cui_push_id_int(ui, k);
                if (k == 1) kit_menu_separator(ui);
                const char *url = openai_side() ? PRESETS[k].openai : PRESETS[k].anthropic;
                bool usable = !k || url;   /* a preset without this CLI's kind of endpoint is not offered for it */
                if (kit_menu_item(ui, k ? PRESETS[k].name : TR(provider_preset_custom), .checked = k == P.preset, .disabled = !usable) && k != P.preset) {
                    P.preset = k;
                    if (k) apply_preset(k, true);
                }
                cui_pop_id(ui);
            }
        }
    }
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        label(ui, TR(provider_name));
        kit_input(ui, "provider-name", P.name, sizeof P.name, .framed = true, .autofocus = !P.id[0]);
    }
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        label(ui, P.cli == 2 ? TR(provider_url_direct) : P.cli ? TR(provider_url_codex) : TR(provider_url_claude));
        kit_input(ui, "provider-url", P.url, sizeof P.url, .framed = true, .placeholder = "https://");
    }
    cui_column(ui, .width = CUI_FILL, .gap = 6) {
        label(ui, TR(provider_key));
        static char keep[200];   /* the placeholder is read when the frame is drawn: not a local's */
        keep[0] = 0;
        if (P.key_hint[0]) TRF(keep, sizeof keep, provider_key_keep, TS("hint", P.key_hint));
        kit_input(ui, "provider-key", P.key, sizeof P.key, .framed = true, .password = true, .placeholder = keep[0] ? keep : "sk-…");
    }
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {   /* http to a private network (a NAS's Ollama) */
        kit_text(ui, TR(provider_lan), .small = true, .tone = KIT_TONE_DIM);
        cui_spacer(ui);
        if (kit_switch(ui, "provider-lan", P.lan)) P.lan = !P.lan;
    }
    if (P.cli == 1) cui_column(ui, .width = CUI_FILL, .gap = 6) {
        label(ui, TR(provider_wire));
        const char *wires[2] = { TR(provider_wire_responses), TR(provider_wire_chat) };
        kit_segmented(ui, "provider-wire", wires, 2, &P.wire);
    }
    quota_fields(ui);
}

/* The models, a panel `height` high (0: the room it is given): its header (fetch, all, none), a search and the switch
 * between all and the picked ones, the list filling the rest with only the rows in view built (cui_virtual_list: an
 * API may list thousands), a model added by its id at its foot. Its size does not follow its rows: searching or
 * switching to the picked ones changes the list, not the dialog. */
static void models_panel(cui_ctx *ui, float height) {
    const kit_palette *pal = kit_pal();
    static int shown[LIST_MAX];
    int ns = 0, picked_n = picked();
    for (int i = 0; i < P.nrows; i++) if (matches(&P.rows[i], P.query) && (!P.filter || P.rows[i].on)) shown[ns++] = i;
    cui_column(ui, .width = CUI_FILL, .height = height > 0 ? CUI_PX(height) : CUI_FILL, .gap = 10, .pad = 12, .radius = KIT_RADIUS_CARD,
               .bg = kit_c(pal->group_bg)) {
        cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, TR(provider_models), .medium = true, .nowrap = true);
            bool failed = P.status[0] && !P.seq && !M.provider_models.ok;
            if (P.status[0] && !failed) kit_text(ui, P.status, .small = true, .nowrap = true, .tone = P.seq ? KIT_TONE_DIM : KIT_TONE_ADDED);
            cui_box(ui, .width = CUI_FILL) {}
            bool all = false, none = false;
            if (P.nrows && kit_button(ui, "provider-all", TR(provider_all), KIT_BUTTON_GHOST, true)) all = true;
            if (P.nrows && kit_button(ui, "provider-none", TR(provider_none), KIT_BUTTON_GHOST, picked_n > 0)) none = true;
            for (int k = 0; (all || none) && k < ns; k++) P.rows[shown[k]].on = all;   /* the ones the search shows */
            if (kit_button(ui, "provider-fetch", TR(provider_fetch), KIT_BUTTON_NEUTRAL, P.url[0] && !P.seq)) fetch();
            if (kit_icon_button(ui, CUI_ICON_PLUS, TR(provider_add_title))) { P.add_open = true; P.add[0] = P.add_name[0] = 0; }   /* one by its id */
        }
        if (P.status[0] && !P.seq && !M.provider_models.ok) kit_text(ui, P.status, .small = true, .tone = KIT_TONE_ERROR);   /* why: its own lines */
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_input(ui, "provider-search", P.query, sizeof P.query, .framed = true, .placeholder = TR(provider_search));
            static char all_l[48], picked_l[48];   /* read when drawn */
            TRF(all_l, sizeof all_l, provider_filter_all, TN("n", P.nrows));
            TRF(picked_l, sizeof picked_l, provider_filter_picked, TN("n", picked_n));
            const char *filters[2] = { all_l, picked_l };
            kit_segmented(ui, "provider-filter", filters, 2, &P.filter);
        }
        if (!ns) cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            kit_text(ui, P.nrows ? TR(provider_no_match) : TR(provider_models_none), .small = true, .tone = KIT_TONE_DIM, .center = true);
        } else {
            int first = 0, last = 0;
            cui_virtual_list(ui, "provider-models", ns, ROW_H, CUI_FILL, &first, &last) {
                for (int k = first; k < last; k++) {
                    model_row *r = &P.rows[shown[k]];
                    cui_push_id_int(ui, shown[k]);
                    char text[300];
                    if (strcmp(r->name, r->value)) yb_snprintf(text, sizeof text, "%s  \xc2\xb7  %s", r->name, r->value);
                    else yb_snprintf(text, sizeof text, "%s", r->value);
                    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(ROW_H), .pad_left = 4) { kit_checkbox(ui, "model", text, &r->on); }
                    cui_pop_id(ui);
                }
            }
        }
    }
}

/* a model the API does not list (or before it was fetched): its id, a name to show (optional); it comes ticked */
static void add_model_dialog(cui_ctx *ui) {
    if (!P.add_open) return;
    kit_dialog(ui, TR(provider_add_title), &P.add_open, .width = 420, .description = TR(provider_add_desc)) {
        int f = 0, g = 0;
        cui_column(ui, .width = CUI_FILL, .gap = 6) {
            label(ui, TR(provider_model_id));
            f = kit_input(ui, "provider-add-id", P.add, sizeof P.add, .framed = true, .autofocus = true, .placeholder = "deepseek-v4-pro");
        }
        cui_column(ui, .width = CUI_FILL, .gap = 6) {
            label(ui, TR(provider_model_name));
            g = kit_input(ui, "provider-add-name", P.add_name, sizeof P.add_name, .framed = true, .placeholder = TR(provider_model_name_hint));
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "provider-add-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) P.add_open = false;
            if ((kit_button(ui, "provider-add-ok", TR(provider_model_add), KIT_BUTTON_PRIMARY, P.add[0]) || ((f | g) & CUI_SUBMITTED)) && P.add[0]) {
                row_add(P.add, P.add_name[0] ? P.add_name : NULL, true);
                P.add[0] = P.add_name[0] = 0;
                P.add_open = false;
            }
        }
    }
}

#define WIDE_AT 980.0f        /* the window this wide or more: the form at the left, the models beside it */
#define DIALOG_CHROME 250.0f  /* the dialog's title, description, footer and margins around its body */
#define BODY_MIN 380.0f       /* the body's height: the room the window leaves, within these */
#define BODY_MAX 560.0f

void ui_provider_dialog(cui_ctx *ui) {
    if (!P.open) return;
    take_answer();
    cui_vec2 vp = cui_viewport_size(ui);
    bool wide = vp.x >= WIDE_AT;
    float body = vp.y - DIALOG_CHROME;
    body = body < BODY_MIN ? BODY_MIN : body > BODY_MAX ? BODY_MAX : body;
    float width = vp.x - 96 < 940 ? vp.x - 96 : 940;
    kit_dialog(ui, P.id[0] ? TR(provider_title_edit) : TR(provider_title_add), &P.open, .width = wide ? width : 600,
               .description = P.cli == 2 ? TR(provider_desc_direct) : TR(provider_desc)) {
        if (wide) cui_row(ui, .width = CUI_FILL, .height = CUI_PX(body), .gap = 24, .align = CUI_ALIGN_START) {   /* one size, whatever it lists */
            cui_column(ui, .width = CUI_PX(300), .gap = 14) { connection_fields(ui); }
            models_panel(ui, 0);
        } else {   /* narrow: the form and the models each a tab of the same height, neither scrolled under the other */
            static char models_l[48];
            TRF(models_l, sizeof models_l, provider_tab_models, TN("n", picked()));
            const char *tabs[2] = { TR(provider_tab_connection), models_l };
            kit_segmented(ui, "provider-tab", tabs, 2, &P.tab);
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(body - 40), .gap = 14) {
                if (P.tab == 0) connection_fields(ui);
                else models_panel(ui, 0);
            }
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "provider-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) P.open = false;
            bool ok = P.name[0] && P.url[0] && picked() > 0;
            if (kit_button(ui, "provider-save", TR(provider_save), KIT_BUTTON_PRIMARY, ok) && ok) {
                save();
                P.open = false;
            }
        }
    }
    add_model_dialog(ui);   /* over it */
    if (!P.open) { memset(P.key, 0, sizeof P.key); rows_clear(); P.add_open = false; }   /* closed: nothing of it kept */
}

/* ---- the Accounts page: a card for each provider ---- */

/* the profiles with an API, then the endpoints asked directly only (api-client.md AP3) */
static const ui_agent *api_nth(int i) { return i < M.nagents ? &M.agents[i] : &M.direct[i - M.nagents]; }

/* a URL's host ("api.deepseek.com"), into out */
static void host_of(const char *url, char *out, size_t cap) {
    const char *h = url ? strstr(url, "://") : NULL;
    h = h ? h + 3 : url ? url : "";
    size_t n = *h == '[' ? strcspn(h, "]") + (strchr(h, ']') ? 1 : 0) : strcspn(h, "/:?#");   /* ("[::1]": the brackets with it) */
    yb_snprintf(out, cap, "%.*s", (int)n, h);
}

/* the preset whose endpoint has a's host, 0 none */
static int preset_of_url(const char *url) {
    char h[200], ph[200];
    host_of(url, h, sizeof h);
    for (int k = 1; k < NPRESETS && h[0]; k++)
        for (int c = 0; c < 2; c++) {
            host_of(c ? PRESETS[k].openai : PRESETS[k].anthropic, ph, sizeof ph);
            if (ph[0] && !strcmp(h, ph)) return k;
        }
    return 0;
}

/* whose card an API profile goes on: the provider it was saved with, else its URL's preset, else its host (a relay) */
static void provider_name(const ui_agent *a, char *out, size_t cap) {
    if (a->provider && *a->provider) { yb_snprintf(out, cap, "%s", a->provider); return; }
    int k = preset_of_url(a->url);
    if (k) yb_snprintf(out, cap, "%s", PRESETS[k].name);
    else host_of(a->url, out, cap);
}

/* "Add to this provider": a new one like a, run by the CLI it has not got here (its preset's endpoint for that) */
static void open_like(const ui_agent *a, int other_cli) {
    ui_provider_open(NULL);
    char name[96];
    provider_name(a, name, sizeof name);
    yb_snprintf(P.name, sizeof P.name, "%s", name);
    yb_snprintf(P.provider, sizeof P.provider, "%s", a->provider ? a->provider : "");
    P.cli = other_cli;
    P.preset = preset_of_url(a->url);
    if (P.preset) apply_preset(P.preset, false);
}

/* the models' names, the first few: "deepseek-v4-pro, deepseek-v4-flash +2" */
static void models_line(const ui_agent *a, char *out, size_t cap) {
    out[0] = 0;
    yyjson_doc *d = a->models ? yyjson_read(a->models, strlen(a->models), 0) : NULL;
    size_t i, n, len = 0;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) {
        if (i == 3) { len += (size_t)yb_snprintf(out + len, len < cap ? cap - len : 0, " +%d", (int)(n - 3)); break; }
        const char *nm = yyjson_get_str(yyjson_obj_get(x, "name"));
        if (len < cap) len += (size_t)yb_snprintf(out + len, cap - len, "%s%s", i ? ", " : "", nm ? nm : "?");
    }
    yyjson_doc_free(d);
}

static const char *state_of(const ui_agent *a) {
    return a->available ? TR(settings_agent_available) : a->missing ? TRS(settings_agent_needs, TS("name", a->missing)) : TR(settings_agent_missing);
}

/* ---- a subscription's login (core/agent/login.c): its state, log in / out, the sign-in under way ---- */

static struct { char agent[96]; char code[200]; char key[300]; bool key_open; } LOGIN;   /* the code or key being typed, for one agent */

#define auth_cmd ui_agent_auth   /* actions.c */

/* its state, asked for when the page shows it and then each AUTH_REFRESH seconds (a login under way is pushed) */
#define AUTH_REFRESH 120.0
static ui_auth *auth_of(cui_ctx *ui, const ui_agent *a) {
    ui_auth *s = model_auth(a->id, true);
    double now = cui_time(ui);
    if (s && a->available && s->state != YC_AUTH_WAITING && s->state != YC_AUTH_CHECKING && (!s->asked || now - s->asked > AUTH_REFRESH)) {
        s->asked = now;
        auth_cmd(a->id, 0, NULL, NULL);
    }
    return s;
}

const ui_account_cli UI_ACCOUNT_CLI[UI_ACCOUNT_CLIS] = {
    { "claude", "claude-code", "Claude Code", "claude" }, { "codex", "codex-cli", "Codex", "codex" },
    { "agy", "antigravity", "Antigravity", "agy" }, { "grok", "grok", "Grok", "grok" },
};

bool ui_account_cli_shown(int c) {
    const ui_agent *a = c >= 0 && c < UI_ACCOUNT_CLIS ? model_agent(UI_ACCOUNT_CLI[c].agent) : NULL;
    return c < 2 || (a && a->installed && !a->disabled);
}

static bool by_text(const ui_agent *a) { return a->cli && strcmp(a->cli, "claude") && strcmp(a->cli, "codex"); }   /* one way to log in, by its command */

static void login_menu(cui_ctx *ui, const ui_agent *a, bool codex) {
    if (by_text(a)) {
        if (kit_button(ui, "login", TR(accounts_login), KIT_BUTTON_NEUTRAL, true)) auth_cmd(a->id, 1, NULL, NULL);
        return;
    }
    kit_dropdown(ui, "login", .label = TR(accounts_login), .placement = CUI_PLACE_BOTTOM_END, .width = 260) {
        if (codex) {   /* (on a remote machine the code first: the browser's way back goes to that machine's localhost) */
            if (M.core.remote && kit_menu_item(ui, TR(accounts_login_device))) auth_cmd(a->id, 1, "chatgptDeviceCode", NULL);
            if (kit_menu_item(ui, TR(accounts_login_chatgpt))) auth_cmd(a->id, 1, "chatgpt", NULL);
            if (!M.core.remote && kit_menu_item(ui, TR(accounts_login_device))) auth_cmd(a->id, 1, "chatgptDeviceCode", NULL);
            if (kit_menu_item(ui, TR(accounts_login_apikey))) {
                yb_snprintf(LOGIN.agent, sizeof LOGIN.agent, "%s", a->id);
                LOGIN.key[0] = 0;
                LOGIN.key_open = true;
            }
        } else {
            if (kit_menu_item(ui, TR(accounts_login_claudeai))) auth_cmd(a->id, 1, "claudeai", NULL);
            if (kit_menu_item(ui, TR(accounts_login_console))) auth_cmd(a->id, 1, "console", NULL);
            if (kit_menu_item(ui, TR(accounts_login_sso))) auth_cmd(a->id, 1, "sso", NULL);
        }
    }
}

/* under the row while it logs in: the page to sign in on, and Claude's code or Codex's device code */
static void login_panel(cui_ctx *ui, const ui_agent *a, ui_auth *s) {
    bool text = by_text(a);
    cui_column(ui, .width = CUI_FILL, .gap = 8, .pad_left = 14, .pad_right = 14, .pad_bottom = 12) {
        if (s->user_code) {
            kit_text(ui, TR(accounts_device), .small = true, .tone = KIT_TONE_DIM);
            kit_text(ui, s->user_code, .medium = true, .mono = true);
        } else kit_text(ui, !s->codex && !text ? TR(accounts_browser_claude) : s->url ? TR(accounts_browser_codex) : TR(accounts_browser_soon), .small = true, .tone = KIT_TONE_DIM);
        if (s->url) cui_row(ui, .gap = 8) {
            if (kit_button(ui, "open-page", TR(accounts_open_page), KIT_BUTTON_NEUTRAL, true)) cui_app_open_url(s->url);
            if (kit_button(ui, "copy-link", TR(accounts_copy_link), KIT_BUTTON_GHOST, true)) cui_set_clipboard_text(ui, s->url);
        }
        /* what the sign-in page gives back, for when its own way back to this computer does not work: Claude's code (it
         * asks for one on its stdin; the field is there the whole login, whether or not its prompt was seen), or the
         * address a ChatGPT sign-in ended on (http://localhost:1455/auth/callback?code=…), fetched here for Codex */
        bool by_device = s->user_code || (text && !s->needs_code);   /* (nothing to paste) */
        int port = M.core.remote && !by_device ? ui_login_callback_port(s->url) : 0;
        if (port || (M.core.remote && !by_device && s->codex)) {   /* the page's way back is the remote machine's localhost */
            char note[400];
            TRF(note, sizeof note, accounts_remote_callback, TN("port", port ? port : 1455));
            kit_text(ui, note, .small = true, .tone = KIT_TONE_WARNING);
        }
        if (!by_device) {
            kit_text(ui, s->codex ? TR(accounts_callback_hint) : text ? TR(accounts_code_paste) : TR(accounts_code_hint), .small = true, .tone = KIT_TONE_DIM);
            if (s->error) kit_text(ui, yc_tr_core_rot(s->error), .small = true, .tone = KIT_TONE_ERROR);   /* the core's words, in this language */
        }
        if (!by_device) cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            if (strcmp(LOGIN.agent, a->id)) { yb_snprintf(LOGIN.agent, sizeof LOGIN.agent, "%s", a->id); LOGIN.code[0] = 0; }
            int f = kit_input(ui, "login-code", LOGIN.code, sizeof LOGIN.code, .framed = true,
                              .placeholder = s->codex ? TR(accounts_callback) : TR(accounts_code));
            if ((kit_button(ui, "login-submit", TR(accounts_submit), KIT_BUTTON_PRIMARY, LOGIN.code[0]) || (f & CUI_SUBMITTED)) && LOGIN.code[0]) {
                auth_cmd(a->id, 2, LOGIN.code, NULL);
                LOGIN.code[0] = 0;
            }
        }
    }
    /* the page is not opened for the person: they open or copy it themselves (an address longer than a buffer kept to
     * open it "once" was opened again every frame) */
}

/* a folder as a row shows it: ~ for the home folder, the middle left out past PATH_SHOWN characters (a path has no
 * spaces to wrap at: whole, it would widen the row past the page) */
#define PATH_SHOWN 56
static void short_path(const char *path, char *out, size_t cap) {
    const char *home = yb_home_dir();
    size_t hn = home ? strlen(home) : 0;
    char tmp[1024];
    if (hn && !strncmp(path, home, hn) && (path[hn] == '/' || !path[hn])) yb_snprintf(tmp, sizeof tmp, "~%s", path + hn);
    else yb_snprintf(tmp, sizeof tmp, "%s", path);
    size_t n = strlen(tmp);
    if (n <= PATH_SHOWN) { yb_snprintf(out, cap, "%s", tmp); return; }
    size_t head = 18, tail = PATH_SHOWN - head - 1;
    while (tail < n && ((unsigned char)tmp[n - tail] & 0xC0) == 0x80) tail++;   /* not in a character */
    yb_snprintf(out, cap, "%.*s\xe2\x80\xa6%s", (int)head, tmp, tmp + n - tail);
}

/* an account of a subscription card: who is logged in, log in / out, its folder's login command, remove */
static void account_row(cui_ctx *ui, const ui_agent *a, bool codex) {
    ui_auth *s = auth_of(ui, a);
    int st = s ? s->state : YC_AUTH_UNKNOWN;
    char desc[700], who[300] = "";
    if (st == YC_AUTH_IN) {
        const char *method = s->method && !strcmp(s->method, "apiKey") ? TR(accounts_api_key_method) : NULL;
        yb_snprintf(who, sizeof who, "%s%s%s%s%s", s->email ? s->email : method ? method : "", s->plan && (s->email || method) ? " \xc2\xb7 " : "",
                 s->plan ? s->plan : "", method && s->email ? " \xc2\xb7 " : "", method && s->email ? method : "");
    }
    const char *state = !a->available ? state_of(a) : st == YC_AUTH_IN ? who : st == YC_AUTH_OUT ? TR(accounts_not_signed_in)
                      : st == YC_AUTH_WAITING ? TR(accounts_waiting) : st == YC_AUTH_ERROR ? TRS(accounts_failed, TS("why", s->error ? yc_tr_core_rot(s->error) : "?"))
                      : TR(accounts_checking);
    char folder[200];
    if (a->home) short_path(a->home, folder, sizeof folder);
    yb_snprintf(desc, sizeof desc, "%s\n%s", state, a->home ? folder : TR(accounts_default_desc));
    kit_setting_begin_ex(ui, "account", !a->home && !a->user ? TR(accounts_default) : a->name, &(kit_setting_opts){ .description = desc });
    if (a->login_cmd && kit_icon_button(ui, CUI_ICON_COPY, TR(settings_agent_copy_login))) cui_set_clipboard_text(ui, a->login_cmd);
    if (a->user) {
        if (kit_icon_button(ui, CUI_ICON_TRASH_2, TR(settings_agent_remove))) cui_popover_open(ui, "account-ask");
        if (kit_confirm(ui, "account-ask", .title = TRS(settings_agent_remove_title, TS("name", a->name)), .description = TR(settings_agent_remove_desc), .action = TR(settings_agent_delete)))
            ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, a->id, NULL, 0, 0);
    }
    if (a->available) {
        if (st == YC_AUTH_IN) { if (!s->no_logout && kit_button(ui, "logout", TR(accounts_logout), KIT_BUTTON_GHOST, true)) auth_cmd(a->id, 4, NULL, NULL); }
        else if (st == YC_AUTH_WAITING) { if (kit_button(ui, "cancel-login", TR(common_cancel), KIT_BUTTON_GHOST, true)) auth_cmd(a->id, 3, NULL, NULL); }
        else if (st != YC_AUTH_CHECKING) login_menu(ui, a, codex);
    }
    kit_setting_end(ui);
    if (a->no_instructions) cui_row(ui, .width = CUI_FILL, .gap = 10, .pad_left = 14, .pad_right = 14, .pad_bottom = 10, .align = CUI_ALIGN_CENTER) {   /* AC2 */
        kit_text(ui, TR(accounts_no_instructions), .small = true, .tone = KIT_TONE_MUTED);
        if (kit_link(ui, "instructions", TR(accounts_instructions_add))) ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, a->id, NULL, 4, 0);
    }
    if (s && st == YC_AUTH_WAITING) login_panel(ui, a, s);
    if (LOGIN.key_open && !strcmp(LOGIN.agent, a->id)) cui_row(ui, .width = CUI_FILL, .gap = 8, .pad_left = 14, .pad_right = 14, .pad_bottom = 12, .align = CUI_ALIGN_CENTER) {
        int f = kit_input(ui, "login-key", LOGIN.key, sizeof LOGIN.key, .framed = true, .password = true, .placeholder = TR(accounts_apikey));
        if ((kit_button(ui, "login-key-go", TR(accounts_login), KIT_BUTTON_PRIMARY, LOGIN.key[0]) || (f & CUI_SUBMITTED)) && LOGIN.key[0]) {
            auth_cmd(a->id, 1, "apiKey", LOGIN.key);
            memset(LOGIN.key, 0, sizeof LOGIN.key);
            LOGIN.key_open = false;
        }
        if (kit_button(ui, "login-key-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) { memset(LOGIN.key, 0, sizeof LOGIN.key); LOGIN.key_open = false; }
    }
}

/* a card: its title, what it is under it, a "+" at the right; its rows built by the caller */
static bool card_head(cui_ctx *ui, const char *title, const char *sub, const char *tip) {
    bool add = false;
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(44), .align = CUI_ALIGN_CENTER, .pad_left = 14, .pad_right = 8, .gap = 8) {
        kit_text(ui, title, .medium = true, .nowrap = true);
        if (sub && *sub) kit_text(ui, sub, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        cui_box(ui, .width = CUI_FILL) {}
        add = kit_icon_button(ui, CUI_ICON_PLUS, tip);
    }
    return add;
}

#define CARDS 32   /* API cards on the page; more providers are left out */

void ui_accounts_page(cui_ctx *ui) {
    kit_text(ui, TR(accounts_intro), .small = true, .tone = KIT_TONE_DIM);
    cui_gap(ui, 10);
    cui_row(ui, .width = CUI_FILL, .gap = 8) {
        if (kit_button(ui, "accounts-add-provider", TR(settings_providers_add), KIT_BUTTON_NEUTRAL, true)) ui_provider_open(NULL);
        if (kit_button(ui, "accounts-add-account", TR(settings_agents_add), KIT_BUTTON_NEUTRAL, true)) ui_account_open(0);
    }
    cui_gap(ui, 16);
    /* the subscriptions: each CLI's own login and the accounts added beside it */
    for (int c = 0; c < UI_ACCOUNT_CLIS; c++) {
        bool any = false;
        /* the CLI itself and its accounts (a folder of their own); another agent on its driver is no login of it */
        #define ON_CARD(a) ((a)->cli && !strcmp((a)->cli, UI_ACCOUNT_CLI[c].cli) && !(a)->url && ((a)->home || (!strcmp((a)->id, UI_ACCOUNT_CLI[c].agent) && ui_account_cli_shown(c))))
        for (int i = 0; i < M.nagents && !any; i++) any = ON_CARD(&M.agents[i]);
        if (!any) continue;
        cui_push_id_int(ui, c);
        kit_section(ui, NULL) {
            const ui_agent *cli = model_agent(UI_ACCOUNT_CLI[c].agent);
            const char *const titles[UI_ACCOUNT_CLIS] = { TR(accounts_claude), TR(accounts_codex), TR(accounts_agy), TR(accounts_grok) };
            if (card_head(ui, titles[c], cli ? cli->detail : NULL, TR(accounts_add_account_here))) ui_account_open(c);
            for (int i = 0; i < M.nagents; i++) {
                const ui_agent *a = &M.agents[i];
                if (!ON_CARD(a)) continue;
                cui_push_id(ui, a->id);
                account_row(ui, a, c == 1);
                cui_pop_id(ui);
            }
        }
        cui_pop_id(ui);
        cui_gap(ui, 16);
        #undef ON_CARD
    }
    /* the APIs, a card each provider: each of its profiles a row (the CLI it runs in, its key, its models) */
    char names[CARDS][96];
    int ncards = 0;
    for (int i = 0; i < M.nagents + M.ndirect; i++) {
        const ui_agent *x = api_nth(i);
        if (!x->url) continue;
        char nm[96];
        provider_name(x, nm, sizeof nm);
        int k = 0;
        while (k < ncards && strcmp(names[k], nm)) k++;
        if (k == ncards && ncards < CARDS) yb_snprintf(names[ncards++], sizeof names[0], "%s", nm);
    }
    if (!ncards) kit_section(ui, NULL) { kit_setting_empty(ui, TR(settings_providers_none)); }
    for (int k = 0; k < ncards; k++) {
        cui_push_id_int(ui, 100 + k);
        const ui_agent *first = NULL;
        bool has[2] = { false, false };
        for (int i = 0; i < M.nagents + M.ndirect; i++) {
            const ui_agent *a = api_nth(i);
            char nm[96];
            if (!a->url) continue;
            provider_name(a, nm, sizeof nm);
            if (strcmp(nm, names[k])) continue;
            if (!first) first = a;
            has[a->driver && !strcmp(a->driver, "codex")] = true;
        }
        char host[200];
        host_of(first ? first->url : NULL, host, sizeof host);
        kit_section(ui, NULL) {
            if (card_head(ui, names[k], strcmp(host, names[k]) ? host : NULL, TR(accounts_add_here)) && first) open_like(first, has[0] && !has[1]);
            for (int i = 0; i < M.nagents + M.ndirect; i++) {
                const ui_agent *a = api_nth(i);
                char nm[96];
                if (!a->url) continue;
                provider_name(a, nm, sizeof nm);
                if (strcmp(nm, names[k])) continue;
                cui_push_id(ui, a->id);
                const ui_agent *b = a->base ? model_agent(a->base) : NULL;
                const char *runs = a->api ? TR(provider_direct_only) : b ? b->name : "?";
                char label[200], desc[1400], models[400];
                if (strcmp(a->name, names[k])) yb_snprintf(label, sizeof label, "%s \xc2\xb7 %s", runs, a->name);
                else yb_snprintf(label, sizeof label, "%s", runs);
                models_line(a, models, sizeof models);
                char url[200];
                short_path(a->url, url, sizeof url);
                const char *quota = ui_quota_summary(a->id);   /* batch 13: its plan or balance, a line */
                char qline[160] = "";
                if (quota[0]) TRF(qline, sizeof qline, provider_quota_line, TS("text", quota));
                char dline[400] = "";   /* AP2: whether it can be asked directly, and what "test direct" found */
                if (a->direct == YC_DIRECT_OK + 1) yb_snprintf(dline, sizeof dline, "%s", TR(provider_direct_ok));
                else if (a->direct == YC_DIRECT_TESTING + 1) yb_snprintf(dline, sizeof dline, "%s", TR(provider_direct_testing));
                else if (a->direct == YC_DIRECT_REFUSED + 1)
                    TRF(dline, sizeof dline, provider_direct_refused, TS("why", a->direct_why ? yc_tr_core_rot(a->direct_why) : "?"));
                yb_snprintf(desc, sizeof desc, "%s%s%s%s%s%s%s%s%s", url, a->key_hint ? " \xc2\xb7 " : "", a->key_hint ? a->key_hint : "", models[0] ? "\n" : "", models,
                            qline[0] ? "\n" : "", qline, dline[0] ? "\n" : "", dline);
                kit_setting_begin_ex(ui, "provider", label, &(kit_setting_opts){ .description = desc });
                if (a->direct && kit_icon_button(ui, CUI_ICON_ZAP, TR(provider_direct_test)) && a->direct != YC_DIRECT_TESTING + 1)
                    ui_cmd(CMD_DIRECT_TEST, 0, 0, a->id, NULL, 0, 0);
                if (kit_icon_button(ui, CUI_ICON_PENCIL, TR(settings_provider_edit))) ui_provider_open(a->id);
                if (kit_icon_button(ui, CUI_ICON_TRASH_2, TR(settings_provider_remove))) cui_popover_open(ui, "provider-ask");
                if (kit_confirm(ui, "provider-ask", .title = TRS(settings_provider_remove_title, TS("name", label)), .description = TR(settings_provider_remove_desc), .action = TR(settings_provider_remove)))
                    ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, a->id, NULL, 0, 0);
                kit_text(ui, state_of(a), .small = true, .tone = a->available ? KIT_TONE_ADDED : KIT_TONE_DIM, .nowrap = true);
                kit_setting_end(ui);
                cui_pop_id(ui);
            }
        }
        cui_pop_id(ui);
        cui_gap(ui, 16);
    }
    char *dir = yb_data_dir(), note[1200], shown[200];
    char *path = yb_printf("%s/agents.json", dir ? dir : "");
    short_path(path, shown, sizeof shown);
    TRF(note, sizeof note, settings_agents_providers, TS("path", shown));
    kit_text(ui, note, .small = true, .tone = KIT_TONE_DIM);
    free(path);
    free(dir);
}

/* ---- self test: the dialog driven as a person would (PROVIDERS) ---- */
void ui_provider_test_fill(const char *base, int cli, const char *name, const char *url, const char *key) {
    ui_provider_open(NULL);
    yb_snprintf(P.base, sizeof P.base, "%s", base);
    P.cli = cli;
    yb_snprintf(P.name, sizeof P.name, "%s", name);
    yb_snprintf(P.url, sizeof P.url, "%s", url);
    yb_snprintf(P.key, sizeof P.key, "%s", key);
}
void ui_provider_test_fetch(void) { fetch(); }
bool ui_provider_test_waiting(void) { take_answer(); return P.seq != 0; }
int ui_provider_test_rows(void) { return P.nrows; }
bool ui_provider_test_open(void) { return P.open; }
const char *ui_provider_test_status(void) { return P.status; }
void ui_provider_test_tick(int n) { for (int i = 0; i < P.nrows; i++) P.rows[i].on = i < n; }
void ui_provider_test_add(const char *value) { row_add(value, NULL, true); }
void ui_provider_test_add_dialog(const char *value) {
    if (!value) { P.add_open = false; return; }   /* closed */
    P.add_open = true; yb_snprintf(P.add, sizeof P.add, "%s", value); P.add_name[0] = 0; }
void ui_provider_test_save(void) { save(); P.open = false; rows_clear(); }
