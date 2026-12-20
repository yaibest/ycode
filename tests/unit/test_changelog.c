/* The changelog the app carries (text/changelog.c): a file's front matter and summary, the versions a build shows, when
 * a start tells of an update; and the repository's own files read. */
#include "unit.h"
#include "text/changelog.h"
#include <string.h>

static bool eq(const char *s, size_t n, const char *want) { return n == strlen(want) && !memcmp(s, want, n); }

static void parse(void) {
    yb_changelog_entry e;
    const char *a = "---\nversion: \"0.8.1\"\ndate: 2026-12-18\nreleased: true\n---\nFirst line\nsecond line.\n\n## Part\n- one\n";
    CHECK(yb_changelog_parse(a, strlen(a), &e));
    CHECK(eq(e.version, e.nversion, "0.8.1") && eq(e.date, e.ndate, "2026-12-18") && e.released);
    CHECK(eq(e.summary, e.nsummary, "First line\nsecond line."));
    CHECK(eq(e.body, e.nbody, "First line\nsecond line.\n\n## Part\n- one"));
    /* CRLF, a BOM, single quotes, not released, blank lines before the body */
    const char *b = "\xef\xbb\xbf---\r\nversion: '1.0.0'\r\nreleased: false\r\n---\r\n\r\n\r\nHello.\r\n";
    CHECK(yb_changelog_parse(b, strlen(b), &e) && eq(e.version, e.nversion, "1.0.0") && !e.released && !e.ndate);
    CHECK(eq(e.summary, e.nsummary, "Hello."));
    /* a body that starts with a heading or a list: no summary */
    const char *c = "---\nversion: 1.0.0\n---\n## New\n- a\n";
    CHECK(yb_changelog_parse(c, strlen(c), &e) && e.nsummary == 0 && eq(e.body, e.nbody, "## New\n- a"));
    const char *d = "---\nversion: 1.0.0\n---\n- a\n- b\n";
    CHECK(yb_changelog_parse(d, strlen(d), &e) && e.nsummary == 0);
    /* a paragraph up to a heading with no blank line */
    const char *f = "---\nversion: 1.0.0\n---\nText\n## H\n";
    CHECK(yb_changelog_parse(f, strlen(f), &e) && eq(e.summary, e.nsummary, "Text"));
    /* an empty body */
    const char *g = "---\nversion: 1.0.0\n---\n";
    CHECK(yb_changelog_parse(g, strlen(g), &e) && e.nbody == 0 && e.nsummary == 0);
    /* refused: no front matter, not closed, no version; a length that cuts the fence off */
    const char *bad[] = { "", "version: 1.0.0\n", "---\nversion: 1.0.0\n", "---\ndate: 2026-01-01\n---\nx\n", "--\nversion: 1\n--\n" };
    for (int i = 0; i < (int)(sizeof bad / sizeof bad[0]); i++) CHECK(!yb_changelog_parse(bad[i], strlen(bad[i]), &e));
    CHECK(!yb_changelog_parse(a, 20, &e) && !yb_changelog_parse(NULL, 0, &e));
    /* a length short of the NUL is kept to: the summary stops where the length does */
    CHECK(yb_changelog_parse(a, strlen("---\nversion: \"0.8.1\"\ndate: 2026-12-18\nreleased: true\n---\nFirst"), &e) && eq(e.summary, e.nsummary, "First"));
}

static void pick(void) {
    static const yb_changelog_file fs[] = {
        { "0.2.0", "en", "", 0 }, { "0.2.0", "zh", "", 0 }, { "0.10.0", "en", "", 0 }, { "0.9.0", "zh", "", 0 },
        { "0.9.0", "en", "", 0 }, { "0.3.0", "en", "", 0 }, { "1.0.0", "en", "", 0 }, { "0.9.1", "fr", "", 0 }, { "bad", "en", "", 0 },
    };
    int n = (int)(sizeof fs / sizeof fs[0]), out[YB_CHANGELOG_SHOW];
    /* 0.10.0: newest first, no newer one (1.0.0), Chinese where there is one, English else; no French, no "bad" */
    int k = yb_changelog_pick(fs, n, "0.10.0", "zh", out, YB_CHANGELOG_SHOW);
    CHECK(k == 4);
    if (k == 4) {
        CHECK(!strcmp(fs[out[0]].version, "0.10.0") && !strcmp(fs[out[0]].lang, "en"));
        CHECK(!strcmp(fs[out[1]].version, "0.9.0") && !strcmp(fs[out[1]].lang, "zh"));
        CHECK(!strcmp(fs[out[2]].version, "0.3.0"));
        CHECK(!strcmp(fs[out[3]].version, "0.2.0") && !strcmp(fs[out[3]].lang, "zh"));
    }
    k = yb_changelog_pick(fs, n, "0.10.0", "en", out, YB_CHANGELOG_SHOW);
    CHECK(k == 4 && !strcmp(fs[out[1]].lang, "en") && !strcmp(fs[out[3]].lang, "en"));
    /* a preview shows its release's file */
    k = yb_changelog_pick(fs, n, "1.0.0-beta.1", "en", out, YB_CHANGELOG_SHOW);
    CHECK(k == 5 && !strcmp(fs[out[0]].version, "1.0.0"));
    k = yb_changelog_pick(fs, n, "0.9.5", "en", out, YB_CHANGELOG_SHOW);
    CHECK(k == 3 && !strcmp(fs[out[0]].version, "0.9.0"));
    /* at most max: the newest kept */
    k = yb_changelog_pick(fs, n, "1.0.0", "en", out, 2);
    CHECK(k == 2 && !strcmp(fs[out[0]].version, "1.0.0") && !strcmp(fs[out[1]].version, "0.10.0"));
    /* nothing: no version, an older one than all, no files */
    CHECK(yb_changelog_pick(fs, n, "dev", "en", out, YB_CHANGELOG_SHOW) == 0);
    CHECK(yb_changelog_pick(fs, n, "0.1.0", "en", out, YB_CHANGELOG_SHOW) == 0);
    CHECK(yb_changelog_pick(NULL, 0, "1.0.0", "en", out, YB_CHANGELOG_SHOW) == 0);
}

static void is_update(void) {
    CHECK(yb_changelog_is_update("0.8.0", "0.8.1") == 1);
    CHECK(yb_changelog_is_update("0.9.0-beta.1", "0.9.0-beta.2") == 1 && yb_changelog_is_update("0.9.0-beta.2", "0.9.0") == 1);
    CHECK(yb_changelog_is_update("0.8.1", "0.8.1") == 0 && yb_changelog_is_update("0.9.0", "0.8.1") == 0);   /* the same; a downgrade */
    CHECK(yb_changelog_is_update("", "0.8.1") == 0 && yb_changelog_is_update(NULL, "0.8.1") == 0);           /* a first run */
}

/* the repository's files: each read, its version the one its name says, released ones dated */
static void ours(void) {
    static const char *const names[] = { "0.2.0.en", "0.2.0.zh", "0.8.1.en", "0.8.1.zh" };
    for (int i = 0; i < (int)(sizeof names / sizeof names[0]); i++) {
        char path[1024], buf[65536];
        snprintf(path, sizeof path, "%s/changelog/%s.md", YCODE_SOURCE_DIR, names[i]);
        FILE *f = fopen(path, "rb");
        CHECK(f != NULL);
        if (!f) continue;
        size_t n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        yb_changelog_entry e;
        CHECK(yb_changelog_parse(buf, n, &e));
        CHECK(e.nversion == 5 && !memcmp(e.version, names[i], 5) && e.released && e.ndate == 10 && e.nsummary > 0 && e.nbody > e.nsummary);
    }
}

void test_changelog(void) {
    parse();
    pick();
    is_update();
    ours();
}
