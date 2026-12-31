/* A tiny test harness: CHECK counts failures, the suites live in test_*.c. */
#ifndef YC_UNIT_H
#define YC_UNIT_H
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef _WIN32   /* POSIX's time calls under the Windows CRT's names */
#define timegm _mkgmtime
static inline struct tm *unit_gmtime_r(const time_t *t, struct tm *out) { return gmtime_s(out, t) ? NULL : out; }
#define gmtime_r unit_gmtime_r
#endif

/* An environment variable set or removed for a test, on every platform (Windows has no setenv; tools/check-deps.sh
 * keeps the tests to these). A time zone is written the POSIX way ("CST-8"): the Windows CRT reads no IANA names
 * ("Asia/Shanghai" is UTC there); unit_tzset after changing TZ */
static inline void unit_setenv(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}
static inline void unit_unsetenv(const char *name) {
#ifdef _WIN32
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
}
static inline void unit_tzset(void) {
#ifdef _WIN32
    _tzset();
#else
    tzset();
#endif
}

extern int unit_checks, unit_failures;

/* a fresh folder under the temporary directory, "<tmp>/<prefix>-XXXXXX" made (main.c); NULL when it fails. And one
 * removed with what is in it */
char *unit_tmpdir(char *buf, size_t cap, const char *prefix);
void unit_rmtree(const char *dir);
#define CHECK(cond) do { unit_checks++; if (!(cond)) { unit_failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

void test_fonts(void);
void test_theme(void);
void test_icons(void);
void test_bookmarks(void);
void test_runconfig(void);
void test_store(void);
void test_spaces(void);
void test_dockdrop(void);
void test_app(void);
void test_changelog(void);
void test_update(void);
void test_bridgeline(void);
void test_roles(void);
void test_skills(void);
void test_isolate(void);
void test_service(void);
void test_botpack(void);
void test_look(void);
void test_bot(void);
void test_memlines(void);
void test_telegram(void);
void test_feishu(void);
void test_channels(void);
void test_checkpoint(void);
void test_turnback(void);
void test_tilefx(void);
void test_wire(void);
void test_wire_compact(void);
void test_wire_zstd(void);
void test_import(void);
void test_handoff(void);
void test_textjob(void);
void test_intro(void);
void test_lead(void);
void test_tasktext(void);
void test_usage(void);
void test_quota(void);
void test_ignorepat(void);
void test_path_absolute(void);
void test_path_expand(void);
void test_path_under(void);
void test_wtname(void);
void test_lint(void);
void test_models(void);
void test_route(void);
void test_ssh(void);
void test_hold(void);
void test_chan(void);
void test_toolflow(void);
void test_platform(void);
void test_desk_platform(void);
void test_platform_address(void);
void test_claim_code(void);
void test_link_web_base(void);
void test_i18n(void);
void test_linediff(void);
void test_brandfill(void);
void test_items(void);
void test_owntool(void);
void test_trees(void);
void test_res(void);
void test_res_home(void);
void test_net(void);

#endif
