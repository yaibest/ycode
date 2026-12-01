/* A SKILL.md's frontmatter (core/agent/skillmd.c, batch 8 step 4): any bytes; what it gives is NUL-ended, one line,
 * within its fields. */
#include "core/agent/skills.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    yc_skill_meta m;
    yc_skillmd_parse((const char *)data, size, &m);
    if (!memchr(m.name, 0, sizeof m.name) || !memchr(m.description, 0, sizeof m.description)) abort();
    for (const char *p = m.name; *p; p++) if ((unsigned char)*p < 0x20) abort();
    for (const char *p = m.description; *p; p++) if ((unsigned char)*p < 0x20) abort();
    return 0;
}
