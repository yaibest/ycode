/* The update manifest and its signature (research/ycode-发布与更新设计.html 5.1, docs/releasing.md): what a release
 * says about itself, signed with minisign (Ed25519 over the BLAKE2b-512 of the file, "ED"), checked against the
 * public key built into ycode. Pure: no I/O, no threads; parses outside input (tests/fuzz/fuzz_update.c). */
#ifndef YC_UPDATE_MANIFEST_H
#define YC_UPDATE_MANIFEST_H

#include "base/version.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_UPD_MANIFEST_MAX (64 * 1024)   /* bytes: a larger manifest is refused */
#define YC_UPD_SIG_MAX 1024               /* bytes of a .minisig: a larger one is refused */
#define YC_UPD_FILE_MAX (64LL << 20)      /* a package larger than a manifest may say: refused (the app is ~4 MB) */
#define YC_UPD_TEXT 512                   /* a URL, a summary: longer ones refused */
/* the key the release workflow signs with (minisign -E, key id 3204B78DEADCCE27, made 2026-12-10; docs/releasing.md): its
 * .pub file's second line. A new key: a release signed by the old one that carries the new one first (both accepted) */
#define YC_UPD_PUBKEY "RWQnztzqjbcEMjO4quBry0qtimyyfBe5kJ37FW6XQfdjWn8Naogw6rfE"

typedef struct {
    char kind[16];              /* "app-zip" (macOS: the app, zipped), "nsis" (Windows: the installer), "notify" (only told) */
    char url[YC_UPD_TEXT];      /* https only; "" for notify */
    char sha256[65];            /* lower-case hex; "" for notify */
    int64_t size;               /* bytes; 0 for notify */
} yc_upd_file;

typedef struct {
    char version[YC_VERSION_MAX + 1], min_from[YC_VERSION_MAX + 1];   /* min_from "" none */
    char channel[16];           /* "stable" or "preview" */
    char date[16];
    char notes_en[YC_UPD_TEXT], notes_zh[YC_UPD_TEXT];       /* the changelog's page */
    char summary_en[YC_UPD_TEXT], summary_zh[YC_UPD_TEXT];   /* one line */
    bool critical;
    int rollout;                /* 0-100: the share of installs that download it on their own */
    bool has_file;
    yc_upd_file file;           /* this platform's */
} yc_upd_manifest;

/* a minisign public key's base64 (the second line of its .pub): false not one (not Ed25519, a wrong length) */
bool yc_upd_pubkey(const char *b64, size_t n, unsigned char keyid[8], unsigned char pk[32]);
/* msg's .minisig (sig, nsig bytes) checked against a key: true only for an "ED" signature by that key whose trusted
 * comment's signature holds too. *why a fixed English reason (a log line) when false */
bool yc_upd_verify(const unsigned char keyid[8], const unsigned char pk[32], const void *msg, size_t n,
                   const char *sig, size_t nsig, const char **why);
/* the manifest's JSON for platform ("macos-arm64", "windows-x64", "linux-x64", ...): false not a usable one (*why) */
bool yc_upd_parse(const char *json, size_t n, const char *platform, yc_upd_manifest *out, const char **why);
/* SHA256SUMS (text, n bytes): the digest it gives for the file called name (64 lower-case hex digits and a NUL in out);
 * false when it names that file nowhere in sha256sum's shape (core/remote/hostbuild.c) */
bool yc_upd_sums_find(const char *text, size_t n, const char *name, char out[65]);

#endif
