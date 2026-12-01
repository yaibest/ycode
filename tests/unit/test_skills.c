/* A SKILL.md's frontmatter (core/agent/skillmd.c, batch 8 step 4). */
#include "unit.h"
#include "core/agent/skills.h"
#include <string.h>

void test_skills(void) {
    yc_skill_meta m;
    const char *a = "---\nname: pdf\ndescription: \"Read and write PDF files\"\ndisable-model-invocation: true\n---\n# PDF\nname: not this\n";
    CHECK(yc_skillmd_parse(a, strlen(a), &m) && !strcmp(m.name, "pdf") && !strcmp(m.description, "Read and write PDF files") && m.no_model && m.user_invocable);
    const char *b = "\xEF\xBB\xBF---\r\nname: x\r\ndescription: >\r\n  folded\r\n  over lines\r\nuser-invocable: false\r\n---\r\n";
    CHECK(yc_skillmd_parse(b, strlen(b), &m) && !strcmp(m.name, "x") && !strcmp(m.description, "folded over lines") && !m.user_invocable);
    CHECK(!yc_skillmd_parse("# no frontmatter\n", 17, &m) && !m.name[0]);
    CHECK(!yc_skillmd_parse("---\nname: cut", 13, &m));   /* never closed */
    char big[1200];
    memset(big, 'y', sizeof big);
    memcpy(big, "---\ndescription: ", 17);
    memcpy(big + sizeof big - 5, "\n---\n", 5);
    CHECK(yc_skillmd_parse(big, sizeof big, &m) && strlen(m.description) < sizeof m.description);   /* cut, not past */
}
