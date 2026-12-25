/* What a bot's look says, read (core/bot/lookrule.c, plan 29 BR7): the suggestions, nothing in them that is not seen; the same said
 * again; when it is time for one. */
#include "core/bot/lookrule.h"
#include "base/util.h"
#include "unit.h"
#include <stdlib.h>
#include <string.h>

static int reads(const char *s, yc_suggestion out[YC_LOOK_MAX]) { return yc_look_parse(s, strlen(s), out); }

void test_look(void) {
    yc_suggestion o[YC_LOOK_MAX];
    CHECK(reads("[]", o) == 0 && reads("Nothing:\n[ ]\n", o) == 0);
    CHECK(reads("", o) == -1 && reads("none", o) == -1 && reads("[1, 2]", o) == -1 && reads("[{\"do\": \"a\"", o) == -1 && reads("[{\"why\":\"b\"}]", o) == -1);
    CHECK(reads("See [this] first:\n```json\n[{\"do\": \" Merge\\n it \", \"why\": \"left  there\"}]\n```", o) == 1 && !strcmp(o[0].what, "Merge it") && !strcmp(o[0].why, "left there"));
    /* what would not be seen by who agrees to it: taken out (no width, turning the text around, tags, a control character) */
    CHECK(reads("[{\"do\":\"a\\u200bb\\u202ec\\u0007d\\ufefe\\udb40\\udc41e\",\"why\":\"\\u4e2d\\u3000\\u6587\"}]", o) == 1 && !strcmp(o[0].why, "\xe4\xb8\xad \xe6\x96\x87"));
    CHECK(!strstr(o[0].what, "\xe2\x80\x8b") && !strstr(o[0].what, "\xe2\x80\xae") && !strchr(o[0].what, 7) && !strstr(o[0].what, "\xf3\xa0"));
    CHECK(reads("[{\"do\":\"one\"},{\"do\":\"One.\"},{\"do\":\"2\"},{\"do\":\"3\"},{\"do\":\"\"},{\"do\":\"4\"},{\"do\":\"5\"},{\"do\":\"6\"}]", o) == 5 && !strcmp(o[4].what, "5"));
    char *big = malloc(9000);
    strcpy(big, "[{\"do\":\"");
    for (int i = 0; i < 1000; i++) strcat(big, "\xe4\xb8\xad");
    strcat(big, "\"}]");
    CHECK(reads(big, o) == 1 && strlen(o[0].what) == YC_LOOK_DO / 3 * 3);   /* (cut between two characters) */
    free(big);

    CHECK(yc_look_same("Merge the branch!", "merge  the Branch") && !yc_look_same("Merge a", "Merge b") && !yc_look_same("a", "") && yc_look_same("\xe5\x90\x88\xe5\xb9\xb6", "\xe5\x90\x88 \xe5\xb9\xb6"));

    CHECK(yc_look_due(0, 1000000, 1, 9) && !yc_look_due(0, 1000000, 1, 8) && !yc_look_due(0, 1000000, 1, 19) && !yc_look_due(0, 1000000, 0, 12) && !yc_look_due(0, 1000000, 6, 12));
    CHECK(!yc_look_due(1000000 - YC_LOOK_EVERY + 1, 1000000, 5, 18) && yc_look_due(1000000 - YC_LOOK_EVERY, 1000000, 5, 18) && yc_look_due(2000000, 1000000, 5, 18));

    char *w = yc_look_words("Helper", "## Latest commits\n- x\n", "", "", "- Merge it\n");
    CHECK(strstr(w, "Helper") && strstr(w, "did not want these") && strstr(w, "- Merge it\n") && strstr(w, "- x\n") && !strstr(w, "Suggested last time") && !strstr(w, "agreed to these"));
    free(w);
}
