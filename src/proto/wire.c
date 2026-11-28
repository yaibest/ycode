/* yc_msg frames (wire.h). */
#include "proto/wire.h"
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

bool yc_wire_read(yc_wire_reader *r, const char *data, size_t n, void (*on)(void *u, yc_msg *m), void *u) {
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
    size_t at = 0;
    for (;;) {
        yc_msg *m = NULL;
        size_t used = 0;
        int got = yc_wire_decode(r->p + at, r->len - at, &m, &used);
        if (got < 0) return false;
        if (got == 0) break;
        at += used;
        on(u, m);
    }
    if (at) { memmove(r->p, r->p + at, r->len - at); r->len -= at; }
    if (!r->len && r->cap > (1u << 20)) { free(r->p); r->p = NULL; r->cap = 0; }   /* a big frame passed: its room goes */
    return true;
}

void yc_wire_reader_free(yc_wire_reader *r) { free(r->p); r->p = NULL; r->len = r->cap = 0; }
