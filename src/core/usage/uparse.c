/* The usage statistics' line parsers (uparse.h): Claude Code's projects/ jsonl files, Codex's rollout files, omp's sessions.
 * The rules, and why, are docs/design/product/usage.md Q4. Pure: fuzz_usage. */
#include "core/usage/uparse.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

const char *const YC_USRC_NAMES[YC_USRC_N] = { "", "claude", "codex", "omp", "agy", "opencode" };

uint64_t yc_uparse_hash(uint64_t h, const char *s, size_t n) {
    if (!h) h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) { h ^= (unsigned char)s[i]; h *= 1099511628211ULL; }
    h ^= 0xff;   /* a field's end: "ab"+"c" is not "a"+"bc" */
    h *= 1099511628211ULL;
    return h;
}

static uint64_t hash_str(uint64_t h, const char *s) { return yc_uparse_hash(h, s ? s : "", s ? strlen(s) : 0); }

static int digits(const char *s, size_t n, size_t at, int count) {   /* count digits at s[at], -1 when they are not */
    int v = 0;
    if (at + (size_t)count > n) return -1;
    for (int i = 0; i < count; i++) {
        char c = s[at + i];
        if (c < '0' || c > '9') return -1;
        v = v * 10 + (c - '0');
    }
    return v;
}

static int64_t days_from_civil(int64_t y, int m, int d) {   /* days since 1970-01-01 (proleptic Gregorian) */
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int64_t yc_uparse_time(const char *s, size_t n) {
    if (!s) return -1;
    int y = digits(s, n, 0, 4), mo = digits(s, n, 5, 2), d = digits(s, n, 8, 2);
    if (y < 1970 || n < 10 || s[4] != '-' || s[7] != '-' || mo < 1 || mo > 12 || d < 1 || d > 31) return -1;
    int h = 0, mi = 0, se = 0;
    size_t at = 10;
    if (n > 10 && (s[10] == 'T' || s[10] == ' ')) {
        h = digits(s, n, 11, 2), mi = digits(s, n, 14, 2), se = digits(s, n, 17, 2);
        if (h < 0 || h > 23 || mi < 0 || mi > 59 || se < 0 || se > 60 || s[13] != ':' || s[16] != ':') return -1;
        at = 19;
        if (at < n && s[at] == '.') { at++; while (at < n && s[at] >= '0' && s[at] <= '9') at++; }   /* fractions dropped */
    }
    int64_t t = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
    if (at < n && (s[at] == '+' || s[at] == '-')) {   /* an offset: "+08:00", "+0800" */
        int oh = digits(s, n, at + 1, 2), om = digits(s, n, at + (at + 3 < n && s[at + 3] == ':' ? 4 : 3), 2);
        if (oh < 0 || om < 0 || oh > 18 || om > 59) return -1;
        int64_t off = oh * 3600 + om * 60;
        t += s[at] == '+' ? -off : off;
    }
    return t;
}

static int64_t timestamp_of(yyjson_val *v) {   /* an ISO string, or epoch seconds / milliseconds */
    if (yyjson_is_str(v)) return yc_uparse_time(yyjson_get_str(v), yyjson_get_len(v));
    if (yyjson_is_num(v)) {
        double d = yyjson_get_num(v);
        if (d > 1e11) d /= 1000;   /* milliseconds */
        return d > 0 && d < 1e11 ? (int64_t)d : -1;
    }
    return -1;
}

/* a token count: absent is 0 (*ok stays), null / negative / not a number / unbelievable sets *ok false */
static int64_t count_of(yyjson_val *o, const char *key, bool *ok) {
    yyjson_val *v = yyjson_obj_get(o, key);
    if (!v) return 0;
    if (!yyjson_is_num(v)) { *ok = false; return 0; }
    double d = yyjson_get_num(v);
    if (!(d >= 0) || d > (double)YC_UPARSE_TOKENS_MAX) { *ok = false; return 0; }
    return (int64_t)d;
}

static const char *str_of(yyjson_val *o, const char *key) {
    const char *s = yyjson_get_str(yyjson_obj_get(o, key));
    return s && *s ? s : NULL;
}

static void keep(char *dst, size_t cap, const char *s) {   /* into the state, cut at a character; NULL / "" clears it */
    dst[0] = 0;
    if (!s) return;
    size_t n = strlen(s);
    if (n >= cap) n = yc_utf8_cut(s, n, cap - 1);
    memcpy(dst, s, n);
    dst[n] = 0;
}

void yc_uparse_init(yc_uparse *p, int src) {
    memset(p, 0, sizeof *p);
    p->src = src;
}

static bool has(const char *s, size_t n, const char *needle) {
    size_t k = strlen(needle);
    if (k > n) return false;
    const char *end = s + n - k;
    for (const char *q = s; q <= end; q++) {
        q = memchr(q, needle[0], (size_t)(end - q) + 1);
        if (!q) return false;
        if (!memcmp(q, needle, k)) return true;
    }
    return false;
}

bool yc_uparse_wants(int src, const char *line, size_t n) {
    switch (src) {
    case YC_USRC_CLAUDE: return has(line, n, "\"usage\"") && has(line, n, "\"assistant\"");   /* (a tool's result may say "usage": never parsed) */
    case YC_USRC_CODEX: return has(line, n, "token_count") || has(line, n, "session_meta") || has(line, n, "turn_context") || has(line, n, "token_usage_record");
    case YC_USRC_OMP: return has(line, n, "\"usage\"") || has(line, n, "\"session\"");
    default: return false;
    }
}

/* ---- Claude Code ---- */

static void emit_claude(yc_uparse *p, yyjson_val *root, yyjson_val *msg, yyjson_val *usage, const char *model, uint64_t key,
                        uint64_t key_msg, yc_urec_fn fn, void *u) {
    bool ok = true;
    yc_urec r = { 0 };
    r.usd = -1;
    r.in = count_of(usage, "input_tokens", &ok);
    r.out = count_of(usage, "output_tokens", &ok);
    r.cache_read = count_of(usage, "cache_read_input_tokens", &ok);
    int64_t written = count_of(usage, "cache_creation_input_tokens", &ok);
    yyjson_val *cc = yyjson_obj_get(usage, "cache_creation");
    int64_t w5 = count_of(cc, "ephemeral_5m_input_tokens", &ok), w1h = count_of(cc, "ephemeral_1h_input_tokens", &ok);
    if (!ok) { p->refused++; return; }
    if (w5 + w1h > 0) { r.cache_write5 = w5; r.cache_write1h = w1h; }
    else r.cache_write5 = written;   /* not split: all the 5 minute kind */
    r.ts = timestamp_of(yyjson_obj_get(root, "timestamp"));
    if (r.ts < 0) { p->refused++; return; }
    r.key = key;
    r.key_msg = key_msg;
    r.sidechain = yyjson_get_bool(yyjson_obj_get(root, "isSidechain"));
    r.model = model;
    r.project = str_of(root, "cwd");
    r.session = str_of(root, "sessionId");
    (void)msg;
    p->records++;
    fn(u, &r);
}

static void line_claude(yc_uparse *p, yyjson_val *root, yc_urec_fn fn, void *u) {
    const char *type = str_of(root, "type");
    yyjson_val *msg = yyjson_obj_get(root, "message");
    yyjson_val *usage = yyjson_obj_get(msg, "usage");
    if (!type || strcmp(type, "assistant") || !yyjson_is_obj(usage)) return;
    const char *model = str_of(msg, "model");
    if (model && !strcmp(model, "<synthetic>")) return;   /* written by the CLI itself, no request behind it */
    const char *mid = str_of(msg, "id"), *rid = str_of(root, "requestId");
    uint64_t key = 0, key_msg = 0;
    if (mid) {
        key = hash_str(hash_str(hash_str(0, "c"), mid), rid);
        if (!rid) key = hash_str(hash_str(key, str_of(root, "sessionId")), str_of(root, "timestamp"));
        key_msg = hash_str(hash_str(0, "cm"), mid);
    }
    emit_claude(p, root, msg, usage, model, key, key_msg, fn, u);
    /* an advisor's requests inside it, each at its own model (counted apart, as ccusage does) */
    yyjson_val *its = yyjson_obj_get(usage, "iterations"), *it;
    size_t i, n;
    yyjson_arr_foreach(its, i, n, it) {
        const char *t = str_of(it, "type");
        if (!t || strcmp(t, "advisor_message") || i >= 64) continue;
        char tag[24];
        yc_snprintf(tag, sizeof tag, "adv%zu", i);
        emit_claude(p, root, msg, it, str_of(it, "model") ? str_of(it, "model") : model, key ? hash_str(key, tag) : 0, 0, fn, u);
    }
}

/* ---- Codex ---- */

/* a UUID v7's time (its first 48 bits, milliseconds), -1 when it is not one: Codex's thread and turn ids since mid 2026 */
static int64_t uuid7_ms(const char *id) {
    if (!id || strlen(id) < 15 || id[8] != '-' || id[14] != '7') return -1;
    int64_t t = 0;
    for (int i = 0; i < 13; i++) {
        if (i == 8) continue;
        char c = id[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return -1;
        t = t * 16 + v;
    }
    return t;
}

static bool totals_of(yyjson_val *t, int64_t out[5]) {
    bool ok = true;
    out[0] = count_of(t, "input_tokens", &ok);
    out[1] = count_of(t, "cached_input_tokens", &ok);
    out[2] = count_of(t, "cache_write_input_tokens", &ok);
    out[3] = count_of(t, "output_tokens", &ok);
    out[4] = count_of(t, "reasoning_output_tokens", &ok);
    return ok && yyjson_is_obj(t);
}

static void line_codex(yc_uparse *p, yyjson_val *root, yc_urec_fn fn, void *u) {
    const char *type = str_of(root, "type");
    yyjson_val *pl = yyjson_obj_get(root, "payload");
    if (!type || !yyjson_is_obj(pl)) return;
    if (!strcmp(type, "session_meta")) {
        const char *id = str_of(pl, "id");
        if (p->session[0]) {   /* another thread's, after the file's own: its history replayed (a fork, a sub-agent) */
            if (id && strcmp(id, p->session)) p->forked = true;
            return;
        }
        keep(p->session, sizeof p->session, id);
        keep(p->cwd, sizeof p->cwd, str_of(pl, "cwd"));
        keep(p->provider, sizeof p->provider, str_of(pl, "model_provider"));
        if (str_of(pl, "forked_from_id")) p->forked = true;   /* the parent's history copied in first (with its usage) */
        return;
    }
    if (!strcmp(type, "turn_context")) {
        if (str_of(pl, "model")) keep(p->model, sizeof p->model, str_of(pl, "model"));
        /* a fork's own turn: an id made after the fork (the parent's copied turns are older, or not v7); a session id
         * that is not v7 cannot tell them apart: everything counts, as before forks were told */
        int64_t own = uuid7_ms(p->session), turn = uuid7_ms(str_of(pl, "turn_id"));
        if (p->forked && !p->own_seen && (own < 0 || (turn >= 0 && turn >= own))) p->own_seen = true;
        return;
    }
    if (!strcmp(type, "token_usage_record")) {
        p->has_records = true;
        const char *tid = str_of(pl, "thread_id");
        if (tid && p->session[0] && !strcmp(tid, p->session)) p->own_seen = true;
        return;
    }
    if (strcmp(type, "event_msg")) return;
    const char *pt = str_of(pl, "type");
    yyjson_val *info = yyjson_obj_get(pl, "info");
    if (!pt || strcmp(pt, "token_count") || !yyjson_is_obj(info)) return;
    int64_t total[5] = { 0 }, last[5] = { 0 };
    bool have_total = totals_of(yyjson_obj_get(info, "total_token_usage"), total);
    bool have_last = totals_of(yyjson_obj_get(info, "last_token_usage"), last);
    if (!have_total && !have_last) { p->refused++; return; }
    if (have_total && p->have_total && !memcmp(total, p->total, sizeof total)) return;   /* told again, nothing new */
    if (!have_last) {   /* the difference from the last total */
        for (int i = 0; i < 4; i++) last[i] = total[i] - (p->have_total ? p->total[i] : 0);   /* (reasoning is inside output) */
        for (int i = 0; i < 4; i++) if (last[i] < 0) { memcpy(p->total, total, sizeof total); p->refused++; return; }
    }
    uint64_t key = 0;
    if (have_total) {
        char buf[160];
        yc_snprintf(buf, sizeof buf, "%lld %lld %lld %lld", (long long)total[0], (long long)total[1], (long long)total[2], (long long)total[3]);
        key = hash_str(hash_str(hash_str(0, "x"), p->session), buf);
        memcpy(p->total, total, sizeof total);
        p->have_total = true;
    }
    if (p->forked && !p->own_seen) return;   /* the parent's history replayed: its usage is the parent's file's */
    yc_urec r = { 0 };
    r.usd = -1;
    r.cache_read = last[1];
    r.in = last[0] > last[1] ? last[0] - last[1] : 0;   /* input includes the cached part */
    r.cache_write5 = last[2];
    r.out = last[3];                                  /* reasoning is inside output already */
    r.ts = timestamp_of(yyjson_obj_get(root, "timestamp"));
    if (r.ts < 0) { p->refused++; return; }
    if (r.in + r.out + r.cache_read + r.cache_write5 == 0) return;
    r.key = key;
    r.model = p->model[0] ? p->model : NULL;
    r.provider = p->provider[0] ? p->provider : NULL;
    r.project = p->cwd[0] ? p->cwd : NULL;
    r.session = p->session[0] ? p->session : NULL;
    p->records++;
    fn(u, &r);
}

/* ---- omp ---- */

static void line_omp(yc_uparse *p, yyjson_val *root, yc_urec_fn fn, void *u) {
    const char *type = str_of(root, "type");
    if (!type) return;
    if (!strcmp(type, "session")) {
        keep(p->omp_session, sizeof p->omp_session, str_of(root, "id"));
        keep(p->omp_cwd, sizeof p->omp_cwd, str_of(root, "cwd"));
        return;
    }
    yyjson_val *at;   /* what has the model, the provider and the usage */
    if (!strcmp(type, "message")) {
        at = yyjson_obj_get(root, "message");
        const char *role = str_of(at, "role");
        if (!role || strcmp(role, "assistant")) return;
    } else if (!strcmp(type, "model_usage")) at = root;   /* a side request (a title, a summary) */
    else return;
    yyjson_val *usage = yyjson_obj_get(at, "usage");
    if (!yyjson_is_obj(usage)) return;
    bool ok = true;
    yc_urec r = { 0 };
    r.in = count_of(usage, "input", &ok);
    r.out = count_of(usage, "output", &ok);
    r.cache_read = count_of(usage, "cacheRead", &ok);
    r.cache_write5 = count_of(usage, "cacheWrite", &ok);
    if (!ok) { p->refused++; return; }
    if (r.in + r.out + r.cache_read + r.cache_write5 == 0) return;
    yyjson_val *cost = yyjson_obj_get(yyjson_obj_get(usage, "cost"), "total");
    r.usd = yyjson_is_num(cost) && yyjson_get_num(cost) >= 0 && yyjson_get_num(cost) < 1e6 ? yyjson_get_num(cost) : -1;
    r.ts = timestamp_of(yyjson_obj_get(root, "timestamp"));
    if (r.ts < 0) { p->refused++; return; }
    char buf[96];
    yc_snprintf(buf, sizeof buf, "%lld %lld %lld", (long long)r.in, (long long)r.out, (long long)r.cache_read);
    const char *id = str_of(root, "id");
    r.key = id ? hash_str(hash_str(hash_str(hash_str(0, "o"), id), str_of(root, "timestamp")), buf) : 0;   /* a fork's copy: the same */
    r.model = str_of(at, "model");
    r.provider = str_of(at, "provider");
    r.project = p->omp_cwd[0] ? p->omp_cwd : NULL;
    r.session = p->omp_session[0] ? p->omp_session : NULL;
    p->records++;
    fn(u, &r);
}

void yc_uparse_line(yc_uparse *p, const char *line, size_t n, yc_urec_fn fn, void *u) {
    p->lines++;
    if (!line || !n || !yc_uparse_wants(p->src, line, n)) return;
    yyjson_doc *d = yyjson_read_opts((char *)line, n, 0, p->alc, NULL);
    yyjson_val *root = yyjson_doc_get_root(d);
    if (yyjson_is_obj(root)) {
        if (p->src == YC_USRC_CLAUDE) line_claude(p, root, fn, u);
        else if (p->src == YC_USRC_CODEX) line_codex(p, root, fn, u);
        else if (p->src == YC_USRC_OMP) line_omp(p, root, fn, u);
    }
    yyjson_doc_free(d);
}

/* ---- the state with a file's cursor ---- */

char *yc_uparse_save(const yc_uparse *p) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "v", 1);
    if (p->src == YC_USRC_CODEX) {
        yyjson_mut_obj_add_str(d, o, "model", p->model);
        yyjson_mut_obj_add_str(d, o, "provider", p->provider);
        yyjson_mut_obj_add_str(d, o, "session", p->session);
        yyjson_mut_obj_add_str(d, o, "cwd", p->cwd);
        yyjson_mut_val *t = yyjson_mut_arr(d);
        for (int i = 0; i < 5; i++) yyjson_mut_arr_add_int(d, t, p->total[i]);
        yyjson_mut_obj_add_val(d, o, "total", t);
        yyjson_mut_obj_add_bool(d, o, "have_total", p->have_total);
        yyjson_mut_obj_add_bool(d, o, "forked", p->forked);
        yyjson_mut_obj_add_bool(d, o, "own_seen", p->own_seen);
        yyjson_mut_obj_add_bool(d, o, "has_records", p->has_records);
    } else if (p->src == YC_USRC_OMP) {
        yyjson_mut_obj_add_str(d, o, "cwd", p->omp_cwd);
        yyjson_mut_obj_add_str(d, o, "session", p->omp_session);
    }
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (!s) abort();
    return s;
}

bool yc_uparse_load(yc_uparse *p, int src, const char *text) {
    yc_uparse_init(p, src);
    yyjson_doc *d = text ? yyjson_read(text, strlen(text), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    if (!yyjson_is_obj(o) || yyjson_get_int(yyjson_obj_get(o, "v")) != 1) { yyjson_doc_free(d); return false; }
    if (src == YC_USRC_CODEX) {
        keep(p->model, sizeof p->model, str_of(o, "model"));
        keep(p->provider, sizeof p->provider, str_of(o, "provider"));
        keep(p->session, sizeof p->session, str_of(o, "session"));
        keep(p->cwd, sizeof p->cwd, str_of(o, "cwd"));
        yyjson_val *t = yyjson_obj_get(o, "total");
        for (int i = 0; i < 5; i++) {
            yyjson_val *v = yyjson_arr_get(t, (size_t)i);
            p->total[i] = yyjson_is_int(v) && yyjson_get_sint(v) >= 0 ? yyjson_get_sint(v) : 0;
        }
        p->have_total = yyjson_get_bool(yyjson_obj_get(o, "have_total"));
        p->forked = yyjson_get_bool(yyjson_obj_get(o, "forked"));
        p->own_seen = yyjson_get_bool(yyjson_obj_get(o, "own_seen"));
        p->has_records = yyjson_get_bool(yyjson_obj_get(o, "has_records"));
    } else if (src == YC_USRC_OMP) {
        keep(p->omp_cwd, sizeof p->omp_cwd, str_of(o, "cwd"));
        keep(p->omp_session, sizeof p->omp_session, str_of(o, "session"));
    }
    yyjson_doc_free(d);
    return true;
}
