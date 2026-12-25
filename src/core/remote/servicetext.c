/* What service.c writes and reads, without the machine: two builds' order, the build a path is of, systemd's unit. */
#include "core/remote/service.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

int yc_build_cmp(const char *a, const char *b) {
    for (int part = 0; part < 3; part++) {
        long x = 0, y = 0;
        for (; *a >= '0' && *a <= '9'; a++) if (x < 1000000) x = x * 10 + (*a - '0');
        for (; *b >= '0' && *b <= '9'; b++) if (y < 1000000) y = y * 10 + (*b - '0');
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

static void unit_word(yb_buf *b, const char *s, bool command) {   /* systemd's quoting: \ and " escaped, % twice, and in a command $ twice */
    yb_buf_puts(b, "\"");
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') yb_buf_puts(b, "\\");
        if (*s == '%' || (*s == '$' && command)) yb_buf_append(b, s, 1);
        yb_buf_append(b, s, 1);
    }
    yb_buf_puts(b, "\"");
}

char *yc_service_unit(const char *exe, const char *data_dir) {
    if (!exe || !data_dir || exe[0] != '/' || strpbrk(exe, "\r\n") || strpbrk(data_dir, "\r\n")) return NULL;
    yb_buf b = { 0 };
    char *dir = yb_printf("YCODE_DATA_DIR=%s", data_dir);
    /* no limit on starts: whatever ends it, it comes back; the core first when stopped, what it started after */
    yb_buf_puts(&b, "[Unit]\nDescription=YCode: agents and bots\nStartLimitIntervalSec=0\n\n[Service]\nExecStart=");
    unit_word(&b, exe, true);
    yb_buf_puts(&b, " --core\nEnvironment=YCODE_SERVICE=1\nEnvironment=");
    unit_word(&b, dir, false);
    yb_buf_puts(&b, "\nRestart=always\nRestartSec=2\nKillMode=mixed\nTimeoutStopSec=20\n\n[Install]\nWantedBy=default.target\n");
    free(dir);
    return yb_buf_take(&b);
}

bool yc_service_unit_is(const char *unit, const char *data_dir) {
    yb_buf b = { 0 };
    char *dir = yb_printf("YCODE_DATA_DIR=%s", data_dir);
    yb_buf_puts(&b, "\nEnvironment=");
    unit_word(&b, dir, false);
    yb_buf_puts(&b, "\n");
    bool is = strstr(unit, b.p) != NULL;
    yb_buf_free(&b);
    free(dir);
    return is;
}

bool yc_bin_build_of(const char *exe, const char *home, char *build, size_t cap) {
    if (!exe || !home || !*home) return false;
    char *bin = yb_printf("%s/.ycode/bin/", home);
    size_t n = strlen(bin);
    bool is = !strncmp(exe, bin, n);
    const char *b = exe + n, *e = is ? strchr(b, '/') : NULL;
    is = e && e > b && !strcmp(e, "/ycoded") && (size_t)(e - b) < cap;
    if (is) yb_snprintf(build, cap, "%.*s", (int)(e - b), b);
    free(bin);
    return is;
}
