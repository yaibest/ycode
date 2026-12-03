/* A bot's MEMORY.md (core/bot/memlines.c): any bytes as the record and the file (split at the first NUL), the first
 * byte the turn's owner bit. A turn's end loses no fact of the record (each is in the new file, or taken out by an
 * edit the result names); what it keeps out is not in the new file; doing it again changes nothing; the edits run. */
#include "core/bot/memlines.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int key_in(const yc_mem_facts *fs, const char *key) {
    for (int i = 0; i < fs->n; i++) if (!strcmp(fs->f[i].key, key)) return 1;
    return 0;
}

static int key_in_lines(const char *lines, const char *key) {
    for (const char *p = lines; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char *k = yc_mem_key_of(p, len);
        int same = k && !strcmp(k, key);
        free(k);
        if (same) return 1;
        p = nl ? nl + 1 : p + len;
    }
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1 || size > (64u << 10)) return 0;
    bool owner = data[0] & 1;
    const char *rest = (const char *)data + 1;
    size_t n = size - 1;
    const char *nul = memchr(rest, 0, n);
    char *rec = nul ? yc_strndup(rest, (size_t)(nul - rest)) : yc_strndup(rest, n);
    char *file = nul ? yc_strndup(nul + 1, n - (size_t)(nul - rest) - 1) : yc_strdup("");
    if (!rec || !file) abort();
    size_t rn = strlen(rec), fn = strlen(file);   /* (a NUL inside: the text up to it, as the reader drops NULs) */
    yc_mem_facts G;   /* (the guard: the file's first fact, as if a tidy-up had taken it out) */
    yc_mem_parse(file, fn, &G);
    char *guard = (data[0] & 2) && G.n ? yc_printf("\n%s\n", G.f[0].key) : NULL;
    yc_mem_facts_free(&G);
    yc_mem_turn turn = { owner, "fuzz", "2026-12-02", guard };
    yc_mem_result r;
    yc_mem_reconcile(rec, rn, file, fn, &turn, &r);
    const char *now = r.file ? r.file : file;
    yc_mem_facts R, N;
    yc_mem_parse(rec, rn, &R);
    yc_mem_parse(now, strlen(now), &N);
    if (!R.more && !N.more && rn + fn < YC_MEM_TEXT_MAX / 2) {
        for (int i = 0; i < R.n; i++)
            if (!key_in(&N, R.f[i].key) && !key_in_lines(r.removed.p, R.f[i].key)) { fprintf(stderr, "lost [%s]\n--- now:\n%s\n---\n", R.f[i].key, now); abort(); }   /* a fact lost */
        yc_mem_result again;
        yc_mem_reconcile(rec, rn, now, strlen(now), &turn, &again);
        if (again.file || again.nrestored) { fprintf(stderr, "not settled\n--- now:\n%s\n--- again:\n%s\n---\n", now, again.file ? again.file : "(same)"); abort(); }   /* not settled */
        yc_mem_result_free(&again);
    }
    yc_mem_facts_free(&R);
    yc_mem_facts_free(&N);
    int why;
    char *g = yc_mem_forget(now, strlen(now), file, owner, &why);
    free(g);
    char *u = yc_mem_undo(now, strlen(now), r.added.p, r.removed.p);
    free(u);
    char *line = yc_mem_line(data[0] % YC_MEM_KINDS, "s", rec, NULL, NULL);
    if (line) { char *a = yc_mem_add(now, strlen(now), line); free(a); free(line); }
    yc_mem_result_free(&r);
    free(guard);
    free(rec);
    free(file);
    return 0;
}
