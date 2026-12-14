/* A platform's config (proto/platform.c), as ycode-platform exports it: the JSON and its link give the same platform
 * (the same id, roots, list); a wrong format, a bad root, a broken link are refused with a reason. A claim code from its
 * "add a computer" page, typed loosely, comes out as XXXX-XXXX-XXXX; other text is not one. */
#include "unit.h"
#include "proto/platform.h"
#include "core/remote/hostcfg.h"
#include "os/fs.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

void test_platform(void) {
    size_t n1 = 0, n2 = 0;
    char *json = yc_fs_read(YCODE_SOURCE_DIR "/tests/fuzz/corpus/platform/config.json", 1 << 16, &n1);
    char *link = yc_fs_read(YCODE_SOURCE_DIR "/tests/fuzz/corpus/platform/link.txt", 1 << 16, &n2);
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
