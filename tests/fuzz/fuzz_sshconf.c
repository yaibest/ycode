/* What ssh and the person's ssh configuration say (core/ssh/sshconf.h, proto/sshtext.h, core/ssh/sshwrap.h): any bytes.
 * A name, a host, a user that comes out is one that may go on ssh's command line; what is wrapped has nothing left that
 * a shell reads. */
#include "base/util.h"
#include "core/ssh/sshconf.h"
#include "core/ssh/sshwrap.h"
#include "proto/sshtext.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void inc(void *u, const char *p) { *(size_t *)u += strlen(p); }

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (!n) return 0;
    int op = d[0] % 7;
    char *t = malloc(n);   /* (n - 1 bytes and a NUL: exact, so a read past them is seen) */
    if (!t) abort();
    memcpy(t, d + 1, n - 1);
    t[n - 1] = 0;
    size_t m = n - 1;
    if (op == 6) {   /* a server's output for the model: no longer, nothing left that a terminal acts on */
        yc_ssh_plain(t);
        if (strlen(t) > m) abort();
        for (const unsigned char *p = (const unsigned char *)t; *p; p++) if ((*p < 32 && *p != '\n' && *p != '\t') || *p == 127) abort();
    } else if (op == 0) {
        yc_sshconf c = { 0 };
        size_t k = 0;
        yc_sshconf_scan(&c, t, m, inc, &k);
        for (int i = 0; i < c.n; i++) if (!yc_sshconf_name_ok(c.names[i])) abort();
        yc_sshconf_free(&c);
    } else if (op == 1) {
        yc_ssh_g g;
        if (yc_ssh_g_read(t, m, &g) && !g.host[0]) abort();
        if (g.port < 0 || g.port > 65535) abort();
    } else if (op == 2) {
        yc_ssh_addr a;
        if (yc_ssh_addr_read(t, &a) && (!yc_ssh_host_ok(a.host) || (a.user[0] && !yc_ssh_user_ok(a.user)) || a.port < 0 || a.port > 65535)) abort();
    } else if (op == 3) {
        yc_ssh_ask a;
        yc_ssh_ask_read(t, m, &a);
        if (a.kind == YC_SSH_ASK_PASSWORD && (!yc_ssh_user_ok(a.user) || !yc_ssh_host_ok(a.host))) abort();
    } else if (op == 4) {
        char line[64], print[128];
        int w = yc_ssh_why(t, m, line, sizeof line, print, sizeof print);
        if (w <= YC_SSH_OK || w >= YC_SSH_WHYS || strlen(line) >= sizeof line) abort();
        long g;
        size_t from, to;
        if (yc_ssh_mark_read(t, m, "ab", &g, &from, &to) && (from >= to || to > m || g < 0)) abort();
    } else {
        const char *why;
        char *w = yc_ssh_wrap(t, m, "mark", NULL, &why);
        if (!w != !!why) abort();
        if (w) {
            static const char H[] = "exec /bin/sh -c 'eval \"$(printf %b \"";
            size_t k = strlen(w);
            if (k < sizeof H + 3 || strncmp(w, H, sizeof H - 1)) abort();
            for (char *p = w + sizeof H - 1; p < w + k - 4; p++) if (*p < 32 || *p > 126 || strchr("'\"$`!", *p) || (*p == '\\' && p[1] != '0')) abort();
        }
        free(w);
    }
    free(t);
    return 0;
}
