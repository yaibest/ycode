/* The Feishu channel and getting its app by scanning (core/bot/ch_feishu.c, ch_feishu_sign.c): inputs in, actions out, no network. */
#include "unit.h"
#include "core/bot/ch_feishu.h"
#include "base/pb.h"
#include <stdlib.h>
#include <string.h>

static const yc_ch_action *find(const yc_ch_out *o, int kind, int nth) {
    for (int i = 0; i < o->n; i++) if (o->a[i].kind == kind && nth-- == 0) return &o->a[i];
    return NULL;
}
static int count(const yc_ch_out *o, int kind) { int n = 0; for (int i = 0; i < o->n; i++) n += o->a[i].kind == kind; return n; }
#define CHECK_STR(a, b) CHECK((a) && !strcmp(a, b))
static bool has(const char *s, const char *part) { return s && strstr(s, part); }

static void give(const yc_channel_kind *k, void *st, yc_ch_out *o, yc_ch_input in) {
    yc_ch_out_free(o);
    if (!in.now) in.now = 1000;
    if (k) k->input(st, &in, o); else yc_ch_feishu_signup.input(st, &in, o);
}
static void done(const yc_channel_kind *k, void *st, yc_ch_out *o, int64_t id, int status, const char *body) {
    give(k, st, o, (yc_ch_input){ .kind = YC_CHI_HTTP_DONE, .id = id, .status = status, .body = body, .nbody = body ? strlen(body) : 0 });
}

static void header(yb_buf *b, const char *k, const char *v) {
    yb_buf h = { 0 };
    yb_pb_put_bytes(&h, 1, k, strlen(k));
    yb_pb_put_bytes(&h, 2, v, strlen(v));
    yb_pb_put_bytes(b, 5, h.p, h.len);
    yb_buf_free(&h);
}
static void frame(void *st, yc_ch_out *o, int64_t now, int method, const char *type, const char *id, int sum, int seq, const char *p, size_t n) {
    yb_buf b = { 0 };
    char num[16];
    yb_pb_put_varint(&b, 1, 9);
    yb_pb_put_varint(&b, 2, 1ull << 40);
    yb_pb_put_varint(&b, 3, 77);
    yb_pb_put_varint(&b, 4, (uint64_t)method);
    header(&b, "type", type);
    header(&b, "message_id", id);
    yb_snprintf(num, sizeof num, "%d", sum); header(&b, "sum", num);
    yb_snprintf(num, sizeof num, "%d", seq); header(&b, "seq", num);
    yb_pb_put_bytes(&b, 8, p, n);
    yb_pb_put_bytes(&b, 9, "log-new", 7);
    give(&yc_ch_feishu, st, o, (yc_ch_input){ .kind = YC_CHI_WS_MESSAGE, .now = now, .body = b.p, .nbody = b.len });
    yb_buf_free(&b);
}
static bool acked(const yc_ch_out *o) {   /* one frame back: numbered as it came, the code 200, its headers and one more */
    const yc_ch_action *a = find(o, YC_CHA_WS_SEND, 0);
    uint64_t seq = 0, log = 0;
    const unsigned char *p = NULL;
    size_t n = 0;
    if (!a || count(o, YC_CHA_WS_SEND) != 1 || !yb_pb_varint(a->body, a->nbody, 1, &seq) || !yb_pb_varint(a->body, a->nbody, 2, &log) || !yb_pb_bytes(a->body, a->nbody, 8, &p, &n)) return false;
    int headers = 0;
    yb_pb_reader r = yb_pb_of(a->body, a->nbody);
    for (yb_pb_field f; yb_pb_next(&r, &f);) headers += f.number == 5;
    return !r.broken && seq == 9 && log == 1ull << 40 && headers == 5 && n > 11 && !memcmp(p, "{\"code\":200,", 12);
}

#define EVENT(message) "{\"schema\":\"2.0\",\"header\":{\"event_id\":\"e1\",\"event_type\":\"im.message.receive_v1\"},\"event\":{\"sender\":{\"sender_id\":{\"open_id\":\"ou_owner\"},\"sender_type\":\"user\"},\"message\":{" message "}}}"
static const char PRIVATE[] = EVENT("\"message_id\":\"om_1\",\"create_time\":\"5000\",\"chat_id\":\"oc_p\",\"chat_type\":\"p2p\",\"message_type\":\"text\",\"parent_id\":\"om_0\",\"content\":\"{\\\"text\\\":\\\"hello \xe4\xbd\xa0\\\"}\"");
static const char GROUP[] = EVENT("\"message_id\":\"om_2\",\"create_time\":\"6000\",\"chat_id\":\"oc_g\",\"chat_type\":\"group\",\"message_type\":\"text\",\"content\":\"{\\\"text\\\":\\\"@_user_1 ask @_user_10 and @_user_3 a@b\\\"}\","
    "\"mentions\":[{\"key\":\"@_user_1\",\"id\":{\"open_id\":\"ou_bot\"},\"name\":\"Bot\"},{\"key\":\"@_user_10\",\"id\":{\"open_id\":\"ou_x\"},\"name\":\"Ann\"}]");
static const char POST[] = EVENT("\"message_id\":\"om_3\",\"chat_id\":\"oc_g\",\"chat_type\":\"group\",\"message_type\":\"post\",\"content\":\"{\\\"title\\\":\\\"T\\\",\\\"content\\\":[[{\\\"tag\\\":\\\"text\\\",\\\"text\\\":\\\"one \\\"},{\\\"tag\\\":\\\"a\\\",\\\"text\\\":\\\"link\\\",\\\"href\\\":\\\"https://x.y\\\"}],[{\\\"tag\\\":\\\"at\\\",\\\"user_id\\\":\\\"@_user_1\\\"},{\\\"tag\\\":\\\"text\\\",\\\"text\\\":\\\"two\\\"}]]}\","
    "\"mentions\":[{\"key\":\"@_user_1\",\"id\":{\"open_id\":\"ou_y\"},\"name\":\"Bo\"}]");

static void *started(yc_ch_out *o) {   /* as far as connected */
    void *st = yc_ch_feishu.open();
    give(&yc_ch_feishu, st, o, (yc_ch_input){ .kind = YC_CHI_START, .config = "app_id=cli_1\nlark=0\n" });
    done(&yc_ch_feishu, st, o, 1, 200, "{\"code\":0,\"tenant_access_token\":\"t-1\",\"expire\":7200}");
    done(&yc_ch_feishu, st, o, 2, 200, "{\"code\":0,\"bot\":{\"open_id\":\"ou_bot\"}}");
    done(&yc_ch_feishu, st, o, 3, 200, "{\"code\":0,\"data\":{\"URL\":\"wss://ws.x/ws?a=1&service_id=77\",\"ClientConfig\":{\"PingInterval\":90}}}");
    give(&yc_ch_feishu, st, o, (yc_ch_input){ .kind = YC_CHI_WS_OPEN });
    return st;
}

static void starting(void) {
    void *st = yc_ch_feishu.open();
    yc_ch_out o = { 0 };
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_START, .config = "app_id=cli_1\nlark=1\n" });
    const yc_ch_action *h = find(&o, YC_CHA_HTTP, 0);
    CHECK(find(&o, YC_CHA_STATE, 0) && find(&o, YC_CHA_STATE, 0)->state == YC_CH_CONNECTING);
    CHECK(h && !strcmp(h->url, "https://open.larksuite.com/open-apis/auth/v3/tenant_access_token/internal"));
    CHECK(h && h->body_secret && has(h->body, "\"{secret:app_secret}\"") && has(h->body, "\"cli_1\"") && !h->auth);
    done(&yc_ch_feishu, st, &o, 1, 200, "{\"code\":0,\"tenant_access_token\":\"t-1\",\"expire\":7200}");
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && has(h->url, "/open-apis/bot/v3/info") && h->auth && !strcmp(h->auth, "Bearer t-1") && !h->body_secret);
    CHECK(find(&o, YC_CHA_TIMER, 0) && find(&o, YC_CHA_TIMER, 0)->id == 1 && find(&o, YC_CHA_TIMER, 0)->ms == 6900 * 1000);
    done(&yc_ch_feishu, st, &o, 2, 200, "{\"code\":0,\"bot\":{\"open_id\":\"ou_bot\"}}");
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && has(h->url, "/callback/ws/endpoint") && h->body_secret && has(h->body, "\"AppSecret\"") && !h->auth);
    done(&yc_ch_feishu, st, &o, 3, 200, "{\"code\":0,\"data\":{\"URL\":\"wss://ws.x/ws?a=1&service_id=77\",\"ClientConfig\":{\"PingInterval\":90}}}");
    h = find(&o, YC_CHA_WS_OPEN, 0);
    CHECK(h && !strcmp(h->url, "wss://ws.x/ws?a=1&service_id=77") && h->idle_ms == 185000);
    CHECK(!find(&o, YC_CHA_STATE, 0));   /* (not before it is open) */
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_WS_OPEN });
    CHECK(find(&o, YC_CHA_STATE, 0) && find(&o, YC_CHA_STATE, 0)->state == YC_CH_CONNECTED);
    h = find(&o, YC_CHA_WS_SEND, 0);
    uint64_t service = 0, method = 9;
    CHECK(h && yb_pb_varint(h->body, h->nbody, 3, &service) && yb_pb_varint(h->body, h->nbody, 4, &method) && service == 77 && method == 0);
    /* pings on; one that comes late by minutes: the computer slept */
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_TIMER, .id = 0, .now = 1090 });
    CHECK(count(&o, YC_CHA_WS_SEND) == 1 && find(&o, YC_CHA_TIMER, 0) && find(&o, YC_CHA_TIMER, 0)->ms == 90000);
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_TIMER, .id = 0, .now = 1090 + 400 });
    CHECK(find(&o, YC_CHA_STATE, 0) && find(&o, YC_CHA_STATE, 0)->state == YC_CH_ERROR && !find(&o, YC_CHA_WS_SEND, 0));
    /* what stops it */
    static const struct { int64_t id; int status; const char *body; int state; const char *why; } BAD[] = {
        { 1, 200, "{\"code\":10014,\"msg\":\"app secret invalid\"}", YC_CH_BAD_CREDENTIALS, "app secret invalid (10014)" },
        { 1, 500, "oops", YC_CH_ERROR, "HTTP 500" },
        { 1, 200, "{\"code\":0,\"tenant_access_token\":\"a\\r\\nX: y\"}", YC_CH_ERROR, "no token" },
        { 2, 200, "{\"code\":0,\"bot\":{}}", YC_CH_ERROR, "no bot" },
        { 3, 200, "{\"code\":1000040346,\"msg\":\"\"}", YC_CH_ERROR, "1000040346" },
        { 3, 200, "{\"code\":0,\"data\":{\"URL\":\"ws://plain/\"}}", YC_CH_ERROR, "no address" },
        { 3, 0, NULL, YC_CH_ERROR, "no answer" },
    };
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_START, .config = "app_id=cli_1\n" });
        if (BAD[i].id > 1) done(&yc_ch_feishu, st, &o, 1, 200, "{\"code\":0,\"tenant_access_token\":\"t\",\"expire\":7200}");
        done(&yc_ch_feishu, st, &o, BAD[i].id, BAD[i].status, BAD[i].body);
        const yc_ch_action *s = find(&o, YC_CHA_STATE, 0);
        CHECK(s && s->state == BAD[i].state && has(s->why, BAD[i].why));
    }
    yc_ch_out_free(&o);
    yc_ch_feishu.close(st);
}

static void messages(void) {
    yc_ch_out o = { 0 };
    void *st = started(&o);
    frame(st, &o, 1000, 1, "event", "f1", 1, 0, PRIVATE, sizeof PRIVATE - 1);
    const yc_ch_event *e = find(&o, YC_CHA_EVENT, 0) ? &find(&o, YC_CHA_EVENT, 0)->ev : NULL;
    CHECK(e && acked(&o));
    if (e) {
        CHECK_STR(e->key, "fs:om_1"); CHECK_STR(e->text, "hello \xe4\xbd\xa0"); CHECK_STR(e->from_id, "ou_owner");
        CHECK_STR(e->reply_to, "u:ou_owner"); CHECK_STR(e->ref, "m:om_1"); CHECK_STR(e->quotes, "om_0");
        CHECK(e->place_kind == YC_CH_PRIVATE && !e->from_bot && e->at == 5 && !e->cut);
    }
    /* in a group: named, itself taken out, another by name, what is no mention left */
    frame(st, &o, 1000, 1, "event", "f2", 1, 0, GROUP, sizeof GROUP - 1);
    e = find(&o, YC_CHA_EVENT, 0) ? &find(&o, YC_CHA_EVENT, 0)->ev : NULL;
    CHECK(e && e->mentions_me && e->place_kind == YC_CH_GROUP);
    if (e) CHECK_STR(e->text, "ask @Ann and @_user_3 a@b");
    frame(st, &o, 1000, 1, "event", "f3", 1, 0, POST, sizeof POST - 1);
    e = find(&o, YC_CHA_EVENT, 0) ? &find(&o, YC_CHA_EVENT, 0)->ev : NULL;
    CHECK(e && !e->mentions_me);
    if (e) CHECK_STR(e->text, "T\none link (https://x.y)\n@Botwo");
    /* in pieces, the last first; a piece again; pieces too late are begun anew */
    size_t n = sizeof PRIVATE - 1;
    frame(st, &o, 1000, 1, "event", "p", 3, 2, PRIVATE + 200, n - 200);
    CHECK(o.n == 0);
    frame(st, &o, 1000, 1, "event", "p", 3, 2, PRIVATE + 200, n - 200);
    frame(st, &o, 1001, 1, "event", "p", 3, 0, PRIVATE, 100);
    CHECK(o.n == 0);
    frame(st, &o, 1002, 1, "event", "p", 3, 1, PRIVATE + 100, 100);
    CHECK(count(&o, YC_CHA_EVENT) == 1 && acked(&o) && !strcmp(find(&o, YC_CHA_EVENT, 0)->ev.key, "fs:om_1"));
    frame(st, &o, 1010, 1, "event", "q", 2, 0, PRIVATE, 100);
    frame(st, &o, 1020, 1, "event", "q", 2, 1, PRIVATE + 100, n - 100);
    CHECK(o.n == 0);
    frame(st, &o, 1020, 1, "event", "r", 1000, 1, PRIVATE, n);
    CHECK(o.n == 0);
    /* another event, one that is no JSON: got, nothing said of it; a pong's time between pings only shorter */
    frame(st, &o, 1020, 1, "event", "s", 1, 0, "{\"header\":{\"event_type\":\"x\"}}", 29);
    CHECK(o.n == 1 && acked(&o));
    frame(st, &o, 1020, 1, "event", "s", 1, 0, "\xff{", 2);
    CHECK(o.n == 1 && acked(&o));
    frame(st, &o, 1020, 0, "pong", "", 0, 0, "{\"PingInterval\":30}", 19);
    CHECK(o.n == 1 && find(&o, YC_CHA_TIMER, 0) && find(&o, YC_CHA_TIMER, 0)->ms == 30000);
    frame(st, &o, 1020, 0, "pong", "", 0, 0, "{\"PingInterval\":300}", 20);
    CHECK(o.n == 0);
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_WS_CLOSED, .why = "gone" });
    CHECK(find(&o, YC_CHA_STATE, 0) && find(&o, YC_CHA_STATE, 0)->state == YC_CH_ERROR);
    yc_ch_out_free(&o);
    yc_ch_feishu.close(st);
}

static void sending(void) {
    yc_ch_out o = { 0 };
    void *st = started(&o);
    static const char *const OPTS[] = { "Allow", "Deny" };
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_SEND_REPLY, .id = 5, .ref = "m:om_1", .text = "hi <at user_id=\"all\"></at> \"q\" {secret:app_secret}" });
    const yc_ch_action *h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && has(h->url, "/im/v1/messages/om_1/reply") && !strcmp(h->auth, "Bearer t-1") && !h->body_secret && !has(h->body, "<at") && has(h->body, "{secret:app_secret}"));
    char *first = h ? yb_strdup(h->body) : NULL;
    int64_t id = h ? h->id : 0;
    /* what became of it */
    static const struct { int status; const char *body; int sent; bool renews; } BACK[] = {
        { 200, "{\"code\":0,\"data\":{\"message_id\":\"om_9\"}}", YC_CH_SENT_OK, false },
        { 400, "{\"code\":230020,\"msg\":\"too many\"}", YC_CH_SENT_AGAIN, false },
        { 502, "bad", YC_CH_SENT_AGAIN, false },
        { 0, NULL, YC_CH_SENT_AGAIN, false },
        { 400, "{\"code\":230011,\"msg\":\"withdrawn\"}", YC_CH_SENT_NEVER, false },
        { 400, "{\"code\":99991663,\"msg\":\"token\"}", YC_CH_SENT_AGAIN, true },
        { 400, "{\"code\":99991663,\"msg\":\"token\"}", YC_CH_SENT_AGAIN, false },   /* (asked for already) */
    };
    for (size_t i = 0; i < sizeof BACK / sizeof BACK[0]; i++) {
        done(&yc_ch_feishu, st, &o, id, BACK[i].status, BACK[i].body);
        const yc_ch_action *s = find(&o, YC_CHA_SENT, 0);
        CHECK(s && s->id == 5 && s->sent == BACK[i].sent && (find(&o, YC_CHA_HTTP, 0) != NULL) == BACK[i].renews);
        if (!i) CHECK(s && s->msg && !strcmp(s->msg, "om_9"));
    }
    done(&yc_ch_feishu, st, &o, 4, 200, "{\"code\":0,\"tenant_access_token\":\"t-2\",\"expire\":7200}");
    CHECK(!find(&o, YC_CHA_STATE, 0));
    /* again: the same request but for its token; another's: not the same uuid */
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_SEND_REPLY, .id = 5, .ref = "m:om_1", .text = "hi <at user_id=\"all\"></at> \"q\" {secret:app_secret}" });
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && first && !strcmp(h->body, first) && !strcmp(h->auth, "Bearer t-2"));
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_SEND_PROMPT, .id = 5, .ref = "u:ou_owner", .text = "Which?", .options = OPTS, .noptions = 2 });
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && has(h->url, "receive_id_type=open_id") && has(h->body, "\"receive_id\":\"ou_owner\"") && has(h->body, "\"interactive\"") && has(h->body, "\\\"content\\\":\\\"Deny\\\"") && has(h->body, "{\\\"q\\\":\\\"5\\\",\\\"n\\\":1}"));
    const char *ua = strstr(first ? first : "", "yc-5-"), *ub = h ? strstr(h->body, "yc-5-") : NULL;
    CHECK(ua && ub && strncmp(ua, ub, 21));
    static const char *const REFS[] = { "", "x:1", "m:", "m:a/../b", "u:a b", NULL };
    for (size_t i = 0; i < sizeof REFS / sizeof REFS[0]; i++) {
        give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_SEND_REPLY, .id = 7, .ref = REFS[i], .text = "x" });
        CHECK(!find(&o, YC_CHA_HTTP, 0) && find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->sent == YC_CH_SENT_NEVER);
    }
    char *p = yc_ch_feishu.person_ref("ou_1"), *q = yc_ch_feishu.person_ref("a/b");
    CHECK(p && !strcmp(p, "u:ou_1") && !q);
    free(p); free(q); free(first);
    yc_ch_out_free(&o);
    yc_ch_feishu.close(st);
}

/* Markdown as a card has it; an answer too long for one, one refused: as text */
static void cards(void) {
    static const struct { const char *in, *out; } M[] = {
        { "a <at id=all></at> b", "a &#60;at id=all>&#60;/at> b" },
        { "`<at id=all>` <div>", "`<\xe2\x80\x8b" "at id=all>` &#60;div>" },   /* (not "<at" in any words: put after the "<") */
        { "see <https://x.y> ![p](k)", "see <https://x.y> [p](k)" },
        { "\\<at id=all> \\*", "&#60;at id=all> \\*" },
        { "```c\n<at x> ![a](b) <b>\n```\n<b>", "```c\n<\xe2\x80\x8b" "at x> ![a](b) <b>\n```\n&#60;b>" },
        { "~~~\n```\n<b>\n~~~~\n<b>", "~~~\n```\n<b>\n~~~~\n&#60;b>" },
        { "``a ` <b>`` <b>", "``a ` <b>`` &#60;b>" },
        { "`open <b>", "`open &#60;b>" },
        { "", "" },
    };
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) {
        char *g = yc_feishu_markdown(M[i].in);
        CHECK_STR(g, M[i].out);
        if (strcmp(g, M[i].out)) printf("  %s\n", g);
        free(g);
    }
    CHECK(yc_feishu_is_markdown("a **b**") && yc_feishu_is_markdown("x\n- y") && yc_feishu_is_markdown("## t") && yc_feishu_is_markdown("1. x") && yc_feishu_is_markdown("[a](b)"));
    CHECK(!yc_feishu_is_markdown("Done. 3 of 4 - fine #1\nok") && !yc_feishu_is_markdown(""));
    yc_ch_out o = { 0 };
    void *st = started(&o);
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_SEND_REPLY, .id = 5, .ref = "m:om_1", .text = "**hi** <at id=all>" });
    const yc_ch_action *h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && has(h->body, "\"interactive\"") && has(h->body, "markdown") && !has(h->body, "<at"));
    done(&yc_ch_feishu, st, &o, h ? h->id : 0, 400, "{\"code\":230099,\"msg\":\"Failed to create card content\"}");
    CHECK(o.n == 1 && o.a[0].sent == YC_CH_SENT_PLAIN && o.a[0].id == 5);
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_SEND_REPLY, .id = 5, .ref = "m:om_1", .text = "**hi**" });
    CHECK(find(&o, YC_CHA_HTTP, 0) && has(find(&o, YC_CHA_HTTP, 0)->body, "\"text\""));
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_SEND_REPLY, .id = 6, .ref = "m:om_1", .text = "**hi**" });
    CHECK(find(&o, YC_CHA_HTTP, 0) && has(find(&o, YC_CHA_HTTP, 0)->body, "\"interactive\""));
    char *big = malloc(20001);
    memset(big, '\n', 20000); big[20000] = 0; memcpy(big, "**a**", 5);   /* (each a line's end: twice as long and more, written) */
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_SEND_REPLY, .id = 7, .ref = "m:om_1", .text = big });
    CHECK(o.n == 1 && has(o.a[0].body, "\"msg_type\":\"text\""));
    free(big);
    /* a button pressed: the answer, and the frame back says so there; what is not one of ours: only got */
    static const char PRESS[] = "{\"header\":{\"event_type\":\"card.action.trigger\"},\"event\":{\"operator\":{\"open_id\":\"ou_p\"},\"action\":{\"value\":{\"q\":\"2199023255557\",\"n\":1}}}}";
    static const char ODD[] = "{\"header\":{\"event_type\":\"card.action.trigger\"},\"event\":{\"operator\":{\"open_id\":\"ou_p\"},\"action\":{\"value\":{\"q\":\"-5\",\"n\":\"1\"}}}}";
    frame(st, &o, 1000, 1, "event", "c1", 1, 0, PRESS, sizeof PRESS - 1);
    const yc_ch_action *a = find(&o, YC_CHA_ANSWER, 0);
    CHECK(o.n == 2 && a && a->id == 2199023255557LL && a->choice == 1 && !strcmp(a->from_id, "ou_p") && !strcmp(a->reply_to, "u:ou_p") && acked(&o));
    const unsigned char *p = NULL;
    size_t n = 0;
    CHECK(find(&o, YC_CHA_WS_SEND, 0) && yb_pb_bytes(find(&o, YC_CHA_WS_SEND, 0)->body, find(&o, YC_CHA_WS_SEND, 0)->nbody, 8, &p, &n) && n > 60 && !memcmp(p, "{\"code\":200,\"headers\":null,\"data\":\"eyJ0b2FzdCI6", 47));
    frame(st, &o, 1000, 1, "event", "c2", 1, 0, ODD, sizeof ODD - 1);
    CHECK(o.n == 1 && acked(&o));
    yc_ch_out_free(&o);
    yc_ch_feishu.close(st);
}

static void files(void) {
    yc_ch_out o = { 0 };
    void *st = started(&o);
    static const char FILE_IN[] = EVENT("\"message_id\":\"om_4\",\"chat_id\":\"oc_p\",\"chat_type\":\"p2p\",\"message_type\":\"file\",\"content\":\"{\\\"file_key\\\":\\\"file_v3_1\\\",\\\"file_name\\\":\\\"a b.pdf\\\"}\"");
    static const char POST_IN[] = EVENT("\"message_id\":\"om_5\",\"chat_id\":\"oc_p\",\"chat_type\":\"p2p\",\"message_type\":\"post\",\"content\":\"{\\\"content\\\":[[{\\\"tag\\\":\\\"text\\\",\\\"text\\\":\\\"look\\\"}],[{\\\"tag\\\":\\\"img\\\",\\\"image_key\\\":\\\"img_v2_12345678-abcd\\\"},{\\\"tag\\\":\\\"img\\\",\\\"image_key\\\":\\\"../x\\\"}]]}\"");
    frame(st, &o, 1000, 1, "event", "f", 1, 0, FILE_IN, sizeof FILE_IN - 1);
    const yc_ch_event *e = find(&o, YC_CHA_EVENT, 0) ? &find(&o, YC_CHA_EVENT, 0)->ev : NULL;
    CHECK(e && e->nfiles == 1 && !strcmp(e->file[0].name, "a b.pdf") && !strcmp(e->file[0].ref, "f:om_4:file_v3_1") && !e->text[0]);
    frame(st, &o, 1000, 1, "event", "g", 1, 0, POST_IN, sizeof POST_IN - 1);
    e = find(&o, YC_CHA_EVENT, 0) ? &find(&o, YC_CHA_EVENT, 0)->ev : NULL;
    CHECK(e && e->nfiles == 1 && !strcmp(e->file[0].name, "picture-678-abcd.jpg") && !strcmp(e->file[0].ref, "p:om_5:img_v2_12345678-abcd") && !strcmp(e->text, "look"));
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_FETCH, .id = 3, .ref = "p:om_5:img_1" });
    const yc_ch_action *h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && has(h->url, "/im/v1/messages/om_5/resources/img_1?type=image") && h->file == 3 && !h->boundary && h->auth);
    done(&yc_ch_feishu, st, &o, h ? h->id : 0, 200, NULL);
    CHECK(o.n == 1 && o.a[0].kind == YC_CHA_FETCHED && o.a[0].id == 3 && o.a[0].ok);
    done(&yc_ch_feishu, st, &o, -3, 400, "{\"code\":234003}");
    CHECK(o.n == 1 && !o.a[0].ok);
    static const char *const BAD[] = { "p:om_5", "p:om_5:a/b", "x:om_5:a", "", NULL };
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_FETCH, .id = 3, .ref = BAD[i] });
        CHECK(o.n == 1 && o.a[0].kind == YC_CHA_FETCHED && !o.a[0].ok);
    }
    /* a picture up, then its message; one it does not take as a picture; a file whose name is told */
    yc_ch_input pic = { .kind = YC_CHI_SEND_FILE, .id = 9, .ref = "u:ou_1", .name = "a.png", .size = 10, .picture = true, .boundary = "BB" };
    give(&yc_ch_feishu, st, &o, pic);
    h = find(&o, YC_CHA_HTTP, 0);
    int64_t up = h ? h->id : 0;
    CHECK(h && has(h->url, "/im/v1/images") && h->file == 9 && !strcmp(h->boundary, "BB") && h->tail && has(h->body, "image_type") && h->nbody == strlen(h->body));
    done(&yc_ch_feishu, st, &o, up, 200, "{\"code\":0,\"data\":{\"image_key\":\"img_7\"}}");
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(o.n == 1 && h && has(h->body, "\"receive_id\":\"ou_1\"") && has(h->body, "\"image\"") && has(h->body, "img_7"));
    done(&yc_ch_feishu, st, &o, h ? h->id : 0, 200, "{\"code\":0,\"data\":{\"message_id\":\"om_8\"}}");
    CHECK(o.n == 1 && o.a[0].sent == YC_CH_SENT_OK && o.a[0].id == 9 && !strcmp(o.a[0].msg, "om_8"));
    give(&yc_ch_feishu, st, &o, pic);
    done(&yc_ch_feishu, st, &o, up, 400, "{\"code\":234011,\"msg\":\"format\"}");
    CHECK(o.n == 1 && o.a[0].sent == YC_CH_SENT_PLAIN);
    pic.picture = false;
    give(&yc_ch_feishu, st, &o, pic);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && has(h->url, "/im/v1/files") && has(h->body, "stream") && has(h->body, "file_name") && has(h->body, "a.png"));
    give(&yc_ch_feishu, st, &o, (yc_ch_input){ .kind = YC_CHI_HTTP_DONE, .id = h ? h->id : 0, .failed = true, .unsent = "it changed" });
    CHECK(o.n == 1 && o.a[0].sent == YC_CH_SENT_NEVER && !strcmp(o.a[0].why, "it changed"));
    /* no more at once than there is place for; a key come twice */
    for (int i = 1; i <= 5; i++) { pic.id = i; give(&yc_ch_feishu, st, &o, pic); }
    CHECK(o.n == 1 && o.a[0].kind == YC_CHA_SENT && o.a[0].sent == YC_CH_SENT_AGAIN);
    yc_ch_out_free(&o);
    yc_ch_feishu.close(st);
}

/* base64url, then gzip's one stored block: the JSON in the address, its check sums right */
static char *addons(const char *url) {
    const char *s = strstr(url, "&addons=");
    static const char AB[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    unsigned char z[2048];
    size_t n = 0;
    uint32_t bits = 0;
    int have = 0;
    for (s = s ? s + 8 : ""; *s && n < sizeof z; s++) {
        const char *at = strchr(AB, *s);
        if (!at) return NULL;
        bits = bits << 6 | (uint32_t)(at - AB); have += 6;
        if (have >= 8) { have -= 8; z[n++] = (unsigned char)(bits >> have); }
    }
    if (n < 23 || z[0] != 0x1f || z[1] != 0x8b || z[2] != 8 || z[3] || z[10] != 1) return NULL;
    size_t len = z[11] | (size_t)z[12] << 8;
    if ((z[11] ^ z[13]) != 0xff || (z[12] ^ z[14]) != 0xff || n != len + 23) return NULL;
    uint32_t c = 0xffffffffu, want = 0;
    for (size_t i = 0; i < len; i++) { c ^= z[15 + i]; for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0); }
    for (int i = 3; i >= 0; i--) want = want << 8 | z[15 + len + (size_t)i];
    if (~c != want || z[19 + len] != (len & 255) || z[20 + len] != len >> 8) return NULL;
    return yb_strndup((const char *)z + 15, len);
}

#define BEGUN "{\"device_code\":\"d&1\",\"verification_uri_complete\":\"https://open.feishu.cn/page/launcher?user_code=A-B\",\"expires_in\":600,\"interval\":5}"
static void signing(void) {
    void *st = yc_ch_feishu_signup.open();
    yc_ch_out o = { 0 };
    give(NULL, st, &o, (yc_ch_input){ .kind = YC_CHI_START, .config = "name=\xe5\xb0\x8f a&b\n" });
    const yc_ch_action *a = find(&o, YC_CHA_HTTP, 0);
    CHECK(a && !strcmp(a->url, "https://accounts.feishu.cn/oauth/v1/app/registration") && has(a->body, "action=begin"));
    done(NULL, st, &o, 1, 200, BEGUN);
    a = find(&o, YC_CHA_SIGN, 0);
    CHECK(a && a->sign == YC_CH_SIGN_SHOW && has(a->url, "?user_code=A-B&from=sdk") && has(a->url, "&name=%E5%B0%8F%20a%26b&"));
    char *w = a ? addons(a->url) : NULL;
    CHECK(has(w, "\"preset\":false") && has(w, "im:message.p2p_msg:readonly") && has(w, "im.message.receive_v1") && w && w[strlen(w) - 1] == '}');
    free(w);
    CHECK(find(&o, YC_CHA_TIMER, 0) && find(&o, YC_CHA_TIMER, 0)->ms == 5000);
    give(NULL, st, &o, (yc_ch_input){ .kind = YC_CHI_TIMER, .now = 1005 });
    a = find(&o, YC_CHA_HTTP, 0);
    CHECK(a && has(a->body, "action=poll&device_code=d%261"));
    give(NULL, st, &o, (yc_ch_input){ .kind = YC_CHI_TIMER, .now = 1006 });
    CHECK(o.n == 0);   /* (one at a time) */
    done(NULL, st, &o, 2, 400, "{\"error\":\"authorization_pending\"}");
    CHECK(o.n == 1 && find(&o, YC_CHA_TIMER, 0)->ms == 5000);
    done(NULL, st, &o, 2, 400, "{\"error\":\"slow_down\"}");
    CHECK(o.n == 1 && find(&o, YC_CHA_TIMER, 0)->ms == 10000);
    done(NULL, st, &o, 2, 0, NULL);
    CHECK(o.n == 1 && find(&o, YC_CHA_TIMER, 0));
    /* Lark's: the rest from its site */
    done(NULL, st, &o, 2, 200, "{\"user_info\":{\"tenant_brand\":\"lark\"}}");
    a = find(&o, YC_CHA_HTTP, 0);
    CHECK(o.n == 1 && a && has(a->url, "accounts.larksuite.com"));
    done(NULL, st, &o, 2, 200, "{\"client_id\":\"cli_9\",\"client_secret\":\"s3\",\"user_info\":{\"open_id\":\"ou_me\",\"tenant_brand\":\"lark\"}}");
    CHECK(count(&o, YC_CHA_FIELD) == 3 && !strcmp(find(&o, YC_CHA_FIELD, 1)->value, "s3") && !strcmp(find(&o, YC_CHA_FIELD, 2)->value, "1"));
    a = find(&o, YC_CHA_SIGN, 0);
    CHECK(a && a->sign == YC_CH_SIGN_DONE && a->from_id && !strcmp(a->from_id, "ou_me"));
    give(NULL, st, &o, (yc_ch_input){ .kind = YC_CHI_TIMER });
    CHECK(o.n == 0);
    yc_ch_out_free(&o);
    yc_ch_feishu_signup.close(st);
    static const struct { const char *begin, *poll; int64_t now; int sign; } END[] = {
        { BEGUN, "{\"error\":\"access_denied\"}", 1005, YC_CH_SIGN_REFUSED },
        { BEGUN, "{\"error\":\"invalid_grant\"}", 1005, YC_CH_SIGN_EXPIRED },
        { BEGUN, "{\"error\":\"authorization_pending\"}", 1601, YC_CH_SIGN_EXPIRED },
        { BEGUN, "{\"error\":\"odd\",\"error_description\":\"why\"}", 1005, YC_CH_SIGN_FAILED },
        { "{\"error\":\"x\",\"error_description\":\"no\"}", NULL, 0, YC_CH_SIGN_FAILED },
        { "{\"device_code\":\"d\",\"verification_uri_complete\":\"javascript:x\"}", NULL, 0, YC_CH_SIGN_FAILED },
    };
    for (size_t i = 0; i < sizeof END / sizeof END[0]; i++) {
        st = yc_ch_feishu_signup.open();
        give(NULL, st, &o, (yc_ch_input){ .kind = YC_CHI_START });
        done(NULL, st, &o, 1, 200, END[i].begin);
        if (END[i].poll) {
            give(NULL, st, &o, (yc_ch_input){ .kind = YC_CHI_TIMER, .now = END[i].now });
            give(NULL, st, &o, (yc_ch_input){ .kind = YC_CHI_HTTP_DONE, .now = END[i].now, .id = 2, .status = 400, .body = END[i].poll, .nbody = strlen(END[i].poll) });
        }
        CHECK(o.n == 1 && o.a[0].kind == YC_CHA_SIGN && o.a[0].sign == END[i].sign);
        yc_ch_out_free(&o);
        yc_ch_feishu_signup.close(st);
    }
}

void test_feishu(void) {
    starting();
    messages();
    sending();
    cards();
    files();
    signing();
}
