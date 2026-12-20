/* Messages as bytes and back (proto/wire.h): every field survives, binary data with its NULs,
 * partial frames wait, malformed ones are refused. */
#include "unit.h"
#include "base/util.h"
#include "proto/wire.h"
#include <stdlib.h>
#include <string.h>

static int frames_n, frames_seq[8];
static void on_frame(void *u, yc_msg *m) {
    (void)u;
    if (frames_n < 8) frames_seq[frames_n] = m->seq;
    frames_n++;
    if (m->kind == EV_TERM_DATA && (m->i1 != 3 || memcmp(m->s1, "a\0b", 3))) frames_seq[frames_n - 1] = -1;
    yc_msg_free(m);
}

void test_wire(void) {
    /* every field, a blob */
    yc_msg *m = yc_msg_new(EV_RES);
    m->project = -7; m->thread = 1234567890123LL; m->seq = 42; m->ver = 0xfedcba9876543210ull; m->base = 3;
    m->i1 = RK_BRANCHES; m->i2 = -5; m->i3 = RES_SNAP;
    m->s1 = yb_strdup("src/ui"); m->s3 = yb_strdup("");
    m->blob = yb_strdup("l\tmain\t*\n"); m->nblob = strlen(m->blob);
    size_t n = 0, used = 0;
    char *bytes = yc_wire_encode(m, &n);
    yc_msg *b = NULL;
    CHECK(bytes && yc_wire_decode(bytes, n, &b, &used) == 1 && used == n);
    CHECK(b && b->kind == EV_RES && b->project == -7 && b->thread == 1234567890123LL && b->seq == 42 && b->ver == 0xfedcba9876543210ull &&
          b->base == 3 && b->i1 == RK_BRANCHES && b->i2 == -5 && b->i3 == RES_SNAP);
    CHECK(b && b->s1 && !strcmp(b->s1, "src/ui") && !b->s2 && b->s3 && !*b->s3 && !b->s4 && b->nblob == m->nblob && !memcmp(b->blob, m->blob, m->nblob));
    /* a frame cut short waits for the rest; anything malformed is refused */
    for (size_t k = 0; k < n; k++) { yc_msg *x = NULL; CHECK(yc_wire_decode(bytes, k, &x, &used) == 0 && !x); }
    char *bad = malloc(n + 1);
    memcpy(bad, bytes, n);
    bad[0] = (char)0xff; bad[1] = (char)0xff; bad[2] = (char)0xff; bad[3] = (char)0x7f;   /* over YC_WIRE_MAX */
    yc_msg *x = NULL;
    CHECK(yc_wire_decode(bad, n, &x, &used) == -1 && !x);
    memcpy(bad, bytes, n);
    bad[4 + 4 + 8 + 8 + 4 + 8 + 8 + 12 + 4] = 'x';   /* inside s1, fine */
    bad[0] = (char)(bad[0] - 1);                     /* the frame says one byte less: what is left does not add up */
    CHECK(yc_wire_decode(bad, n, &x, &used) == -1);
    free(bad);
    free(bytes);
    yc_msg_free(b);
    yc_msg_free(m);

    /* a terminal's bytes, with NULs in them, sized by i1 */
    m = yc_msg_new(EV_TERM_DATA);
    m->s1 = malloc(5); memcpy(m->s1, "a\0b\0c", 5); m->i1 = 5;
    m = yc_wire_roundtrip(m);
    CHECK(m->i1 == 5 && !memcmp(m->s1, "a\0b\0c", 5));
    yc_msg_free(m);
    /* a NUL in a string a kind does not size: refused */
    m = yc_msg_new(EV_TOAST);
    m->s1 = yb_strdup("hello");
    bytes = yc_wire_encode(m, &n);
    bytes[n - 4 * 4 - 3] = 0;   /* inside "hello" */
    CHECK(yc_wire_decode(bytes, n, &x, &used) == -1);
    free(bytes);
    /* two frames in a row: one at a time */
    char *a = yc_wire_encode(m, &n);
    char *two = malloc(2 * n);
    memcpy(two, a, n); memcpy(two + n, a, n);
    CHECK(yc_wire_decode(two, 2 * n, &x, &used) == 1 && used == n);
    yc_msg_free(x);
    CHECK(yc_wire_decode(two + used, n, &x, &used) == 1 && used == n);
    yc_msg_free(x);
    free(a);
    free(two);
    yc_msg_free(m);

    /* a stream of frames in pieces of every size: each message whole, in order; garbage closes it */
    
    size_t n1 = 0, n2 = 0;
    yc_msg *a1 = yc_msg_new(CMD_PROMPT); a1->seq = 1; a1->s1 = yb_strdup("first");
    yc_msg *a2 = yc_msg_new(EV_TERM_DATA); a2->seq = 2; a2->s1 = malloc(3); memcpy(a2->s1, "a\0b", 3); a2->i1 = 3;
    char *f1 = yc_wire_encode(a1, &n1), *f2 = yc_wire_encode(a2, &n2);
    char stream[512];
    memcpy(stream, f1, n1); memcpy(stream + n1, f2, n2); memcpy(stream + n1 + n2, f1, n1);
    size_t total = n1 * 2 + n2;
    for (size_t step = 1; step <= total; step += step < 8 ? 1 : 13) {
        yc_wire_reader r = { 0 };
        frames_n = 0;
        bool ok = true;
        for (size_t at = 0; at < total && ok; at += step) ok = yc_wire_read(&r, stream + at, at + step > total ? total - at : step, on_frame, NULL);
        CHECK(ok && frames_n == 3 && frames_seq[0] == 1 && frames_seq[1] == 2 && frames_seq[2] == 1);
        yc_wire_reader_free(&r);
    }
    yc_wire_reader junk = { 0 };
    CHECK(!yc_wire_read(&junk, "\xff\xff\xff\xff....", 8, on_frame, NULL));
    yc_wire_reader_free(&junk);
    free(f1); free(f2); yc_msg_free(a1); yc_msg_free(a2);
}

/* the compact form (batch 9, transport.md): every field and its absence come back; a terminal's echo is small; a reader
 * that switches after the hello that chose it reads both forms in one stream; truncated input is "not yet", bad is bad */
static void got_one(void *u, yc_msg *m) { yc_msg **slot = u; while (*slot) slot++; *slot = m; }

void test_wire_compact(void) {
    yc_msg *m = yc_msg_new(EV_RES);
    m->project = -7; m->thread = 1234567890123LL; m->seq = -42; m->ver = 0xfedcba9876543210ull; m->base = 3;
    m->i1 = INT32_MIN; m->i2 = INT32_MAX; m->i3 = RES_SNAP;
    m->s1 = yb_strdup("src/ui"); m->s3 = yb_strdup("");
    m->blob = malloc(5); memcpy(m->blob, "a\0b\0c", 5); m->nblob = 5;
    size_t n = 0, used = 0;
    char *f = yc_wire_encode_compact(m, &n);
    yc_msg *back = NULL;
    CHECK(f && yc_wire_decode_compact(f, n, &back, &used) == 1 && used == n);
    CHECK(back && back->kind == EV_RES && back->project == -7 && back->thread == 1234567890123LL && back->seq == -42);
    CHECK(back && back->ver == 0xfedcba9876543210ull && back->base == 3 && back->i1 == INT32_MIN && back->i2 == INT32_MAX);
    CHECK(back && back->s1 && !strcmp(back->s1, "src/ui") && !back->s2 && back->s3 && !back->s3[0] && !back->s4);
    CHECK(back && back->nblob == 5 && !memcmp(back->blob, "a\0b\0c", 5));
    for (size_t cut = 0; cut < n; cut++) { yc_msg *x = NULL; CHECK(yc_wire_decode_compact(f, cut, &x, &used) == 0 && !x); }
    yc_msg_free(back);
    free(f);
    yc_msg_free(m);

    yc_msg *t = yc_msg_new(EV_TERM_DATA);   /* one byte of echo */
    t->thread = 3; t->seq = 1; t->ver = 1000; t->i1 = 1; t->s1 = yb_strdup("x");
    size_t plain = 0;
    char *pf = yc_wire_encode(t, &plain);
    f = yc_wire_encode_compact(t, &n);
    CHECK(plain == 77 && n <= 14);
    free(pf);

    yc_msg *h = yc_msg_new(EV_HELLO);   /* a stream: the plain hello choosing the compact form, then compact frames */
    h->i1 = 1; h->seq = YC_CAP_COMPACT; h->s1 = yb_strdup("{}");
    size_t hn = 0;
    char *hf = yc_wire_encode(h, &hn);
    char *stream = malloc(hn + 2 * n);
    memcpy(stream, hf, hn); memcpy(stream + hn, f, n); memcpy(stream + hn + n, f, n);
    yc_wire_reader rd = { 0 };
    rd.compact_after_hello = true;
    yc_msg *got[4] = { 0 };
    for (size_t i = 0; i < hn + 2 * n; i++) CHECK(yc_wire_read(&rd, stream + i, 1, got_one, got));   /* a byte at a time */
    CHECK(got[0] && got[0]->kind == EV_HELLO && got[1] && got[1]->kind == EV_TERM_DATA && got[2] && got[2]->s1 && got[2]->s1[0] == 'x' && !got[3]);
    for (int i = 0; i < 3; i++) yc_msg_free(got[i]);
    yc_wire_reader_free(&rd);
    CHECK(!rd.compact);
    free(stream); free(hf); free(f);
    yc_msg_free(h); yc_msg_free(t);

    const char bad[] = { 4, 0, 0, (char)0xff, (char)0xff };   /* slots beyond the 13 */
    yc_msg *x = NULL;
    CHECK(yc_wire_decode_compact(bad, sizeof bad, &x, &used) == -1 && !x);
}

/* zstd on a connection (proto/zc.h): a plain hello choosing compact and zstd, then compressed compact frames, read a few
 * bytes at a time; the same frames many times cost little; bytes that are not zstd's end the stream */
#include "proto/zc.h"
void test_wire_zstd(void) {
    yc_msg *h = yc_msg_new(EV_HELLO);
    h->i1 = 1; h->seq = YC_CAP_COMPACT | YC_CAP_ZSTD; h->s1 = yb_strdup("{}");
    size_t hn = 0;
    char *hf = yc_wire_encode(h, &hn);
    yb_buf stream = { 0 };
    yb_buf_append(&stream, hf, hn);
    yc_zc *zc = yc_zc_compressor();
    size_t plain = 0;
    for (int i = 0; i < 200; i++) {
        yc_msg *a = yc_msg_new(EV_APPEND);
        a->thread = 7; a->seq = 12; a->ver = 100 + (uint64_t)i;
        a->s1 = yb_strdup("{\"path\":\"src/core/clients.c\",\"text\":\"the same words again\"}");
        size_t n = 0;
        char *f = yc_wire_encode_compact(a, &n);
        plain += n;
        CHECK(yc_zc_put(zc, f, n, &stream));
        free(f);
        yc_msg_free(a);
    }
    CHECK(stream.len - hn < plain / 4);   /* repeated keys and paths: a fraction */
    yc_wire_reader rd = { 0 };
    rd.compact_after_hello = true;
    static yc_msg *got[256];
    memset(got, 0, sizeof got);
    for (size_t i = 0; i < stream.len; i += 7) CHECK(yc_wire_read(&rd, stream.p + i, stream.len - i < 7 ? stream.len - i : 7, got_one, got));
    int n = 0;
    while (got[n]) n++;
    CHECK(n == 201 && got[200]->kind == EV_APPEND && got[200]->ver == 299 && rd.zd != NULL);
    for (int i = 0; i < n; i++) yc_msg_free(got[i]);
    /* the early choice (YC_CAP_EARLY): a plain EV_CAPS first, everything after it compressed, the hello among them */
    {
        yc_msg *e = yc_msg_new(EV_CAPS);
        e->seq = YC_CAP_COMPACT | YC_CAP_ZSTD | YC_CAP_EARLY;
        size_t en = 0;
        char *ef = yc_wire_encode(e, &en);
        yb_buf es = { 0 };
        yb_buf_append(&es, ef, en);
        yc_zc *z2 = yc_zc_compressor();
        yc_msg *greet = yc_msg_new(EV_THREAD);
        greet->thread = 9; greet->s1 = yb_strdup("a thread of the greeting");
        size_t gn = 0;
        char *gf = yc_wire_encode_compact(greet, &gn);
        CHECK(yc_zc_put(z2, gf, gn, &es));
        yc_msg *h2 = yc_msg_new(EV_HELLO);
        h2->i1 = 1; h2->seq = YC_CAP_COMPACT | YC_CAP_ZSTD | YC_CAP_EARLY; h2->s1 = yb_strdup("{}");
        size_t h2n = 0;
        char *h2f = yc_wire_encode_compact(h2, &h2n);
        CHECK(yc_zc_put(z2, h2f, h2n, &es));
        yc_wire_reader r2 = { 0 };
        r2.compact_after_hello = true;
        static yc_msg *g2[8];
        memset(g2, 0, sizeof g2);
        for (size_t i = 0; i < es.len; i += 5) CHECK(yc_wire_read(&r2, es.p + i, es.len - i < 5 ? es.len - i : 5, got_one, g2));
        CHECK(g2[0] && g2[0]->kind == EV_CAPS && g2[1] && g2[1]->kind == EV_THREAD && g2[1]->thread == 9
              && g2[2] && g2[2]->kind == EV_HELLO && !g2[3] && r2.compact && r2.zd);
        for (int i = 0; g2[i]; i++) yc_msg_free(g2[i]);
        yc_wire_reader_free(&r2);
        yc_zc_free(z2);
        yb_buf_free(&es);
        free(ef); free(gf); free(h2f);
        yc_msg_free(e); yc_msg_free(greet); yc_msg_free(h2);
    }
    const char junk[] = "not zstd at all, not at all";
    CHECK(!yc_wire_read(&rd, junk, sizeof junk, got_one, got));
    yc_wire_reader_free(&rd);
    CHECK(!rd.zd);
    yc_zc_free(zc);
    yb_buf_free(&stream);
    free(hf);
    yc_msg_free(h);
}
