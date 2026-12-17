/* The update manifest and its signature (core/update/manifest.c): a manifest signed by minisign 2.0.1 (-E: Ed25519,
 * prehashed) with a throwaway key made for this test, checked against that key, another key, and changed bytes. */
#include "unit.h"
#include "core/update/manifest.h"
#include <stdlib.h>
#include <string.h>

static const char PUB[] = "RWRmfvKyQLBwrUPs2eYHMWYGN/gxs4eRAMvYyzDknivCJ+z0ToxRqwth";
static const char OTHER[] = "RWTAlhXf02mZm4HCJsm+VL+ad4+HaLSCRJGnOkJhDePF7uxK1LICxhTc";
static const char JSON[] = "{\"schema\":1,\"version\":\"0.3.0\",\"channel\":\"stable\",\"date\":\"2026-12-20\",\"notes\":{\"en\":\"https://code.yai.best/changelog/#v0.3.0\",\"zh\":\"https://code.yai.best/zh/changelog/#v0.3.0\"},\"summary\":{\"en\":\"Faster.\",\"zh\":\"\346\233\264\345\277\253\343\200\202\"},\"rollout\":100,\"files\":{\"macos-arm64\":{\"kind\":\"app-zip\",\"url\":\"https://example.com/a.zip\",\"size\":1234,\"sha256\":\"0000000000000000000000000000000000000000000000000000000000000000\"},\"linux-x64\":{\"kind\":\"notify\",\"url\":\"https://code.yai.best/download/\"}}}";
static const char SIG[] = "untrusted comment: signature from minisign secret key\nRURmfvKyQLBwrapwNU7W4fA/3hIljj6k+QZk02BfU7jBX91ZytNhASvLViz+TzhX4Uj84N87FP3jGDkbxHgiAClmzrooAuDTww0=\ntrusted comment: ycode 0.3.0\nNlal38KlEgzyERSjajyWn7L/f8+SGMRAESM/qb4xn762YHgyo5u5QXC03r0adr9prT/7t+gYOb75ab1+tcutCw==\n";

void test_update(void) {
    unsigned char id[8], pk[32], oid[8], opk[32];
    CHECK(yc_upd_pubkey(PUB, strlen(PUB), id, pk) && yc_upd_pubkey(OTHER, strlen(OTHER), oid, opk));
    CHECK(!yc_upd_pubkey("U0x6nR5uDoTE5MX1VJVRcaShQZUOooZod2aCiS+VxJUAgyeT5wXU5PdZ", 56, id, pk));   /* minisign 2.0's SLH-DSA key: not one */
    CHECK(yc_upd_pubkey(YC_UPD_PUBKEY, strlen(YC_UPD_PUBKEY), id, pk));   /* the one built in: an Ed25519 key */
    CHECK(yc_upd_pubkey(PUB, strlen(PUB), id, pk));
    const char *why = NULL;
    size_t n = strlen(JSON), ns = strlen(SIG);
    CHECK(yc_upd_verify(id, pk, JSON, n, SIG, ns, &why) && !why);
    CHECK(!yc_upd_verify(oid, opk, JSON, n, SIG, ns, &why) && why && strstr(why, "another key"));
    char *bad = malloc(n + 1);
    if (bad) {
        memcpy(bad, JSON, n + 1);
        bad[20] ^= 1;   /* one bit of the manifest */
        CHECK(!yc_upd_verify(id, pk, bad, n, SIG, ns, &why) && why && strstr(why, "does not match"));
        free(bad);
    }
    char *badc = malloc(ns + 1);
    if (badc) {   /* the trusted comment changed: its own signature fails */
        memcpy(badc, SIG, ns + 1);
        char *t = strstr(badc, "ycode 0.3.0");
        if (t) t[6] = '9';
        CHECK(t && !yc_upd_verify(id, pk, JSON, n, badc, ns, &why) && why && strstr(why, "trusted comment"));
        free(badc);
    }
    CHECK(!yc_upd_verify(id, pk, JSON, n, "nope", 4, &why));
    yc_upd_manifest m;
    CHECK(yc_upd_parse(JSON, n, "macos-arm64", &m, &why) && !strcmp(m.version, "0.3.0") && m.has_file && !strcmp(m.file.kind, "app-zip"));
    CHECK(m.file.size == 1234 && m.rollout == 100 && !strcmp(m.channel, "stable") && !strcmp(m.summary_zh, "更快。"));
    CHECK(yc_upd_parse(JSON, n, "linux-x64", &m, &why) && !strcmp(m.file.kind, "notify") && !m.file.size);
    CHECK(yc_upd_parse(JSON, n, "windows-x64", &m, &why) && !m.has_file);   /* none for it: told only, nothing to fetch */
    const char *refused[] = {
        "{\"schema\":2,\"version\":\"1.0.0\",\"channel\":\"stable\",\"files\":{}}",
        "{\"schema\":1,\"version\":\"1.0\",\"channel\":\"stable\",\"files\":{}}",
        "{\"schema\":1,\"version\":\"1.0.0\",\"channel\":\"nightly\",\"files\":{}}",
        "{\"schema\":1,\"version\":\"1.0.0\",\"channel\":\"stable\",\"rollout\":101,\"files\":{}}",
        "{\"schema\":1,\"version\":\"1.0.0\",\"channel\":\"stable\",\"files\":{\"x\":{\"kind\":\"nsis\",\"url\":\"http://a/b\",\"size\":1,\"sha256\":\"0000000000000000000000000000000000000000000000000000000000000000\"}}}",
        "{\"schema\":1,\"version\":\"1.0.0\",\"channel\":\"stable\",\"files\":{\"x\":{\"kind\":\"nsis\",\"url\":\"https://a/b c\",\"size\":1,\"sha256\":\"0000000000000000000000000000000000000000000000000000000000000000\"}}}",
        "{\"schema\":1,\"version\":\"1.0.0\",\"channel\":\"stable\",\"files\":{\"x\":{\"kind\":\"nsis\",\"url\":\"https://a/b\",\"size\":999999999999,\"sha256\":\"0000000000000000000000000000000000000000000000000000000000000000\"}}}",
        "{\"schema\":1,\"version\":\"1.0.0\",\"channel\":\"stable\",\"files\":{\"x\":{\"kind\":\"nsis\",\"url\":\"https://a/b\",\"size\":1,\"sha256\":\"XYZ\"}}}",
        "{\"schema\":1,\"version\":\"1.0.0\",\"channel\":\"stable\",\"files\":{\"x\":{\"kind\":\"msi\"}}}",
        "[1]", "",
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) CHECK(!yc_upd_parse(refused[i], strlen(refused[i]), "x", &m, &why) && why);
    /* SHA256SUMS (core/remote/hostbuild.c): sha256sum's lines, the named file's digest only, upper case taken as lower */
    static const char SUMS[] =
        "1111111111111111111111111111111111111111111111111111111111111111  ycode-0.8.0-linux-x64.tar.gz\n"
        "ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef0123456789  ycoded-linux-x64\r\n"
        "2222222222222222222222222222222222222222222222222222222222222222 *ycoded-linux-arm64\n"
        "333  ycoded-macos-arm64\n"
        "4444444444444444444444444444444444444444444444444444444444444444  ycoded-linux-x64.old";
    char hex[65];
    CHECK(yc_upd_sums_find(SUMS, strlen(SUMS), "ycoded-linux-x64", hex) && !strcmp(hex, "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"));
    CHECK(yc_upd_sums_find(SUMS, strlen(SUMS), "ycoded-linux-arm64", hex) && hex[0] == '2');
    CHECK(!yc_upd_sums_find(SUMS, strlen(SUMS), "ycoded-macos-arm64", hex));   /* not 64 digits */
    CHECK(!yc_upd_sums_find(SUMS, strlen(SUMS), "ycoded", hex) && !yc_upd_sums_find(SUMS, 30, "ycoded-linux-x64", hex));   /* (cut short: never past n) */
}
