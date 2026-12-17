/* .xz unpacked in memory (third_party/xz-embedded's decoder): the SSH hosts' builds come as ycoded-<machine>.xz
 * (docs/remote.md "主机的构建"). A pure library: no files, no threads. */
#ifndef YC_MEDIA_UNXZ_H
#define YC_MEDIA_UNXZ_H
#include <stdbool.h>
#include <stddef.h>

#define YC_UNXZ_DICT_MAX (64u << 20)   /* the largest dictionary an .xz may ask for (xz -9e's); more: refused */

/* in (n bytes: one or more .xz streams, CRC32 / CRC64 checked) unpacked into *out (malloc'd, *nout bytes, a NUL past
 * them), at most max_out bytes: more is refused. false with *why (a fixed English reason) when it is not a whole, good
 * .xz, it is larger than max_out, or memory ran out (*out NULL then) */
bool yc_unxz(const void *in, size_t n, size_t max_out, char **out, size_t *nout, const char **why);

#endif
