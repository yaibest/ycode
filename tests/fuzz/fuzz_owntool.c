/* A row of ycode's own tools read back (client/owntool.h): its title, arguments, answer and detail are what an agent wrote and
 * what a database gave back. The input is the four of them, a 0x1F between; every field stays in its room and on whole
 * characters, every list in its cap, every number an id or none. */
#include "client/ownask.h"
#include "client/ownsay.h"
#include "client/owntool.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void check_str(const char *s, size_t cap) {
    size_t n = strnlen(s, cap);
    if (n == cap) abort();
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20) abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char *all = malloc(size + 1), *part[4] = { NULL, NULL, NULL, NULL };
    if (!all) return 0;
    memcpy(all, data, size);
    all[size] = 0;
    int np = 0;
    part[np++] = all;
    for (size_t i = 0; i < size && np < 4; i++) if (all[i] == 0x1F) { all[i] = 0; part[np++] = all + i + 1; }

    static yc_own o;
    bool is = yc_own_read(part[0], part[1], part[2], part[3], &o);
    if (is != (o.tool > 0) || o.tool < 0 || o.tool >= YC_OWN_COUNT) abort();
    if (o.nthreads < 0 || o.nthreads > YC_OWN_IDS || o.more < 0) abort();
    for (int i = 0; i < o.nthreads; i++) if (o.threads[i] <= 0) abort();
    if (o.thread < 0 || o.wt < 0 || o.job < 0 || o.log < 0 || o.automation < 0 || o.ask < 0) abort();
    check_str(o.host, sizeof o.host); check_str(o.path, sizeof o.path); check_str(o.to, sizeof o.to);
    check_str(o.name, sizeof o.name); check_str(o.line, sizeof o.line); check_str(o.end, sizeof o.end);
    if (o.nasks < 0 || o.nasks > YC_OWN_ASKS || (o.web >> o.nasks)) abort();
    for (int i = 0; i < o.nasks; i++) check_str(o.asks[i], sizeof o.asks[i]);
    int tool = yc_own_tool_of(part[0], part[3]);
    if (tool < 0 || tool >= YC_OWN_COUNT) abort();
    yc_own_hands_out(part[1], part[1] ? strlen(part[1]) : 0, tool, part[3]);

    /* what its row says: its strings in their room, an id for every way it stands (the ids are texts: tests/unit) */
    for (int st = 0; is && st < 5; st++) {
        yc_own_say s;
        yc_own_say_of(&o, &(yc_own_row){ st, part[0], part[2], (size & 1) != 0, part[1], -1 }, &s);
        if (strnlen(s.name, sizeof s.name) == sizeof s.name || strnlen(s.arg, sizeof s.arg) == sizeof s.arg || s.mark < 1 || s.mark > 4) abort();
        if (!s.verb && o.tool != YC_OWN_SSH_EXEC) abort();
    }
    {   /* a request with those arguments: a row for each, all of them in the pool */
        yyjson_doc *d;
        yc_own_asked a = yc_own_ask_read(part[0], part[1], part[1] ? strlen(part[1]) : 0, &d);
        static yc_own_ask_rows b;
        yc_own_ask_rows_of(&a, NULL, &b);
        if (b.n < 0 || b.n > YC_OWN_ASK_ROWS || (a.cut && a.args)) abort();
        if (yyjson_obj_size(a.args) && !b.n) abort();
        for (int i = 0; i < b.n; i++) {
            if (!b.r[i].label && !b.r[i].key[0]) abort();
            if (b.r[i].at >= b.pool.len || b.r[i].at + strlen(b.pool.p + b.r[i].at) >= b.pool.len) abort();
        }
        yc_own_ask_short s;
        yc_own_ask_short_of(&a, &s);
        if (a.tool && !s.kind) abort();
        yyjson_doc_free(d);
    }

    int lines = yc_own_lines(part[2]);
    size_t n;
    if (yc_own_line(part[2], lines, &n) || n) abort();
    for (int k = 0; k < lines && k < 64; k++) {
        const char *l = yc_own_line(part[2], k, &n);
        if (!l || !n) abort();
        yc_own_who w;
        yc_own_who_read(l, n, &w);
        check_str(w.name, sizeof w.name); check_str(w.id, sizeof w.id); check_str(w.what, sizeof w.what);
        yc_own_project p;
        yc_own_project_read(l, n, &p);
        if (p.id < 0) abort();
        check_str(p.name, sizeof p.name); check_str(p.folder, sizeof p.folder);
    }
    free(all);
    return 0;
}
