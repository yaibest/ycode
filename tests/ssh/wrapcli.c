/* tests/ssh/shells.sh: the wrapped form of the command on standard input (core/ssh/sshwrap.h) */
#include "core/ssh/sshwrap.h"
#include <stdio.h>
#include <stdlib.h>
int main(void) {
    static char in[YC_SSH_CMD_MAX + 1];
    size_t n = fread(in, 1, sizeof in, stdin);
    const char *why;
    char *w = yc_ssh_wrap(in, n, "mark", NULL, &why);
    if (!w) return 1;
    fputs(w, stdout);
    free(w);
    return 0;
}
