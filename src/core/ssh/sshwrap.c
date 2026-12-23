/* A command as it is sent to a server (sshwrap.h). */
#include "core/ssh/sshwrap.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

char *yc_ssh_quote(const char *s) {
    yb_buf b = { 0 };
    yb_buf_append(&b, "'", 1);
    for (; *s; s++) if (*s == '\'') yb_buf_puts(&b, "'\\''"); else yb_buf_append(&b, s, 1);
    yb_buf_append(&b, "'", 1);
    return yb_buf_take(&b);
}

char *yc_ssh_wrap_raw(const char *script, size_t n) {
    yb_buf b = { 0 };
    yb_buf_puts(&b, "exec /bin/sh -c 'eval \"$(printf %b \"");
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)script[i];
        if (c < 32 || c > 126 || strchr("'\"\\$`!", c)) {
            char o[8];
            yb_snprintf(o, sizeof o, "\\0%03o", c);
            yb_buf_puts(&b, o);
        } else yb_buf_append(&b, script + i, 1);
    }
    yb_buf_puts(&b, "\")\"'");
    return yb_buf_take(&b);
}

/* "cd …" for a folder: "~" and "~/x" are `home`'s (a shell word) */
static void put_cd(yb_buf *b, const char *cwd, const char *home) {
    bool tilde = *cwd == '~' && (!cwd[1] || cwd[1] == '/');
    char *q = yc_ssh_quote(tilde ? (cwd[1] ? cwd + 2 : "") : cwd);
    yb_buf_puts(b, "cd -- ");
    if (tilde) { yb_buf_puts(b, home); yb_buf_puts(b, "/"); }
    yb_buf_puts(b, q);
    yb_buf_puts(b, " || exit 1\n");
    free(q);
}

char *yc_ssh_sudo(const char *cmd, size_t n, const char *ask, const char *begun, const char *cwd) {
    yb_buf in = { 0 }, b = { 0 };
    yb_buf_puts(&in, "if [ -n \"$2\" ]; then LC_ALL=$2; export LC_ALL; else unset LC_ALL; fi\necho ");
    yb_buf_puts(&in, begun);
    yb_buf_puts(&in, " >&2\n");
    if (cwd && *cwd) put_cd(&in, cwd, "\"$1\"");
    yb_buf_puts(&in, "shift 2\n");
    yb_buf_append(&in, cmd, n);
    char *script = yb_buf_take(&in), *q = yc_ssh_quote(script);
    yb_buf_puts(&b, "y=${LC_ALL-}\nLC_ALL=C sudo -S -p ");
    yb_buf_puts(&b, ask);
    yb_buf_puts(&b, " -- /bin/sh -c ");
    yb_buf_puts(&b, q);
    yb_buf_puts(&b, " sh \"$HOME\" \"$y\"\n");
    free(script);
    free(q);
    return yb_buf_take(&b);
}

char *yc_ssh_wrap(const char *cmd, size_t n, const char *mark, const char *cwd, const char **why) {
    *why = NULL;
    if (n > YC_SSH_CMD_MAX) { *why = YB_T("core-srv-command-long"); return NULL; }
    if (memchr(cmd, 0, n)) { *why = YB_T("core-srv-command-nul"); return NULL; }
    yb_buf b = { 0 };
    char head[256];
    yb_snprintf(head, sizeof head, "g=$(ps -o pgid= -p $$ 2>/dev/null | tr -d \" \"); echo \"%s ${g:-$$}\" >&2; unset g\n", mark);
    yb_buf_puts(&b, head);
    if (cwd && *cwd) put_cd(&b, cwd, "\"$HOME\"");
    yb_buf_append(&b, cmd, n);
    char *out = yc_ssh_wrap_raw(b.p, b.len);
    yb_buf_free(&b);
    if (strlen(out) > YC_SSH_LINE_MAX) { free(out); *why = YB_T("core-srv-command-long"); return NULL; }
    return out;
}

bool yc_ssh_mark_read(const char *err, size_t n, const char *mark, long *pgid, size_t *from, size_t *to) {
    size_t k = strlen(mark);
    for (size_t i = 0; i + k < n; i++) {
        if (memcmp(err + i, mark, k) || err[i + k] != ' ') continue;
        const char *e = memchr(err + i, '\n', n - i);
        if (!e) return false;
        long g = 0;
        for (const char *p = err + i + k + 1; p < e && *p >= '0' && *p <= '9' && g < 100000000L; p++) g = g * 10 + (*p - '0');
        *pgid = g > 1 ? g : 0;
        *from = i;
        *to = (size_t)(e + 1 - err);
        return true;
    }
    return false;
}
