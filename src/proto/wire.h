/* A yc_msg as bytes and back: what a remote core and its client will exchange (CLAUDE.md R2, R3).
 * In process the queues pass the struct itself; YCODE_WIRE=1 sends every message through
 * yc_wire_roundtrip as well, so the self tests show that each one survives it.
 *
 * A frame: its length (u32, of what follows), then kind (i32), project, thread (i64), seq (i32),
 * ver, base (u64), i1, i2, i3 (i32), then s1..s4 and the blob, each a u32 length (0xFFFFFFFF: none)
 * and its bytes. Little endian. A string a kind sizes with i1 (EV_TERM_DATA's s1 ...) may hold NULs;
 * other strings may not. Decoding trusts nothing: tests/fuzz/fuzz_wire.c. */
#ifndef YC_WIRE_H
#define YC_WIRE_H

#include "proto/msg.h"
#include <stddef.h>

#define YC_WIRE_MAX (128u << 20)   /* a frame's most bytes: a saved document of 64 MB, with room */

/* m as a frame, malloc'd; its length in *n. NULL when m is over YC_WIRE_MAX. */
char *yc_wire_encode(const yc_msg *m, size_t *n);
/* The first frame in buf: 1 with *out a new message and *used its bytes; 0 when buf holds only part
 * of it (read more); -1 when it is malformed (the stream cannot go on). */
int yc_wire_decode(const char *buf, size_t n, yc_msg **out, size_t *used);
/* m written out and read back: a new message, m freed (YCODE_WIRE). Aborts when m does not survive it. */
yc_msg *yc_wire_roundtrip(yc_msg *m);
bool yc_wire_on(void);   /* YCODE_WIRE is set */

#endif
