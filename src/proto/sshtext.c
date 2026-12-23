/* What ssh's words say, and the address a person types (sshtext.h). */
#include "proto/sshtext.h"
#include "proto/msg.h"
#include <stdlib.h>
#include <yyjson.h>
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

static bool alnum(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool yc_ssh_host_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (!n || n >= YC_SSH_HOST || *s == '-') return false;
    for (; *s; s++) if (!alnum(*s) && !strchr("._-:%", *s)) return false;
    return true;
}

bool yc_ssh_user_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (!n || n >= YC_SSH_USER || *s == '-') return false;
    for (; *s; s++) if ((unsigned char)*s <= 32 || *s == 127 || strchr("'\"`$;&<>|(){}*?!#", *s)) return false;
    return true;
}

/* ---- the address field ---- */

/* the next word of a command line: quotes as a shell's, no expansion; false at the end. cap bytes (longer: cut) */
static bool word(const char **at, char *out, size_t cap) {
    const char *p = *at;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (!*p) { *at = p; return false; }
    size_t n = 0;
    char q = 0;
    for (; *p; p++) {
        if (q) { if (*p == q) { q = 0; continue; } }
        else if (*p == '\'' || *p == '"') { q = *p; continue; }
        else if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') break;
        else if (*p == '\\' && (p[1] == ' ' || p[1] == '\'' || p[1] == '"' || p[1] == '\\')) p++;
        if (n + 1 < cap) out[n++] = *p;
    }
    out[yb_utf8_trim(out, n)] = 0;
    *at = p;
    return true;
}

static int port_of(const char *s) {
    int v = 0;
    if (!*s) return 0;
    for (; *s; s++) { if (*s < '0' || *s > '9' || v > 65535) return 0; v = v * 10 + (*s - '0'); }
    return v >= 1 && v <= 65535 ? v : 0;
}

/* user@host:port into its parts */
static bool target(const char *s, yc_ssh_addr *o) {
    char t[YC_SSH_USER + YC_SSH_HOST + 32];
    if (!strncmp(s, "ssh://", 6)) s += 6;
    if (strlen(s) >= sizeof t) return false;
    yb_snprintf(t, sizeof t, "%s", s);
    char *h = t, *at = strrchr(t, '@');
    if (at) {
        *at = 0;
        h = at + 1;
        if (!yc_ssh_user_ok(t)) return false;
        yb_snprintf(o->user, sizeof o->user, "%s", t);
    }
    size_t n = strlen(h);
    if (n && h[n - 1] == '/') h[--n] = 0;   /* (ssh://host/) */
    char *port = NULL;
    if (*h == '[') {   /* [::1]:22 */
        char *e = strchr(h, ']');
        if (!e) return false;
        *e = 0;
        h++;
        if (e[1] == ':') port = e + 2;
        else if (e[1]) return false;
    } else {
        char *c = strchr(h, ':');
        if (c && !strchr(c + 1, ':')) { *c = 0; port = c + 1; }   /* (two colons: an IPv6 address, no port) */
    }
    if (port) { int p = port_of(port); if (!p) return false; o->port = p; }
    if (!yc_ssh_host_ok(h)) return false;
    yb_snprintf(o->host, sizeof o->host, "%s", h);
    return true;
}

static void unknown(yc_ssh_addr *o, const char *w) {
    size_t n = strlen(o->unknown);
    if (n + 2 < sizeof o->unknown) yb_snprintf(o->unknown + n, sizeof o->unknown - n, "%s%s", n ? " " : "", w);
}

bool yc_ssh_addr_read(const char *in, yc_ssh_addr *o) {
    memset(o, 0, sizeof *o);
    if (!in) return false;
    const char *p = in;
    char w[YC_SSH_PATH];
    if (!word(&p, w, sizeof w)) return false;
    if (strcmp(w, "ssh") && w[0] != '-') {   /* the address alone */
        char rest[2];
        const char *q = p;
        if (word(&q, rest, sizeof rest)) return false;
        return target(w, o);
    }
    bool have = false;
    if (w[0] == '-') p = in;
    while (word(&p, w, sizeof w)) {
        if (have) { unknown(o, w); continue; }   /* a command after the host */
        if (w[0] != '-' || !w[1]) { if (!target(w, o)) return false; have = true; continue; }
        char k = w[1];
        if (!strchr("pilJoBbcDEeFILmOQRSWwP", k)) { unknown(o, w); continue; }   /* a flag with no value (-v, -A, -C) */
        char v[YC_SSH_PATH];
        if (w[2]) yb_snprintf(v, sizeof v, "%s", w + 2);
        else if (!word(&p, v, sizeof v)) { unknown(o, w); break; }
        const char *val = v;
        if (k == 'o') {   /* -o Port=2222, -o "Port 2222" */
            static const struct { const char *name; char k; } OPT[] = { { "port", 'p' }, { "user", 'l' }, { "identityfile", 'i' }, { "proxyjump", 'J' } };
            char *e = v;
            while (*e && *e != '=' && *e != ' ') e++;
            size_t nk = (size_t)(e - v);
            while (*e == '=' || *e == ' ') e++;
            for (size_t i = 0; i < sizeof OPT / sizeof *OPT; i++) if (strlen(OPT[i].name) == nk && !strncasecmp(v, OPT[i].name, nk)) { k = OPT[i].k; val = e; }
        }
        if (k == 'p') { int n = port_of(val); if (!n) return false; o->port = n; }
        else if (k == 'l') { if (!yc_ssh_user_ok(val)) return false; yb_snprintf(o->user, sizeof o->user, "%s", val); }
        else if (k == 'i') yb_snprintf(o->key, sizeof o->key, "%s", val);
        else if (k == 'J') yb_snprintf(o->jump, sizeof o->jump, "%s", val);
        else { char both[80]; yb_snprintf(both, sizeof both, "-%c %.60s", k, val); unknown(o, both); }
    }
    return have;
}

/* ---- ssh's questions ---- */

static const char *find(const char *s, size_t n, const char *what) {
    size_t k = strlen(what);
    for (size_t i = 0; i + k <= n; i++) if (!memcmp(s + i, what, k)) return s + i;
    return NULL;
}
static bool ends(const char *s, size_t n, const char *what) { size_t k = strlen(what); return n >= k && !memcmp(s + n - k, what, k); }

/* a SHA256:... or MD5:... fingerprint at or after s, ended at e */
static void print_read(const char *s, const char *e, char *out, size_t cap) {
    out[0] = 0;
    const char *p = find(s, (size_t)(e - s), "SHA256:");
    if (!p) p = find(s, (size_t)(e - s), "MD5:");
    if (!p) return;
    const char *q = p;
    while (q < e && (alnum(*q) || *q == ':' || *q == '+' || *q == '/' || *q == '=')) q++;
    if ((size_t)(q - p) < cap) yb_snprintf(out, cap, "%.*s", (int)(q - p), p);
}

/* "user@host" of n bytes; a user or a host ssh could not have: false */
static bool login_read(const char *s, size_t n, yc_ssh_ask *o) {
    char t[YC_SSH_USER + YC_SSH_HOST + 2];
    if (n >= sizeof t || memchr(s, 0, n)) return false;
    memcpy(t, s, n);
    t[n] = 0;
    char *at = strrchr(t, '@');
    if (!at) return false;
    *at = 0;
    if (!yc_ssh_user_ok(t) || !yc_ssh_host_ok(at + 1)) return false;
    yb_snprintf(o->user, sizeof o->user, "%s", t);
    yb_snprintf(o->host, sizeof o->host, "%s", at + 1);
    return true;
}

void yc_ssh_ask_read(const char *q, size_t n, yc_ssh_ask *o) {
    memset(o, 0, sizeof *o);
    if (!q || !n) return;
    const char *e = q + n;
    o->kind = YC_SSH_ASK_OTHER;
    const char *a = find(q, n, "The authenticity of host '");
    if (a && find(q, n, "yes/no")) {
        o->kind = YC_SSH_ASK_HOSTKEY;
        a += strlen("The authenticity of host '");
        const char *z = a;
        while (z < e && *z != '\'' && *z != ' ' && *z != '\n') z++;
        if ((size_t)(z - a) < sizeof o->host) yb_snprintf(o->host, sizeof o->host, "%.*s", (int)(z - a), a);
        const char *k = find(q, n, " key fingerprint is");
        if (k) {
            const char *b = k;
            while (b > q && alnum(b[-1])) b--;
            if ((size_t)(k - b) < sizeof o->type) yb_snprintf(o->type, sizeof o->type, "%.*s", (int)(k - b), b);
            print_read(k, e, o->print, sizeof o->print);
        }
        return;
    }
    while (n && (q[n - 1] == ' ' || q[n - 1] == '\n' || q[n - 1] == '\r')) n--;
    static const char KEY[] = "Enter passphrase for key '";
    if (n > sizeof KEY && !memcmp(q, KEY, sizeof KEY - 1) && ends(q, n, "':")) {
        size_t k = n - 2 - (sizeof KEY - 1);
        if (k && k < sizeof o->path && !memchr(q + sizeof KEY - 1, '\n', k) && !memchr(q + sizeof KEY - 1, 0, k)) {
            o->kind = YC_SSH_ASK_PASSPHRASE;
            memcpy(o->path, q + sizeof KEY - 1, k);
            o->path[k] = 0;
        }
        return;
    }
    /* the two whose words are ssh's own: "u@h's password:", and a server that asks for one itself, "(u@h) Password:" */
    static const char PW[] = "'s password:";
    if (n > sizeof PW && !memcmp(q + n - (sizeof PW - 1), PW, sizeof PW - 1)) {
        if (login_read(q, n - (sizeof PW - 1), o)) o->kind = YC_SSH_ASK_PASSWORD;
    } else if (*q == '(' && ends(q, n, ") Password:")) {
        size_t k = n - strlen(") Password:");
        if (k > 1 && login_read(q + 1, k - 1, o)) o->kind = YC_SSH_ASK_PASSWORD;
    }
}

/* ---- why it ended ---- */

int yc_ssh_why(const char *err, size_t n, char *line, size_t cap, char *print, size_t print_cap) {
    static const struct { const char *text; int why; } SAID[] = {
        { "REMOTE HOST IDENTIFICATION HAS CHANGED", YC_SSH_HOSTKEY_CHANGED },   /* (before "verification failed": both are said) */
        { "Host key verification failed", YC_SSH_HOSTKEY },
        { "Permission denied (", YC_SSH_DENIED }, { "Too many authentication failures", YC_SSH_DENIED }, { "No more authentication methods", YC_SSH_DENIED },
        { "Could not resolve hostname", YC_SSH_NO_HOST }, { "Name or service not known", YC_SSH_NO_HOST },
        { "Connection refused", YC_SSH_NO_ANSWER }, { "Connection timed out", YC_SSH_NO_ANSWER }, { "Operation timed out", YC_SSH_NO_ANSWER },
        { "No route to host", YC_SSH_NO_ANSWER }, { "Network is unreachable", YC_SSH_NO_ANSWER }, { "timed out during banner exchange", YC_SSH_NO_ANSWER },
        { "Bad configuration option", YC_SSH_CONFIG }, { "terminating, ", YC_SSH_CONFIG }, { "Bad owner or permissions", YC_SSH_CONFIG },
        { "Broken pipe", YC_SSH_LOST }, { "Connection reset", YC_SSH_LOST }, { "not responding", YC_SSH_LOST }, { "Connection closed", YC_SSH_LOST }, { "closed by remote host", YC_SSH_LOST },
    };
    if (print && print_cap) print[0] = 0;
    if (cap) line[0] = 0;
    if (!err) n = 0;
    const char *at = NULL;
    int why = YC_SSH_FAILED;
    for (size_t i = 0; i < sizeof SAID / sizeof *SAID && !at; i++) if ((at = find(err, n, SAID[i].text)) != NULL) why = SAID[i].why;
    if (why == YC_SSH_HOSTKEY_CHANGED && print) print_read(at, err + n, print, print_cap);
    if (!at) {   /* its last line with words */
        while (n && (unsigned char)err[n - 1] <= 32) n--;
        at = err + n;
        if (!n) return why;
        at--;
    }
    const char *b = at, *e = at;
    while (b > err && b[-1] != '\n') b--;
    while (e < err + n && *e != '\n') e++;
    if (why == YC_SSH_HOSTKEY_CHANGED) { b = at; e = at + strlen(SAID[0].text); }   /* (in a frame of @) */
    if (cap) yb_clean_line(line, cap, b, (size_t)(e - b), cap - 1);
    return why;
}

bool yc_srvask_is(const char *json) { return json && !strncmp(json, "{\"" YC_SRV_ASK_KEY "\"", sizeof YC_SRV_ASK_KEY + 2); }

char *yc_srvask_text(const char *json) {
    if (!yc_srvask_is(json)) return NULL;
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    yyjson_val *o = yyjson_obj_get(yyjson_doc_get_root(d), YC_SRV_ASK_KEY);
    const char *server = yyjson_get_str(yyjson_obj_get(o, "server")), *login = yyjson_get_str(yyjson_obj_get(o, "login")), *cmd = yyjson_get_str(yyjson_obj_get(o, "command")),
               *cwd = yyjson_get_str(yyjson_obj_get(o, "cwd")), *why = yyjson_get_str(yyjson_obj_get(o, "why")), *into = yyjson_get_str(yyjson_obj_get(o, "into"));
    int kind = (int)yyjson_get_sint(yyjson_obj_get(o, "kind"));
    char *t = NULL;
    if (server && cmd)
        t = yb_printf("%s%s%s%s%s%s%s\n%s%s%s%s%s%s", server, login ? " (" : "", login ? login : "", login ? ")" : "", cwd ? "\n" : "", cwd ? cwd : "",
                      into ? "\n$ " : "", into ? into : "", into ? "\n< " : kind == YC_SRVLOG_UPLOAD ? "\xe2\x86\x91 " : kind == YC_SRVLOG_DOWNLOAD ? "\xe2\x86\x93 " : kind == YC_SRVLOG_LIST ? "ls " : yyjson_get_bool(yyjson_obj_get(o, "sudo")) ? "[sudo] $ " : "$ ", cmd, why ? "\n\n" : "", why ? why : "", "");
    yyjson_doc_free(d);
    return t;
}

void yc_ssh_plain(char *t) {
    char *o = t;
    for (const char *p = t; *p;) {
        unsigned char c = (unsigned char)*p;
        if (c == 27) {
            p++;
            if (*p == '[') { p++; while (*p >= 0x20 && *p < 0x40) p++; if (*p >= 0x40 && *p < 0x7f) p++; }   /* CSI ... final */
            else if (*p == ']' || *p == 'P' || *p == '^' || *p == '_' || *p == 'X') {   /* OSC, DCS ...: to BEL or ESC \, at most a line */
                while (*p && *p != 7 && *p != 27 && *p != '\n') p++;
                if (*p == 7) p++; else if (p[0] == 27 && p[1] == '\\') p += 2;
            } else { while (*p >= 0x20 && *p < 0x30) p++; if (*p >= 0x30 && *p < 0x7f) p++; }
            continue;
        }
        if (c == '\r') { p++; if (*p != '\n' && *p) *o++ = '\n'; continue; }
        if ((c < 32 && c != '\n' && c != '\t') || c == 127) { p++; continue; }
        if (c == 0xC2 && (unsigned char)p[1] >= 0x80 && (unsigned char)p[1] < 0xA0) { p += 2; continue; }   /* (C1) */
        *o++ = *p++;
    }
    *o = 0;
}
