/* yc_msg frames (wire.h). */
#include "proto/wire.h"
#include "proto/zc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONE 0xFFFFFFFFu
#define FIXED (4 + 8 + 8 + 4 + 8 + 8 + 4 + 4 + 4)   /* kind .. i3 */

/* the string of m that holds i1 bytes (may have NULs): 0..3 for s1..s4, -1 none (as yc_msg_bytes) */
static int sized_string(int kind) {
    if (kind == EV_TERM_DATA || kind == CMD_TERM_INPUT) return 0;
    if (kind == CMD_SAVE_FILE) return 1;
    return -1;
}

static void put32(char *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (char)(v >> (8 * i)); }
static void put64(char *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (char)(v >> (8 * i)); }
static uint32_t get32(const char *p) { uint32_t v = 0; for (int i = 0; i < 4; i++) v |= (uint32_t)(unsigned char)p[i] << (8 * i); return v; }
static uint64_t get64(const char *p) { uint64_t v = 0; for (int i = 0; i < 8; i++) v |= (uint64_t)(unsigned char)p[i] << (8 * i); return v; }

char *yc_wire_encode(const yc_msg *m, size_t *n) {
    const char *s[5] = { m->s1, m->s2, m->s3, m->s4, m->blob };
    size_t len[5];
    int sized = sized_string(m->kind);
    size_t total = 4 + FIXED;
    for (int i = 0; i < 5; i++) {
        len[i] = !s[i] ? 0 : i == 4 ? m->nblob : i == sized ? (m->i1 > 0 ? (size_t)m->i1 : 0) : strlen(s[i]);
        total += 4 + len[i];
        if (len[i] >= NONE || total > YC_WIRE_MAX) return NULL;
    }
    char *out = malloc(total);
    if (!out) abort();
    char *p = out;
    put32(p, (uint32_t)(total - 4)); p += 4;
    put32(p, (uint32_t)m->kind); p += 4;
    put64(p, (uint64_t)m->project); p += 8;
    put64(p, (uint64_t)m->thread); p += 8;
    put32(p, (uint32_t)m->seq); p += 4;
    put64(p, m->ver); p += 8;
    put64(p, m->base); p += 8;
    put32(p, (uint32_t)m->i1); p += 4;
    put32(p, (uint32_t)m->i2); p += 4;
    put32(p, (uint32_t)m->i3); p += 4;
    for (int i = 0; i < 5; i++) {
        put32(p, s[i] ? (uint32_t)len[i] : NONE); p += 4;
        if (s[i] && len[i]) { memcpy(p, s[i], len[i]); p += len[i]; }
    }
    *n = total;
    return out;
}

int yc_wire_decode(const char *buf, size_t n, yc_msg **out, size_t *used) {
    *out = NULL;
    if (n < 4) return 0;
    uint32_t body = get32(buf);
    if (body < FIXED + 5 * 4 || body > YC_WIRE_MAX) return -1;
    if (n - 4 < body) return 0;
    const char *p = buf + 4, *end = p + body;
    yc_msg *m = yc_msg_new(0);
    m->kind = (int)get32(p); p += 4;
    m->project = (int64_t)get64(p); p += 8;
    m->thread = (int64_t)get64(p); p += 8;
    m->seq = (int)get32(p); p += 4;
    m->ver = get64(p); p += 8;
    m->base = get64(p); p += 8;
    m->i1 = (int)get32(p); p += 4;
    m->i2 = (int)get32(p); p += 4;
    m->i3 = (int)get32(p); p += 4;
    int sized = sized_string(m->kind);
    char **dst[5] = { &m->s1, &m->s2, &m->s3, &m->s4, &m->blob };
    for (int i = 0; i < 5; i++) {
        if (end - p < 4) goto bad;
        uint32_t l = get32(p); p += 4;
        if (l == NONE) continue;
        if ((size_t)(end - p) < l) goto bad;
        if (i < 4 && i != sized && memchr(p, 0, l)) goto bad;   /* a C string with a NUL in it: not ours */
        if (i == sized && (m->i1 < 0 || (uint32_t)m->i1 != l)) goto bad;
        char *s = malloc((size_t)l + 1);
        if (!s) abort();
        memcpy(s, p, l);
        s[l] = 0;
        *dst[i] = s;
        if (i == 4) m->nblob = l;
        p += l;
    }
    if (p != end) goto bad;   /* bytes left over: a writer that does not agree with us */
    *out = m;
    *used = 4 + (size_t)body;
    return 1;
bad:
    yc_msg_free(m);
    return -1;
}

/* ---- the compact form (wire.h; transport.md "帧的紧凑编码") ----
 * varint(length of what follows) ‖ varint(kind, zigzag) ‖ u16 slots present (LE) ‖ each present slot in order: project,
 * thread (varint zigzag), seq (zigzag), ver, base (varint), i1, i2, i3 (zigzag), s1..s4, blob (varint length, bytes). A
 * slot not written is 0 (an integer) or NULL (a string); an empty string is present with length 0 */

static size_t put_var(char *p, uint64_t v) { size_t k = 0; do { unsigned char b = v & 0x7f; v >>= 7; p[k++] = (char)(b | (v ? 0x80 : 0)); } while (v); return k; }
static uint64_t zz(int64_t v) { return ((uint64_t)v << 1) ^ (uint64_t)(v >> 63); }
static int64_t unzz(uint64_t v) { return (int64_t)(v >> 1) ^ -(int64_t)(v & 1); }

/* a varint at p (at most 10 bytes, within end): 1 read (*v, *k bytes), 0 not all there yet, -1 malformed */
static int get_var(const char *p, const char *end, uint64_t *v, size_t *k) {
    uint64_t x = 0;
    for (size_t i = 0; i < 10; i++) {
        if (p + i >= end) return 0;
        unsigned char b = (unsigned char)p[i];
        if (i == 9 && b > 1) return -1;
        x |= (uint64_t)(b & 0x7f) << (7 * i);
        if (!(b & 0x80)) { *v = x; *k = i + 1; return 1; }
    }
    return -1;
}

char *yc_wire_encode_compact(const yc_msg *m, size_t *n) {
    const char *s[5] = { m->s1, m->s2, m->s3, m->s4, m->blob };
    size_t len[5];
    int sized = sized_string(m->kind);
    size_t room = 10 + 10 + 2 + 8 * 10;
    for (int i = 0; i < 5; i++) {
        len[i] = !s[i] ? 0 : i == 4 ? m->nblob : i == sized ? (m->i1 > 0 ? (size_t)m->i1 : 0) : strlen(s[i]);
        room += 10 + len[i];
        if (room > YC_WIRE_MAX) return NULL;
    }
    uint64_t ints[8] = { zz(m->project), zz(m->thread), zz(m->seq), m->ver, m->base, zz(m->i1), zz(m->i2), zz(m->i3) };
    char *body = malloc(room);
    if (!body) abort();
    size_t b = put_var(body, zz(m->kind));
    unsigned slots = 0;
    for (int i = 0; i < 8; i++) if (ints[i]) slots |= 1u << i;
    for (int i = 0; i < 5; i++) if (s[i]) slots |= 1u << (8 + i);
    body[b++] = (char)(slots & 0xff);
    body[b++] = (char)(slots >> 8);
    for (int i = 0; i < 8; i++) if (ints[i]) b += put_var(body + b, ints[i]);
    for (int i = 0; i < 5; i++) {
        if (!s[i]) continue;
        b += put_var(body + b, len[i]);
        if (len[i]) { memcpy(body + b, s[i], len[i]); b += len[i]; }
    }
    char *out = malloc(b + 10);
    if (!out) abort();
    size_t h = put_var(out, b);
    memcpy(out + h, body, b);
    free(body);
    *n = h + b;
    return out;
}

int yc_wire_decode_compact(const char *buf, size_t n, yc_msg **out, size_t *used) {
    *out = NULL;
    uint64_t body = 0;
    size_t h = 0;
    int r = get_var(buf, buf + n, &body, &h);
    if (r <= 0) return r;
    if (body < 3 || body > YC_WIRE_MAX) return -1;
    if (n - h < body) return 0;
    const char *p = buf + h, *end = p + body;
    uint64_t v = 0;
    size_t k = 0;
    if (get_var(p, end, &v, &k) != 1) return -1;
    p += k;
    int64_t kind = unzz(v);
    if (kind < INT32_MIN || kind > INT32_MAX || end - p < 2) return -1;
    unsigned slots = (unsigned)(unsigned char)p[0] | (unsigned)(unsigned char)p[1] << 8;
    p += 2;
    if (slots >> 13) return -1;
    yc_msg *m = yc_msg_new((int)kind);
    uint64_t ints[8] = { 0 };
    for (int i = 0; i < 8; i++) {
        if (!(slots & (1u << i))) continue;
        if (get_var(p, end, &ints[i], &k) != 1) goto bad;
        p += k;
    }
    m->project = unzz(ints[0]);
    m->thread = unzz(ints[1]);
    int64_t si[4] = { unzz(ints[2]), unzz(ints[5]), unzz(ints[6]), unzz(ints[7]) };
    for (int i = 0; i < 4; i++) if (si[i] < INT32_MIN || si[i] > INT32_MAX) goto bad;
    m->seq = (int)si[0];
    m->ver = ints[3];
    m->base = ints[4];
    m->i1 = (int)si[1];
    m->i2 = (int)si[2];
    m->i3 = (int)si[3];
    int sized = sized_string(m->kind);
    char **dst[5] = { &m->s1, &m->s2, &m->s3, &m->s4, &m->blob };
    for (int i = 0; i < 5; i++) {
        if (!(slots & (1u << (8 + i)))) continue;
        uint64_t l = 0;
        if (get_var(p, end, &l, &k) != 1) goto bad;
        p += k;
        if ((uint64_t)(end - p) < l) goto bad;
        if (i < 4 && i != sized && memchr(p, 0, (size_t)l)) goto bad;
        if (i == sized && (m->i1 < 0 || (uint64_t)m->i1 != l)) goto bad;
        char *s = malloc((size_t)l + 1);
        if (!s) abort();
        memcpy(s, p, (size_t)l);
        s[l] = 0;
        *dst[i] = s;
        if (i == 4) m->nblob = (size_t)l;
        p += l;
    }
    if (p != end) goto bad;
    *out = m;
    *used = h + (size_t)body;
    return 1;
bad:
    yc_msg_free(m);
    return -1;
}

yc_msg *yc_wire_roundtrip(yc_msg *m) {
    size_t n = 0, used = 0;
    char *bytes = yc_wire_encode(m, &n);
    yc_msg *back = NULL;
    if (!bytes || yc_wire_decode(bytes, n, &back, &used) != 1 || used != n) {
        fprintf(stderr, "ycode: message kind %d does not survive the wire\n", m->kind);
        abort();
    }
    free(bytes);
    back->next = NULL;
    yc_msg_free(m);
    return back;
}

bool yc_wire_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("YCODE_WIRE") && *getenv("YCODE_WIRE") && strcmp(getenv("YCODE_WIRE"), "0");
    return on == 1;
}

static bool append_raw(yc_wire_reader *r, const char *data, size_t n);

bool yc_wire_read(yc_wire_reader *r, const char *data, size_t n, void (*on)(void *u, yc_msg *m), void *u) {
    if (n && r->zd) {   /* compressed: what it decompresses to is the stream */
        yb_buf plain = { 0 };
        bool ok = yc_zc_take(r->zd, data, n, &plain, (size_t)YC_WIRE_MAX + 64);
        r->zin += n;
        r->zout += plain.len;
        ok = ok && append_raw(r, plain.p, plain.len);
        yb_buf_free(&plain);
        if (!ok) return false;
        n = 0;
    }
    if (n && !append_raw(r, data, n)) return false;
    size_t at = 0;
    for (;;) {
        yc_msg *m = NULL;
        size_t used = 0;
        int got = r->compact ? yc_wire_decode_compact(r->p + at, r->len - at, &m, &used) : yc_wire_decode(r->p + at, r->len - at, &m, &used);
        if (got < 0) return false;
        if (got == 0) break;
        at += used;
        bool hello = (m->kind == EV_HELLO || m->kind == EV_CAPS) && r->compact_after_hello;   /* (EV_CAPS: the choice made early) */
        int caps = m->seq;
        on(u, m);
        if (r->stop) break;
        if (hello && (caps & YC_CAP_COMPACT)) r->compact = true;   /* (the frames after it are compact: transport.md) */
        if (hello && (caps & YC_CAP_ZSTD) && !r->zd) {   /* the bytes after it are zstd's: those already here decompressed */
            r->zd = yc_zc_decompressor();
            size_t rest = r->len - at;
            char *tail = rest ? malloc(rest) : NULL;
            if (rest && !tail) abort();
            if (rest) memcpy(tail, r->p + at, rest);
            r->len = at;
            yb_buf plain = { 0 };
            bool ok = !rest || yc_zc_take(r->zd, tail, rest, &plain, (size_t)YC_WIRE_MAX + 64);
            r->zin += rest;
            r->zout += plain.len;
            free(tail);
            ok = ok && append_raw(r, plain.p, plain.len);
            yb_buf_free(&plain);
            if (!ok) return false;
        }
    }
    if (at) { memmove(r->p, r->p + at, r->len - at); r->len -= at; }
    if (!r->len && r->cap > (1u << 20)) { free(r->p); r->p = NULL; r->cap = 0; }   /* a big frame passed: its room goes */
    return true;
}

static bool append_raw(yc_wire_reader *r, const char *data, size_t n) {
    if (n) {
        if (r->len + n > (size_t)YC_WIRE_MAX + 64) return false;   /* a frame cannot be this long: the peer is broken */
        if (r->len + n > r->cap) {
            size_t cap = r->cap ? r->cap : 65536;
            while (cap < r->len + n) cap *= 2;
            char *p = realloc(r->p, cap);
            if (!p) return false;
            r->p = p;
            r->cap = cap;
        }
        memcpy(r->p + r->len, data, n);
        r->len += n;
    }
    return true;
}

void yc_wire_reader_free(yc_wire_reader *r) { free(r->p); r->p = NULL; r->len = r->cap = 0; r->compact = false; yc_zc_free(r->zd); r->zd = NULL; }   /* (a new connection starts plain) */
