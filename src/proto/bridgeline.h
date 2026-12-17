/* The SSH bridge's first line (core/remote/bridge.c, docs/design/remote/remote.md "SSH"):
 *
 *   "\0ycode-bridge 1 <lowest protocol> <newest protocol> <build number> <machine id> <token>\n"
 *
 * written by the bridge on the host, found by the client (ui/link_ssh.c) in what ssh's standard output brings: a shell's
 * start-up may print before it, so the client looks past up to YC_BRIDGE_JUNK_MAX bytes for the NUL and the word. The
 * "1" is the line's own format. Each field is printable ASCII with no space; parsing trusts nothing
 * (tests/fuzz/fuzz_bridge_banner.c). Pure. */
#ifndef YC_BRIDGELINE_H
#define YC_BRIDGELINE_H
#include <stdbool.h>
#include <stddef.h>

#define YC_BRIDGE_JUNK_MAX (64u << 10)   /* bytes before the line the client drops; past them it is not a bridge (failed) */
#define YC_BRIDGE_LINE_MAX 640           /* the line's most bytes (three fields at their most fit) */
#define YC_BRIDGE_FIELD 160              /* a field's most bytes (with its NUL) */

typedef struct {
    int proto_min, proto_max;
    char build[YC_BRIDGE_FIELD], machine[YC_BRIDGE_FIELD], token[YC_BRIDGE_FIELD];
} yc_bridge_hello;

/* the line, malloc'd, *n its bytes (it starts with a NUL, so it is not a C string) */
char *yc_bridge_line(const char *build, const char *machine, const char *token, size_t *n);
/* The line in buf (what came so far): 1 found (*out its fields, *junk the bytes before it, *used up to after its newline:
 * frames follow), 0 not yet (read more), -1 not a bridge (no line within YC_BRIDGE_JUNK_MAX, or a malformed one) */
int yc_bridge_find(const char *buf, size_t n, yc_bridge_hello *out, size_t *junk, size_t *used);

/* The host's script asks for this build (ui/link_ssh.c, remote.md "SSH" 安装): before the bridge's line,
 *   "\0ycode-need <uname -s> <uname -m>[ xz=<its xz's version, or ->]\n"
 * when ~/.ycode/bin/<build>/ycoded is not there; the client answers on ssh's standard input "<size> <sha256 hex>[ xz]\n"
 * and the bytes, xz when they are an .xz the script unpacks ("0 -" none for that machine: the script ends). 1 found (*os
 * "linux" / "macos", *arch "x64" / "arm64", or what uname said when another; *xz the host's xz as major * 100 + minor
 * (504: 5.4), 0 none or not said; *at its first byte, *used after its newline), 0 not (yet), -1 a malformed one */
int yc_bridge_find_need(const char *buf, size_t n, char *os, size_t os_cap, char *arch, size_t arch_cap, int *xz, size_t *at, size_t *used);

#endif
