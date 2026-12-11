/* The usage statistics' parsers and prices (core/usage/uparse.c, agent/modelmeta.c's prices): docs/design/product/usage.md Q4, Q5 */
#include "unit.h"
#include "core/usage/uparse.h"
#include "base/pb.h"
#include "core/usage/usage.h"
#include <yyjson.h>
#include <stdio.h>
#include "core/agent/modelmeta.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

typedef struct { yc_urec r[16]; char model[16][64], provider[16][64], project[16][128], session[16][64]; int n; } got;

static void take(void *u, const yc_urec *r) {
    got *g = u;
    if (g->n >= 16) return;
    int i = g->n++;
    g->r[i] = *r;
    yc_snprintf(g->model[i], sizeof g->model[i], "%s", r->model ? r->model : "");
    yc_snprintf(g->provider[i], sizeof g->provider[i], "%s", r->provider ? r->provider : "");
    yc_snprintf(g->project[i], sizeof g->project[i], "%s", r->project ? r->project : "");
    yc_snprintf(g->session[i], sizeof g->session[i], "%s", r->session ? r->session : "");
}

static void feed(yc_uparse *p, got *g, const char *line) { yc_uparse_line(p, line, strlen(line), take, g); }

static void test_time(void) {
    CHECK(yc_uparse_time("1970-01-01T00:00:00Z", 20) == 0);
    CHECK(yc_uparse_time("2026-12-07T10:06:12.942Z", 24) == 1796637972);
    CHECK(yc_uparse_time("2026-12-07T18:06:12+08:00", 25) == 1796637972);
    CHECK(yc_uparse_time("2026-12-07T18:06:12.5+0800", 26) == 1796637972);
    CHECK(yc_uparse_time("2024-02-29T00:00:00Z", 20) == 1709164800);   /* a leap day */
    CHECK(yc_uparse_time("2026-13-07T10:06:12Z", 20) == -1);
    CHECK(yc_uparse_time("2026-12-07T25:06:12Z", 20) == -1);
    CHECK(yc_uparse_time("2026-12", 7) == -1);
    CHECK(yc_uparse_time("", 0) == -1);
}

#define CL_A "{\"type\":\"assistant\",\"timestamp\":\"2026-12-07T10:00:00.000Z\",\"sessionId\":\"s1\",\"cwd\":\"/p/one\",\"requestId\":\"req_1\"," \
             "\"message\":{\"id\":\"msg_1\",\"model\":\"claude-opus-5-5\",\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"hi\"}]," \
             "\"usage\":{\"input_tokens\":10,\"output_tokens\":20,\"cache_creation_input_tokens\":300,\"cache_read_input_tokens\":4000," \
             "\"cache_creation\":{\"ephemeral_5m_input_tokens\":100,\"ephemeral_1h_input_tokens\":200}}}}"

static void test_claude(void) {
    yc_uparse p;
    got g = { 0 };
    yc_uparse_init(&p, YC_USRC_CLAUDE);
    feed(&p, &g, CL_A);
    feed(&p, &g, CL_A);   /* the same response's next content block: the same key (the index drops the second) */
    CHECK(g.n == 2 && g.r[0].key && g.r[0].key == g.r[1].key && g.r[0].key_msg);
    CHECK(g.r[0].in == 10 && g.r[0].out == 20 && g.r[0].cache_read == 4000 && g.r[0].cache_write5 == 100 && g.r[0].cache_write1h == 200);
    CHECK(g.r[0].ts == 1796637600 && g.r[0].usd < 0 && !g.r[0].sidechain);
    CHECK(!strcmp(g.model[0], "claude-opus-5-5") && !strcmp(g.project[0], "/p/one") && !strcmp(g.session[0], "s1") && !g.provider[0][0]);
    /* a sub-agent's replay: the same message, another request: another key, the same message key, marked */
    g.n = 0;
    feed(&p, &g, "{\"type\":\"assistant\",\"isSidechain\":true,\"timestamp\":\"2026-12-07T10:00:01Z\",\"requestId\":\"req_9\","
                 "\"message\":{\"id\":\"msg_1\",\"model\":\"claude-opus-5-5\",\"usage\":{\"input_tokens\":10,\"output_tokens\":20}}}");
    CHECK(g.n == 1 && g.r[0].sidechain && g.r[0].key_msg);
    /* not split into 5 minutes and 1 hour: all the 5 minute kind */
    g.n = 0;
    feed(&p, &g, "{\"type\":\"assistant\",\"timestamp\":\"2026-12-07T10:00:02Z\",\"message\":{\"id\":\"msg_2\",\"model\":\"m\","
                 "\"usage\":{\"input_tokens\":1,\"output_tokens\":2,\"cache_creation_input_tokens\":50}}}");
    CHECK(g.n == 1 && g.r[0].cache_write5 == 50 && g.r[0].cache_write1h == 0 && g.r[0].key);
    /* left out: the CLI's own placeholder, a user line, no usage, a null count, no time, broken JSON */
    g.n = 0;
    unsigned long refused = p.refused;
    feed(&p, &g, "{\"type\":\"assistant\",\"timestamp\":\"2026-12-07T10:00:00Z\",\"message\":{\"model\":\"<synthetic>\",\"usage\":{\"input_tokens\":0}}}");
    feed(&p, &g, "{\"type\":\"user\",\"timestamp\":\"2026-12-07T10:00:00Z\",\"message\":{\"usage\":{\"input_tokens\":5}}}");
    feed(&p, &g, "{\"type\":\"assistant\",\"timestamp\":\"2026-12-07T10:00:00Z\",\"message\":{\"model\":\"m\"}}");
    feed(&p, &g, "{\"type\":\"assistant\",\"timestamp\":\"2026-12-07T10:00:00Z\",\"message\":{\"model\":\"m\",\"usage\":{\"input_tokens\":null}}}");
    feed(&p, &g, "{\"type\":\"assistant\",\"message\":{\"model\":\"m\",\"usage\":{\"input_tokens\":1}}}");
    feed(&p, &g, "{\"type\":\"assistant\",\"timestamp\":\"2026-12-07T10:00:00Z\",\"message\":{\"model\":\"m\",\"usage\":{\"input_tokens\":-4}}}");
    feed(&p, &g, "{\"type\":\"assistant\",\"usage\":");
    CHECK(g.n == 0 && p.refused == refused + 3);
    /* an advisor's request inside one: apart, at its own model */
    g.n = 0;
    feed(&p, &g, "{\"type\":\"assistant\",\"timestamp\":\"2026-12-07T10:00:03Z\",\"requestId\":\"r3\",\"message\":{\"id\":\"msg_3\",\"model\":\"claude-opus-5-5\","
                 "\"usage\":{\"input_tokens\":1,\"output_tokens\":1,\"iterations\":[{\"type\":\"message\",\"input_tokens\":1},"
                 "{\"type\":\"advisor_message\",\"model\":\"claude-fable-5-1\",\"input_tokens\":7,\"output_tokens\":8}]}}}");
    CHECK(g.n == 2 && g.r[1].in == 7 && g.r[1].out == 8 && !strcmp(g.model[1], "claude-fable-5-1") && g.r[1].key && g.r[1].key != g.r[0].key && !g.r[1].key_msg);
    /* a line without the word is not parsed at all */
    CHECK(!yc_uparse_wants(YC_USRC_CLAUDE, "{\"type\":\"user\"}", 15));
}

#define CX_META "{\"timestamp\":\"2026-12-04T10:49:59.151Z\",\"type\":\"session_meta\",\"payload\":{\"id\":\"T1\",\"cwd\":\"/p/two\",\"model_provider\":\"openai\"}}"
#define CX_TURN "{\"timestamp\":\"2026-12-04T10:49:59.305Z\",\"type\":\"turn_context\",\"payload\":{\"turn_id\":\"u1\",\"model\":\"gpt-6-sol\"}}"
#define CX_TC(ts, ti, tc, to, li, lc, lo) "{\"timestamp\":\"" ts "\",\"type\":\"event_msg\",\"payload\":{\"type\":\"token_count\",\"info\":{" \
    "\"total_token_usage\":{\"input_tokens\":" #ti ",\"cached_input_tokens\":" #tc ",\"output_tokens\":" #to ",\"reasoning_output_tokens\":3}," \
    "\"last_token_usage\":{\"input_tokens\":" #li ",\"cached_input_tokens\":" #lc ",\"output_tokens\":" #lo ",\"reasoning_output_tokens\":3}}}}"

static void test_codex(void) {
    yc_uparse p;
    got g = { 0 };
    yc_uparse_init(&p, YC_USRC_CODEX);
    feed(&p, &g, CX_META);
    feed(&p, &g, CX_TURN);
    feed(&p, &g, CX_TC("2026-12-04T10:50:04Z", 18044, 14708, 177, 18044, 14708, 177));
    CHECK(g.n == 1 && g.r[0].in == 18044 - 14708 && g.r[0].cache_read == 14708 && g.r[0].out == 177 && g.r[0].key);
    CHECK(!strcmp(g.model[0], "gpt-6-sol") && !strcmp(g.provider[0], "openai") && !strcmp(g.project[0], "/p/two") && !strcmp(g.session[0], "T1"));
    /* the same total told again: nothing; a total with no last: the difference */
    feed(&p, &g, CX_TC("2026-12-04T10:50:05Z", 18044, 14708, 177, 18044, 14708, 177));
    CHECK(g.n == 1);
    feed(&p, &g, "{\"timestamp\":\"2026-12-04T10:51:00Z\",\"type\":\"event_msg\",\"payload\":{\"type\":\"token_count\",\"info\":{"
                 "\"total_token_usage\":{\"input_tokens\":20044,\"cached_input_tokens\":15708,\"output_tokens\":277}}}}");
    CHECK(g.n == 2 && g.r[1].in == 1000 && g.r[1].cache_read == 1000 && g.r[1].out == 100);
    feed(&p, &g, "{\"timestamp\":\"2026-12-04T10:51:00Z\",\"type\":\"event_msg\",\"payload\":{\"type\":\"token_count\",\"info\":null}}");
    CHECK(g.n == 2);
    /* the state goes with the cursor: an appended file goes on from the last total */
    char *saved = yc_uparse_save(&p);
    yc_uparse q;
    CHECK(yc_uparse_load(&q, YC_USRC_CODEX, saved) && q.have_total && q.total[0] == 20044 && !strcmp(q.model, "gpt-6-sol"));
    free(saved);
    CHECK(!yc_uparse_load(&q, YC_USRC_CODEX, "{\"v\":7}") && !yc_uparse_load(&q, YC_USRC_CODEX, "nonsense") && !yc_uparse_load(&q, YC_USRC_CODEX, NULL));
    /* a sub-agent's file with its parent's history replayed: only from its own first record */
    yc_uparse_init(&p, YC_USRC_CODEX);
    g.n = 0;
    feed(&p, &g, CX_META);
    feed(&p, &g, "{\"timestamp\":\"2026-12-04T10:00:00Z\",\"type\":\"session_meta\",\"payload\":{\"id\":\"PARENT\"}}");
    feed(&p, &g, CX_TC("2026-12-04T10:00:01Z", 500, 0, 50, 500, 0, 50));   /* the parent's */
    feed(&p, &g, "{\"timestamp\":\"2026-12-04T10:50:00Z\",\"type\":\"token_usage_record\",\"payload\":{\"thread_id\":\"T1\",\"usage\":{\"input_tokens\":10}}}");
    feed(&p, &g, CX_TC("2026-12-04T10:50:01Z", 600, 0, 60, 100, 0, 10));
    CHECK(g.n == 1 && g.r[0].in == 100 && g.r[0].out == 10 && p.forked && p.own_seen);
    /* an older fork: forked_from_id, the parent's turns and their usage copied in (one session_meta), its own turns'
     * ids made after it (UUID v7, its time at the session's or later) */
    yc_uparse_init(&p, YC_USRC_CODEX);
    g.n = 0;
    feed(&p, &g, "{\"timestamp\":\"2026-06-22T17:45:44Z\",\"type\":\"session_meta\",\"payload\":{\"id\":\"019ef070-2ec3-7aaa-8000-000000000000\",\"forked_from_id\":\"P\"}}");
    feed(&p, &g, "{\"timestamp\":\"2026-06-22T17:45:44Z\",\"type\":\"turn_context\",\"payload\":{\"turn_id\":\"5e022bf9-0000-4000-8000-000000000000\",\"model\":\"m\"}}");
    feed(&p, &g, CX_TC("2026-06-22T17:45:44Z", 191894866, 0, 10, 63105, 0, 1));   /* the parent's */
    feed(&p, &g, "{\"timestamp\":\"2026-06-22T17:45:44Z\",\"type\":\"turn_context\",\"payload\":{\"turn_id\":\"019ef070-1000-7000-8000-000000000000\",\"model\":\"m\"}}");
    feed(&p, &g, CX_TC("2026-06-22T17:45:44Z", 191951265, 0, 11, 56399, 0, 1));   /* still the parent's (made before the fork) */
    feed(&p, &g, "{\"timestamp\":\"2026-06-22T17:45:45Z\",\"type\":\"turn_context\",\"payload\":{\"turn_id\":\"019ef070-3000-7000-8000-000000000000\",\"model\":\"m\"}}");
    feed(&p, &g, CX_TC("2026-06-22T17:45:46Z", 192008203, 0, 12, 56938, 0, 1));   /* its own */
    CHECK(g.n == 1 && g.r[0].in == 56938 && p.forked && p.own_seen);
    /* its usage without a model said yet: no model, not a guess */
    yc_uparse_init(&p, YC_USRC_CODEX);
    g.n = 0;
    feed(&p, &g, CX_TC("2026-12-04T10:50:01Z", 600, 0, 60, 100, 0, 10));
    CHECK(g.n == 1 && !g.model[0][0] && !g.r[0].model);
}

static void test_omp(void) {
    yc_uparse p;
    got g = { 0 };
    yc_uparse_init(&p, YC_USRC_OMP);
    feed(&p, &g, "{\"type\":\"session\",\"version\":3,\"id\":\"S9\",\"timestamp\":\"2026-12-07T10:05:15.585Z\",\"cwd\":\"/p/three\"}");
    const char *line = "{\"type\":\"message\",\"id\":\"2aa731eb\",\"timestamp\":\"2026-12-07T10:06:12.942Z\",\"message\":{\"role\":\"assistant\","
                       "\"provider\":\"openai-codex\",\"model\":\"gpt-6.2-astra\",\"usage\":{\"input\":12004,\"output\":70,\"cacheRead\":100,\"cacheWrite\":0,"
                       "\"totalTokens\":12174,\"cost\":{\"total\":0.1015}}}}";
    feed(&p, &g, line);
    feed(&p, &g, line);   /* a fork's copy: the same key */
    CHECK(g.n == 2 && g.r[0].key && g.r[0].key == g.r[1].key);
    CHECK(g.r[0].in == 12004 && g.r[0].out == 70 && g.r[0].cache_read == 100 && g.r[0].usd > 0.1 && g.r[0].usd < 0.102);
    CHECK(!strcmp(g.model[0], "gpt-6.2-astra") && !strcmp(g.provider[0], "openai-codex") && !strcmp(g.project[0], "/p/three") && !strcmp(g.session[0], "S9"));
    g.n = 0;
    feed(&p, &g, "{\"type\":\"model_usage\",\"id\":\"54c729ca\",\"timestamp\":\"2026-12-07T10:06:16Z\",\"purpose\":\"title-fork\",\"provider\":\"openai-codex\","
                 "\"model\":\"gpt-6.2-astra\",\"usage\":{\"input\":747,\"output\":38,\"cacheRead\":11904,\"cacheWrite\":0,\"cost\":{\"total\":0.012}}}");
    feed(&p, &g, "{\"type\":\"message\",\"id\":\"x\",\"timestamp\":\"2026-12-07T10:06:16Z\",\"message\":{\"role\":\"toolResult\",\"usage\":{\"input\":5}}}");
    CHECK(g.n == 1 && g.r[0].in == 747 && g.r[0].cache_read == 11904);
    char *saved = yc_uparse_save(&p);
    yc_uparse q;
    CHECK(yc_uparse_load(&q, YC_USRC_OMP, saved) && !strcmp(q.omp_cwd, "/p/three") && !strcmp(q.omp_session, "S9"));
    free(saved);
}

static void test_opencode(void) {
    yc_uparse p;
    got g = { 0 };
    yc_uparse_init(&p, YC_USRC_OPENCODE);
    const char *done = "{\"role\":\"assistant\",\"time\":{\"created\":1769069038563,\"completed\":1769069054776},\"modelID\":\"glm-4.6\",\"providerID\":\"zhipuai-coding-plan\","
                       "\"path\":{\"cwd\":\"/p/four\"},\"cost\":0,\"tokens\":{\"input\":7740,\"output\":1299,\"reasoning\":10,\"cache\":{\"read\":16283,\"write\":5}}}";
    yc_uparse_opencode(&p, "msg_1", "ses_1", done, strlen(done), take, &g);
    CHECK(g.n == 1 && g.r[0].in == 7740 && g.r[0].out == 1309 && g.r[0].cache_read == 16283 && g.r[0].cache_write5 == 5 && g.r[0].usd < 0);
    CHECK(g.r[0].ts == 1769069038 && g.r[0].key && !strcmp(g.model[0], "glm-4.6") && !strcmp(g.provider[0], "zhipuai-coding-plan") && !strcmp(g.project[0], "/p/four") && !strcmp(g.session[0], "ses_1"));
    g.n = 0;
    const char *going = "{\"role\":\"assistant\",\"time\":{\"created\":1769069038563},\"tokens\":{\"input\":1}}";   /* not finished: its tokens not final */
    const char *user = "{\"role\":\"user\",\"time\":{\"created\":1,\"completed\":2},\"tokens\":{\"input\":1}}";
    const char *claude = "{\"role\":\"assistant\",\"providerID\":\"claude-agent\",\"time\":{\"created\":1,\"completed\":2},\"tokens\":{\"input\":1}}";
    yc_uparse_opencode(&p, "m2", "s", going, strlen(going), take, &g);
    yc_uparse_opencode(&p, "m3", "s", user, strlen(user), take, &g);
    yc_uparse_opencode(&p, "m4", "s", claude, strlen(claude), take, &g);
    yc_uparse_opencode(&p, "m5", "s", "{bad", 4, take, &g);
    CHECK(g.n == 0);
    const char *paid = "{\"role\":\"assistant\",\"time\":{\"created\":1769069038563,\"completed\":1},\"cost\":0.25,\"tokens\":{\"input\":1}}";
    yc_uparse_opencode(&p, "m6", "s", paid, strlen(paid), take, &g);
    CHECK(g.n == 1 && g.r[0].usd == 0.25);
}

/* a protobuf writer for the tests: varints and length delimited fields */
typedef struct { unsigned char b[512]; size_t n; } pbw;
static void pw_varint(pbw *w, uint64_t v) { do { unsigned char c = v & 0x7f; v >>= 7; w->b[w->n++] = (unsigned char)(c | (v ? 0x80 : 0)); } while (v); }
static void pw_int(pbw *w, uint32_t field, uint64_t v) { pw_varint(w, (uint64_t)field << 3); pw_varint(w, v); }
static void pw_bytes(pbw *w, uint32_t field, const void *d, size_t n) { pw_varint(w, (uint64_t)field << 3 | 2); pw_varint(w, n); memcpy(w->b + w->n, d, n); w->n += n; }

static void test_agy(void) {
    /* the reader: fields in order, a truncated message stops it */
    pbw m = { { 0 }, 0 };
    pw_int(&m, 1, 300);
    pw_bytes(&m, 2, "abc", 3);
    yc_pb_reader r = yc_pb_of(m.b, m.n);
    yc_pb_field f;
    CHECK(yc_pb_next(&r, &f) && f.number == 1 && f.value == 300 && yc_pb_next(&r, &f) && f.number == 2 && f.len == 3 && !yc_pb_next(&r, &f) && !r.broken);
    r = yc_pb_of(m.b, m.n - 1);
    CHECK(yc_pb_next(&r, &f) && !yc_pb_next(&r, &f) && r.broken);
    /* a generation: usage (2 in, 3 out, 5 cache read, 11 response id), a retry mirroring it (left out) and one of its own,
     * the model's name, its steps 3 and 4 (packed) whose first time dates it */
    pbw use = { { 0 }, 0 }, retry = { { 0 }, 0 }, own = { { 0 }, 0 }, own_r = { { 0 }, 0 }, chat = { { 0 }, 0 }, gen = { { 0 }, 0 };
    pw_int(&use, 2, 8079); pw_int(&use, 3, 406); pw_int(&use, 5, 36379); pw_bytes(&use, 11, "resp-1", 6);
    pw_bytes(&retry, 2, use.b, use.n);
    pw_int(&own, 2, 10); pw_int(&own, 3, 1); pw_bytes(&own, 11, "resp-2", 6);
    pw_bytes(&own_r, 2, own.b, own.n);
    pw_int(&chat, 3, 1532); pw_bytes(&chat, 4, use.b, use.n); pw_bytes(&chat, 17, retry.b, retry.n); pw_bytes(&chat, 17, own_r.b, own_r.n);
    pw_bytes(&chat, 19, "gemini-4-neon", 13);
    unsigned char packed[] = { 3, 4 };
    pw_bytes(&gen, 2, packed, 2);
    pw_bytes(&gen, 1, chat.b, chat.n);
    int64_t steps[8] = { 0, 0, 0, 1795413390, 1795413384, 0, 0, 0 };
    yc_uparse p;
    got g = { 0 };
    yc_uparse_init(&p, YC_USRC_AGY);
    yc_uparse_agy(&p, gen.b, gen.n, "conv-1", 2, steps, 8, 1795000000, take, &g);
    CHECK(g.n == 2 && g.r[0].in == 8079 && g.r[0].out == 406 && g.r[0].cache_read == 36379 && g.r[0].ts == 1795413384);
    CHECK(!strcmp(g.model[0], "gemini-4-neon") && !strcmp(g.session[0], "conv-1") && g.r[1].in == 10 && g.r[0].key && g.r[1].key && g.r[0].key != g.r[1].key);
    /* a step carrying the same request: the same key (counted once); its time from its field 1 */
    pbw tsm = { { 0 }, 0 }, step = { { 0 }, 0 };
    pw_int(&tsm, 1, 1795413384);
    pw_bytes(&step, 1, tsm.b, tsm.n);
    pw_bytes(&step, 9, use.b, use.n);
    CHECK(yc_uparse_agy_step_time(step.b, step.n) == 1795413384);
    g.n = 0;
    yc_uparse_agy_step(&p, step.b, step.n, "conv-1", 1, 0, take, &g);
    CHECK(g.n == 1 && g.r[0].in == 8079 && g.r[0].key);
    got g2 = { 0 };
    yc_uparse_agy(&p, gen.b, gen.n, "conv-1", 2, steps, 8, 0, take, &g2);
    CHECK(g2.n == 2 && g2.r[0].key == g.r[0].key);
    /* no time anywhere: not counted; not a message: nothing */
    g.n = 0;
    unsigned long refused = p.refused;
    yc_uparse_agy(&p, gen.b, gen.n, "conv-1", 2, NULL, 0, 0, take, &g);
    yc_uparse_agy(&p, (const unsigned char *)"\xff\xff", 2, "c", 0, NULL, 0, 1, take, &g);
    CHECK(g.n == 0 && p.refused == refused + 1);
}

static void test_prices(void) {
    const char *json = "{\"anthropic\":{\"id\":\"anthropic\",\"models\":{"
                       "\"claude-opus-5-5\":{\"id\":\"claude-opus-5-5\",\"cost\":{\"input\":5,\"output\":25,\"cache_read\":0.5,\"cache_write\":6.25}}}},"
                       "\"openai\":{\"id\":\"openai\",\"models\":{"
                       "\"gpt-6-sol\":{\"id\":\"gpt-6-sol\",\"cost\":{\"input\":2,\"output\":10,\"cache_read\":0.2,"
                       "\"tiers\":[{\"input\":4,\"output\":15,\"tier\":{\"type\":\"context\",\"size\":272000}}]}},"
                       "\"gpt-old\":{\"id\":\"gpt-old\",\"cost\":{\"input\":1,\"output\":2,\"context_over_200k\":{\"input\":3}}}}},"
                       "\"relay\":{\"id\":\"relay\",\"models\":{\"glm-4.6\":{\"id\":\"glm-4.6\",\"cost\":{\"input\":0.6,\"output\":2.2}},"
                       "\"free\":{\"id\":\"free\"}}}}";
    yc_meta *m = yc_meta_parse(json, strlen(json));
    CHECK(m != NULL);
    if (!m) return;
    const yc_meta_model *x = yc_meta_priced(m, NULL, "claude-opus-5-5");   /* by its maker */
    CHECK(x && x->cost.in == 5 && x->cost.cache_write == 6.25f);
    x = yc_meta_priced(m, "openai", "gpt-6-sol");
    CHECK(x && x->ntiers == 1 && x->tiers[0].above == 272000);
    if (x) {
        yc_meta_rates r = yc_meta_rates_at(x, 1000);
        CHECK(r.in == 2 && r.out == 10 && r.cache_read == 0.2f && r.cache_write < 0);
        r = yc_meta_rates_at(x, 300000);
        CHECK(r.in == 4 && r.out == 15 && r.cache_read == 0.2f);   /* a price the tier leaves out stays */
    }
    x = yc_meta_priced(m, NULL, "gpt-old");
    CHECK(x && x->ntiers == 1 && x->tiers[0].above == 200000 && yc_meta_rates_at(x, 250000).in == 3);
    CHECK(yc_meta_priced(m, "nobody", "glm-4.6") != NULL);   /* anyone's with that id */
    CHECK(yc_meta_priced(m, NULL, "free") == NULL);          /* no price told */
    CHECK(yc_meta_priced(m, NULL, "unknown-model") == NULL && yc_meta_priced(m, NULL, NULL) == NULL);
    yc_meta_free(m);
}

static yc_urec rec(int64_t ts, int64_t in, int64_t out, int64_t cr, const char *model, uint64_t key, const char *session, const char *project) {
    yc_urec r = { 0 };
    r.ts = ts, r.in = in, r.out = out, r.cache_read = cr, r.usd = -1, r.key = key;
    r.model = model, r.session = session, r.project = project;
    return r;
}

static yyjson_doc *query(const char *db, const char *spec, int64_t now, bool heat) {
    size_t n = 0;
    char *err = NULL;
    const char *extra = "{\"state\":0,\"projects\":[[\"/p/one\",\"One\"]],\"profiles\":[[\"claude-2\",\"Work account\"]]}";
    char *s = heat ? yc_usage_heat(db, spec, extra, now, &n, &err) : yc_usage_query(db, spec, extra, now, &n, &err);
    yyjson_doc *d = s ? yyjson_read(s, n, 0) : NULL;
    free(s);
    free(err);
    return d;
}

static int64_t num(yyjson_val *o, const char *path) {   /* "totals/in" */
    char buf[64];
    yc_snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf, *e; p; p = e) {
        e = strchr(p, '/');
        if (e) *e++ = 0;
        o = yyjson_obj_get(o, p);
    }
    return yyjson_is_real(o) ? (int64_t)(yyjson_get_real(o) * 1000 + 0.5) : yyjson_get_sint(o);
}

/* the index's database and its queries (udb.c, uquery.c): a batch summed by the hour, the ledger's duplicates, the
 * prices, the local days, the groups and the filters */
static void test_index(void) {
    char dir[512];
    if (!unit_tmpdir(dir, sizeof dir, "usage")) { CHECK(0); return; }
    char *db = yc_usage_db_path(dir);
    const char *tz = getenv("TZ");
    char *keep = tz ? strdup(tz) : NULL;
    unit_setenv("TZ", "CST-8");   /* local days at +8, no summer time (POSIX form: the Windows CRT reads no IANA names) */
    unit_tzset();
    const char *json = "{\"anthropic\":{\"id\":\"anthropic\",\"models\":{\"claude-opus-5-5\":{\"id\":\"claude-opus-5-5\",\"cost\":{\"input\":5,\"output\":25,\"cache_read\":0.5}}}}}";
    yc_meta *m = yc_meta_parse(json, strlen(json));
    yc_udb *u = yc_udb_open(db, true, NULL);
    CHECK(u != NULL);
    if (!u || !m) { free(db); yc_meta_free(m); return; }
    /* 2026-12-07 15:30 +08 (07:30 UTC) and 2026-12-08 01:00 +08 (12-07 17:00 UTC): two local days, one UTC day */
    int64_t t1 = 1796628600, t2 = 1796662800;
    yc_ubatch *b = yc_ubatch_begin(u, m, "s-work\tclaude-2\tAnthropic\n");
    yc_urec r = rec(t1, 1000000, 100000, 2000000, "claude-opus-5-5", 11, "s-work", "/p/one");
    yc_ubatch_add(b, YC_USRC_CLAUDE, &r);
    yc_ubatch_add(b, YC_USRC_CLAUDE, &r);   /* the same request again (another content block, a copied session): once */
    r = rec(t2, 10, 20, 0, "gpt-6-sol", 12, NULL, "/p/two");   /* no price known */
    yc_ubatch_add(b, YC_USRC_CODEX, &r);
    r = rec(t2, 1, 1, 0, "claude-opus-5-5", 13, NULL, NULL);
    r.key_msg = 99;
    yc_ubatch_add(b, YC_USRC_CLAUDE, &r);
    r = rec(t2, 7, 7, 0, "claude-opus-5-5", 14, NULL, NULL);   /* a sub-agent's replay of message 99: left out */
    r.key_msg = 99;
    r.sidechain = true;
    yc_ubatch_add(b, YC_USRC_CLAUDE, &r);
    yc_ubatch_stats bs;
    yc_ubatch_stats_get(b, &bs);
    CHECK(bs.records == 3 && bs.duplicates == 1 && bs.replays == 1 && bs.priced == 2 && bs.unpriced == 1);
    CHECK(yc_ubatch_commit(b, NULL));
    /* a second batch: the ledger remembers across them */
    b = yc_ubatch_begin(u, m, NULL);
    r = rec(t1, 1000000, 100000, 2000000, "claude-opus-5-5", 11, "s-work", "/p/one");
    yc_ubatch_add(b, YC_USRC_CLAUDE, &r);
    yc_ubatch_stats_get(b, &bs);
    CHECK(bs.records == 0 && bs.duplicates == 1);
    CHECK(yc_ubatch_commit(b, NULL));
    yc_udb_close(u);
    int64_t now = 1796700000;   /* 2026-12-08 11:20 +08 */
    yyjson_doc *d = query(db, "range=week;group=model", now, false);
    yyjson_val *o = yyjson_doc_get_root(d);
    CHECK(num(o, "totals/in") == 1000011 && num(o, "totals/out") == 100021 && num(o, "totals/cr") == 2000000 && num(o, "totals/req") == 3);
    /* 1M x $5 + 0.1M x $25 + 2M x $0.5 = $8.5 (+ the small one); the gpt request has no price: cost_n 2 */
    CHECK(num(o, "totals/cost") >= 8500 && num(o, "totals/cost") <= 8501 && num(o, "totals/cost_n") == 2);
    CHECK(num(o, "totals/hit") == 667);   /* 2M / (1M + 2M + 11), in thousandths */
    yyjson_val *rank = yyjson_obj_get(o, "rank");
    CHECK(yyjson_arr_size(rank) == 2 && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(rank, 0), "key")), "claude-opus-5-5"));
    CHECK(yyjson_arr_size(yyjson_obj_get(o, "series")) == 7 && !strcmp(yyjson_get_str(yyjson_obj_get(o, "bucket")), "day"));
    yyjson_doc_free(d);
    /* by source: each source's name (the group's own column, not another's) */
    d = query(db, "range=week;group=src", now, false);
    rank = yyjson_obj_get(yyjson_doc_get_root(d), "rank");
    CHECK(yyjson_arr_size(rank) == 2 && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(rank, 0), "key")), "claude")
          && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(rank, 1), "key")), "codex"));
    yyjson_doc_free(d);
    d = query(db, "range=week;group=project", now, false);
    rank = yyjson_obj_get(yyjson_doc_get_root(d), "rank");
    CHECK(yyjson_arr_size(rank) == 3 && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(rank, 0), "name")), "One"));
    yyjson_doc_free(d);
    /* by profile and project: the names the extra gives */
    d = query(db, "range=week;group=profile", now, false);
    rank = yyjson_obj_get(yyjson_doc_get_root(d), "rank");
    bool named = false;
    for (size_t i = 0; i < yyjson_arr_size(rank); i++) named |= !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(rank, i), "name")), "Work account");
    CHECK(named);
    yyjson_doc_free(d);
    /* a filter: only Codex's; a name nobody has: nothing */
    d = query(db, "range=week;f.src=codex", now, false);
    CHECK(num(yyjson_doc_get_root(d), "totals/in") == 10);
    yyjson_doc_free(d);
    d = query(db, "range=week;f.model=nobody", now, false);
    CHECK(num(yyjson_doc_get_root(d), "totals/req") == 0);
    yyjson_doc_free(d);
    /* today alone (local 12-08): only the 01:00 ones; by hour */
    d = query(db, "range=day", now, false);
    o = yyjson_doc_get_root(d);
    CHECK(num(o, "totals/req") == 2 && yyjson_arr_size(yyjson_obj_get(o, "series")) == 24);
    CHECK(num(o, "prev/req") == 1);   /* yesterday's */
    yyjson_doc_free(d);
    /* the heat map: the local days, the last one today */
    d = query(db, "metric=tokens;days=7", now, true);
    o = yyjson_doc_get_root(d);
    yyjson_val *days = yyjson_obj_get(o, "days");
    CHECK(yyjson_arr_size(days) == 7 && yyjson_get_sint(yyjson_arr_get(days, 6)) == 10 + 20 + 1 + 1 && yyjson_get_sint(yyjson_arr_get(days, 5)) == 3100000);
    yyjson_doc_free(d);
    /* no database yet: an empty answer, not an error */
    char *none = yc_printf("%s/none.db", dir);
    d = query(none, "range=year", now, false);
    CHECK(d && num(yyjson_doc_get_root(d), "totals/req") == 0);
    yyjson_doc_free(d);
    free(none);
    if (keep) { unit_setenv("TZ", keep); free(keep); } else unit_unsetenv("TZ");
    unit_tzset();
    yc_meta_free(m);
    free(db);
    unit_rmtree(dir);
}

void test_usage(void) {
    test_time();
    test_claude();
    test_codex();
    test_omp();
    test_opencode();
    test_agy();
    test_prices();
    test_index();
}
