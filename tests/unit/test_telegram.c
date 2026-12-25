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
    /* files that came: the largest size of a photo, a document's name, a voice's made up; several of an album; five: one left out */
    done(st, &o, poll, 200, "{\"ok\":true,\"result\":[{\"update_id\":46,\"message\":{\"message_id\":21,\"media_group_id\":\"g1\",\"from\":{\"id\":7,\"first_name\":\"O\"},\"chat\":{\"id\":7,\"type\":\"private\"},"
                            "\"caption\":\"look\",\"photo\":[{\"file_id\":\"s\",\"width\":90},{\"file_id\":\"L\",\"width\":1280,\"file_size\":900},{\"file_id\":\"m\",\"width\":320}]}},"
                            "{\"update_id\":47,\"message\":{\"message_id\":22,\"from\":{\"id\":7,\"first_name\":\"O\"},\"chat\":{\"id\":7,\"type\":\"private\"},"
                            "\"document\":{\"file_id\":\"d\",\"file_name\":\"../a b.pdf\",\"file_size\":5},\"voice\":{\"file_id\":\"v\"},\"video\":{\"file_id\":\"w\"},\"audio\":{\"file_id\":\"a\"},\"video_note\":{\"file_id\":\"n\"}}}]}");
    {
        const yc_ch_action *a = find(&o, YC_CHA_EVENT, 0), *b = find(&o, YC_CHA_EVENT, 1);
        CHECK(a && a->ev.nfiles == 1 && !strcmp(a->ev.file[0].ref, "L") && !strcmp(a->ev.file[0].name, "photo-21.jpg") && a->ev.file[0].size == 900 && !strcmp(a->ev.album, "g1") && !strcmp(a->ev.text, "look"));
        CHECK(b && b->ev.nfiles == YC_CH_FILES_MAX && b->ev.more_files == 1 && !b->ev.album && !strcmp(b->ev.file[0].name, "../a b.pdf") && !strcmp(b->ev.file[3].name, "voice-22.ogg"));
        for (int i = 0; i < o.n; i++) if (o.a[i].kind == YC_CHA_HTTP) CHECK(!strstr(o.a[i].url, "getFile"));   /* (nothing fetched by itself) */
        yc_ch_event copy;
        if (b) { yc_ch_event_copy(&copy, &b->ev); CHECK(copy.file[3].name != b->ev.file[3].name && !strcmp(copy.file[3].ref, "v")); yc_ch_event_free(&copy); }
    }
    yc_ch_out_free(&o);
    /* one fetched: where it is, then the file into the host's (its path percent-encoded); a refusal said */
    yc_ch_input f = { .kind = YC_CHI_FETCH, .now = 1002, .id = 5, .ref = "d\"1" };
    yc_ch_telegram.input(st, &f, &o);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && strstr(h->url, "/getFile") && strstr(h->body, "\"d\\\"1\"") && !h->file && h->id < 0);
    int64_t fid = h ? h->id : 0;
    yc_ch_out_free(&o);
    done(st, &o, fid, 200, "{\"ok\":true,\"result\":{\"file_path\":\"documents/a {secret:token}?.pdf\"}}");
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && h->file == 5 && !h->boundary && !strcmp(h->url, "https://api.telegram.org/file/bot{secret:token}/documents/a%20%7Bsecret%3Atoken%7D%3F.pdf"));
    int64_t gid = h ? h->id : 0;
    CHECK(gid != fid && !find(&o, YC_CHA_FETCHED, 0));
    yc_ch_out_free(&o);
    done(st, &o, gid, 200, NULL);
    CHECK(find(&o, YC_CHA_FETCHED, 0) && find(&o, YC_CHA_FETCHED, 0)->id == 5 && find(&o, YC_CHA_FETCHED, 0)->ok);
    yc_ch_out_free(&o);
    done(st, &o, gid, 404, NULL);
    CHECK(find(&o, YC_CHA_FETCHED, 0) && find(&o, YC_CHA_FETCHED, 0)->id == 5 && !find(&o, YC_CHA_FETCHED, 0)->ok);
    yc_ch_out_free(&o);
    done(st, &o, fid, 400, "{\"ok\":false,\"description\":\"Bad Request: file is too big\"}");
    CHECK(find(&o, YC_CHA_FETCHED, 0) && !find(&o, YC_CHA_FETCHED, 0)->ok && strstr(find(&o, YC_CHA_FETCHED, 0)->why, "too big") && !find(&o, YC_CHA_HTTP, 0));
    yc_ch_out_free(&o);
    /* one sent: a picture as a photo, refused as one: again as a file; too large for a photo: a file at once; its host could not: never */
    yc_ch_input sf = { .kind = YC_CHI_SEND_FILE, .now = 1002, .id = 12, .ref = "7:11", .name = "a\"\r\nb.png", .size = 900, .picture = true, .boundary = "BB" };
    yc_ch_telegram.input(st, &sf, &o);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && strstr(h->url, "/sendPhoto") && h->file == 12 && !strcmp(h->boundary, "BB") && !strcmp(h->tail, "\r\n--BB--\r\n") && !h->content_type);
    CHECK(h && !strcmp(h->body, "--BB\r\nContent-Disposition: form-data; name=\"chat_id\"\r\n\r\n7\r\n--BB\r\nContent-Disposition: form-data; name=\"reply_parameters\"\r\n\r\n"
                                "{\"message_id\":11,\"allow_sending_without_reply\":true}\r\n--BB\r\nContent-Disposition: form-data; name=\"photo\"; filename=\"a_b.png\"\r\n"
                                "Content-Type: application/octet-stream\r\n\r\n"));
    int64_t pid = h ? h->id : 0;
    yc_ch_out_free(&o);
    done(st, &o, pid, 400, "{\"ok\":false,\"description\":\"Bad Request: PHOTO_INVALID_DIMENSIONS\"}");
    CHECK(find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->id == 12 && find(&o, YC_CHA_SENT, 0)->sent == YC_CH_SENT_PLAIN);
    yc_ch_out_free(&o);
    yc_ch_input gone = { .kind = YC_CHI_HTTP_DONE, .now = 1002, .id = pid, .failed = true, .unsent = "it changed" };
    yc_ch_telegram.input(st, &gone, &o);
    CHECK(find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->sent == YC_CH_SENT_NEVER && !strcmp(find(&o, YC_CHA_SENT, 0)->why, "it changed"));
    yc_ch_out_free(&o);
    sf.size = 11u << 20;
    yc_ch_telegram.input(st, &sf, &o);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && strstr(h->url, "/sendDocument") && strstr(h->body, "name=\"document\""));
    pid = h ? h->id : 0;
    yc_ch_out_free(&o);
    done(st, &o, pid, 400, "{\"ok\":false}");
    CHECK(find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->id == 12 && find(&o, YC_CHA_SENT, 0)->sent == YC_CH_SENT_NEVER);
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
