/* Protocol Buffers' wire format, read only and just enough: a message's fields one at a time (varint, 64 bit, length
 * delimited, 32 bit), no schema. For data other programs keep in it (Antigravity's conversations, usage statistics).
 * Any bytes: a truncated or broken message stops the reading (yb_pb_next false), never past its end. Pure. */
#ifndef YB_PB_H
#define YB_PB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { YB_PB_VARINT = 0, YB_PB_FIXED64 = 1, YB_PB_BYTES = 2, YB_PB_FIXED32 = 5 };

typedef struct {
    uint32_t number;
    int wire;                    /* YC_PB_* */
    uint64_t value;              /* a varint's, a fixed one's bits */
    const unsigned char *data;   /* YB_PB_BYTES: its bytes (in the message), len long */
    size_t len;
} yb_pb_field;

typedef struct { const unsigned char *p, *end; bool broken; } yb_pb_reader;

static inline yb_pb_reader yb_pb_of(const void *data, size_t n) {
    yb_pb_reader r = { (const unsigned char *)data, (const unsigned char *)data + n, false };
    return r;
}
bool yb_pb_next(yb_pb_reader *r, yb_pb_field *f);   /* the next field; false at the end or when broken (r->broken) */

/* the last varint field `number` of a message (as Protocol Buffers' "last one wins"), or the first bytes one; false none */
bool yb_pb_varint(const void *msg, size_t n, uint32_t number, uint64_t *out);
bool yb_pb_bytes(const void *msg, size_t n, uint32_t number, const unsigned char **data, size_t *len);

#endif
