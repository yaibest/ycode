/* The update manifest and its signature (manifest.h). */
#include "core/update/manifest.h"
#include <monocypher.h>
#include <monocypher-ed25519.h>
#include <string.h>
#include <yyjson.h>

static int b64v(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* standard base64 with padding, exactly `want` bytes out; false otherwise */
static bool b64_exact(const char *s, size_t n, unsigned char *out, size_t want) {
    while (n && (s[n - 1] == '\r' || s[n - 1] == ' ')) n--;
    if (n % 4 || n / 4 * 3 < want || n / 4 * 3 > want + 2) return false;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 4) {
        int v[4];
        for (int k = 0; k < 4; k++) {
            unsigned char c = (unsigned char)s[i + k];
            v[k] = c == '=' && i + 4 == n && k >= 2 ? -2 : b64v(c);
            if (v[k] == -1) return false;
        }
        if (v[2] == -2 && v[3] != -2) return false;
        unsigned bits = (unsigned)(v[0] << 18) | (unsigned)(v[1] << 12) | (unsigned)((v[2] < 0 ? 0 : v[2]) << 6) | (unsigned)(v[3] < 0 ? 0 : v[3]);
        unsigned char b[3] = { (unsigned char)(bits >> 16), (unsigned char)(bits >> 8), (unsigned char)bits };
        int nb = v[2] == -2 ? 1 : v[3] == -2 ? 2 : 3;
        for (int k = 0; k < nb; k++) {
            if (o >= want) return false;
            out[o++] = b[k];
        }
    }
    return o == want;
}

bool yc_upd_pubkey(const char *b64, size_t n, unsigned char keyid[8], unsigned char pk[32]) {
    unsigned char raw[42];
    if (!b64 || !b64_exact(b64, n, raw, sizeof raw) || raw[0] != 'E' || raw[1] != 'd') return false;
    memcpy(keyid, raw + 2, 8);
    memcpy(pk, raw + 10, 32);
    return true;
}

/* the next line of s (from *at): its start and length without the end of line; false at the end */
static bool line(const char *s, size_t n, size_t *at, const char **p, size_t *len) {
    if (*at >= n) return false;
    const char *start = s + *at, *nl = memchr(start, '\n', n - *at);
    size_t l = nl ? (size_t)(nl - start) : n - *at;
    *at += l + (nl ? 1 : 0);
    if (l && start[l - 1] == '\r') l--;
    *p = start;
    *len = l;
    return true;
}

#define TRUSTED "trusted comment: "
#define TRUSTED_MAX 256   /* bytes of the trusted comment kept to check its signature (minisign's own limit is 1024) */

bool yc_upd_verify(const unsigned char keyid[8], const unsigned char pk[32], const void *msg, size_t n,
                   const char *sig, size_t nsig, const char **why) {
    const char *dummy;
    if (!why) why = &dummy;
    *why = "not a minisign signature";
    if (!sig || !nsig || nsig > YC_UPD_SIG_MAX || memchr(sig, 0, nsig)) return false;
    size_t at = 0, l1, l2, l3, l4;
    const char *p1, *p2, *p3, *p4;
    if (!line(sig, nsig, &at, &p1, &l1) || !line(sig, nsig, &at, &p2, &l2) || !line(sig, nsig, &at, &p3, &l3) || !line(sig, nsig, &at, &p4, &l4))
        return false;
    (void)p1; (void)l1;   /* the untrusted comment: not signed, not read */
    unsigned char raw[74], global[64];
    if (!b64_exact(p2, l2, raw, sizeof raw)) return false;
    if (raw[0] != 'E' || raw[1] != 'D') { *why = "not a prehashed (ED) signature"; return false; }
    if (memcmp(raw + 2, keyid, 8)) { *why = "signed by another key"; return false; }
    size_t tl = strlen(TRUSTED);
    if (l3 < tl || memcmp(p3, TRUSTED, tl) || l3 - tl > TRUSTED_MAX) { *why = "no trusted comment"; return false; }
    if (!b64_exact(p4, l4, global, sizeof global)) return false;
    unsigned char hash[64];
    crypto_blake2b(hash, sizeof hash, msg, n);
    if (crypto_ed25519_check(raw + 10, pk, hash, sizeof hash)) { *why = "the signature does not match"; return false; }
    unsigned char both[64 + TRUSTED_MAX];   /* the global signature: over the signature and the trusted comment */
    memcpy(both, raw + 10, 64);
    memcpy(both + 64, p3 + tl, l3 - tl);
    if (crypto_ed25519_check(global, pk, both, 64 + (l3 - tl))) { *why = "the trusted comment's signature does not match"; return false; }
    *why = NULL;
    return true;
}

/* a string member into out (cap bytes with its NUL): false when there and not a string, or too long, or with a NUL */
static bool str_into(yyjson_val *o, const char *key, char *out, size_t cap, bool required) {
    out[0] = 0;
    yyjson_val *v = yyjson_obj_get(o, key);
    if (!v) return !required;
    if (!yyjson_is_str(v)) return false;
    size_t len = yyjson_get_len(v);
    const char *s = yyjson_get_str(v);
    if (len >= cap || memchr(s, 0, len)) return false;
    memcpy(out, s, len);
    out[len] = 0;
    return !required || len > 0;
}

static bool https_url(const char *u) {
    if (strncmp(u, "https://", 8) || !u[8]) return false;
    for (const char *p = u; *p; p++)
        if ((unsigned char)*p <= 0x20 || *p == '"' || *p == '\\' || (unsigned char)*p >= 0x7f) return false;   /* (no quoting games: it goes into a request's URL) */
    return true;
}

static bool hex64(const char *s) {
    if (strlen(s) != 64) return false;
    for (int i = 0; i < 64; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}

bool yc_upd_parse(const char *json, size_t n, const char *platform, yc_upd_manifest *out, const char **why) {
    const char *dummy;
    if (!why) why = &dummy;
    memset(out, 0, sizeof *out);
    *why = "not a manifest";
    if (!json || !n || n > YC_UPD_MANIFEST_MAX) return false;
    yyjson_doc *d = yyjson_read(json, n, 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    bool ok = false;
    yb_version v;
    if (!yyjson_is_obj(o) || yyjson_get_int(yyjson_obj_get(o, "schema")) != 1) { *why = "not a manifest of schema 1"; goto done; }
    if (!str_into(o, "version", out->version, sizeof out->version, true) || !yb_version_parse(out->version, strlen(out->version), &v)) { *why = "no version"; goto done; }
    if (!str_into(o, "channel", out->channel, sizeof out->channel, true) || (strcmp(out->channel, "stable") && strcmp(out->channel, "preview"))) { *why = "no channel"; goto done; }
    if (!str_into(o, "min_from", out->min_from, sizeof out->min_from, false) || (out->min_from[0] && !yb_version_parse(out->min_from, strlen(out->min_from), &v))) { *why = "a bad min_from"; goto done; }
    if (!str_into(o, "date", out->date, sizeof out->date, false)) goto done;
    yyjson_val *notes = yyjson_obj_get(o, "notes"), *sum = yyjson_obj_get(o, "summary");
    if ((notes && !yyjson_is_obj(notes)) || (sum && !yyjson_is_obj(sum))) goto done;
    if (notes && (!str_into(notes, "en", out->notes_en, sizeof out->notes_en, false) || !str_into(notes, "zh", out->notes_zh, sizeof out->notes_zh, false))) goto done;
    if ((out->notes_en[0] && !https_url(out->notes_en)) || (out->notes_zh[0] && !https_url(out->notes_zh))) { *why = "a notes link that is not https"; goto done; }
    if (sum && (!str_into(sum, "en", out->summary_en, sizeof out->summary_en, false) || !str_into(sum, "zh", out->summary_zh, sizeof out->summary_zh, false))) goto done;
    out->critical = yyjson_get_bool(yyjson_obj_get(o, "critical"));
    yyjson_val *ro = yyjson_obj_get(o, "rollout");
    out->rollout = ro ? (int)yyjson_get_int(ro) : 100;
    if (!ro) out->rollout = 100;
    else if (!yyjson_is_int(ro) || out->rollout < 0 || out->rollout > 100) { *why = "a bad rollout"; goto done; }
    yyjson_val *files = yyjson_obj_get(o, "files");
    if (!yyjson_is_obj(files)) { *why = "no files"; goto done; }
    yyjson_val *f = platform ? yyjson_obj_get(files, platform) : NULL;
    if (f) {
        if (!yyjson_is_obj(f) || !str_into(f, "kind", out->file.kind, sizeof out->file.kind, true)) { *why = "a file without its kind"; goto done; }
        if (!strcmp(out->file.kind, "notify")) {
            if (!str_into(f, "url", out->file.url, sizeof out->file.url, false) || (out->file.url[0] && !https_url(out->file.url))) { *why = "a bad download page"; goto done; }
        } else if (!strcmp(out->file.kind, "app-zip") || !strcmp(out->file.kind, "nsis")) {
            yyjson_val *sz = yyjson_obj_get(f, "size");
            out->file.size = yyjson_is_int(sz) ? yyjson_get_sint(sz) : 0;
            if (!str_into(f, "url", out->file.url, sizeof out->file.url, true) || !https_url(out->file.url)) { *why = "a file that is not on https"; goto done; }
            if (!str_into(f, "sha256", out->file.sha256, sizeof out->file.sha256, true) || !hex64(out->file.sha256)) { *why = "a file without its SHA-256"; goto done; }
            if (out->file.size <= 0 || out->file.size > YC_UPD_FILE_MAX) { *why = "a file of a bad size"; goto done; }
        } else { *why = "a file of a kind this build does not know"; goto done; }
        out->has_file = true;
    }
    ok = true;
    *why = NULL;
done:
    yyjson_doc_free(d);
    if (!ok) memset(out, 0, sizeof *out);
    return ok;
}

/* a SHA256SUMS line's digest for one file (sha256sum's "<64 hex>  <name>" or "<64 hex> *<name>"): lines read with their
 * length, never past n; a line too long or not of that shape skipped */
bool yc_upd_sums_find(const char *text, size_t n, const char *name, char out[65]) {
    size_t nl = name ? strlen(name) : 0;
    out[0] = 0;
    if (!text || !nl) return false;
    for (size_t at = 0; at < n;) {
        const char *line = text + at;
        const char *e = memchr(line, '\n', n - at);
        size_t len = e ? (size_t)(e - line) : n - at;
        at += len + 1;
        if (len && line[len - 1] == '\r') len--;
        if (len != 64 + 2 + nl) continue;
        if (line[64] != ' ' || (line[65] != ' ' && line[65] != '*') || memcmp(line + 66, name, nl)) continue;
        char hex[65];
        for (int i = 0; i < 64; i++) hex[i] = line[i] >= 'A' && line[i] <= 'F' ? (char)(line[i] - 'A' + 'a') : line[i];
        hex[64] = 0;
        if (!hex64(hex)) continue;
        memcpy(out, hex, 65);
        return true;
    }
    return false;
}
