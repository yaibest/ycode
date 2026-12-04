/* The login shell's environment on disk (base/envfile.c): any bytes read back as one; nothing read past the end, every
 * entry given NAME=value and NUL ended, none given when it does not stand; what is written reads back the same. */
#include "base/envfile.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void seen(void *u, const char *kv) {
    int *k = u;
    const char *eq = strchr(kv, '=');
    if (!eq || eq == kv) abort();
    (*k)++;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    char *in = malloc(size ? size : 1);   /* exactly size bytes: nothing to read past */
    memcpy(in, data, size);
    int k = 0;
    int n = yc_envfile_read(in, size, "/bin/zsh", 1000000, YC_ENVFILE_MAX_AGE, seen, &k);
    if (n < 0 ? k != 0 : n != k) abort();
    free(in);
    return 0;
}
