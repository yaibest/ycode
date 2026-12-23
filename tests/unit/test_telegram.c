/* The Telegram channel (core/bot/ch_telegram.c): inputs in, actions out, no network. */
#include "unit.h"
#include "core/bot/channel.h"
#include <stdlib.h>
#include <string.h>

static const yc_ch_action *find(const yc_ch_out *o, int kind, int nth) {
    for (int i = 0; i < o->n; i++) if (o->a[i].kind == kind && nth-- == 0) return &o->a[i];
    return NULL;
}

static void done(void *st, yc_ch_out *o, int64_t id, int status, const char *body) {
    yc_ch_input in = { .kind = YC_CHI_HTTP_DONE, .now = 1000, .id = id, .status = status, .body = body, .nbody = body ? strlen(body) : 0 };
    yc_ch_telegram.input(st, &in, o);
}

void test_telegram(void) {
    void *st = yc_ch_telegram.open();
    yc_ch_out o = { 0 };
    /* start: connecting, then its name asked; the token only as the placeholder */
    yc_ch_input start = { .kind = YC_CHI_START, .now = 1000, .saved = "offset=41\n" };
    yc_ch_telegram.input(st, &start, &o);
    const yc_ch_action *h = find(&o, YC_CHA_HTTP, 0);
    CHECK(find(&o, YC_CHA_STATE, 0) && find(&o, YC_CHA_STATE, 0)->state == YC_CH_CONNECTING);
    CHECK(h && strstr(h->url, "/bot{secret:token}/getMe") && !strstr(h->url, "123:"));
    int64_t me = h ? h->id : 0;
    yc_ch_out_free(&o);
    /* its name known: connected, the poll goes from the kept offset */
    done(st, &o, me, 200, "{\"ok\":true,\"result\":{\"id\":9,\"is_bot\":true,\"username\":\"PagerBot\"}}");
    CHECK(find(&o, YC_CHA_STATE, 0) && find(&o, YC_CHA_STATE, 0)->state == YC_CH_CONNECTED);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && strstr(h->url, "getUpdates?timeout=50&offset=41"));
    int64_t poll = h ? h->id : 0;
    yc_ch_out_free(&o);
    /* updates: a private message, a group message naming it, a bot's, one seen already, a button pressed */
    done(st, &o, poll, 200,
         "{\"ok\":true,\"result\":["
         "{\"update_id\":40,\"message\":{\"message_id\":1,\"date\":5,\"from\":{\"id\":7,\"first_name\":\"Old\"},\"chat\":{\"id\":7,\"type\":\"private\"},\"text\":\"old\"}},"
         "{\"update_id\":41,\"message\":{\"message_id\":11,\"date\":100,\"from\":{\"id\":7,\"first_name\":\"Ann\",\"last_name\":\"Lee\"},\"chat\":{\"id\":7,\"type\":\"private\"},\"text\":\"hello\"}},"
         "{\"update_id\":42,\"message\":{\"message_id\":12,\"date\":101,\"from\":{\"id\":8,\"username\":\"bo\"},\"chat\":{\"id\":-100,\"type\":\"supergroup\"},\"text\":\"@pagerbot  check the deploy\"}},"
         "{\"update_id\":43,\"message\":{\"message_id\":13,\"date\":102,\"from\":{\"id\":5,\"is_bot\":true,\"first_name\":\"X\"},\"chat\":{\"id\":-100,\"type\":\"group\"},\"text\":\"spam\"}},"
         "{\"update_id\":44,\"callback_query\":{\"id\":\"cb1\",\"from\":{\"id\":7},\"data\":\"p:5:1\"}}"
         "]}");
    const yc_ch_action *e1 = find(&o, YC_CHA_EVENT, 0), *e2 = find(&o, YC_CHA_EVENT, 1), *e3 = find(&o, YC_CHA_EVENT, 2);
    CHECK(e1 && !strcmp(e1->ev.key, "tg:41") && !strcmp(e1->ev.text, "hello") && !strcmp(e1->ev.from_name, "Ann Lee") &&
          !strcmp(e1->ev.from_id, "7") && e1->ev.place_kind == YC_CH_PRIVATE && !strcmp(e1->ev.ref, "7:11") && e1->ev.at == 100);
    CHECK(e2 && e2->ev.mentions_me && !strcmp(e2->ev.text, "check the deploy") && e2->ev.place_kind == YC_CH_GROUP && !strcmp(e2->ev.place, "-100"));
    CHECK(e3 && e3->ev.from_bot);
    CHECK(!find(&o, YC_CHA_EVENT, 3));   /* (update 40: before the offset, not again) */
    const yc_ch_action *an = find(&o, YC_CHA_ANSWER, 0);
    CHECK(an && an->id == 5 && an->choice == 1 && !strcmp(an->from_id, "7") && !strcmp(an->reply_to, "7"));
    const yc_ch_action *sv = find(&o, YC_CHA_SAVE, 0);
    CHECK(sv && !strcmp(sv->key, "offset") && !strcmp(sv->value, "45"));
    int polls = 0;
    for (int i = 0; i < o.n; i++) if (o.a[i].kind == YC_CHA_HTTP && strstr(o.a[i].url, "getUpdates?timeout=50&offset=45")) { polls++; poll = o.a[i].id; }
    CHECK(polls == 1);
    CHECK(find(&o, YC_CHA_HTTP, 0) && strstr(find(&o, YC_CHA_HTTP, 0)->url, "answerCallbackQuery"));
    yc_ch_out_free(&o);
    /* a reply: to that chat, as a reply to that message; its outcome by its id */
    yc_ch_input rep = { .kind = YC_CHI_SEND_REPLY, .now = 1001, .id = 3, .ref = "7:11", .text = "done" };
    yc_ch_telegram.input(st, &rep, &o);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && strstr(h->url, "sendMessage") && strstr(h->body, "\"chat_id\":7") && strstr(h->body, "\"message_id\":11") && strstr(h->body, "\"text\":\"done\""));
    int64_t rid = h ? h->id : 0;
    yc_ch_out_free(&o);
    done(st, &o, rid, 200, "{\"ok\":true,\"result\":{}}");
    CHECK(find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->id == 3 && find(&o, YC_CHA_SENT, 0)->sent == YC_CH_SENT_OK);
    yc_ch_out_free(&o);
    done(st, &o, rid, 200, "{\"ok\":true,\"result\":{\"message_id\":12,\"chat\":{\"id\":7}}}");   /* the message it became, as a reply to it names it */
    CHECK(find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->msg && !strcmp(find(&o, YC_CHA_SENT, 0)->msg, "7:12"));
    yc_ch_out_free(&o);
    done(st, &o, poll, 200, "{\"ok\":true,\"result\":[{\"update_id\":45,\"message\":{\"message_id\":13,\"from\":{\"id\":7,\"first_name\":\"O\"},\"chat\":{\"id\":7,\"type\":\"private\"},"
                            "\"text\":\"blue\",\"reply_to_message\":{\"message_id\":12}}}]}");
    CHECK(find(&o, YC_CHA_EVENT, 0) && !strcmp(find(&o, YC_CHA_EVENT, 0)->ev.quotes, "7:12") && !strcmp(find(&o, YC_CHA_EVENT, 0)->ev.reply_to, "7"));
    yc_ch_out_free(&o);
    done(st, &o, rid, 429, "{\"ok\":false,\"description\":\"Too Many Requests\"}");   /* later */
    CHECK(find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->sent == YC_CH_SENT_AGAIN);
    yc_ch_out_free(&o);
    done(st, &o, rid, 403, "{\"ok\":false,\"description\":\"Forbidden: bot was blocked by the user\"}");   /* never */
    CHECK(find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->sent == YC_CH_SENT_NEVER && strstr(find(&o, YC_CHA_SENT, 0)->why, "blocked"));
    yc_ch_out_free(&o);
    /* a question: a button a choice, its data naming the question */
    const char *opts[] = { "Allow", "Deny" };
    yc_ch_input q = { .kind = YC_CHI_SEND_PROMPT, .now = 1002, .id = 6, .ref = "7:11", .text = "Run rm?", .options = opts, .noptions = 2 };
    yc_ch_telegram.input(st, &q, &o);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && strstr(h->body, "inline_keyboard") && strstr(h->body, "\"callback_data\":\"p:6:1\"") && strstr(h->body, "Deny"));
    yc_ch_out_free(&o);
    /* a chat alone (the owner's private one): no reply to anything */
    yc_ch_input own = { .kind = YC_CHI_SEND_PROMPT, .now = 1002, .id = 9, .ref = "7", .text = "Allow?", .options = opts, .noptions = 2 };
    yc_ch_telegram.input(st, &own, &o);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && strstr(h->body, "\"chat_id\":7") && !strstr(h->body, "reply_parameters"));
    yc_ch_out_free(&o);
    /* a bad ref: never sendable; a long answer: cut, said */
    yc_ch_input bad = { .kind = YC_CHI_SEND_REPLY, .now = 1003, .id = 7, .ref = "nope", .text = "x" };
    yc_ch_telegram.input(st, &bad, &o);
    CHECK(find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->sent == YC_CH_SENT_NEVER && !find(&o, YC_CHA_HTTP, 0));
    yc_ch_out_free(&o);
    char *longt = malloc(9000);
    memset(longt, 'a', 8999);
    longt[8999] = 0;
    yc_ch_input lg = { .kind = YC_CHI_SEND_REPLY, .now = 1004, .id = 8, .ref = "7:11", .text = longt };
    yc_ch_telegram.input(st, &lg, &o);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && h->nbody < 4200 && strstr(h->body, "(cut)"));
    yc_ch_out_free(&o);
    free(longt);
    /* the poll fails: an error (the host backs off); a token it does not know: bad credentials */
    done(st, &o, poll, 0, NULL);
    CHECK(find(&o, YC_CHA_STATE, 0) && find(&o, YC_CHA_STATE, 0)->state == YC_CH_ERROR && !find(&o, YC_CHA_HTTP, 0));
    yc_ch_out_free(&o);
    done(st, &o, poll, 401, "{\"ok\":false,\"error_code\":401,\"description\":\"Unauthorized\"}");
    CHECK(find(&o, YC_CHA_STATE, 0) && find(&o, YC_CHA_STATE, 0)->state == YC_CH_BAD_CREDENTIALS && !strcmp(find(&o, YC_CHA_STATE, 0)->why, "Unauthorized"));
    yc_ch_out_free(&o);
    /* garbage: no event, no crash; a stopped one polls no more */
    done(st, &o, poll, 200, "{\"ok\":true,\"result\":[{\"update_id\":\"x\"},{\"message\":7},null,{\"update_id\":46,\"message\":{\"chat\":{}}}]}");
    CHECK(!find(&o, YC_CHA_EVENT, 0));
    yc_ch_out_free(&o);
    yc_ch_input stop = { .kind = YC_CHI_STOP, .now = 1005 };
    yc_ch_telegram.input(st, &stop, &o);
    done(st, &o, poll, 200, "{\"ok\":true,\"result\":[]}");
    CHECK(!find(&o, YC_CHA_HTTP, 0));
    yc_ch_out_free(&o);
    yc_ch_telegram.close(st);
}
