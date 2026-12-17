/* The update manifest, its signature and version numbers (core/update/manifest.c, base/version.c): any bytes as a
 * manifest for each platform, as a .minisig of itself, as a public key and as two versions. Nothing read past the end;
 * a parsed manifest keeps its rules (https only, a SHA-256 of 64 hex digits, a size within the cap, a rollout of
 * 0-100); a SHA256SUMS line found is 64 lower-case hex digits; version order is antisymmetric. Random bytes never carry a good signature: one that verifies aborts. */
#include "core/update/manifest.h"
#include "base/version.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const char PUB[] = "RWRmfvKyQLBwrUPs2eYHMWYGN/gxs4eRAMvYyzDknivCJ+z0ToxRqwth";   /* tests/unit/test_update.c's */

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char *in = malloc(size ? size : 1);   /* exactly size bytes */
    memcpy(in, data, size);
    static const char *const platforms[] = { "macos-arm64", "windows-x64", "linux-x64", "x" };
    for (int i = 0; i < 4; i++) {
        yc_upd_manifest m;
        const char *why = NULL;
        if (yc_upd_parse(in, size, platforms[i], &m, &why)) {
            if (why || m.rollout < 0 || m.rollout > 100) abort();
            if (strcmp(m.channel, "stable") && strcmp(m.channel, "preview")) abort();
            if (m.has_file && strcmp(m.file.kind, "notify")) {
                if (strncmp(m.file.url, "https://", 8) || strlen(m.file.sha256) != 64 || m.file.size <= 0 || m.file.size > YC_UPD_FILE_MAX) abort();
            }
        } else if (!why) abort();
    }
    unsigned char id[8], pk[32];
    if (!yc_upd_pubkey(PUB, strlen(PUB), id, pk)) abort();
    const char *why = NULL;
    size_t half = size / 2;   /* the first half signed by the second */
    if (yc_upd_verify(id, pk, in, half, in + half, size - half, &why)) abort();
    yc_upd_pubkey(in, size, id, pk);
    char hex[65];
    if (yc_upd_sums_find(in, size, "ycoded-linux-x64", hex) && (strlen(hex) != 64 || strspn(hex, "0123456789abcdef") != 64)) abort();
    yc_version a, b;
    bool pa = yc_version_parse(in, half, &a), pb = yc_version_parse(in + half, size - half, &b);
    if (pa && pb) {
        int x = yc_version_cmp(&a, &b), y = yc_version_cmp(&b, &a);
        if ((x > 0) != (y < 0) || (x == 0) != (y == 0) || yc_version_cmp(&a, &a)) abort();
    }
    free(in);
    return 0;
}
