/* The login shell's environment on disk (base/envfile.c): written and read back; another shell, too old, from the
 * future, cut short, an entry without '=': none of it used. */
#include "unit.h"
#include "base/envfile.h"
#include <stdlib.h>
#include <string.h>

typedef struct { char got[8][64]; int n; } got;

static void take(void *u, const char *kv) {
    got *g = u;
    if (g->n < 8) strncpy(g->got[g->n++], kv, 63);
}

void test_envfile(void) {
    char *list[] = { "PATH=/opt/homebrew/bin:/usr/bin", "HOME=/Users/a", "noequals", "=x", "EMPTY=", "MULTI=a\nb", NULL };
    yc_buf b = { 0 };
    yc_envfile_write(&b, "/bin/zsh", 1000, list);
    got g = { .n = 0 };
    CHECK(yc_envfile_read(b.p, b.len, "/bin/zsh", 1000 + 3600, YC_ENVFILE_MAX_AGE, take, &g) == 4);
    CHECK(g.n == 4 && !strcmp(g.got[0], "PATH=/opt/homebrew/bin:/usr/bin") && !strcmp(g.got[2], "EMPTY=") && !strcmp(g.got[3], "MULTI=a\nb"));
    got none = { .n = 0 };
    CHECK(yc_envfile_read(b.p, b.len, "/bin/bash", 1000, YC_ENVFILE_MAX_AGE, take, &none) == -1);   /* another shell */
    CHECK(yc_envfile_read(b.p, b.len, "/bin/zsh", 1000 + YC_ENVFILE_MAX_AGE + 1, YC_ENVFILE_MAX_AGE, take, &none) == -1);   /* too old */
    CHECK(yc_envfile_read(b.p, b.len, "/bin/zsh", 999, YC_ENVFILE_MAX_AGE, take, &none) == -1);   /* written after now */
    CHECK(yc_envfile_read(b.p, b.len - 1, "/bin/zsh", 1000, YC_ENVFILE_MAX_AGE, take, &none) == -1);   /* cut short */
    yc_buf bad = { 0 };
    yc_buf_append(&bad, b.p, b.len);
    yc_buf_append(&bad, "broken", 7);   /* an entry without '=' */
    CHECK(yc_envfile_read(bad.p, bad.len, "/bin/zsh", 1000, YC_ENVFILE_MAX_AGE, take, &none) == -1 && none.n == 0);
    CHECK(yc_envfile_read("", 0, "/bin/zsh", 1000, YC_ENVFILE_MAX_AGE, take, &none) == -1);
    yc_buf_free(&b);
    yc_buf_free(&bad);
}
