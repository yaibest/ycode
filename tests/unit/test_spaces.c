/* Spaces (batch 23): client/spaces.c -- EV_SPACES read, the projects grouped by their folders, the names. */
#include "unit.h"
#include "client/spaces.h"
#include <string.h>

void test_spaces(void) {
    ycs_space s[4];
    const char *b = "3\tWork\n12\t\xe5\xad\xa6\xe4\xb9\xa0\nx\tno\n7\n0\tzero\n9\t\n5\tlast";
    CHECK(ycs_read(b, strlen(b), s, 4) == 3 && s[0].id == 3 && !strcmp(s[0].name, "Work") && s[1].id == 12 && s[2].id == 5 && !strcmp(s[2].name, "last"));
    CHECK(ycs_read(b, strlen(b), s, 1) == 1 && ycs_read(NULL, 0, s, 4) == 0 && ycs_read("1\ta\0b\n", 6, s, 4) == 0);
    {   /* a name past its length: cut at a whole character */
        char big[400] = "1\t";
        for (int i = 0; i < 100; i++) strcat(big, "\xe5\xad\xa6");
        CHECK(ycs_read(big, strlen(big), s, 4) == 1 && strlen(s[0].name) == 159);
    }
    size_t n = 0;
    CHECK(ycs_parent("/a/b", &n) && n == 2 && !ycs_parent("/a", &n) && !ycs_parent("/", &n) && !ycs_parent("", &n) && !ycs_parent(NULL, &n));
    CHECK(ycs_parent("C:\\Work\\x\\", &n) && n == 7 && !ycs_parent("C:\\x", &n) && !ycs_parent("C:/x", &n));
    CHECK(ycs_parent("/a/b\\c", &n) && n == 2);   /* a backslash in a name here is a name's */
    char name[YCS_NAME_CAP];
    ycs_parent_name("/Work/XiaoJu/api", name); CHECK(!strcmp(name, "XiaoJu"));
    ycs_parent_name("D:\\Src\\one", name); CHECK(!strcmp(name, "Src"));

    /* the folders of a person with 18 projects: two groups, two left */
    const char *p[18] = { "/W/Work/XiaoJu/a", "/W/Idea/ycode", "/W/Work/XiaoJu/b", "/W/Godot/game", "/W/Work/XiaoJu/c", "/W/Idea/x", "/W/Work/XiaoJu/d",
                          "/W/Work/XiaoJu/e", "/W/Idea/y", "/W/Work/XiaoJu/f", "/W/Work/XiaoJu/g", "/W/Agent/one", "/W/Idea/z", "/W/Work/XiaoJu/h",
                          "/W/Idea/u", "/W/Work/XiaoJu/i", "/W/Idea/v/", "/W/Work/XiaoJu/j" };
    bool in[18] = { false };
    int of[18];
    ycs_group g[8];
    CHECK(ycs_tidy(p, in, 18, NULL, 0, of, g, 8) == 2 && !strcmp(g[0].name, "XiaoJu") && g[0].count == 10 && !strcmp(g[1].name, "Idea") && g[1].count == 6);
    CHECK(of[3] == -1 && of[11] == -1 && of[1] == 1 && of[16] == 1 && of[17] == 0);
    /* ones in a space left alone; a name taken gets a number; two folders of one name */
    in[1] = in[5] = in[8] = in[12] = in[14] = true;
    const char *taken[2] = { "xiaoju", "XiaoJu 2" };
    CHECK(ycs_tidy(p, in, 18, taken, 2, of, g, 8) == 1 && !strcmp(g[0].name, "XiaoJu 3") && of[16] == -1 && of[1] == -1);
    const char *q[6] = { "/a/src/1", "/b/src/1", "/a/src/2", "/b/src/2", "/r", "/s" };
    bool none[6] = { false };
    CHECK(ycs_tidy(q, none, 6, NULL, 0, of, g, 8) == 2 && !strcmp(g[0].name, "src") && !strcmp(g[1].name, "src 2") && of[4] == -1);
    CHECK(ycs_tidy(q, none, 6, NULL, 0, of, g, 1) == 1 && of[1] == -1);   /* at the most groups */
    const char *w[3] = { "C:\\Work\\a", "c:/work/b", "D:\\Work\\c" };
    CHECK(ycs_tidy(w, none, 3, NULL, 0, of, g, 8) == 1 && of[0] == 0 && of[1] == 0 && of[2] == -1);

    static const char *const shorts[][2] = { { "code", "code" }, { "XiaoJu", "XiaoJu" }, { "frontend", "fron" }, { "client-a", "CA" }, { "client-b", "CB" },
                                             { "New space 2", "NS2" }, { "a 12345 b", "AB" }, { "", "" }, { NULL, "" }, { "- -", "" }, { "\xe5\xb0\x8f\xe6\x95\x99", "\xe5\xb0\x8f\xe6\x95\x99" },
                                             { "\xe5\x89\x8d\xe7\xab\xaf\xe9\xa1\xb9\xe7\x9b\xae", "\xe5\x89\x8d\xe7\xab\xaf" },
                                             { "\xe6\x96\xb0\xe7\xa9\xba\xe9\x97\xb4 2", "\xe6\x96\xb0" "2" } };
    for (size_t i = 0; i < sizeof shorts / sizeof *shorts; i++) {
        char sh[YCS_SHORT_CAP];
        ycs_short(shorts[i][0], sh);
        CHECK(!strcmp(sh, shorts[i][1]));
    }
    char longest[200] = "";
    for (int i = 0; i < 45; i++) strcat(longest, "\xe5\xad\xa6");
    ycs_free_name(longest, NULL, 0, name); CHECK(ycs_chars(name) == YC_SPACE_NAME);
    const char *full[1] = { name };
    char again[YCS_NAME_CAP];
    ycs_free_name(longest, full, 1, again); CHECK(ycs_chars(again) == YC_SPACE_NAME && !strcmp(again + strlen(again) - 2, " 2"));

    int64_t sp[6] = { 4, 9, 4, 0, 1, 1 };
    CHECK(ycs_beside("/a/src/new", q, sp, 6) == 4 && ycs_beside("/b/src/new", q, sp, 6) == 9 && ycs_beside("/c/new", q, sp, 6) == 0 && ycs_beside("/new", q, sp, 6) == 0);
    sp[2] = 9;
    CHECK(ycs_beside("/a/src/new", q, sp, 6) == 0);   /* as many in each: none */
}
