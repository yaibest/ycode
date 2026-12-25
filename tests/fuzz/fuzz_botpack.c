/* A bot moved here from another computer (core/bot/botpack.c, plan 29 BR6): any bytes; every path of it stays in its folder, its counts
 * within their limits, and what was read is written and read again the same. */
#include "core/bot/botpack.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void files(const yc_pack_file *f, int n) {
    for (int i = 0; i < n; i++) {
        if (!yc_pack_path_ok(f[i].rel) || *f[i].rel == '/' || strstr(f[i].rel, "..") == f[i].rel || strstr(f[i].rel, "/.") || strchr(f[i].rel, '\\') || f[i].data[f[i].n]) abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    yc_botpack p, q;
    int why;
    if (!yc_botpack_read((const char *)data, size, &p, &why)) { if (why == YC_PACKW_OK || p.name || p.nskills) abort(); return 0; }
    if (!p.name || !p.def || p.nskills > YC_PACK_SKILLS || p.nmemory > YC_PACK_MEMORY) abort();
    int all = p.nnotes;
    files(p.notes, p.nnotes);
    for (int i = 0; i < p.nskills; i++) { files(p.skills[i].f, p.skills[i].nf); all += p.skills[i].nf; if (strchr(p.skills[i].name, '/')) abort(); }
    if (all > YC_PACK_FILES) abort();
    size_t n = 0;
    char *s = yc_botpack_write(&p, &n, &why);
    if (s) {
        if (!yc_botpack_read(s, n, &q, &why)) abort();
        if (strcmp(p.name, q.name) || p.nnotes != q.nnotes || p.nskills != q.nskills || p.nmemory != q.nmemory) abort();
        for (int i = 0; i < p.nnotes; i++) if (p.notes[i].n != q.notes[i].n || memcmp(p.notes[i].data, q.notes[i].data, p.notes[i].n)) abort();
        yc_botpack_free(&q);
    } else if (why != YC_PACKW_BIG) abort();
    free(s);
    yc_botpack_free(&p);
    return 0;
}
