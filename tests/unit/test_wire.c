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
    m->s1 = yc_strdup("src/ui"); m->s3 = yc_strdup("");
    m->blob = yc_strdup("l\tmain\t*\n"); m->nblob = strlen(m->blob);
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
    m->s1 = yc_strdup("hello");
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
    yc_msg *a1 = yc_msg_new(CMD_PROMPT); a1->seq = 1; a1->s1 = yc_strdup("first");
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
