/* core/ssh/readonly.h and ownssh.h: any bytes as a command. What it says "only reads" has nothing a shell acts on outside its quotes,
 * begins with a plain word, and is judged the same with a space before it. */
#include "core/ssh/readonly.h"
#include "core/ssh/ownssh.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static bool host(void *u, const char *h) { size_t *n = u; if (!*h || strlen(h) > 300) abort(); *n += 1; return false; }

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    char *t = malloc(n + 1);
    if (!t) abort();
    t[0] = ' ';
    if (n) memcpy(t + 1, d, n);
    char *e = malloc(n ? n : 1);   /* (exact: a read past it is seen) */
    if (!e) abort();
    if (n) memcpy(e, d, n);
    bool r = yc_ssh_readonly(e, n, NULL);
    if (r && n < YC_READONLY_MAX && !yc_ssh_readonly(t, n + 1, NULL)) abort();
    size_t hosts = 0;
    yc_ownssh_hosts(e, n, host, &hosts);
    if (r) {
        char q = 0;
        bool first = true;
        for (size_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char)e[i];
            if (c == '\n' || c == '\r' || !c) abort();
            if (q) { if (c == (unsigned char)q) q = 0; else if (q == '"' && strchr("$`\\", c)) abort(); continue; }
            if (c == '\'' || c == '"') { if (first) abort(); q = (char)c; continue; }
            if (strchr(";&|<>$`(){}*?[]~#!\\", c)) abort();
            if (first && c == '=') abort();
            if (c == ' ' || c == '\t') { for (size_t k = 0; k < i && first; k++) if (e[k] != ' ' && e[k] != '\t') first = false; }
        }
        if (q) abort();
    }
    free(e);
    free(t);
    return 0;
}
