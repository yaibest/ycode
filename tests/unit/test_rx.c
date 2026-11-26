/* text/rx.c: syntax, captures, leftmost-first, lazy and counted repetition, folding. */
#include "unit.h"
#include "text/rx.h"
#include <stdio.h>
#include <string.h>

/* the group g of the first match of p in s, "" none, "<no>" when nothing matches */
static const char *grp(const char *p, const char *s, int g) {
    static char out[256];
    yc_rx *rx = yc_rx_new(p);
    yc_rx_match m;
    if (!rx) return "<bad>";
    if (!yc_rx_find(rx, s, strlen(s), 0, &m)) { yc_rx_free(rx); return "<no>"; }
    if (m.start[g] < 0) snprintf(out, sizeof out, "<unset>");
    else snprintf(out, sizeof out, "%.*s", (int)(m.end[g] - m.start[g]), s + m.start[g]);
    yc_rx_free(rx);
    return out;
}

static const char *named(const char *p, const char *s, const char *name) {
    yc_rx *rx = yc_rx_new(p);
    int g = yc_rx_group(rx, name);
    yc_rx_free(rx);
    return g < 0 ? "<noname>" : grp(p, s, g);
}

void test_rx(void) {
    CHECK(!strcmp(grp("b+", "abbbc", 0), "bbb"));
    CHECK(!strcmp(grp("b+?", "abbbc", 0), "b"));                       /* lazy */
    CHECK(!strcmp(grp("a|ab", "ab", 0), "a"));                          /* leftmost-first, not longest */
    CHECK(!strcmp(grp("(a+)(b*)", "xaab", 1), "aa") && !strcmp(grp("(a+)(b*)", "xaab", 2), "b"));
    CHECK(!strcmp(grp("^#{1,6}\\s+(.*?)\\s*#*\\s*$", "## Title ##", 1), "Title"));   /* Winc's heading */
    CHECK(!strcmp(grp("x{2}", "xxx", 0), "xx") && !strcmp(grp("x{2,}", "xxxx", 0), "xxxx") && !strcmp(grp("x{1,2}?", "xxx", 0), "x"));
    CHECK(!strcmp(grp("\\bfn\\b", "afn fn", 0), "fn") && !strcmp(grp("o\\B", "foo", 0), "o"));
    CHECK(!strcmp(grp("(?i)select", "SeLeCt *", 0), "SeLeCt"));
    CHECK(!strcmp(grp("\\b(?i:create)\\s+x", "CREATE x", 0), "CREATE x") && !strcmp(grp("(?i:a)b", "AB", 0), "<no>"));   /* folded in the group only */
    CHECK(!strcmp(grp("[\\w$--\\d][\\w$]*", "9abc1", 0), "abc1"));     /* Winc's IDENT: no digit first */
    CHECK(!strcmp(grp("[^a-c]+", "abcxyz", 0), "xyz") && !strcmp(grp("[a\\-z]+", "q-a-z", 0), "-a-z"));
    CHECK(!strcmp(named("^\\s*(?P<kw>fn|struct)\\s+(?P<name>\\w+)", "  struct Point {", "name"), "Point"));
    CHECK(!strcmp(grp("(a)|b", "b", 1), "<unset>"));                    /* a group that took no part */
    CHECK(!strcmp(grp("^a", "ba", 0), "<no>") && !strcmp(grp("a$", "ab", 0), "<no>"));
    CHECK(!strcmp(grp("(a*)*b", "aab", 0), "aab"));                     /* an empty loop ends */
    CHECK(!strcmp(grp("\\w+", "名字x", 0), "名字x"));                     /* UTF-8 bytes are word bytes */
    CHECK(yc_rx_new("(") == NULL && yc_rx_new("a)") == NULL && yc_rx_new("[a") == NULL && yc_rx_new("(?=a)") == NULL);
    yc_rx *rx = yc_rx_new("o");
    yc_rx_match m;
    CHECK(yc_rx_find(rx, "foo", 3, 2, &m) && m.start[0] == 2);           /* from a position */
    yc_rx_free(rx);
}
