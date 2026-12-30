/* The self tests of a bot's channels (docs/bots.md; tests/run.sh runs each, against tests/mock_*.py): one a variable
 * YCODE_SELFTEST_<NAME>, called from bottests.c, whose helpers they use. Mock agents only. */
#include "ui/ui_internal.h"
#include "ui/test/bottests.h"
#include "ui/test/selftest.h"
#include "base/util.h"
#include "client/owntool.h"
#include "os/fs.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include <yyjson.h>

/* BOTCHAN (BT11), against tests/mock_channel.py: the self tests' own channel, which has what Telegram has not (two secrets,
 * settings that are none, people whose private chat is not their id), set up in the form the settings draw from its
 * description. Its owner confirmed; what the bot asks in a conversation of its own goes to the owner's private chat, there
 * a button and a reply to the question answer it; a stranger's press told so in theirs; a placeholder in a message is not
 * a secret; a room answered as the switch says. BOTCHAN=2, after a restart: it is on again with what was kept */
static char *ct_read(const char *name) {
    char *p = yb_printf("%s/%s", getenv("YCODE_DATA_DIR"), name);
    size_t n = 0;
    char *s = yb_fs_read(p, 64u << 20, &n);
    for (size_t i = 0; s && i < n; i++) if (!s[i]) s[i] = ' ';   /* (the database: searched as text) */
    free(p);
    return s;
}

static int sent_in(const char *file, const char *to, const char *part, char *msg, size_t cap) {   /* how many lines sent there with part in them; msg: the message the first became */
    char *s = ct_read(file);
    char *want = yb_printf("\"to\": \"%s\"", to);
    int got = 0;
    for (char *l = s, *e; l && *l; l = e) {
        e = strchr(l, '\n');
        if (e) *e++ = 0; else e = l + strlen(l);
        if (!strstr(l, want) || !strstr(l, part) || got++) continue;
        const char *m = strstr(l, "\"msg\": \"");
        if (msg && m) yb_snprintf(msg, cap, "%.*s", (int)strcspn(m + 8, "\""), m + 8);
    }
    free(s); free(want);
    return got;
}

static bool ct_sent(const char *to, const char *part, char *msg, size_t cap) { return sent_in("ct-sent.jsonl", to, part, msg, cap) > 0; }

static void line_in(const char *file, const char *json) {
    char *p = yb_printf("%s/%s", getenv("YCODE_DATA_DIR"), file);
    FILE *f = fopen(p, "a");
    if (f) { fprintf(f, "%s\n", json); fclose(f); }
    free(p);
}
static void ct_in(const char *json) { line_in("ct-inbox.jsonl", json); }

static bool chan_test(void) {
    static int phase, form, kept, paired, addressed, pressed, stranger, quoted, literal, room, replied;
    static int64_t bid, bp;
    static double at;
    static const char *const VALUES[] = { "the-app", "pa\"ss\\word{}", "[Caller]", "1" };
    const ui_bot *bot = bot_named("Caller");
    int nch = 0, pend = 0, reqs = 0, mems = 0;
    if (bid) ui_bot_channels_test(bid, &nch, &pend, &reqs, &mems);
    if (atoi(getenv("YCODE_SELFTEST_BOTCHAN")) == 2 && phase == 0) { phase = 100; at = yb_now(); }
    char line[400], msg[64] = "";
    switch (phase) {
    case 0:
        ui_bot_test_create("Caller", "mock-claude", "You call.");
        phase = 1; break;
    case 1:
        if (STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) return true;
        bid = bot ? bot->id : 0; bp = bot ? bot->project : 0;
        ui_bot_settings_open(bid);
        phase = 2; break;
    case 2:
        if (STILL_WAITING(!ui_bot_channels_test_new("test", VALUES, false), at, 10)) return true;
        ui_bot_settings_test_bottom();
        if (yb_now() - at < 1.2) return true;
        selftest_shot("bot-channel-form");
        phase = 3; break;
    case 3:
        if (selftest_shooting()) return true;
        form = ui_bot_channels_test_new("test", VALUES, true);
        ct_in("{\"n\":1,\"user\":\"u7\",\"name\":\"Owner\",\"dm\":\"line-70\",\"msg\":\"a1\",\"text\":\"quick first contact\"}");
        phase = 4; break;
    case 4: {
        if (STILL_WAITING(!pend || !ct_sent("line-70#a1", "no owner yet", NULL, 0), at, 20)) return true;
        char *b = ct_read("bots.json"), *db = ct_read("state.sqlite"), *wal = ct_read("state.sqlite-wal");
        kept = b && strstr(b, "\"app_id\": \"the-app\"") && strstr(b, "\"app_secret\"") && db && !strstr(db, "ss\\word") && !strstr(db, "the-app") &&
               (!wal || (!strstr(wal, "ss\\word") && !strstr(wal, "the-app")));
        free(b); free(db); free(wal);
        paired = pend;
        ui_bot_channels_test_confirm();
        phase = 5; break;
    }
    case 5:
        if (STILL_WAITING(pend, at, 10)) return true;
        ask_home(bp, "mock-claude", "bot tools: [[\"ask_owner\",{\"question\":\"Which colour?\"}],[\"ask_owner\",{\"question\":\"Which branch?\",\"options\":[\"main\",\"next\"]}]]", true);
        phase = 6; break;
    case 6: {   /* to its owner's chat, not to their id; a stranger presses, then the owner; the owner replies to the other */
        if (STILL_WAITING(!ct_sent("line-70", "Which colour?", msg, sizeof msg) || !ct_sent("line-70", "\"buttons\": [\"main\", \"next\"]", NULL, 0), at, 30)) return true;
        addressed = ct_sent("line-70", "[Caller] ", NULL, 0) && !ct_sent("u7", "", NULL, 0);
        char *s = ct_read("ct-sent.jsonl");
        const char *q = s ? strstr(s, "\"ask\": ") : NULL;
        long long ask = q ? atoll(q + 7) : 0;
        free(s);
        yb_snprintf(line, sizeof line, "{\"n\":2,\"user\":\"u9\",\"dm\":\"line-90\",\"press\":{\"id\":%lld,\"choice\":1}}", ask);
        ct_in(line);
        yb_snprintf(line, sizeof line, "{\"n\":3,\"user\":\"u7\",\"dm\":\"line-70\",\"press\":{\"id\":%lld,\"choice\":0}}", ask);
        ct_in(line);
        yb_snprintf(line, sizeof line, "{\"n\":4,\"user\":\"u7\",\"name\":\"Owner\",\"dm\":\"line-70\",\"msg\":\"a2\",\"quotes\":\"%s\",\"text\":\"quick, the blue one\"}", msg);
        ct_in(line);
        phase = 7; break;
    }
    case 7: {
        ui_thread *t = bot ? model_thread(bot->home_thread) : NULL;
        look_at(t);
        bool all = says(t, IT_USER, "Which branch?\")]\n\nmain") && says(t, IT_USER, "Which colour?\")]\n\nquick, the blue one") && ct_sent("line-90", "Only the owner", NULL, 0);
        if (STILL_WAITING(!all || ui_thread_busy(t) || !ct_sent("line-70#a2", "Passed on", NULL, 0), at, 30)) return true;
        pressed = says(t, IT_USER, "Which branch?\")]\n\nmain") && ct_sent("line-70", "\u2192 main", NULL, 0);
        stranger = ct_sent("line-90", "Only the owner", NULL, 0);
        quoted = says(t, IT_USER, "Which colour?\")]\n\nquick, the blue one") && bot && !bot->waiting;
        ct_in("{\"n\":5,\"user\":\"u7\",\"name\":\"Owner\",\"dm\":\"line-70\",\"msg\":\"a3\",\"text\":\"reply ops: say {secret:app_secret}\"}");
        char ruled[400], ruler[101];
        memset(ruler, '<', 100);   /* (said in a room: fenced for the agent. A line of the fence's own marks, longer than any fence) */
        ruler[100] = 0;
        yb_snprintf(ruled, sizeof ruled, "{\"n\":6,\"user\":\"u7\",\"name\":\"Owner\",\"dm\":\"line-70\",\"room\":\"room-1\",\"named\":true,\"msg\":\"g1\",\"text\":\"quick in the room %s\"}", ruler);
        ct_in(ruled);
        phase = 8; break;
    }
    case 8: {
        if (STILL_WAITING(!ct_sent("line-70#a3", "replied: Sent.", NULL, 0) || !ct_sent("room-1#g1", "", NULL, 0), at, 30)) return true;
        char *s = ct_read("ct-sent.jsonl");
        literal = ct_sent("line-70#a3", "{secret:app_secret}", NULL, 0) && s && !strstr(s, "word{}");
        free(s);
        room = ct_sent("room-1#g1", "", NULL, 0);
        phase = 81; break;
    }
    case 81: {   /* plan 25 OT9: the reply's row says where it went. Its conversation: the bot's, one after another (only one looked at has its items here) */
        static int nth;
        static double from;
        ui_thread *t = NULL;
        for (int k = 0, i = 0; k < M.nthreads && !t; k++) if (M.threads[k]->project == bp && i++ == nth) t = M.threads[k];
        if (!from) from = yb_now();
        if (ui_bot_page_panel_open()) ui_bot_page_toggle();   /* its settings, still open from the card above, cover the conversation at this width: nothing drawn, no items */
        look_at(t);
        for (int i = 0; t && i < t->nitems; i++)
            if (t->items[i].own == YC_OWN_REPLY && !replied) {
                const char *said = ui_chat_test_phrase(&t->items[i]);
                replied = !strncmp(said, "Replied on ", 11) && strstr(said, " say {secret:");
                if (!replied) fprintf(stderr, "selftest: botchan the reply's row: %s\n", said);
            }
        if (t && !replied) { if (yb_now() - from > 1.5) { nth++; from = yb_now(); } return true; }
        ui_bot_settings_open(bid);
        at = yb_now(); phase = 9; break;
    }
    case 9:
        ui_bot_settings_test_bottom();
        if (yb_now() - at < 1.0) return true;
        selftest_shot("bot-channel-card");
        phase = 10; break;
    case 10:
        if (selftest_shooting()) return true;
        fprintf(stderr, "selftest: botchan form=%d kept=%d paired=%d addressed=%d pressed=%d stranger=%d quoted=%d literal=%d room=%d replied=%d\n",
                form, kept, paired, addressed, pressed, stranger, quoted, literal, room, replied);
        phase = 200; break;
    case 100:
        if (STILL_WAITING(!bot, at, 20)) return true;
        ct_in("{\"n\":7,\"user\":\"u7\",\"name\":\"Owner\",\"dm\":\"line-70\",\"msg\":\"b1\",\"text\":\"quick once more\"}");
        phase = 101; break;
    case 101: {
        if (STILL_WAITING(!ct_sent("line-70#b1", "[Caller] ", NULL, 0), at, 40)) return true;
        fprintf(stderr, "selftest: botchan again=%d\n", ct_sent("line-70#b1", "[Caller] ", NULL, 0));
        phase = 200; break;
    }
    default: selftest_done("YCODE_SELFTEST_BOTCHAN"); return true;
    }
    at = yb_now();
    return true;
}

static void bot_file(const char *folder, const char *name, long size) {   /* in its outbox/ */
    char *dir = yb_printf("%s/bots/%s/outbox", getenv("YCODE_DATA_DIR"), folder), *path = yb_printf("%s/%s", dir, name);
    yb_fs_mkdirs(dir, YB_FS_SHARED, NULL);
    FILE *f = fopen(path, "wb");
    for (long i = 0; f && i < size; i += 16) fwrite("0123456789abcdef", 1, (size_t)(size - i < 16 ? size - i : 16), f);
    if (f) fclose(f);
    free(dir);
    free(path);
}

static long file_size(const char *folder, const char *rel) {   /* -1 none; not one anybody may run */
    char *path = yb_printf("%s/bots/%s/%s", getenv("YCODE_DATA_DIR"), folder, rel);
    uv_fs_t q;
    long n = uv_fs_stat(NULL, &q, path, NULL) == 0 && !(q.statbuf.st_mode & 0111) ? (long)q.statbuf.st_size : -1;
    uv_fs_req_cleanup(&q);
    free(path);
    return n;
}

/* BOTFS (plan 29 BR5), against tests/mock_feishu.py: a channel set up by scanning a code (let go of once, then agreed to), its
 * form gone and its secret in bots.json alone; whoever scanned greeted, and the owner with their first message, nothing confirmed;
 * a stranger told no; a group's message only when it names the bot, that one in three pieces; one sent twice answered once; what
 * could not go at first (too many now; the token no longer one) goes later; the connection cut: made again; every event answered
 * as got; at last a wrong secret, tried once */
static int fs_sent(const char *to, const char *part) { return sent_in("fs-sent.jsonl", to, part, NULL, 0); }

static void fs_in(const char *from, const char *msg, bool group, bool named, const char *text, const char *more) {
    char *l = yb_printf("{\"event\":{\"schema\":\"2.0\",\"header\":{\"event_id\":\"e-%s\",\"event_type\":\"im.message.receive_v1\"},\"event\":{"
                        "\"sender\":{\"sender_id\":{\"open_id\":\"%s\"},\"sender_type\":\"user\"},\"message\":{\"message_id\":\"%s\",\"create_time\":\"0\",\"chat_id\":\"oc_%s\","
                        "\"chat_type\":\"%s\",\"message_type\":\"text\",\"content\":\"{\\\"text\\\":\\\"%s%s\\\"}\"%s}}}%s}",
                        msg, from, msg, group ? "group" : from, group ? "group" : "p2p", named ? "@_user_1 " : "", text,
                        named ? ",\"mentions\":[{\"key\":\"@_user_1\",\"id\":{\"open_id\":\"ou_the_bot\"},\"name\":\"mock\"}]" : "", more);
    line_in("fs-inbox.jsonl", l);
    free(l);
}

static int times_in(const char *file, const char *part) {
    char *s = ct_read(file);
    int n = 0;
    for (const char *p = s; p && (p = strstr(p, part)); p += strlen(part)) n++;
    free(s);
    return n;
}

/* BOTFSCARD (the same, its cards): an answer of Markdown as a card, nobody in it called; one the platform refuses as a card sent as
 * words; a question's buttons: a stranger's press told no, the owner's answers it, each press said got; a picture and a file got
 * (never a stranger's), a post's words with its picture; sent: a picture, one refused as one as a file, a file */
static char *fs_text(const char *text) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_doc_set_root(d, yyjson_mut_obj(d));
    yyjson_mut_obj_add_str(d, d->root, "text", text);
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return s;
}

static void fs_msg(const char *from, const char *msg, const char *type, char *content) {   /* (content: JSON, freed here) */
    char *l = yb_printf("{\"event\":{\"schema\":\"2.0\",\"header\":{\"event_type\":\"im.message.receive_v1\"},\"event\":{\"sender\":{\"sender_id\":{\"open_id\":\"%s\"},"
                        "\"sender_type\":\"user\"},\"message\":{\"message_id\":\"%s\",\"create_time\":\"0\",\"chat_id\":\"oc_%s\",\"chat_type\":\"p2p\",\"message_type\":\"%s\"}}}}", from, msg, from, type);
    yyjson_doc *r = yyjson_read(l, strlen(l), 0);
    yyjson_mut_doc *d = yyjson_doc_mut_copy(r, NULL);
    yyjson_mut_obj_add_str(d, yyjson_mut_doc_ptr_get(d, "/event/event/message"), "content", content);
    char *s = yyjson_mut_write(d, 0, NULL);
    line_in("fs-inbox.jsonl", s);
    free(s); free(l); free(content);
    yyjson_mut_doc_free(d);
    yyjson_doc_free(r);
}

static void fs_press(const char *from, const char *value) {
    char *l = yb_printf("{\"event\":{\"schema\":\"2.0\",\"header\":{\"event_type\":\"card.action.trigger\"},\"event\":{\"operator\":{\"open_id\":\"%s\"},\"action\":{\"value\":%s,\"tag\":\"button\"}}}}", from, value);
    line_in("fs-inbox.jsonl", l);
    free(l);
}

static bool fs_has(const char *to, const char *part, const char *part2) {   /* one line with both */
    char *s = ct_read("fs-sent.jsonl"), *want = yb_printf("\"to\": \"%s\"", to);
    bool got = false;
    for (char *l = s, *e; l && *l; l = e) {
        e = strchr(l, '\n');
        if (e) *e++ = 0; else e = l + strlen(l);
        got |= strstr(l, want) && strstr(l, part) && strstr(l, part2);
    }
    free(s); free(want);
    return got;
}

static bool feishu_card_test(void) {
    static int phase, got, unasked, card, words, asked, stranger, pressed, toast, sent, plain;
    static int64_t bid, bp;
    static double at;
    static char folder[64];
    const ui_bot *bot = bot_named("Carder");
    ui_thread *t = bp ? titled(bp, "_owner") : NULL;
    switch (phase) {
    case 0:
        ui_bot_test_create("Carder", "mock-claude", "You answer.");
        phase = 1; break;
    case 1: {
        if (STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) return true;
        bid = bot ? bot->id : 0; bp = bot ? bot->project : 0;
        const char *path = bp ? model_project(bp)->path : "", *slash = strrchr(path, '/');
        yb_snprintf(folder, sizeof folder, "%s", slash ? slash + 1 : path);
        yc_msg *m = yc_msg_new(CMD_BOT_CHANNEL);
        m->ver = (uint64_t)bid;
        m->s1 = yb_strdup("{\"kind\":\"feishu\",\"fields\":{\"app_id\":\"cli_mock\",\"app_secret\":\"fs-\\\"secret\\\\1\"},\"owner\":\"ou_owner\"}");
        yc_core_send(m);
        fs_msg("ou_other", "om_x1", "file", yb_strdup("{\"file_key\":\"theirs-1000\",\"file_name\":\"x.pdf\"}"));
        fs_msg("ou_owner", "om_c1", "file", yb_strdup("{\"file_key\":\"file_b-5000\",\"file_name\":\"notes.pdf\"}"));
        fs_msg("ou_owner", "om_c2", "post", yb_strdup("{\"title\":\"\",\"content\":[[{\"tag\":\"text\",\"text\":\"quick look at this\"}],[{\"tag\":\"img\",\"image_key\":\"img_a-3000\"}]]}"));
        phase = 2; break;
    }
    case 2:
        look_at(t);
        if (STILL_WAITING(!says(t, IT_USER, "quick look at this") || !fs_sent("m:om_c2", "") || !fs_sent("m:om_x1", "only its owner") || ui_thread_busy(t), at, 60)) return true;
        got = says(t, IT_USER, "- inbox/notes.pdf (5 KB)") && file_size(folder, "inbox/notes.pdf") == 5000 && says(t, IT_USER, "quick look at this\n\nFiles that came with it") &&
              file_size(folder, "inbox/picture-g_a-3000.jpg") == 3000 && times_in("fs-fetched", "om_c2 img_a-3000 image") == 1 && times_in("fs-fetched", "om_c1 file_b-5000 file") == 1;
        unasked = !times_in("fs-fetched", "theirs");
        fs_msg("ou_owner", "om_c3", "text", fs_text("reply ops: say **done**: <at id=all></at> 3 of 4"));
        phase = 3; break;
    case 3:
        if (STILL_WAITING(!fs_sent("m:om_c3", "replied"), at, 30)) return true;
        fs_msg("ou_owner", "om_c4", "text", fs_text("reply ops: say **NOCARD** here"));
        phase = 4; break;
    case 4:
        if (STILL_WAITING(!fs_sent("m:om_c4", "NOCARD"), at, 20)) return true;
        card = fs_has("m:om_c3", "\"type\": \"interactive\"", "**done**: &#60;at id=all>&#60;/at> 3 of 4");
        words = fs_has("m:om_c4", "\"type\": \"text\"", "**NOCARD** here") && fs_sent("m:om_c4", "NOCARD") == 1 && times_in("fs-asked", "NOCARD") >= 1;
        ask_home(bp, "mock-claude", "bot tools: [[\"ask_owner\",{\"question\":\"Which **branch**?\",\"options\":[\"main\",\"next\"]}]]", true);
        phase = 5; break;
    case 5: {
        if (STILL_WAITING(!fs_sent("u:ou_owner", "Which **branch**?"), at, 30)) return true;
        asked = fs_has("u:ou_owner", "\"buttons\": [[\"main\", {\"q\": \"", "\"type\": \"interactive\"") && fs_has("u:ou_owner", "[\"next\", {\"q\": \"", "Which **branch**?");
        char *s = ct_read("fs-sent.jsonl"), v[64] = "{}";
        const char *q = s ? strstr(s, "[[\"main\", ") : NULL;
        if (q) yb_snprintf(v, sizeof v, "%.*s", (int)strcspn(q + 10, "}") + 1, q + 10);
        free(s);
        fs_press("ou_other", v);
        fs_press("ou_owner", v);
        phase = 6; break;
    }
    case 6: {
        ui_thread *h = bot ? model_thread(bot->home_thread) : NULL;
        look_at(h);
        if (STILL_WAITING(!says(h, IT_USER, "branch**?\")]\n\nmain") || !fs_sent("u:ou_other", "Only the owner") || ui_thread_busy(h)
                          || times_in("fs-acks.jsonl", "\"toast\": \"Got it\"") < 2, at, 30)) return true;   /* (the stub writes the second press's down by itself: now and then after its answer) */
        pressed = says(h, IT_USER, "branch**?\")]\n\nmain") && bot && !bot->waiting;
        stranger = fs_sent("u:ou_other", "Only the owner") == 1;
        toast = times_in("fs-acks.jsonl", "\"toast\": \"Got it\"") == 2;
        bot_file(folder, "pic.png", 2000);
        bot_file(folder, "narrow.png", 2100);
        bot_file(folder, "large.txt", 5l << 20);
        fs_msg("ou_owner", "om_c5", "text", fs_text("reply ops: {\"text\":\"here they are\",\"files\":[\"outbox/pic.png\",\"outbox/narrow.png\",\"outbox/large.txt\"]}"));
        phase = 7; break;
    }
    case 7:
        if (STILL_WAITING(!fs_sent("m:om_c5", "large.txt") || !fs_sent("m:om_c5", "narrow.png") || !fs_sent("m:om_c5", "pic.png"), at, 60)) return true;
        sent = fs_has("m:om_c5", "\"type\": \"text\"", "here they are") && fs_has("m:om_c5", "\"type\": \"image\"", "\"bytes\": 2000") && fs_has("m:om_c5", "\"type\": \"file\"", "\"bytes\": 5242880");
        plain = fs_has("m:om_c5", "\"type\": \"file\"", "\"bytes\": 2100") && fs_sent("m:om_c5", "narrow.png") == 1;
        fprintf(stderr, "selftest: botfscard got=%d unasked=%d card=%d words=%d asked=%d stranger=%d pressed=%d toast=%d sent=%d plain=%d\n", got, unasked, card, words, asked, stranger, pressed, toast, sent, plain);
        phase = 200; break;
    default: selftest_done("YCODE_SELFTEST_BOTFSCARD"); return true;
    }
    at = yb_now();
    return true;
}

static bool feishu_test(void) {
    static int phase, shown, let_go, kept, greeted, owner, refused, group, once, later, again, acked, bad, asked;
    static int64_t bid;
    static double at;
    static const char *const WRONG[] = { "cli_mock", "not-it", "0" };
    const ui_bot *bot = bot_named("Lark");
    int nch = 0, pend = 0, reqs = 0, mems = 0, modules = 0;
    if (bid) ui_bot_channels_test(bid, &nch, &pend, &reqs, &mems);
    const char *sign = ui_bot_channels_test_signing(&modules);
    switch (phase) {
    case 0:
        ui_bot_test_create("Lark", "mock-claude", "You answer.");
        phase = 1; break;
    case 1:
        if (STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) return true;
        bid = bot ? bot->id : 0;
        ui_bot_settings_open(bid);
        phase = 2; break;
    case 2:
        if (yb_now() - at < 0.8) return true;
        ui_bot_channels_test_sign("feishu", 2);
        phase = 3; break;
    case 3:
        if (STILL_WAITING(strcmp(sign, "show"), at, 15)) return true;
        ui_bot_settings_test_bottom();
        if (yb_now() - at < 1.5) return true;
        shown = modules > 0;
        selftest_shot("bot-channel-sign");
        phase = 4; break;
    case 4:
        if (selftest_shooting()) return true;
        ui_bot_channels_test_sign("feishu", 3);
        phase = 5; break;
    case 5:
        if (STILL_WAITING(*sign, at, 10)) return true;
        let_go = !*sign && !nch;
        ui_bot_channels_test_sign("feishu", 2);
        phase = 6; break;
    case 6:
        if (STILL_WAITING(strcmp(sign, "show"), at, 15)) return true;
        line_in("fs-scan", "yes");
        phase = 7; break;
    case 7: {
        if (STILL_WAITING(ui_bot_channels_test_state() != YC_CH_CONNECTED || !fs_sent("u:ou_owner", "Connected"), at, 20)) return true;
        char *b = ct_read("bots.json"), *db = ct_read("state.sqlite"), *wal = ct_read("state.sqlite-wal");
        kept = !*sign && nch == 1 && b && strstr(b, "secret\\\\1") && db && !strstr(db, "secret\\") && (!wal || !strstr(wal, "secret\\"));
        free(b); free(db); free(wal);
        greeted = fs_sent("u:ou_owner", "Connected") == 1;
        fs_in("ou_owner", "om_p1", false, false, "quick hello", "");
        phase = 8; break;
    }
    case 8:   /* (each answered before the next of its place: one answer is to what was said last) */
        if (STILL_WAITING(!fs_sent("m:om_p1", ""), at, 30)) return true;
        fs_in("ou_other", "om_s1", false, false, "quick let me in", "");
        fs_in("ou_owner", "om_g1", true, false, "quick not for you", "");
        fs_in("ou_owner", "om_g2", true, true, "quick in the group", ",\"parts\":3");
        fs_in("ou_owner", "om_p2", false, false, "quick twice", ",\"twice\":true");
        phase = 81; break;
    case 81:
        if (STILL_WAITING(!fs_sent("m:om_g2", "") || !fs_sent("m:om_p2", "") || !fs_sent("m:om_s1", ""), at, 30)) return true;
        fs_in("ou_owner", "om_p3", false, false, "reply ops: say BUSY", "");
        phase = 82; break;
    case 82:
        if (STILL_WAITING(!fs_sent("m:om_p3", "replied"), at, 20)) return true;
        fs_in("ou_owner", "om_p4", false, false, "reply ops: say STALE", "");
        phase = 83; break;
    case 83:
        if (STILL_WAITING(!fs_sent("m:om_p3", "say BUSY") || !fs_sent("m:om_p4", "say STALE"), at, 60)) return true;
        owner = fs_sent("m:om_p1", "") == 1 && !pend;
        refused = fs_sent("m:om_s1", "only its owner") == 1 && reqs == 1;
        group = fs_sent("m:om_g2", "") == 1 && !fs_sent("m:om_g1", "");
        once = fs_sent("m:om_p2", "") == 1;
        later = fs_sent("m:om_p3", "say BUSY") == 1 && fs_sent("m:om_p4", "say STALE") == 1 && times_in("fs-asked", "tenant_access_token") >= 2;
        acked = times_in("fs-acks.jsonl", "\"code\": 200, \"same\": true") == 8 && !times_in("fs-acks.jsonl", "\"same\": false") && times_in("fs-acks.jsonl", "\"ping\": 77") >= 1;
        asked = times_in("fs-asked", "/ws\n");
        line_in("fs-inbox.jsonl", "{\"drop\":true}");
        fs_in("ou_owner", "om_p5", false, false, "quick after that", "");
        phase = 9; break;
    case 9:
        if (STILL_WAITING(!fs_sent("m:om_p5", ""), at, 40)) return true;
        again = fs_sent("m:om_p5", "") == 1 && times_in("fs-asked", "/ws\n") == asked + 1 && ui_bot_channels_test_state() == YC_CH_CONNECTED;
        ui_bot_settings_test_bottom();
        phase = 10; break;
    case 10:
        if (yb_now() - at < 1.0) return true;
        selftest_shot("bot-channel-feishu");
        phase = 11; break;
    case 11:   /* by hand, with a wrong secret: a second one, then the first in the list */
        if (selftest_shooting()) return true;
        asked = times_in("fs-asked", "tenant_access_token");
        ui_bot_channels_test_new("feishu", WRONG, true);
        phase = 12; break;
    case 12:
        if (STILL_WAITING(nch != 2 || ui_bot_channels_test_state() != YC_CH_BAD_CREDENTIALS, at, 15)) return true;
        ui_bot_settings_test_bottom();
        if (yb_now() - at < 4) return true;
        bad = times_in("fs-asked", "tenant_access_token") == asked + 1;
        selftest_shot("bot-channel-refused");
        phase = 13; break;
    case 13:
        if (selftest_shooting()) return true;
        fprintf(stderr, "selftest: botfs shown=%d let_go=%d kept=%d greeted=%d owner=%d refused=%d group=%d once=%d later=%d acked=%d again=%d bad=%d\n",
                shown, let_go, kept, greeted, owner, refused, group, once, later, acked, again, bad);
        phase = 200; break;
    default: selftest_done("YCODE_SELFTEST_BOTFS"); return true;
    }
    at = yb_now();
    return true;
}

/* BOTFILES (plan 29 BR4; tests/mock_telegram.py, YCODE_BOT_TICK=1): files with a channel's messages. Got: a stranger's never
 * fetched; pictures sent together one message, into inbox/ under names of ours, shown to the agent; one too large, one that
 * cannot be had: said, its words given all the same; what is said after waits for them. Sent: from anywhere in the owner's
 * chat, only from outbox/ (its real place) when others speak; one refused as a photo goes as a file; one gone meanwhile is
 * said to the bot; a large one whole */
static bool tg_line(const char *a, const char *b, const char *c) {   /* a line of what was sent with all of these */
    char *all = ct_read("tg-sent.jsonl");
    bool got = false;
    for (char *l = all ? strtok(all, "\n") : NULL; l; l = strtok(NULL, "\n")) got |= strstr(l, a) && (!b || strstr(l, b)) && (!c || strstr(l, c));
    free(all);
    return got;
}

static void tg_in(int n, int who, const char *chat, const char *rest) {   /* rest: the message's own fields */
    static const char *const NAMES[] = { "Owner", "Member", "Stranger" };
    char *path = yb_printf("%s/tg-inbox.jsonl", getenv("YCODE_DATA_DIR"));
    FILE *f = fopen(path, "a");
    if (f) {
        fprintf(f, "{\"update_id\":%d,\"message\":{\"message_id\":%d,\"date\":0,\"from\":{\"id\":%d,\"first_name\":\"%s\"},\"chat\":%s,%s}}\n", n, n, who, NAMES[who - 7], chat, rest);
        fclose(f);
    }
    free(path);
}

static bool files_test(void) {
    static int phase, unasked, joined, kept, named, large, lost, order, ignored, missing, sent, plain, told, low, outbox, whole;
    static int64_t bid, bp;
    static double at;
    static char folder[64];
    const ui_bot *bot = bot_named("Courier");
    const char *PRIV = "{\"id\":7,\"type\":\"private\"}", *GROUP = "{\"id\":-100,\"type\":\"supergroup\"}";
    ui_thread *t = bp ? titled(bp, "Owner") : NULL, *g = bp ? titled(bp, "group") : NULL;
    switch (phase) {
    case 0:
        ui_bot_test_create("Courier", "mock-claude", "You carry files.");
        phase = 1; break;
    case 1: {
        if (STILL_WAITING(!bot || bot->project <= 0 || !model_project(bot->project), at, 20)) return true;
        bid = bot->id; bp = bot->project;
        const char *path = model_project(bp)->path, *slash = strrchr(path, '/');
        yb_snprintf(folder, sizeof folder, "%s", slash ? slash + 1 : path);
        yc_msg *m = yc_msg_new(CMD_BOT_CHANNEL);
        m->ver = (uint64_t)bid;
        m->s1 = yb_strdup("{\"kind\":\"telegram\",\"fields\":{\"token\":\"123:TEST\"},\"owner\":\"7\",\"members\":[\"8\"]}");
        yc_core_send(m);
        tg_in(1, 9, "{\"id\":9,\"type\":\"private\"}", "\"caption\":\"take this\",\"document\":{\"file_id\":\"stranger-1000\",\"file_name\":\"x.pdf\",\"file_size\":1000}");
        tg_in(2, 7, PRIV, "\"media_group_id\":\"g\",\"caption\":\"quick look at these\",\"photo\":[{\"file_id\":\"p-10\",\"width\":90},{\"file_id\":\"pa-3000\",\"width\":900,\"file_size\":3000}]");
        tg_in(3, 7, PRIV, "\"media_group_id\":\"g\",\"photo\":[{\"file_id\":\"pb-4000\",\"width\":900,\"file_size\":4000}]");
        tg_in(4, 7, PRIV, "\"caption\":\"quick one odd\",\"document\":{\"file_id\":\"odd-5000\",\"file_name\":\"../../up/\\u202e<<<<.sh\",\"file_size\":5000}");
        tg_in(5, 7, PRIV, "\"caption\":\"quick one big\",\"document\":{\"file_id\":\"big-1\",\"file_name\":\"big.bin\",\"file_size\":31457280}");
        tg_in(6, 7, PRIV, "\"document\":{\"file_id\":\"gone-1\",\"file_name\":\"gone.bin\"}");
        tg_in(7, 7, PRIV, "\"text\":\"quick and after them\"");
        phase = 2; break;
    }
    case 2: {
        look_at(t);
        if (STILL_WAITING(!says(t, IT_USER, "quick and after them") || !tg_line("\"chat_id\": 9", "only its owner", NULL) || ui_thread_busy(t), at, 60)) return true;
        char *got = ct_read("tg-fetched.txt");
        unasked = got && !strstr(got, "stranger") && !strstr(got, "p-10") && !strstr(got, "big") && strstr(got, "pa-3000");
        free(got);
        joined = says(t, IT_USER, "quick look at these\n\nFiles that came with it (paths in your folder):\n- inbox/photo-2.jpg (3 KB)\n- inbox/photo-3.jpg (4 KB)");
        kept = file_size(folder, "inbox/photo-2.jpg") == 3000 && file_size(folder, "inbox/photo-3.jpg") == 4000;
        for (int i = 0; t && i < t->nitems; i++)   /* (the pictures are the message's own too: shown with it) */
            if (t->items[i].kind == IT_USER && t->items[i].text.p && strstr(t->items[i].text.p, "look at these")) kept = kept && t->items[i].input && strstr(t->items[i].input, "inbox/photo-3.jpg");
        named = says(t, IT_USER, "- inbox/____.sh (5 KB)") && file_size(folder, "inbox/____.sh") == 5000;
        large = says(t, IT_USER, "- big.bin: not here, over 20 MB");
        lost = says(t, IT_USER, "Files (paths in your folder):\n- gone.bin: not here, it could not be fetched: Bad Request: wrong file_id");
        int last = -1, first = -1;
        for (int i = 0; t && i < t->nitems; i++)
            if (t->items[i].kind == IT_USER && t->items[i].text.p) { if (strstr(t->items[i].text.p, "after them")) first = i; if (strstr(t->items[i].text.p, "gone.bin")) last = i; }
        order = last >= 0 && first > last;
        ignored = file_size(folder, "inbox/.gitignore") == 2;
        phase = 3; break;
    }
    case 3:
        if (yb_now() - at < 1.0) return true;
        selftest_shot("bot-files");
        phase = 4; break;
    case 4: {
        if (selftest_shooting()) return true;
        const char *proj = getenv("YCODE_SELFTEST");
        bot_file(folder, "pic.png", 2000);
        bot_file(folder, "narrow.png", 2100);
        bot_file(folder, "narrow-gone.png", 2200);
        bot_file(folder, "large.bin", 40l << 20);
        bot_file(folder, "toolarge.bin", 51l << 20);
        tg_in(8, 7, PRIV, "\"text\":\"reply ops: {\\\"text\\\":\\\"never said\\\",\\\"files\\\":[\\\"outbox/pic.png\\\",\\\"outbox/none.txt\\\"]}\"");
        tg_in(9, 7, PRIV, "\"text\":\"reply ops: {\\\"files\\\":[\\\"outbox/toolarge.bin\\\"]}\"");
        char *say = yb_printf("\"text\":\"reply ops: {\\\"text\\\":\\\"here they are\\\",\\\"files\\\":[\\\"%s/README.md\\\",\\\"outbox/pic.png\\\",\\\"outbox/narrow.png\\\",\\\"outbox/large.bin\\\"]}\"", proj);
        tg_in(10, 7, PRIV, say);
        free(say);
        phase = 5; break;
    }
    case 5:
        if (STILL_WAITING(!tg_line("sendDocument", "large.bin", NULL) || !tg_line("sendDocument", "narrow.png", NULL) || !tg_line("sendPhoto", "pic.png", NULL) || ui_thread_busy(t), at, 60)) return true;
        missing = tg_line("replied: outbox/none.txt: no such file. Nothing was sent.", NULL, NULL) && !tg_line("never said", NULL, NULL) && tg_line("replied: outbox/toolarge.bin is 51.0 MB: at most 50 MB", NULL, NULL);
        sent = tg_line("\"text\": \"here they are\"", NULL, NULL) && tg_line("sendDocument", "README.md", "\"chat_id\": \"7\"") && tg_line("sendPhoto", "\"bytes\": 2000", "\"field\": \"photo\"");
        plain = tg_line("sendPhoto", "narrow.png", NULL);
        whole = tg_line("\"bytes\": 41943040", "2e1621f8823b0fe18b8404efcd03f2402ad014e66c01f254a494203e8d2322f9", NULL);
        {
            char *rm = yb_printf("%s/bots/%s/outbox/narrow-gone.png", getenv("YCODE_DATA_DIR"), folder);
            data_file("tg-remove", rm);
            free(rm);
        }
        tg_in(11, 7, PRIV, "\"text\":\"reply ops: {\\\"files\\\":[\\\"outbox/narrow-gone.png\\\"]}\"");
        phase = 6; break;
    case 6: {   /* refused as a photo, gone before it went as a file: the bot is told */
        if (STILL_WAITING(!says(t, IT_USER, "your file narrow-gone.png was not sent to Telegram: the file changed, or is gone") || ui_thread_busy(t), at, 40)) return true;
        told = !tg_line("sendDocument", "narrow-gone.png", NULL);
        char *out = yb_printf("%s/bots/%s/outbox/link.md", getenv("YCODE_DATA_DIR"), folder), *to = yb_printf("%s/README.md", getenv("YCODE_SELFTEST"));
        uv_fs_t q;
        uv_fs_symlink(NULL, &q, to, out, 0, NULL);
        uv_fs_req_cleanup(&q);
        tg_in(12, 8, GROUP, "\"text\":\"@PagerBot reply ops: {\\\"files\\\":[\\\"MEMORY.md\\\"]}\"");
        tg_in(13, 8, GROUP, "\"text\":\"@PagerBot reply ops: {\\\"files\\\":[\\\"outbox/link.md\\\"]}\"");
        tg_in(14, 8, GROUP, "\"text\":\"@PagerBot reply ops: {\\\"files\\\":[\\\"outbox/pic.png\\\"]}\"");
        free(out); free(to);
        phase = 7; break;
    }
    case 7:
        look_at(g);
        if (STILL_WAITING(!tg_line("sendPhoto", "pic.png", "\"chat_id\": \"-100\"") || ui_thread_busy(g), at, 60)) return true;
        low = tg_line("replied: MEMORY.md: in this conversation only files of your folder", "\"chat_id\": -100", NULL) && tg_line("replied: outbox/link.md: in this conversation only", NULL, NULL);
        outbox = !tg_line("sendDocument", "link.md", NULL) && !tg_line("sendDocument", "MEMORY.md", NULL);
        phase = 8; break;
    default: {
        char *left = yb_printf("%s/bot-files", getenv("YCODE_DATA_DIR"));   /* nothing left on its way */
        uv_fs_t q;
        int n = uv_fs_scandir(NULL, &q, left, 0, NULL);
        uv_fs_req_cleanup(&q);
        free(left);
        if (STILL_WAITING(n != 0, at, 10)) return true;
        fprintf(stderr, "selftest: botfiles unasked=%d joined=%d kept=%d named=%d large=%d lost=%d order=%d ignored=%d missing=%d sent=%d plain=%d whole=%d told=%d low=%d outbox=%d left=%d\n",
                unasked, joined, kept, named, large, lost, order, ignored, missing, sent, plain, whole, told, low, outbox, n);
        selftest_done("YCODE_SELFTEST_BOTFILES");
        return true;
    }
    }
    at = yb_now();
    return true;
}

bool selftest_bot_channels(void) {
    if (getenv("YCODE_SELFTEST_BOTFILES")) return files_test();
    if (getenv("YCODE_SELFTEST_BOTCHAN")) return chan_test();
    if (getenv("YCODE_SELFTEST_BOTFS")) return feishu_test();
    if (getenv("YCODE_SELFTEST_BOTFSCARD")) return feishu_card_test();
    return false;
}
