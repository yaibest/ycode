/* hostcfg.h */
#include "core/remote/hostcfg.h"
#include "base/util.h"
#include "os/fs.h"
#include <uv.h>
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void yc_psk_hex(const uint8_t psk[32], char out[65]) {
    for (int i = 0; i < 32; i++) yb_snprintf(out + i * 2, 3, "%02x", psk[i]);
}

bool yc_psk_parse(const char *hex, uint8_t psk[32]) {
    if (!hex || strlen(hex) != 64) return false;
    for (int i = 0; i < 32; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            char c = hex[i * 2 + k];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            v = v * 16 + (unsigned)d;
        }
        psk[i] = (uint8_t)v;
    }
    return true;
}

void yc_host_cfg_new_key(yc_host_cfg *c) { if (uv_random(NULL, NULL, c->psk, sizeof c->psk, 0, NULL) != 0) abort(); }

bool yc_host_cfg_load(const char *data_dir, yc_host_cfg *out, char *why, size_t cap) {
    memset(out, 0, sizeof *out);
    out->direct_port = YC_HOST_PORT;
    char *path = yb_printf("%s/remote/host.json", data_dir);
    size_t n = 0;
    char *text = yb_fs_read(path, 16384, &n);
    free(path);
    yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
    if (text) { memset(text, 0, n); free(text); }
    yyjson_val *o = yyjson_doc_get_root(d);
    bool have_key = false;
    if (yyjson_is_obj(o)) {
        out->enabled = yyjson_get_bool(yyjson_obj_get(o, "enabled"));
        yyjson_val *p = yyjson_obj_get(o, "direct_port");
        if (yyjson_is_int(p) && yyjson_get_int(p) > 0 && yyjson_get_int(p) < 65536) out->direct_port = (int)yyjson_get_int(p);
        const char *h = yyjson_get_str(yyjson_obj_get(o, "direct_host"));
        if (h) yb_snprintf(out->direct_host, sizeof out->direct_host, "%s", h);
        have_key = yc_psk_parse(yyjson_get_str(yyjson_obj_get(o, "psk")), out->psk);
    }
    yyjson_doc_free(d);
    const char *ep = getenv("YCODE_NPF_PORT"), *ek = getenv("YCODE_NPF_PSK");
    if (ep && atoi(ep) > 0) { out->direct_port = atoi(ep); out->enabled = true; }
    if (ek && yc_psk_parse(ek, out->psk)) { have_key = true; out->enabled = true; }
    if (!have_key) { yb_snprintf(why, cap, "no remote/host.json with a key: run `ycode remote enable`"); return false; }
    return true;
}

bool yc_host_cfg_save(const char *data_dir, const yc_host_cfg *c) {
    char hex[65];
    yc_psk_hex(c->psk, hex);
    char *dir = yb_printf("%s/remote", data_dir), *path = yb_printf("%s/host.json", dir);
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    char *json = yb_printf("{\n  \"enabled\": %s,\n  \"direct_port\": %d,\n  \"direct_host\": \"%s\",\n  \"psk\": \"%s\"\n}\n",
                           c->enabled ? "true" : "false", c->direct_port, c->direct_host, hex);
    bool ok = yb_fs_write_atomic(path, json, strlen(json), YB_FS_FILE_PRIVATE, NULL);
    memset(json, 0, strlen(json));
    memset(hex, 0, sizeof hex);
    free(json); free(path); free(dir);
    return ok;
}

bool yc_claim_code(const char *in, char out[15]) {
    static const char alpha[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";
    int n = 0;
    for (const char *p = in ? in : ""; *p; p++) {
        char c = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;
        if (c == ' ' || c == '-' || c == '\t') continue;
        if (n == 12 || !strchr(alpha, c) || !c) return false;
        out[n + n / 4] = c;
        if (n % 4 == 3 && n < 11) out[n + n / 4 + 1] = '-';
        n++;
    }
    out[14] = 0;
    return n == 12;
}

bool yc_host_claim_write(const char *data_dir, const char *code) {
    char c[15];
    if (!yc_claim_code(code, c)) return false;
    char *dir = yb_printf("%s/remote", data_dir), *path = yb_printf("%s/host-account.json", dir);
    char *json = yb_printf("{\"login\":\"#claim\",\"password\":\"%s\"}", c);
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    bool ok = yb_fs_write_atomic(path, json, strlen(json), YB_FS_FILE_PRIVATE, NULL);
    free(dir); free(path); free(json);
    return ok;
}

void yc_link_web_base(const char *server_url, char *out, size_t cap) {
    out[0] = 0;
    const char *rest = NULL, *scheme = NULL;
    if (!strncmp(server_url, "wss://", 6)) { scheme = "https://"; rest = server_url + 6; }
    else if (!strncmp(server_url, "ws://", 5)) { scheme = "http://"; rest = server_url + 5; }
    else if (!strncmp(server_url, "https://", 8)) { scheme = "https://"; rest = server_url + 8; }
    if (!rest) return;
    size_t n = strcspn(rest, "/?#");
    if (n == 0 || memchr(rest, '@', n) || strpbrk(rest, "\"\\ ") ) return;
    /* a default port dropped (the platform's own links have none: https://host/..., not https://host:443/...) */
    if (!strcmp(scheme, "https://") && n > 4 && !memcmp(rest + n - 4, ":443", 4)) n -= 4;
    else if (!strcmp(scheme, "http://") && n > 3 && !memcmp(rest + n - 3, ":80", 3)) n -= 3;
    yb_snprintf(out, cap, "%s%.*s", scheme, (int)n, rest);
}

double yc_desk_platform_wait(int tries, bool answered) {
    const double most = 3600.0;
    if (answered || tries >= 6) return most;
    return 60.0 * (double)(1 << (tries < 0 ? 0 : tries));
}
