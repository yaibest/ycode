/* Skills (batch 8 step 4, docs/design/roles/skills.md): folders with a SKILL.md. The shared folder is
 * ~/.agents/skills; agents that do not read it get links. skillmd.c parses the frontmatter (pure, fuzz_skillmd);
 * skills.c scans the folders for RK_SKILLS. */
#ifndef YC_SKILLS_H
#define YC_SKILLS_H

#include <stdbool.h>
#include <stddef.h>

#define YC_SKILLMD_READ (8u << 10)   /* SKILL.md's bytes read: its frontmatter is at the start */
#define YC_SKILLS_MAX 512            /* skills listed; past it "N more" */

typedef struct {
    char name[96], description[600];
    bool no_model;          /* disable-model-invocation: only the person calls it */
    bool user_invocable;    /* (default true) */
    bool found;             /* a frontmatter was there */
} yc_skill_meta;

bool yc_skillmd_parse(const char *text, size_t n, yc_skill_meta *out);   /* false: no frontmatter */

#endif
