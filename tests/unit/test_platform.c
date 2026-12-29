/* A platform's config (proto/platform.c), as ycode-platform exports it: the JSON and its link give the same platform
 * (the same id, roots, list); a wrong format, a bad root, a broken link are refused with a reason. A claim code from its
 * "add a computer" page, typed loosely, comes out as XXXX-XXXX-XXXX; other text is not one. */
#include "unit.h"
#include "proto/platform.h"
#include "core/remote/hostcfg.h"
#include "desk/platcfg.h"
#include "proto/msg.h"
#include "os/fs.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

void test_platform(void) {
    size_t n1 = 0, n2 = 0;
    char *json = yb_fs_read(YCODE_SOURCE_DIR "/tests/fuzz/corpus/platform/config.json", 1 << 16, &n1);
    char *link = yb_fs_read(YCODE_SOURCE_DIR "/tests/fuzz/corpus/platform/link.txt", 1 << 16, &n2);
    CHECK(json && link);
    yc_platform a, b;
    const char *why = NULL;
    CHECK(yc_platform_parse(json, n1, &a, &why));
    CHECK(yc_platform_parse(link, n2, &b, &why));
    CHECK(strlen(a.id) == 16 && !strcmp(a.id, b.id) && a.nroots == 1 && !memcmp(a.roots[0], b.roots[0], 32));
    CHECK(a.serverlist_len > 0 && a.serverlist_len == b.serverlist_len && !memcmp(a.serverlist, b.serverlist, a.serverlist_len));
    CHECK(!strcmp(a.name, "Test platform") && !strncmp(a.model_cred, "NPFV2.", 6) && !strcmp(a.model, "ycode"));
    yc_platform_free(&a);
    yc_platform_free(&b);
    const char *bad[] = { "{}", "{\"format\":\"ycode-platform/2\"}", "{\"format\":\"ycode-platform/1\",\"roots\":[\"xx\"],\"serverlist\":\"AA\"}",
                          "ycode://platform/!!!", "not json" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) { why = NULL; CHECK(!yc_platform_parse(bad[i], strlen(bad[i]), &a, &why) && why); }
    free(json);
    free(link);
}

void test_claim_code(void) {
    char c[15];
    CHECK(yc_claim_code("ABCD-EFGH-JK23", c) && !strcmp(c, "ABCD-EFGH-JK23"));
    CHECK(yc_claim_code(" abcd efgh jk23 ", c) && !strcmp(c, "ABCD-EFGH-JK23"));
    CHECK(yc_claim_code("abcdefghjk23", c) && !strcmp(c, "ABCD-EFGH-JK23"));
    const char *bad[] = { "", "ABCD-EFGH-JK2", "ABCD-EFGH-JK234", "ABCD-EFGH-JK2O", "ABCD-EFGH-JK21", "ABCD\"EFGH-JK23", "ABCD-EFGH-JK2\xc3\xa9" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) CHECK(!yc_claim_code(bad[i], c));
    CHECK(!yc_claim_code(NULL, c));
}

/* the platform's web address from its server URL (core/remote/hostcfg.c): the browser login's page is there */
void test_link_web_base(void) {
    char b[300];
    yc_link_web_base("wss://plat.example.com/sig", b, sizeof b); CHECK(!strcmp(b, "https://plat.example.com"));
    yc_link_web_base("wss://127.0.0.1:18443/sig", b, sizeof b); CHECK(!strcmp(b, "https://127.0.0.1:18443"));
    yc_link_web_base("ws://127.0.0.1:9000", b, sizeof b); CHECK(!strcmp(b, "http://127.0.0.1:9000"));
    yc_link_web_base("wss://10.0.0.5:443/sig", b, sizeof b); CHECK(!strcmp(b, "https://10.0.0.5"));
    yc_link_web_base("ws://10.0.0.5:80/sig", b, sizeof b); CHECK(!strcmp(b, "http://10.0.0.5"));
    yc_link_web_base("wss://[::1]:4430/sig", b, sizeof b); CHECK(!strcmp(b, "https://[::1]:4430"));
    const char *bad[] = { "", "http://x/sig", "wss://", "wss:///sig", "wss://user@x/sig", "wss://a b/sig", "wss://a\"b/sig", "ftp://x" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) { yc_link_web_base(bad[i], b, sizeof b); CHECK(b[0] == 0); }
}

/* a platform's address as typed (proto/platform.c): its config's URL; and the build's official config (none here) */
void test_platform_address(void) {
    char u[300];
    CHECK(yc_platform_address("plat.example.com", u, sizeof u) && !strcmp(u, "https://plat.example.com/.well-known/ycode-platform.json"));
    CHECK(yc_platform_address("  https://plat.example.com:8443/console/login?x=1", u, sizeof u) && !strcmp(u, "https://plat.example.com:8443/.well-known/ycode-platform.json"));
    CHECK(yc_platform_address("http://127.0.0.1:18711/", u, sizeof u) && !strcmp(u, "http://127.0.0.1:18711/.well-known/ycode-platform.json"));
    const char *bad[] = { "", "   ", "ftp://x", "https://", "https://u@x", "a\"b", "a\\b", "ycode://platform/AA" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) CHECK(!yc_platform_address(bad[i], u, sizeof u));
    size_t n = 1;
    CHECK(yc_official_platform(&n) == NULL && n == 0);
}

/* ---- the remote desktop's service and the platform's config (desk/platcfg.c, proto/platform.c yc_platform_parse_desk) ---- */

static char *desk_config(const char *json, const char *name, const char *model, size_t *n) {   /* the sample one, its name and model changed */
    const char *a = strstr(json, "\"Test platform\""), *b = strstr(json, "\"ycode\"");
    if (!a || !b || b < a) return NULL;
    char *out = yb_printf("%.*s\"%s\"%.*s\"%s\"%s", (int)(a - json), json, name, (int)(b - a - 15), a + 15, model, b + 7);
    *n = strlen(out);
    return out;
}
static bool holds(const char *dir, const char *name, const char *text) {   /* text NULL: not there */
    char *p = yb_printf("%s/%s", dir, name);
    size_t n = 0;
    char *t = yb_fs_read(p, 1 << 17, &n);
    bool ok = text ? t && n == strlen(text) && !memcmp(t, text, n) : !t;
    free(t);
    free(p);
    return ok;
}

void test_desk_platform(void) {
    char dir[512];
    size_t nj = 0, na = 0, nb = 0;
    char *json = yb_fs_read(YCODE_SOURCE_DIR "/tests/fuzz/corpus/platform/config.json", 1 << 16, &nj);
    CHECK(json && unit_tmpdir(dir, sizeof dir, "ycdeskpf"));
    char *a = desk_config(json, "A", "yremote", &na), *b = desk_config(json, "B", "yremote", &nb);
    CHECK(a && b);
    if (!json || !a || !b) return;
    yc_platform p;
    const char *why = NULL;
    CHECK(!yc_platform_parse_desk(json, nj, &p, &why) && why);   /* (the "ycode" model's: what a platform before 0.1.6 answers) */
    CHECK(yc_platform_parse_desk(a, na, &p, &why) && !strcmp(p.name, "A"));
    yc_platform_free(&p);

    /* a service with none: outside input refused and nothing written, then one taken, on trial, kept */
    CHECK(yc_desk_platform_take(dir, NULL, 0, json, nj) == YC_DESK_PF_REFUSED);
    CHECK(yc_desk_platform_take(dir, NULL, 0, "", 0) == YC_DESK_PF_REFUSED);
    CHECK(yc_desk_platform_take(dir, NULL, 0, a, na / 2) == YC_DESK_PF_REFUSED);   /* (cut short) */
    char *big = yb_calloc(1, YC_PLATFORM_MAX + 2);
    memset(big, ' ', YC_PLATFORM_MAX + 1);
    memcpy(big, a, na);
    CHECK(yc_desk_platform_take(dir, NULL, 0, big, YC_PLATFORM_MAX + 1) == YC_DESK_PF_REFUSED);   /* (too long) */
    free(big);
    CHECK(holds(dir, "platform.json", NULL) && holds(dir, "platform.prev", NULL) && !yc_desk_platform_back(dir));
    CHECK(yc_desk_platform_take(dir, NULL, 0, a, na) == YC_DESK_PF_TAKEN && holds(dir, "platform.json", a) && holds(dir, "platform.prev", ""));
    yc_desk_platform_kept(dir);
    CHECK(holds(dir, "platform.prev", NULL) && !yc_desk_platform_back(dir) && holds(dir, "platform.json", a));
    CHECK(yc_desk_platform_take(dir, a, na, a, na) == YC_DESK_PF_SAME && holds(dir, "platform.prev", NULL));

    /* another platform it cannot start with: the one before is back, the bad one not taken again; the installer's is */
    CHECK(yc_desk_platform_take(dir, a, na, b, nb) == YC_DESK_PF_TAKEN && holds(dir, "platform.json", b) && holds(dir, "platform.prev", a));
    CHECK(yc_desk_platform_back(dir) && holds(dir, "platform.json", a) && holds(dir, "platform.refused", b) && !yc_desk_platform_back(dir));
    CHECK(yc_desk_platform_take(dir, a, na, b, nb) == YC_DESK_PF_REFUSED && holds(dir, "platform.json", a));
    CHECK(!yc_desk_platform_install(dir, json, nj) && holds(dir, "platform.json", a) && holds(dir, "platform.refused", b));
    CHECK(yc_desk_platform_install(dir, b, nb) && holds(dir, "platform.json", b) && holds(dir, "platform.refused", NULL));

    /* written, the service not started again yet (the core went): offered again it is still not the one in use */
    CHECK(yc_desk_platform_take(dir, b, nb, a, na) == YC_DESK_PF_TAKEN && yc_desk_platform_take(dir, b, nb, a, na) == YC_DESK_PF_TAKEN);
    CHECK(holds(dir, "platform.json", a) && holds(dir, "platform.prev", b));

    /* the first one ever is bad: none again */
    unit_rmtree(dir);
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    CHECK(yc_desk_platform_take(dir, NULL, 0, a, na) == YC_DESK_PF_TAKEN && yc_desk_platform_back(dir) && holds(dir, "platform.json", NULL));

    /* when it is asked for again: not answered 1, 2, 4 .. 60 minutes; the platform has none: an hour at once */
    double w = 0, last = 0;
    for (int i = 0; i < 40; i++, last = w) { w = yc_desk_platform_wait(i, false); CHECK(w >= last && w >= 60 && w <= 3600); }
    CHECK(yc_desk_platform_wait(0, false) == 60 && yc_desk_platform_wait(1, false) == 120 && w == 3600 && yc_desk_platform_wait(0, true) == 3600);
    unit_rmtree(dir);
    free(json); free(a); free(b);
}
