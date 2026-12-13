/* A platform's config (proto/platform.c), as ycode-platform exports it: the JSON and its link give the same platform
 * (the same id, roots, list); a wrong format, a bad root, a broken link are refused with a reason. */
#include "unit.h"
#include "proto/platform.h"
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
