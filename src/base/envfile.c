/* The login shell's environment on disk (envfile.h). */
#include "base/envfile.h"
#include "base/app.h"
#include "base/util.h"   /* yb_snprintf */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the first field: "<app id>-env 1" ("ycode-env 1") */
static void env_magic(char *out, size_t cap) { yb_snprintf(out, cap, "%s-env 1", YB_APP.id); }

void yb_envfile_write(yb_buf *b, const char *shell, long long now, char *const *list) {
    char t[32];
    yb_snprintf(t, sizeof t, "%lld", now);
    char mg[64];
    env_magic(mg, sizeof mg);
    yb_buf_append(b, mg, strlen(mg) + 1);   /* (with its NUL) */
    yb_buf_append(b, shell ? shell : "", (shell ? strlen(shell) : 0) + (shell ? 1 : 0));
    if (!shell) yb_buf_append(b, "", 1);
    yb_buf_append(b, t, strlen(t) + 1);
    for (int i = 0; list && list[i]; i++) {
        const char *eq = strchr(list[i], '=');
        if (!eq || eq == list[i]) continue;
        yb_buf_append(b, list[i], strlen(list[i]) + 1);
    }
}

/* the NUL ended field at buf[*at], or NULL when it runs past n; *at moves past it */
static const char *field(const char *buf, size_t n, size_t *at) {
    if (*at >= n) return NULL;
    const char *p = buf + *at, *z = memchr(p, 0, n - *at);
    if (!z) return NULL;
    *at = (size_t)(z - buf) + 1;
    return p;
}

int yb_envfile_read(const char *buf, size_t n, const char *shell, long long now, long long max_age,
                    void (*each)(void *u, const char *kv), void *u) {
    if (!buf || n > YB_ENVFILE_MAX) return -1;
    size_t at = 0;
    const char *magic = field(buf, n, &at), *sh = field(buf, n, &at), *when = field(buf, n, &at);
    char mg[64];
    env_magic(mg, sizeof mg);
    if (!magic || !sh || !when || strcmp(magic, mg) || strcmp(sh, shell ? shell : "")) return -1;
    char *end = NULL;
    long long t = strtoll(when, &end, 10);
    if (!*when || !end || *end || t > now || now - t > max_age) return -1;
    /* every entry checked before any is given: a damaged file gives none */
    size_t first = at;
    int count = 0;
    while (at < n) {
        const char *kv = field(buf, n, &at);
        if (!kv) return -1;   /* cut short */
        const char *eq = strchr(kv, '=');
        if (!eq || eq == kv || ++count > YB_ENVFILE_ENTRIES) return -1;
    }
    at = first;
    for (const char *kv; (kv = field(buf, n, &at));) each(u, kv);
    return count;
}
