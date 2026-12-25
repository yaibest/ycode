/* A SKILL.md's frontmatter (core/agent/skillmd.c, batch 8 step 4): any bytes; what it gives is NUL-ended, one line,
 * within its fields. And a bot's own skills (core/bot/skillrule.c, batch 29 step 2): the start checked against the folder's name,
 * the text of a change (every line of both there, each marked), what a session is told. */
#include "core/agent/skills.h"
#include "core/bot/skillrule.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    yc_skill_meta m;
    yc_skillmd_parse((const char *)data, size, &m);
    if (!memchr(m.name, 0, sizeof m.name) || !memchr(m.description, 0, sizeof m.description)) abort();
    for (const char *p = m.name; *p; p++) if ((unsigned char)*p < 0x20) abort();
    for (const char *p = m.description; *p; p++) if ((unsigned char)*p < 0x20) abort();

    char desc[128];
    memset(desc, 1, sizeof desc);
    int why = yc_bsk_meta(m.name, (const char *)data, size, desc, sizeof desc);
    if (why < 0 || why >= YC_BSKW_KINDS || !yc_bsk_why_words(why)) abort();
    if (why == YC_BSKW_OK && (!*m.name || strlen(m.name) > YC_BSK_NAME || !memchr(desc, 0, sizeof desc))) abort();

    if (size > 8192) size = 8192;   /* (the texts below: two of them, compared) */
    size_t half = size / 2;
    char *d = yc_bsk_diff((const char *)data, half, (const char *)data + half, size - half);
    if (d) {
        for (const char *p = d; *p;) {
            if ((*p != '+' && *p != '-' && *p != ' ') || p[1] != ' ') abort();
            const char *e = strchr(p, '\n');
            if (!e) break;
            p = e + 1;
        }
        free(d);
    }
    char *a = malloc(half + 1), *b = malloc(size - half + 1);
    if (!a || !b) abort();
    memcpy(a, data, half); a[half] = 0;
    memcpy(b, data + half, size - half); b[size - half] = 0;
    free(yc_bsk_delta(a, b));
    free(yc_bsk_delta(NULL, b));
    free(yc_bsk_list(b));
    free(a); free(b);
    return 0;
}
