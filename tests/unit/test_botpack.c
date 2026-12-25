/* A bot as one piece of data (core/bot/botpack.c, plan 29 BR6): what goes in comes out, what is no text too; what may not be a
 * file of it; too large, not one, one that would write outside its folder. */
#include "core/bot/botpack.h"
#include "base/util.h"
#include "unit.h"
#include <stdlib.h>
#include <string.h>

static bool reads(const char *json, int *why) {
    yc_botpack p;
    bool ok = yc_botpack_read(json, strlen(json), &p, why);
    if (ok) yc_botpack_free(&p);
    return ok;
}

static bool reads_path(const char *path) {
    int why;
    char *s = yb_printf("{\"kind\":\"ycode-bot\",\"version\":1,\"name\":\"A\",\"record\":{},\"notes\":[{\"path\":\"%s\",\"text\":\"x\"}]}", path);
    bool ok = reads(s, &why);
    free(s);
    return ok;
}

void test_botpack(void) {
    static const char *const BAD[] = { "", "/etc/x", "../x", "a/../x", "a//x", "a/", ".git/hooks/post-commit", "a/.git/x", ".mcp.json", "a\\\\x", "c:x", "nul", "a/con.txt", "x.", "a b ", "a\\u0000b", "a\\nb",
                                       "1/2/3/4/5/6/7/8/9/10/11" };
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) CHECK(!reads_path(BAD[i]));
    static const char *const GOOD[] = { "a.md", "a/b.md", "\xe5\x91\xa8\xe6\x8a\xa5/2026-12.md", "a b/c", "1/2/3/4/5/6/7/8/9/10" };
    for (size_t i = 0; i < sizeof GOOD / sizeof GOOD[0]; i++) CHECK(reads_path(GOOD[i]) && yc_pack_path_ok(GOOD[i]));

    char raw[256];
    for (int i = 0; i < 256; i++) raw[i] = (char)i;
    yc_botpack p = { .name = "Zhuli", .def = "{\"name\":\"Zhuli\",\"agent\":\"codex-cli\"}", .purpose = "Looks after \"it\"", .limits = "{\"turns\":3}", .base = "codex-cli",
                     .autos = "[{\"name\":\"daily\"}]", .every_project = true, .memory = "- one\n", .nmemory = 6 };
    for (int n = 0; n < 4; n++) { char rel[8]; yb_snprintf(rel, sizeof rel, "r%d", n); yc_pack_add(&p.notes, &p.nnotes, rel, raw, (size_t)(253 + n), false); }
    yc_pack_add(&p.notes, &p.nnotes, ".hidden", "x", 1, false);   /* (not taken along) */
    yc_pack_skill s[2] = { { .name = "weekly", .own = true, .off = true }, { .name = "../out" } };
    yc_pack_add(&s[0].f, &s[0].nf, "scripts/go.sh", "#!/bin/sh\n", 10, true);
    p.skills = s;
    p.nskills = 2;
    size_t n = 0;
    int why = -1;
    char *json = yc_botpack_write(&p, &n, &why);
    CHECK(json && why == YC_PACKW_OK && n == strlen(json));
    yc_botpack q;
    CHECK(yc_botpack_read(json, n, &q, &why) && why == YC_PACKW_OK);
    CHECK(!strcmp(q.name, p.name) && !strcmp(q.def, p.def) && !strcmp(q.purpose, p.purpose) && !strcmp(q.limits, p.limits) && !strcmp(q.base, p.base) && !strcmp(q.autos, p.autos) && q.every_project);
    CHECK(q.nmemory == 6 && !memcmp(q.memory, p.memory, 6) && q.nnotes == 4 && q.nskills == 1);
    for (int i = 0; i < q.nnotes; i++) CHECK(q.notes[i].n == (size_t)(253 + i) && !memcmp(q.notes[i].data, raw, q.notes[i].n) && !q.notes[i].run);
    CHECK(q.nskills == 1 && !strcmp(q.skills[0].name, "weekly") && q.skills[0].own && q.skills[0].off && q.skills[0].nf == 1 && q.skills[0].f[0].run && !strcmp(q.skills[0].f[0].rel, "scripts/go.sh"));
    yc_botpack_free(&q);
    json[n / 2] = 0;   /* (cut) */
    CHECK(!yc_botpack_read(json, n / 2, &q, &why) && why == YC_PACKW_NOT && !q.name);
    free(json);

    char *big = malloc(YC_PACK_MAX);   /* what is no text grows by a third: too large, though it is not itself */
    memset(big, 0xff, YC_PACK_MAX);
    yc_pack_add(&p.notes, &p.nnotes, "big", big, YC_PACK_MAX / 4 * 3 + 9, false);
    free(big);
    CHECK(!yc_botpack_write(&p, &n, &why) && why == YC_PACKW_BIG);
    p.skills = NULL; p.nskills = 0; p.name = p.def = p.purpose = p.limits = p.base = p.autos = p.memory = NULL;
    yc_botpack_free(&p);
    free(s[0].f[0].rel); free(s[0].f[0].data); free(s[0].f);

    CHECK(!reads("", &why) && !reads("{}", &why) && !reads("[]", &why) && !reads("{\"kind\":\"ycode-bot\",\"version\":2,\"name\":\"A\",\"record\":{}}", &why) && why == YC_PACKW_NOT);
    CHECK(!reads("{\"kind\":\"ycode-bot\",\"version\":1,\"name\":\"A\"}", &why) && reads("{\"kind\":\"ycode-bot\",\"version\":1,\"name\":\"A\",\"record\":{}}", &why));
    CHECK(!reads("{\"kind\":\"ycode-bot\",\"version\":1,\"name\":\"A\",\"record\":{},\"skills\":[{\"name\":\"a/b\",\"files\":[]}]}", &why));
    CHECK(!reads("{\"kind\":\"ycode-bot\",\"version\":1,\"name\":\"A\",\"record\":{},\"notes\":[{\"path\":\"a\",\"b64\":\"A===\"}]}", &why));
    CHECK(!reads("{\"kind\":\"ycode-bot\",\"version\":1,\"name\":\"A\",\"record\":{},\"notes\":[{\"path\":\"a\",\"b64\":\"AA==AAAA\"}]}", &why));
}
