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

/* The compact form (batch 9, transport.md "帧的紧凑编码"), on remote connections that chose YC_CAP_COMPACT, from the core
 * to the client: the same fields, integers as varints (signed ones zigzagged), only the slots that are not 0 / NULL. A
 * terminal's byte of echo is ~12 bytes instead of 77. Decoding trusts nothing (fuzz_wire). */
char *yc_wire_encode_compact(const yc_msg *m, size_t *n);
int yc_wire_decode_compact(const char *buf, size_t n, yc_msg **out, size_t *used);

/* m as a frame, malloc'd; its length in *n. NULL when m is over YC_WIRE_MAX. */
char *yc_wire_encode(const yc_msg *m, size_t *n);
/* The first frame in buf: 1 with *out a new message and *used its bytes; 0 when buf holds only part
 * of it (read more); -1 when it is malformed (the stream cannot go on). */
int yc_wire_decode(const char *buf, size_t n, yc_msg **out, size_t *used);
/* m written out and read back: a new message, m freed (YCODE_WIRE). Aborts when m does not survive it. */
yc_msg *yc_wire_roundtrip(yc_msg *m);

/* Frames from a byte stream (a socket's reads, any sizes): feed it what came; each whole frame is decoded and handed to
 * on (which owns the message). False when the stream is malformed or a frame is over YC_WIRE_MAX: close it. */
/* compact: its frames are the compact form; compact_after_hello: a client's reader, compact from the frame after an EV_HELLO
 * (or an EV_CAPS: a core that knows YC_CAP_EARLY says its choice before the greeting)
 * that chose YC_CAP_COMPACT (transport.md "帧的紧凑编码": the core switches after its hello, the stream keeps the order) */
typedef struct { char *p; size_t len, cap; bool compact, compact_after_hello, stop; struct yc_zc *zd; size_t zin, zout; } yc_wire_reader;
/* stop: set by the callback, the reading stops after that frame and what follows stays in p (len bytes): the stream
 * changes there (the helper's CMD_BRIDGE: records after it, proto/chan.h) */
/* zd: the stream after an EV_HELLO that chose YC_CAP_ZSTD is zstd's (made by the reader, freed with it); zin, zout the bytes
 * that came compressed and what they gave (metrics) */
bool yc_wire_read(yc_wire_reader *r, const char *data, size_t n, void (*on)(void *u, yc_msg *m), void *u);
void yc_wire_reader_free(yc_wire_reader *r);
bool yc_wire_on(void);   /* YCODE_WIRE is set */

#endif
