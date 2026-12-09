/* Protocol Buffers' wire format, read only and just enough: a message's fields one at a time (varint, 64 bit, length
 * delimited, 32 bit), no schema. For data other programs keep in it (Antigravity's conversations, usage statistics).
 * Any bytes: a truncated or broken message stops the reading (yc_pb_next false), never past its end. Pure. */
#ifndef YC_PB_H
#define YC_PB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { YC_PB_VARINT = 0, YC_PB_FIXED64 = 1, YC_PB_BYTES = 2, YC_PB_FIXED32 = 5 };

typedef struct {
    uint32_t number;
    int wire;                    /* YC_PB_* */
    uint64_t value;              /* a varint's, a fixed one's bits */
    const unsigned char *data;   /* YC_PB_BYTES: its bytes (in the message), len long */
    size_t len;
} yc_pb_field;

typedef struct { const unsigned char *p, *end; bool broken; } yc_pb_reader;

static inline yc_pb_reader yc_pb_of(const void *data, size_t n) {
    yc_pb_reader r = { (const unsigned char *)data, (const unsigned char *)data + n, false };
    return r;
}
bool yc_pb_next(yc_pb_reader *r, yc_pb_field *f);   /* the next field; false at the end or when broken (r->broken) */

/* the last varint field `number` of a message (as Protocol Buffers' "last one wins"), or the first bytes one; false none */
bool yc_pb_varint(const void *msg, size_t n, uint32_t number, uint64_t *out);
bool yc_pb_bytes(const void *msg, size_t n, uint32_t number, const unsigned char **data, size_t *len);

#endif
