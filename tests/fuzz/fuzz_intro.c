/* A project's intro (core/agent/introtext.c): a model's answer, a README, a repository's list of files, a kept one; none of
 * it ours. Parts split at NULs: the first the list, the second the text read every other way. What comes out is UTF-8
 * within its limit, on one line, and what is kept reads back the same. */
#include "core/agent/introtext.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void sound(const char *s, size_t max) {
    size_t n = strlen(s);
    if (!n || n > max || !yb_utf8_valid(s, n) || strpbrk(s, "\r\n\t")) abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > (256u << 10)) return 0;
    const char *all = (const char *)data, *nul = memchr(all, 0, size);
    size_t nf = nul ? (size_t)(nul - all) : size / 2, nt = size - nf - (nul != NULL);
    char *files = malloc(nf ? nf : 1), *text = malloc(nt ? nt : 1);   /* (each its own block: a read past its end is seen) */
    memcpy(files, all, nf);
    memcpy(text, all + size - nt, nt);

    yc_intro_card c;
    memset(&c, 0, sizeof c);
    int got = yc_intro_answer(text, nt, c.text);
    for (int i = 0; i < YC_INTRO_LINES; i++) {
        if (!c.text[i]) continue;
        got--;
        sound(c.text[i], i == YC_INTRO_WHAT ? YC_INTRO_WHAT_MAX : YC_INTRO_LINE_MAX);
        int missing, n = yc_intro_paths(c.text[i], files, nf, &missing);
        if (missing < 0 || missing > n) abort();
        c.mine[i] = i & 1;
    }
    if (got) abort();
    c.written = 1; c.hash = yc_intro_hash(0, text, nt);
    char *j = yc_intro_card_json(&c);
    yc_intro_card d;
    if (!j || !yc_intro_card_read(j, strlen(j), &d) || d.hash != c.hash) abort();
    for (int i = 0; i < YC_INTRO_LINES; i++) if (strcmp(c.text[i] ? c.text[i] : "", d.text[i] ? d.text[i] : "")) abort();
    free(j);
    yc_intro_card_free(&c);
    yc_intro_card_free(&d);

    char *s = yc_intro_first_sentence(text, nt);
    if (s) sound(s, YC_INTRO_WHAT_MAX);
    free(s);
    if (yc_intro_card_read(text, nt, &d)) { free(yc_intro_card_text(&d, "x")); free(yc_intro_card_json(&d)); }
    yc_intro_card_free(&d);

    yc_intro_src src[YC_INTRO_SOURCES];
    int n = yc_intro_pick(files, nf, src);
    if (n < 0 || n > YC_INTRO_SOURCES) abort();
    for (int i = 0; i < n; i++) if (src[i].path < files || src[i].path + src[i].n > files + nf || !src[i].n || src[i].cap <= 0) abort();
    s = yc_intro_folders(files, nf);
    if (strlen(s) > YC_INTRO_FOLDERS + 4096) abort();
    free(s);
    free(files); free(text);
    return 0;
}
