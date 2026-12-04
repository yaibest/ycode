/* The login shell's environment kept on disk (os/env.c, V11 of docs/design/performance/resource-layer.md), so a core
 * starts with the last one at once instead of waiting 1-5 s for the shell: "ycode-env 1", the shell, the Unix second it
 * was written, then NAME=value entries, each ended by a NUL. Pure (test_envfile, fuzz_envfile). */
#ifndef YC_ENVFILE_H
#define YC_ENVFILE_H

#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>

#define YC_ENVFILE_MAX (1u << 20)      /* the file read at most; larger: not used */
#define YC_ENVFILE_ENTRIES 4096        /* entries at most; more: not used */
#define YC_ENVFILE_MAX_AGE (7 * 86400) /* seconds; older: not used (the shell is asked as always meanwhile) */

/* the file's bytes for list (NAME=value, NULL terminated; entries without '=' left out) */
void yc_envfile_write(yc_buf *b, const char *shell, long long now, char *const *list);
/* buf[0..n) read back: each(u, kv) for every entry, when the whole of it stands (its header, this shell, written at most
 * max_age seconds before now and not after it, every entry NAME=value and ended by its NUL, at most YC_ENVFILE_ENTRIES);
 * returns how many, -1 when it does not stand (and each was not called) */
int yc_envfile_read(const char *buf, size_t n, const char *shell, long long now, long long max_age,
                    void (*each)(void *u, const char *kv), void *u);

#endif
