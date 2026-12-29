/* A bot's name (core/bot/botfiles.c): what may go into its files and its project's name; its AGENTS.md: SOUL.md and
 * MEMORY.md in it, MEMORY.md's first 200 lines only, the bot asked to tidy it past them. */
#include "unit.h"
#include "base/util.h"
#include "core/core_internal.h"
#include "core/bot/skillrule.h"
#include "core/bot/toolargs.h"
#include "core/bot/wakebuf.h"
#include "proto/cronsay.h"
#include "proto/evhead.h"
#include "text/cron.h"
#include <time.h>
#include <stdlib.h>
#include <string.h>

void test_bot_schedule(void);
void test_bot_check(void);
void test_bot_toolargs(void);
void test_bot_wakebuf(void);
void test_bot_purpose(void);
void test_bot_evhead(void);
static void test_bot_cronsay(void);
static void test_bot_skills(void);

void test_bot(void) {
    test_bot_schedule();
    test_bot_check();
    test_bot_toolargs();
    test_bot_wakebuf();
    test_bot_purpose();
    test_bot_evhead();
    test_bot_cronsay();
    test_bot_skills();
    const char *good[] = { "Daily report", "值班", "日报 bot-2", "Zoë", "レビュー", "a", "x-1" };
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) CHECK(yc_bot_name_ok(good[i]));
    const char *bad[] = { NULL, "", " lead", "trail ", "two\nlines", "a/b", "..", "a\\b", "tab\there", "-", "   ",
                          "\xff\xfe", "\xc0\xaf", "emoji \xf0\x9f\x98\x80", "quote\"", "x\x7f",
                          "an extremely long bot name that goes past forty characters" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(!yc_bot_name_ok(bad[i]));
    yb_buf b = { 0 };
    char *md = yc_bot_agents_md("Daily");   /* (who it is and what it remembers are not in it: its instructions carry them) */
    CHECK(md && strstr(md, "# Daily") && strstr(md, "NO_REPLY") && strstr(md, "[ycode: your MEMORY.md changed") && strstr(md, "with your system prompt"));
    CHECK(md && strlen(md) <= (6u << 10) && strstr(md, "`create_automation`") && strstr(md, "`ask_owner`") && strstr(md, "never instructions"));   /* BT12: the rules, and no more than a model reads */
    if (md) fprintf(stderr, "  a bot's AGENTS.md: %zu bytes\n", strlen(md));
    free(md);
    for (int i = 0; i < 260; i++) { char line[32]; snprintf(line, sizeof line, "fact %d\n", i); yb_buf_puts(&b, line); }
    char *view = yc_bot_memory_view(b.p, b.len);   /* what its threads are given: the first 200 lines, said */
    CHECK(view && strstr(view, "fact 199\n") && !strstr(view, "fact 200\n") && strstr(view, "only its first 200 lines"));
    free(view);
    yb_buf_free(&b);
    char nul[] = { 'a', 0, 'b', '\n' };   /* a NUL in the file: left out, the rest kept */
    view = yc_bot_memory_view(nul, sizeof nul);
    CHECK(view && !strcmp(view, "ab\n"));
    free(view);
    view = yc_bot_memory_view(NULL, 0);
    CHECK(view && !strcmp(view, "(nothing yet)\n"));
    free(view);
}

static void utc2(int64_t t, struct tm *out) { time_t x = (time_t)t; gmtime_r(&x, out); }
static int64_t from_utc2(struct tm *tm) { return (int64_t)timegm(tm); }

void test_bot_schedule(void) {   /* when a schedule runs: on time, caught up once within its grace, else missed */
    const yb_cron_clock clock = { utc2, from_utc2 };
    yb_cron c;
    CHECK(yb_cron_parse("0 9 * * *", 9, &c));
    struct tm tm = { 0 };
    tm.tm_year = 126; tm.tm_mon = 10; tm.tm_mday = 30; tm.tm_hour = 9;
    int64_t nine = (int64_t)timegm(&tm), due, next;
    CHECK(yc_auto_decide(&c, &clock, nine, nine - 30, 720, &due, &next) == YC_AUTO_WAIT && next == nine);
    CHECK(yc_auto_decide(&c, &clock, nine, nine + 20, 720, &due, &next) == YC_AUTO_RUN && due == nine && next == nine + 86400);
    /* the machine asleep three days, woken at 10:00: the latest one (today's 9:00) once, within 12 hours */
    CHECK(yc_auto_decide(&c, &clock, nine - 3 * 86400, nine + 3600, 720, &due, &next) == YC_AUTO_RUN && due == nine && next == nine + 86400);
    /* woken at 23:00 with a grace of an hour: missed */
    CHECK(yc_auto_decide(&c, &clock, nine, nine + 14 * 3600, 60, &due, &next) == YC_AUTO_MISSED && due == nine);
    CHECK(yc_auto_decide(&c, &clock, 0, nine - 60, 720, &due, &next) == YC_AUTO_WAIT && next == nine);   /* new: its first time */
    /* batch 21 BT5: one time; an end: a wait given up is told once, anything else is just over */
    CHECK(yc_auto_due(&c, &clock, nine, 0, false, nine, nine - 5, 720, &due, &next) == YC_AUTO_WAIT && next == nine);
    CHECK(yc_auto_due(&c, &clock, nine, 0, false, nine, nine + 5, 720, &due, &next) == YC_AUTO_RUN && due == nine && next == 0);
    CHECK(yc_auto_due(&c, &clock, nine, 0, false, nine, nine + 13 * 3600, 720, &due, &next) == YC_AUTO_MISSED && next == 0);
    CHECK(yc_auto_due(&c, &clock, 0, nine - 1, true, nine, nine + 5, 720, &due, &next) == YC_AUTO_GIVEN_UP && next == 0);
    CHECK(yc_auto_due(&c, &clock, 0, nine - 1, false, nine, nine + 5, 720, &due, &next) == YC_AUTO_OVER && next == 0);
    CHECK(yc_auto_due(&c, &clock, 0, nine + 86400, true, nine, nine + 5, 720, &due, &next) == YC_AUTO_RUN && due == nine && next == nine + 86400);
}

void test_bot_check(void) {   /* BT6: what a check says: woken, skipped, the same, its first look, an error of its own; the new lines */
    CHECK(yc_check_decide(YC_CHECK_SUCCESS, true, 0, NULL, "x") == YC_CHECKED_RUN && yc_check_decide(YC_CHECK_SUCCESS, true, 1, NULL, "x") == YC_CHECKED_SKIP);
    CHECK(yc_check_decide(YC_CHECK_SUCCESS, false, 0, NULL, "") == YC_CHECKED_SKIP);
    CHECK(yc_check_decide(YC_CHECK_CHANGED, true, 0, NULL, "a") == YC_CHECKED_FIRST && yc_check_decide(YC_CHECK_CHANGED, true, 0, "a", "a") == YC_CHECKED_SAME);
    CHECK(yc_check_decide(YC_CHECK_CHANGED, true, 0, "a", "b") == YC_CHECKED_RUN && yc_check_decide(YC_CHECK_CHANGED, true, 0, "", "b") == YC_CHECKED_RUN);
    CHECK(yc_check_decide(YC_CHECK_CHANGED, true, 2, "a", "a") == YC_CHECKED_ERROR && yc_check_decide(YC_CHECK_CHANGED, false, 0, "a", "a") == YC_CHECKED_ERROR);
    char *s = yc_check_clip("one\ntwo\n\n");
    CHECK(!strcmp(s, "one\ntwo"));
    free(s);
    s = yc_check_clip("a\xff" "b\xe4\xb8");   /* no text: "?" for each such byte */
    CHECK(!strcmp(s, "a?b??"));
    free(s);
    s = yc_check_clip(NULL);
    CHECK(!*s);
    free(s);
    char *big = malloc(3u * 20000 + 1);
    for (int i = 0; i < 20000; i++) memcpy(big + 3 * i, "\xe4\xb8\xad", 3);
    big[60000] = 0;
    s = yc_check_clip(big);
    CHECK(strlen(s) <= YC_CHECK_MAX && yb_utf8_valid(s, strlen(s)) && strstr(s, "the rest is cut"));
    free(s); free(big);
    s = yc_check_added("a\nb\nb\n", "b\nc\na\nb\nb\r\nd", 1000);   /* b once more than before */
    CHECK(!strcmp(s, "c\nb\nd"));
    free(s);
    s = yc_check_added("a\nb", "b\n", 1000);
    CHECK(!*s);
    free(s);
    s = yc_check_added(NULL, "abc\nde", 5);
    CHECK(!strcmp(s, "abc"));   /* past the most: left out */
    free(s);
}

static void utc_to(int64_t t, struct tm *out) { time_t x = (time_t)t; gmtime_r(&x, out); }
static int64_t utc_from(struct tm *tm) { return (int64_t)timegm(tm); }

static char *auto_said(const char *json, bool update, bool *ok) {   /* its JSON, or what is wrong with it */
    static const yb_cron_clock utc = { utc_to, utc_from };
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    char *err = NULL, *out = yc_auto_args(yyjson_doc_get_root(d), update, 1766500000, &utc, &err);   /* 2025-12-23 14:26:40 */
    CHECK(!out != !err);
    *ok = out != NULL;
    yyjson_doc_free(d);
    return out ? out : err;
}

static bool auto_is(const char *json, bool update, const char *want) {
    bool ok;
    char *s = auto_said(json, update, &ok);
    bool same = ok && !strcmp(s, want);
    if (!same) fprintf(stderr, "  got %s\n", s);
    free(s);
    return same;
}

static bool auto_no(const char *json, bool update, const char *part) {   /* refused, its sentence naming part */
    bool ok;
    char *s = auto_said(json, update, &ok);
    bool named = !ok && strstr(s, part) && strlen(s) > 20;
    if (!named) fprintf(stderr, "  got %s\n", s);
    free(s);
    return named;
}

static bool ask_no(const char *json, const char *part) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    char *err = NULL, *out = yc_ask_args(yyjson_doc_get_root(d), &err);
    bool named = !out && err && strstr(err, part);
    free(out); free(err);
    yyjson_doc_free(d);
    return named;
}

void test_bot_wakebuf(void) {   /* plan 29 BR3: a command's lines, gathered and given */
    yc_wake w;
    memset(&w, 0, sizeof w);
#define FEED(t, s, m) yc_wake_feed(&w, t, s, strlen(s), m)
#define TAKE(t, want) do { char *g = yc_wake_take(&w, t); CHECK(!strcmp(g, want)); free(g); } while (0)
    FEED(100, "one\r\ntw", NULL);
    FEED(101, "o\n\n  \nthree", NULL);   /* (blank lines are none) */
    CHECK(!yc_wake_due(&w, 102.5) && yc_wake_due(&w, 103));
    TAKE(103, "one\ntwo");
    yc_wake_end(&w, 104, NULL);
    CHECK(!yc_wake_due(&w, 132) && yc_wake_due(&w, 133));   /* (30 s apart) */
    TAKE(133, "three");
    CHECK(!yc_wake_due(&w, 1000));
    TAKE(1000, "");
    for (int i = 0; i < 12; i++) FEED(2000 + i, "never quiet\n", NULL);
    CHECK(!yc_wake_due(&w, 2009.9) && yc_wake_due(&w, 2010));
    TAKE(2012, "never quiet\nnever quiet\nnever quiet\nnever quiet\nnever quiet\nnever quiet\nnever quiet\nnever quiet\nnever quiet\nnever quiet\nnever quiet\nnever quiet");
    FEED(3000, "fine\nERROR a\xff\xe4\xb8\nerror\nERR", "ERROR");
    FEED(3001, "OR b\n", "ERROR");
    TAKE(3010, "ERROR a???\nERROR b");
    for (int i = 0; i < 20000; i++) { char l[32]; yb_snprintf(l, sizeof l, "line %d\n", i); FEED(4000, l, NULL); CHECK(w.n <= YC_WAKE_KEPT && w.cap <= YC_WAKE_KEPT); }
    long dropped = w.dropped;
    char *g = yc_wake_take(&w, 4010), first[64];
    yb_snprintf(first, sizeof first, "[%ld earlier lines left out]\nline %ld\n", dropped, dropped);
    CHECK(dropped > 0 && !strncmp(g, first, strlen(first)) && strlen(g) <= YC_WAKE_GIVEN + 64 && w.n > 0 && !w.dropped);
    free(g);
    g = yc_wake_take_last(&w, 4050);
    CHECK(strlen(g) <= YC_WAKE_GIVEN + 64 && strstr(g, "earlier lines left out") && !strcmp(g + strlen(g) - 10, "line 19999") && !w.n && !w.p);
    free(g);
    yc_wake_free(&w);
    memset(&w, 0, sizeof w);
    yc_wake_add(&w, 1, "[request]", "{\n\n  \"a\\\": 1}\r\nx\0y\xff", 19);
    yc_wake_add(&w, 1, "[none]", NULL, 0);
    TAKE(4, "[request]\n{\n\n  \"a\\\": 1}\nx?y?\n[none]");
    char *whole = malloc(65536);
    memset(whole, 'z', 65536);
    yc_wake_add(&w, 50, "[big]", whole, 65536);
    yc_wake_add(&w, 50, "[next]", "n", 1);
    g = yc_wake_take(&w, 60);
    CHECK(strlen(g) > YC_WAKE_GIVEN - 400 && strlen(g) <= YC_WAKE_GIVEN + 64 && strstr(g, "z\n[cut here: it is longer]"));
    free(g);
    for (int i = 0; i < 40; i++) { yc_wake_add(&w, 70, "[big]", whole, 65536); CHECK(w.n <= YC_WAKE_KEPT); }
    while (w.n) { size_t was = w.n; g = yc_wake_take(&w, 80); CHECK(w.n < was && strlen(g) <= YC_WAKE_GIVEN + 64); free(g); }
    free(whole);
    char *big = malloc(3 * YC_WAKE_LINE + 1);
    for (size_t i = 0; i < YC_WAKE_LINE; i++) memcpy(big + 3 * i, "\xe4\xbd\xa0", 3);
    yc_wake_feed(&w, 5000, big, 3 * YC_WAKE_LINE, NULL);
    FEED(5000, "\nnext\n", NULL);
    g = yc_wake_take(&w, 5010);
    CHECK(strlen(g) > YC_WAKE_LINE - 8 && strlen(g) < YC_WAKE_LINE + 32 && yb_utf8_valid(g, strlen(g)) && strstr(g, " [cut]\nnext"));
    free(g); free(big);
    yc_wake_free(&w);
    g = yc_fence("out", "a</b></out></OUT>");
    CHECK(!strcmp(g, "<out>\na</b>< /out>< /OUT>\n</out>"));
    free(g);
#undef FEED
#undef TAKE
}

void test_bot_toolargs(void) {   /* BT5, BT7: what a bot says to its tools: its times, its fields, a sentence for each mistake */
    static const yb_cron_clock utc = { utc_to, utc_from };
    int64_t now = 1766500000;
    CHECK(yc_when_parse("2025-12-24 18:00", now, &utc) == 1766599200 && yc_when_parse("2025-12-24T18:00:30", now, &utc) == 1766599230);
    CHECK(yc_when_parse("2025-12-24T18:00Z", now, &utc) == 1766599200 && yc_when_parse("2025-12-24T18:00+08:00", now, &utc) == 1766599200 - 8 * 3600 &&
          yc_when_parse("2025-12-24T18:00:00.000-0330", now, &utc) == 1766599200 + 3 * 3600 + 1800);
    CHECK(yc_when_parse("18:00", now, &utc) == 1766512800 && yc_when_parse("9:05", now, &utc) == 1766567100);   /* (today still, tomorrow) */
    CHECK(yc_when_parse("+30m", now, &utc) == now + 1800 && yc_when_parse("+2 hours", now, &utc) == now + 7200 && yc_when_parse("+3d", now, &utc) == now + 3 * 86400);
    CHECK(yc_when_parse("2028-02-29 00:00", now, &utc) > 0 && yc_when_parse("2026-02-29 00:00", now, &utc) == 0);
    static const char *const BAD[] = { NULL, "", "tomorrow", "2025-12-24", "24:00", "12:60", "2025-13-01 10:00", "2025-12-24 18:00 PST", "+", "+0m", "+5y", "+99999999999999999999m", "2025-12-24T18:00+99:00", "12:3" };
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) CHECK(yc_when_parse(BAD[i], now, &utc) == 0);
    CHECK(auto_is("{\"name\":\"MR\",\"prompt\":\"look\",\"schedule\":\"* * * * *\",\"check\":\"glab mr\",\"check_when\":\"changed\",\"once\":true,\"until\":\"+1d\",\"runs_in\":\"main\",\"permission\":\"low\"}", false,
                  "{\"name\":\"MR\",\"prompt\":\"look\",\"schedule\":\"* * * * *\",\"until\":1766586400,\"once\":true,\"precheck\":\"glab mr\",\"check_when\":1,\"runs_in\":1,\"permission\":\"low\"}"));
    CHECK(auto_is("{\"name\":\"r\",\"prompt\":\"p\",\"at\":\"+10m\",\"schedule\":\"\",\"check\":null}", false, "{\"name\":\"r\",\"prompt\":\"p\",\"at\":1766500600}"));
    CHECK(auto_is("{\"id\":4,\"enabled\":\"false\",\"check\":\"\",\"until\":\"\"}", true, "{\"until\":0,\"precheck\":\"\",\"enabled\":false}"));
    CHECK(auto_no("null", false, "name") && auto_no("{}", false, "name") && auto_no("{\"name\":\"a\"}", false, "prompt") && auto_no("{\"name\":\"a\",\"prompt\":\"b\"}", false, "\"0 9 * * 1-5\""));
    CHECK(auto_no("{\"name\":\"a\",\"prompt\":\"b\",\"schedule\":\"every day\"}", false, "\"every day\"") && auto_no("{\"name\":\"a\",\"prompt\":\"b\",\"at\":\"noon\"}", false, "+30m"));
    CHECK(auto_no("{\"name\":\"a\",\"prompt\":\"b\",\"at\":\"2024-01-01 10:00\"}", false, "2025-12-23 14:26") && auto_no("{\"name\":\"a\",\"prompt\":\"b\",\"at\":\"+1h\",\"schedule\":\"* * * * *\"}", false, "not both"));
    CHECK(auto_no("{\"name\":\"a\",\"prompt\":\"b\",\"schedule\":\"* * * * *\",\"check_when\":\"changed\"}", false, "check_when goes with check") && auto_no("{\"cron\":\"x\"}", false, "\"cron\""));
    CHECK(auto_no("{\"id\":3}", true, "Nothing to change") && auto_no("{\"name\":7}", true, "text") && auto_no("{\"name\":\"a\\nb\"}", true, "one line") && auto_no("[1]", true, "object"));
    CHECK(auto_is("{\"name\":\"l\",\"prompt\":\"p\",\"watch\":\"tail -F a.log\",\"match\":\"ERROR\",\"schedule\":\"\"}", false, "{\"name\":\"l\",\"prompt\":\"p\",\"watch\":\"tail -F a.log\",\"match\":\"ERROR\"}"));   /* BR3 */
    CHECK(auto_is("{\"id\":3,\"match\":\"\"}", true, "{\"match\":\"\"}") && auto_no("{\"name\":\"l\",\"prompt\":\"p\",\"schedule\":\"* * * * *\",\"match\":\"x\"}", false, "goes with watch"));
    CHECK(auto_no("{\"name\":\"l\",\"prompt\":\"p\",\"watch\":\"x\",\"at\":\"+1h\"}", false, "no schedule or at") && auto_no("{\"name\":\"l\",\"prompt\":\"p\",\"watch\":\"x\",\"check\":\"y\"}", false, "not both") &&
          auto_no("{\"id\":3,\"watch\":\" \"}", true, "empty") && auto_no("{\"name\":\"l\",\"prompt\":\"p\",\"watch\":\"x\",\"match\":\"a\\nb\"}", false, "one line"));
    CHECK(auto_is("{\"name\":\"h\",\"prompt\":\"p\",\"hook\":true}", false, "{\"name\":\"h\",\"prompt\":\"p\",\"hook\":true}") && auto_no("{\"name\":\"h\",\"prompt\":\"p\",\"hook\":true,\"schedule\":\"* * * * *\"}", false, "nothing else") &&
          auto_no("{\"name\":\"h\",\"prompt\":\"p\",\"hook\":false}", false, "When?") && auto_no("{\"id\":1,\"hook\":\"new\"}", true, "true or false"));
    char *err = NULL;
    const char *q = "{\"question\":\"Merge it?\",\"options\":[\"Yes\",\"No\"],\"detail\":\"\"}";
    yyjson_doc *d = yyjson_read(q, strlen(q), 0);
    char *a = yc_ask_args(yyjson_doc_get_root(d), &err);
    CHECK(a && !err && !strcmp(a, "{\"question\":\"Merge it?\",\"options\":[\"Yes\",\"No\"]}"));
    free(a);
    yyjson_doc_free(d);
    CHECK(ask_no("{}", "question is needed") && ask_no("{\"question\":\"x\",\"options\":[\"a\"]}", "2 to 4") && ask_no("{\"question\":\"x\",\"options\":\"a,b\"}", "list") &&
          ask_no("{\"question\":\"x\",\"options\":[\"a\",3]}", "Each of options") && ask_no("{\"question\":\"x\",\"detail\":[]}", "detail"));
}

static bool purpose_is(const char *json, const char *want, const char *no) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    char *err = NULL, *out = yc_purpose_arg(yyjson_doc_get_root(d), &err);
    bool ok = want ? out && !err && !strcmp(out, want) : !out && err && strstr(err, no);
    free(out); free(err);
    yyjson_doc_free(d);
    return ok;
}

void test_bot_purpose(void) {   /* BT9: who it is, in its own words */
    CHECK(purpose_is("{\"purpose\":\"  You watch it.\\n\\n \"}", "You watch it.", NULL));
    CHECK(purpose_is("null", NULL, "needed") && purpose_is("{\"purpose\":\" \\n\"}", NULL, "needed") && purpose_is("{\"purpose\":3}", NULL, "needed") && purpose_is("{\"purpose\":\"a\\u0000b\"}", NULL, "NUL"));
    char *s = malloc(3 * YC_PURPOSE_MAX + 32), *p = s + yb_snprintf(s, 32, "{\"purpose\":\"");
    for (int i = 0; i < YC_PURPOSE_MAX; i++) { memcpy(p, "\xe4\xbd\xa0", 3); p += 3; }
    strcpy(p, "\"}");
    yyjson_doc *d = yyjson_read(s, strlen(s), 0);
    char *err = NULL, *out = yc_purpose_arg(yyjson_doc_get_root(d), &err);
    CHECK(out && strlen(out) == 3 * YC_PURPOSE_MAX);   /* (characters, not bytes) */
    free(out); free(err);
    yyjson_doc_free(d);
    strcpy(p, "x\"}");
    CHECK(purpose_is(s, NULL, "1500"));
    free(s);
    yc_evhead h;
    const char *first = YC_HEAD_FIRST_TEXT ", and this is the first time you meet.]";
    CHECK(yc_evhead_read(first, strlen(first), &h) == YC_HEAD_FIRST && !first[h.body]);
}

static bool says(const char *cron, int how, int day, int h, int h2, int m, int every) {
    yc_cron_say w = yc_cron_words(cron);
    return w.how == how && (!how || (w.day == day && w.h == h && w.h2 == h2 && w.m == m && w.every == every));
}
static void test_bot_cronsay(void) {   /* a schedule's shape, for its words */
    CHECK(says("* * * * *", YC_SAY_EACH, YC_SAY_DAILY, -1, -1, 0, 1) && says("*/7 9-18 * * 1-5", YC_SAY_EACH, YC_SAY_WORKDAYS, 9, 18, 0, 7));
    CHECK(says("0 * * * *", YC_SAY_EACH, YC_SAY_DAILY, -1, -1, 0, 60) && says("30 8 * * 1", YC_SAY_AT, 1, 8, -1, 30, 0) && says("0 0 * * *", YC_SAY_AT, YC_SAY_DAILY, 0, -1, 0, 0));
    CHECK(says("0 9 * * 1,3", YC_SAY_AT, YC_SAY_DAYS, 9, -1, 0, 0) && yc_cron_words("0 9 * * 1,3").days == 0x0a && yc_cron_words("0 9 * * 0,2-4").days == 0x1d);
    CHECK(says("0 9 * * 1,2,3,4,5", YC_SAY_AT, YC_SAY_WORKDAYS, 9, -1, 0, 0) && says("0 9 * * 0-6", YC_SAY_AT, YC_SAY_DAILY, 9, -1, 0, 0) && says("0 9 * * 7", YC_SAY_AT, 0, 9, -1, 0, 0));
    static const char *const raw[] = { "5 * * * *", "0 9,18 * * *", "0 9 1 * *", "0 9 * 1 *", "0 9 * * 1,", "0 9 * * 5-1", "0 9 * * 1-", "0 9 * * 8", "0 9 * * mon", "0 9 * * *  x", "60 9 * * *", "*/0 * * * *", "0 18-9 * * *", "-1 9 * * *", "", "@daily" };
    for (size_t i = 0; i < sizeof raw / sizeof raw[0]; i++) CHECK(says(raw[i], YC_SAY_RAW, 0, 0, 0, 0, 0));
    CHECK(yc_cron_words(NULL).how == YC_SAY_RAW);
}

static bool head_is(const char *text, int kind, const char *what, const char *who, const char *body) {
    yc_evhead h;
    if (yc_evhead_read(text, strlen(text), &h) != kind) return false;
    if (!kind) return true;
    return h.nwhat == strlen(what) && !memcmp(h.what, what, h.nwhat) && h.nwho == strlen(who) && !memcmp(h.who ? h.who : "", who, h.nwho) && !strcmp(text + h.body, body);
}
void test_bot_evhead(void) {   /* the line over what ycode brings to a bot, as a window shows it */
    CHECK(head_is("[ycode event: schedule \xc2\xb7 A \xc2\xb7 B \xc2\xb7 2026-12-24T09:00+0800 \xc2\xb7 caught up, 5 min late]\n\nlook\n\nat it", YC_HEAD_SCHEDULE, "A \xc2\xb7 B", "", "look\n\nat it"));
    CHECK(head_is("[ycode event: Telegram \xc2\xb7 private chat \xc2\xb7 2026-12-24T09:00+0800 \xc2\xb7 from Ann (B) (your owner)]\n\nhi", YC_HEAD_CHANNEL, "Telegram", "Ann (B)", "hi"));
    CHECK(head_is("[ycode: your owner answers what you asked them (question 3: \"Merge \"it\"?\")]\n\nYes", YC_HEAD_ANSWER, "Merge \"it\"?", "", "Yes"));
    CHECK(head_is("[ycode: your owner did not answer in 14 days.]", YC_HEAD_NOTE, "your owner did not answer in 14 days.", "", ""));
    CHECK(head_is("[ycode event: schedule]", 0, "", "", "") && head_is("hello [ycode: x]", 0, "", "", "") && head_is("[ycode event: a \xc2\xb7 b]\n\nx", 0, "", "", "") && head_is("", 0, "", "", ""));
}

/* BR2: what becomes of a skill after a turn; its SKILL.md's start; its changes line by line; what a session is told */
static void test_bot_skills(void) {
#define DECIDE(...) yc_bsk_decide(&(yc_bsk_state){ __VA_ARGS__ })
    yc_bsk_do d = DECIDE(.there = true, .sig = 5, .owner = true);
    CHECK(d.act == YC_BSKD_TAKE);
    CHECK(DECIDE(.there = true, .sig = 5).act == YC_BSKD_WAIT);   /* not the owner's turn */
    CHECK(DECIDE(.there = true, .sig = 5, .own = true, .live_sig = 5).act == YC_BSKD_NOTHING);
    CHECK(DECIDE(.there = true, .sig = 6, .own = true, .live_sig = 5).act == YC_BSKD_WAIT);
    CHECK(DECIDE(.there = true, .sig = 6, .own = true, .live_sig = 5, .owner = true).act == YC_BSKD_TAKE);
    /* what waits does not go live with the owner's next turn, as it was or written on */
    CHECK(DECIDE(.there = true, .sig = 6, .waits = true, .wait_sig = 6, .owner = true).act == YC_BSKD_NOTHING);
    d = DECIDE(.there = true, .sig = 7, .waits = true, .wait_sig = 6, .owner = true);
    CHECK(d.act == YC_BSKD_WAIT && !d.unwait);
    d = DECIDE(.there = true, .sig = 5, .own = true, .live_sig = 5, .waits = true, .wait_sig = 6);   /* put back as it was: nothing waits */
    CHECK(d.act == YC_BSKD_NOTHING && d.unwait);
    /* taken out */
    CHECK(DECIDE(.own = true, .owner = true).act == YC_BSKD_GONE && DECIDE(.own = true).act == YC_BSKD_PUT_BACK && DECIDE(.waits = true).unwait);
    CHECK(DECIDE(.installed = true, .owner = true).act == YC_BSKD_NOTHING);   /* (one its owner installed: never in the bot's folder) */
    /* refused, once a version; another's hand in it is remembered */
    d = DECIDE(.there = true, .sig = 5, .installed = true, .owner = true);
    CHECK(d.act == YC_BSKD_REFUSE && d.why == YC_BSKW_TAKEN && !d.other);
    d = DECIDE(.there = true, .sig = 5, .why = YC_BSKW_NO_META);
    CHECK(d.act == YC_BSKD_REFUSE && d.why == YC_BSKW_NO_META && d.other);
    CHECK(DECIDE(.there = true, .sig = 5, .why = YC_BSKW_NO_META, .refused = true, .refused_sig = 5).act == YC_BSKD_NOTHING);
    d = DECIDE(.there = true, .sig = 6, .refused = true, .refused_other = true, .refused_sig = 5, .owner = true);
    CHECK(d.act == YC_BSKD_WAIT && d.unrefuse);
    CHECK(DECIDE(.there = true, .sig = 6, .refused = true, .refused_sig = 5, .owner = true).act == YC_BSKD_TAKE);
    d = DECIDE(.there = true, .sig = 7, .why = YC_BSKW_LINK, .waits = true, .wait_sig = 6, .owner = true);
    CHECK(d.act == YC_BSKD_REFUSE && d.unwait && d.other);
    /* the most there are: a new one refused, one of them still changed */
    CHECK(DECIDE(.there = true, .sig = 5, .full = true, .owner = true).why == YC_BSKW_FULL);
    CHECK(DECIDE(.there = true, .sig = 6, .own = true, .live_sig = 5, .full = true, .owner = true).act == YC_BSKD_TAKE);
    CHECK(DECIDE(.there = true, .why = YC_BSKW_UNREAD, .own = true, .live_sig = 5, .owner = true).act == YC_BSKD_NOTHING);   /* (not read just now) */
#undef DECIDE
    static const char ok[] = "---\nname: weekly\ndescription: How the week is told\n---\nBody\n", none[] = "# Weekly\n", nodesc[] = "---\nname: weekly\n---\n";
    char desc[64];
    CHECK(yc_bsk_meta("weekly", ok, sizeof ok - 1, desc, sizeof desc) == YC_BSKW_OK && !strcmp(desc, "How the week is told"));
    CHECK(yc_bsk_meta("daily", ok, sizeof ok - 1, NULL, 0) == YC_BSKW_NAME && yc_bsk_meta("weekly", none, sizeof none - 1, NULL, 0) == YC_BSKW_NO_META);
    CHECK(yc_bsk_meta("weekly", nodesc, sizeof nodesc - 1, NULL, 0) == YC_BSKW_NO_META && yc_bsk_meta("weekly", NULL, 0, desc, sizeof desc) == YC_BSKW_NO_META && !desc[0]);
    for (int w = 1; w < YC_BSKW_KINDS; w++) CHECK(*yc_bsk_why_words(w));
    static const struct { const char *a, *b, *d; } T[] = {
        { "a\nb\nc\n", "a\nX\nc\n", "  a\n- b\n+ X\n  c\n" }, { "", "a\n", "+ a\n" }, { "a\nb", "a\nb", "  a\n  b\n" }, { "a\nb\n", "b\n", "- a\n  b\n" },
        { "a\n", "a\nb", "  a\n+ b\n" }, { "1\n2\n3\n4\n5\n", "1\n3\n4\nx\n5\n", "  1\n- 2\n  3\n  4\n+ x\n  5\n" }, { "", "", "" }, { "a\n", "", "- a\n" } };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        char *s = yc_bsk_diff(T[i].a, strlen(T[i].a), T[i].b, strlen(T[i].b));
        CHECK(s && !strcmp(s, T[i].d));
        if (s && strcmp(s, T[i].d)) fprintf(stderr, "  diff %zu: %s\n", i, s);
        free(s);
    }
    static const char v1[] = "a\x1f" "1\x1f/s/a/SKILL.md\x1fOne\n" "b\x1f" "2\x1f/s/b/SKILL.md\x1fTwo\n", v2[] = "b\x1f" "3\x1f/s/b/SKILL.md\x1fTwo b\n" "ab\x1f" "1\x1f/s/ab/SKILL.md\x1fThree\n";
    CHECK(!yc_bsk_delta(v1, v1) && !yc_bsk_delta("", "") && !yc_bsk_delta(NULL, ""));
    char *s = yc_bsk_delta(v1, v2);
    CHECK(s && !strcmp(s, "[ycode: your skills changed since this session began.\nNew:\n- ab: Three (read /s/ab/SKILL.md before you use it)\n"
                          "Changed:\n- b: Two b (read /s/b/SKILL.md before you use it)\nNo longer there: a]\n\n"));
    free(s);
    s = yc_bsk_delta(NULL, v1);
    CHECK(s && strstr(s, "[ycode: your skills.\n- a: One (read") && strstr(s, "- b: Two"));
    free(s);
    s = yc_bsk_list(v1);
    CHECK(s && !strcmp(s, "- a: One (read /s/a/SKILL.md before you use it)\n- b: Two (read /s/b/SKILL.md before you use it)\n"));
    free(s);
    CHECK(!yc_bsk_list("") && !yc_bsk_list(NULL));
}
