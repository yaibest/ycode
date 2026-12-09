/* pb.h: Protocol Buffers' wire format read field by field */
#include "base/pb.h"

static bool varint(yc_pb_reader *r, uint64_t *out) {
    uint64_t v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (r->p >= r->end) return false;
        unsigned char b = *r->p++;
        v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) { *out = v; return true; }
    }
    return false;   /* more than 10 bytes: not a varint */
}

bool yc_pb_next(yc_pb_reader *r, yc_pb_field *f) {
    if (r->broken || r->p >= r->end) return false;
    uint64_t tag;
    if (!varint(r, &tag) || (tag >> 3) == 0 || (tag >> 3) > 0x1fffffff) { r->broken = true; return false; }
    f->number = (uint32_t)(tag >> 3);
    f->wire = (int)(tag & 7);
    f->value = 0;
    f->data = NULL;
    f->len = 0;
    switch (f->wire) {
    case YC_PB_VARINT:
        if (!varint(r, &f->value)) { r->broken = true; return false; }
        return true;
    case YC_PB_FIXED64:
    case YC_PB_FIXED32: {
        size_t k = f->wire == YC_PB_FIXED64 ? 8 : 4;
        if ((size_t)(r->end - r->p) < k) { r->broken = true; return false; }
        for (size_t i = 0; i < k; i++) f->value |= (uint64_t)r->p[i] << (8 * i);
        r->p += k;
        return true;
    }
    case YC_PB_BYTES: {
        uint64_t len;
        if (!varint(r, &len) || len > (uint64_t)(r->end - r->p)) { r->broken = true; return false; }
        f->data = r->p;
        f->len = (size_t)len;
        r->p += len;
        return true;
    }
    default:   /* groups (3, 4) and the rest: not read */
        r->broken = true;
        return false;
    }
}

bool yc_pb_varint(const void *msg, size_t n, uint32_t number, uint64_t *out) {
    yc_pb_reader r = yc_pb_of(msg, n);
    yc_pb_field f;
    bool found = false;
    while (yc_pb_next(&r, &f)) if (f.number == number && f.wire == YC_PB_VARINT) { *out = f.value; found = true; }
    return found;
}

bool yc_pb_bytes(const void *msg, size_t n, uint32_t number, const unsigned char **data, size_t *len) {
    yc_pb_reader r = yc_pb_of(msg, n);
    yc_pb_field f;
    while (yc_pb_next(&r, &f)) if (f.number == number && f.wire == YC_PB_BYTES) { *data = f.data; *len = f.len; return true; }
    return false;
}
