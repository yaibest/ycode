/* Every channel (core/bot/channels.c): the table, a channel's settings, its secrets put into a request; and the self
 * tests' own (ch_test.c), which has what Telegram has not. No network. */
#include "unit.h"
#include "core/bot/channel.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static const yc_ch_action *find(const yc_ch_out *o, int kind, int nth) {
    for (int i = 0; i < o->n; i++) if (o->a[i].kind == kind && nth-- == 0) return &o->a[i];
    return NULL;
}

static bool same(char *got, const char *want) {   /* got freed */
    bool ok = got && !strcmp(got, want);
    if (!ok) fprintf(stderr, "  got %s\n  not %s\n", got ? got : "(none)", want);
    free(got);
    return ok;
}

static void table(void) {
    for (int i = 0; i < yc_nchannel_kinds; i++) {
        const yc_channel_kind *k = yc_channel_kinds[i];
        CHECK(k->id && *k->id && k->name && *k->name && k->note && k->person && k->open && k->close && k->input);
        CHECK(k->nfields > 0 && k->nfields <= YC_CH_FIELDS_MAX);
        for (int j = 0; j < k->nfields; j++) {
            CHECK(yc_ch_field_at(k, k->fields[j].key) == j && k->fields[j].label && k->fields[j].label[0] == '\x01');
            CHECK(strspn(k->fields[j].key, "abcdefghijklmnopqrstuvwxyz_") == strlen(k->fields[j].key));
        }
        for (int j = 0; j < i; j++) CHECK(strcmp(k->id, yc_channel_kinds[j]->id));
    }
    CHECK(yc_ch_kind("telegram") == &yc_ch_telegram && !yc_ch_kind("carrier-pigeon") && !yc_ch_kind(NULL));
    CHECK(!yc_ch_kind("test"));   /* (only with YCODE_CHAN_TEST) */
    CHECK(!strcmp(yc_ch_name("telegram"), "Telegram") && !strcmp(yc_ch_name("gone"), "gone"));
}

static void settings(void) {
    const yc_channel_kind *k = &yc_ch_test;
    char *v[YC_CH_FIELDS_MAX] = { (char *)"the app", (char *)"a\"b\\c}", NULL, (char *)"1" };
    CHECK(yc_ch_complete(k, v));
    char *no[YC_CH_FIELDS_MAX] = { (char *)"x" };
    CHECK(!yc_ch_complete(k, no));
    CHECK(same(yc_ch_config(k, v), "groups=1\n"));   /* no secret in it */
    CHECK(same(yc_ch_config_get("a=1\nab=2\nb=", "ab"), "2") && same(yc_ch_config_get("a=1\nb=", "b"), "") && !yc_ch_config_get("ab=1", "b") && !yc_ch_config_get(NULL, "b"));
    CHECK(yc_ch_value_ok("") && yc_ch_value_ok("\xe5\xaf\x86") && !yc_ch_value_ok("a\nb") && !yc_ch_value_ok("a\r") && !yc_ch_value_ok("\x7f"));
    char big[YC_CH_VALUE_MAX + 2];
    memset(big, 'x', sizeof big - 1); big[sizeof big - 1] = 0;
    CHECK(!yc_ch_value_ok(big));
    big[YC_CH_VALUE_MAX] = 0;
    CHECK(yc_ch_value_ok(big));
    /* each as the place wants it */
    CHECK(same(yc_ch_fill(k, v, "https://x/{secret:app_id}/{secret:app_secret}?", YC_CH_IN_URL), "https://x/the%20app/a%22b%5Cc%7D?"));
    CHECK(same(yc_ch_fill(k, v, "{\"s\":\"{secret:app_secret}\"}", YC_CH_IN_JSON), "{\"s\":\"a\\\"b\\\\c}\"}"));
    CHECK(same(yc_ch_fill(k, v, "Bearer {secret:app_id}", YC_CH_IN_HEADER), "Bearer the app"));
    /* one not there, one that is no secret, one never closed */
    CHECK(same(yc_ch_fill(k, v, "<{secret:nope}{secret:groups}{secret:}>", YC_CH_IN_URL), "<>") && same(yc_ch_fill(k, v, "{secret:app_id", YC_CH_IN_URL), "{secret:app_id"));
    CHECK(!yc_ch_fill(k, v, NULL, YC_CH_IN_URL));
    /* a token has a colon: as it is in a URL */
    char *tg[YC_CH_FIELDS_MAX] = { (char *)"123:A-b_C" };
    CHECK(same(yc_ch_fill(&yc_ch_telegram, tg, "/bot{secret:token}/getMe", YC_CH_IN_URL), "/bot123:A-b_C/getMe"));
}

static void kept(void) {   /* bots.json: by name, and as it was before (one token, a string) */
    static const char J[] = "{\"1\":\"123:OLD\",\"2\":{\"app_id\":\"i\",\"app_secret\":\"s\",\"groups\":\"1\",\"else\":3},\"3\":{\"app_id\":7,\"app_secret\":\"a\\nb\"},\"4\":[1]}";
    yyjson_doc *d = yyjson_read(J, sizeof J - 1, 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    char *a[YC_CH_FIELDS_MAX] = { 0 }, *b[YC_CH_FIELDS_MAX] = { 0 }, *c[YC_CH_FIELDS_MAX] = { 0 };
    yc_ch_secrets_read(&yc_ch_telegram, yyjson_obj_get(o, "1"), a);
    CHECK(a[0] && !strcmp(a[0], "123:OLD"));
    yc_ch_secrets_read(&yc_ch_telegram, yyjson_obj_get(o, "2"), a);   /* (there already: kept) */
    CHECK(a[0] && !strcmp(a[0], "123:OLD"));
    yc_ch_secrets_read(&yc_ch_test, yyjson_obj_get(o, "2"), b);
    CHECK(b[0] && b[1] && !strcmp(b[0], "i") && !strcmp(b[1], "s") && !b[3]);   /* (a switch is not read from there) */
    yc_ch_secrets_read(&yc_ch_test, yyjson_obj_get(o, "1"), c);
    yc_ch_secrets_read(&yc_ch_test, yyjson_obj_get(o, "3"), c);
    yc_ch_secrets_read(&yc_ch_test, yyjson_obj_get(o, "4"), c);
    yc_ch_secrets_read(&yc_ch_test, NULL, c);
    CHECK(!c[0] && !c[1]);
    for (int i = 0; i < YC_CH_FIELDS_MAX; i++) { free(a[i]); free(b[i]); free(c[i]); }
    yyjson_doc_free(d);
}

static void done(void *st, yc_ch_out *o, int64_t id, int status, const char *body) {
    yc_ch_input in = { .kind = YC_CHI_HTTP_DONE, .now = 1000, .id = id, .status = status, .body = body, .nbody = body ? strlen(body) : 0 };
    yc_ch_test.input(st, &in, o);
}

static void other(void) {   /* the test channel: a login, a session in a header, an address that is not the person's id */
    void *st = yc_ch_test.open();
    yc_ch_out o = { 0 };
    yc_ch_input start = { .kind = YC_CHI_START, .now = 1000, .saved = "after=4\n", .config = "sign=Hi:\ngroups=0\n" };
    yc_ch_test.input(st, &start, &o);
    const yc_ch_action *h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && h->body_secret && strstr(h->body, "{secret:app_id}") && strstr(h->body, "{secret:app_secret}") && !h->auth);
    yc_ch_out_free(&o);
    done(st, &o, 1, 401, NULL);
    CHECK(find(&o, YC_CHA_STATE, 0) && find(&o, YC_CHA_STATE, 0)->state == YC_CH_BAD_CREDENTIALS && !find(&o, YC_CHA_HTTP, 0));
    yc_ch_out_free(&o);
    done(st, &o, 1, 200, "{\"session\":\"s\"}");
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && h->auth && !strcmp(h->auth, "Bearer s") && strstr(h->url, "after=4"));
    yc_ch_out_free(&o);
    done(st, &o, 2, 200, "{\"events\":[{\"n\":4,\"user\":\"u\"},{\"n\":5,\"user\":\"u7\",\"dm\":\"line-70\",\"msg\":\"a\",\"text\":\"hi\",\"quotes\":\"m1\"},"
                         "{\"n\":6,\"user\":\"u7\",\"room\":\"r\",\"text\":\"x\"},{\"n\":7,\"user\":\"u9\",\"dm\":\"line-90\",\"press\":{\"id\":3,\"choice\":1}}]}");
    const yc_ch_action *e = find(&o, YC_CHA_EVENT, 0), *p = find(&o, YC_CHA_ANSWER, 0);
    CHECK(e && !strcmp(e->ev.from_id, "u7") && !strcmp(e->ev.reply_to, "line-70") && !strcmp(e->ev.ref, "line-70#a") && !strcmp(e->ev.quotes, "m1"));
    CHECK(!find(&o, YC_CHA_EVENT, 1));   /* (rooms are off, 4 was seen) */
    CHECK(p && p->id == 3 && p->choice == 1 && !strcmp(p->from_id, "u9") && !strcmp(p->reply_to, "line-90"));
    CHECK(find(&o, YC_CHA_SAVE, 0) && !strcmp(find(&o, YC_CHA_SAVE, 0)->value, "7"));
    yc_ch_out_free(&o);
    yc_ch_input say = { .kind = YC_CHI_SEND_REPLY, .now = 1000, .id = 9, .ref = "line-70", .text = "{secret:app_id}" };
    yc_ch_test.input(st, &say, &o);
    h = find(&o, YC_CHA_HTTP, 0);
    CHECK(h && !h->body_secret && strstr(h->body, "\"Hi: {secret:app_id}\"") && h->id == 16 + 9);   /* words from outside: the host leaves them */
    yc_ch_out_free(&o);
    done(st, &o, 16 + 9, 200, "{\"msg\":\"m2\"}");
    CHECK(find(&o, YC_CHA_SENT, 0) && find(&o, YC_CHA_SENT, 0)->id == 9 && !strcmp(find(&o, YC_CHA_SENT, 0)->msg, "m2"));
    yc_ch_out_free(&o);
    yc_ch_test.close(st);
}

static void names(void) {   /* a file's name from outside */
    static const struct { const char *in, *out; } T[] = {
        { "report.pdf", "report.pdf" }, { "../../etc/passwd", "passwd" }, { "C:\\x\\a.txt", "a.txt" }, { "", "file" }, { "..", "_" }, { "/", "file" }, { ".gitignore", "_gitignore" },
        { "a\nb\x7f.txt", "ab.txt" }, { "a<<<<>>>>`.sh", "a_________.sh" }, { "\xe2\x80\xae" "exe.pdf", "exe.pdf" }, { "\xe6\x8a\xa5\xe5\x91\x8a.docx", "\xe6\x8a\xa5\xe5\x91\x8a.docx" },
        { "\xff\xfe.txt", "file" }, { "con.txt", "_con.txt" }, { "COM1", "_COM1" }, { "console.txt", "console.txt" }, { "  a. . ", "a" }, { NULL, "file" },
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        char *s = yc_ch_file_name(T[i].in);
        CHECK(!strcmp(s, T[i].out));
        if (strcmp(s, T[i].out)) fprintf(stderr, "  name %zu: \"%s\"\n", i, s);
        free(s);
    }
    char longer[400] = "";
    for (int i = 0; i < 60; i++) strcat(longer, "\xe6\x8a\xa5");
    strcat(longer, ".pdf");
    char *s = yc_ch_file_name(longer);
    CHECK(strlen(s) <= YC_CH_FILENAME_MAX && strlen(s) > 110 && !strcmp(s + strlen(s) - 4, ".pdf") && yb_utf8_valid(s, strlen(s)));
    free(s);
}

void test_channels(void) { table(); settings(); kept(); other(); names(); }
