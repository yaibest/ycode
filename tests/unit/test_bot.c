/* A bot's name (core/bot/botfiles.c): what may go into its files and its project's name; its AGENTS.md: SOUL.md and
 * MEMORY.md in it, MEMORY.md's first 200 lines only, the bot asked to tidy it past them. */
#include "unit.h"
#include "core/core_internal.h"
#include "text/cron.h"
#include <time.h>
#include <stdlib.h>
#include <string.h>

void test_bot_schedule(void);
void test_bot_check(void);

void test_bot(void) {
    test_bot_schedule();
    test_bot_check();
    const char *good[] = { "Daily report", "值班", "日报 bot-2", "Zoë", "レビュー", "a", "x-1" };
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) CHECK(yc_bot_name_ok(good[i]));
    const char *bad[] = { NULL, "", " lead", "trail ", "two\nlines", "a/b", "..", "a\\b", "tab\there", "-", "   ",
                          "\xff\xfe", "\xc0\xaf", "emoji \xf0\x9f\x98\x80", "quote\"", "x\x7f",
                          "an extremely long bot name that goes past forty characters" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(!yc_bot_name_ok(bad[i]));
    char *md = yc_bot_agents_md("Daily", "You write the daily report.", 27, "- the owner likes short answers\n", 32);
    CHECK(md && strstr(md, "# Daily") && strstr(md, "You write the daily report.") && strstr(md, "the owner likes short answers") &&
          strstr(md, "NO_REPLY") && !strstr(md, "only its first"));
    free(md);
    md = yc_bot_agents_md("Daily", NULL, 0, NULL, 0);
    CHECK(md && strstr(md, "(empty)") && strstr(md, "(nothing yet)"));
    free(md);
    yb_buf b = { 0 };
    for (int i = 0; i < 260; i++) { char line[32]; snprintf(line, sizeof line, "fact %d\n", i); yb_buf_puts(&b, line); }
    md = yc_bot_agents_md("Daily", "x", 1, b.p, b.len);
    CHECK(md && strstr(md, "fact 199\n") && !strstr(md, "fact 200\n") && strstr(md, "only its first 200 lines"));
    free(md);
    yb_buf_free(&b);
    char nul[] = { 'a', 0, 'b' };   /* a NUL in a file: left out, the rest kept */
    md = yc_bot_agents_md("Daily", nul, 3, NULL, 0);
    CHECK(md && strstr(md, "ab"));
    free(md);
    /* a bot by its role: its memory not in AGENTS.md (its instructions carry it, the changes come with a message) */
    md = yc_bot_agents_md_ex("Daily", true, NULL, 0, "- the owner likes short answers\n", 32);
    CHECK(md && !strstr(md, "short answers") && strstr(md, "[ycode: your MEMORY.md changed"));
    free(md);
    for (int i = 0; i < 260; i++) { char line[32]; snprintf(line, sizeof line, "fact %d\n", i); yb_buf_puts(&b, line); }
    char *view = yc_bot_memory_view(b.p, b.len);   /* what its threads are given: the first 200 lines, said */
    CHECK(view && strstr(view, "fact 199\n") && !strstr(view, "fact 200\n") && strstr(view, "only its first 200 lines"));
    free(view);
    yb_buf_free(&b);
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
