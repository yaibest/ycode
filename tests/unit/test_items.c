/* A thread's items as they go to a client (proto/items.h): long outputs cut on character and line
 * boundaries and saying how much is left out; index entries and pages back as they went; a page cut
 * short, or lying about its lengths, read no further than it is well formed. */
#include "unit.h"
#include "proto/items.h"
#include <stdlib.h>
#include <string.h>

static bool utf8_ok(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p;) {
        int n = *p < 0x80 ? 1 : (*p >> 5) == 6 ? 2 : (*p >> 4) == 14 ? 3 : (*p >> 3) == 30 ? 4 : 0;
        if (!n) return false;
        for (int k = 1; k < n; k++) if ((p[k] & 0xC0) != 0x80) return false;
        p += n;
    }
    return true;
}

static void reviews(void) {
    yc_review r = { 3, 2, 14, 3 }, back;
    char s[YC_REVIEW_TEXT];
    yc_review_put(s, sizeof s, &r);
    CHECK(!strcmp(s, "3 2 14 3"));
    CHECK(yc_review_get(s, &back) && back.turn == 3 && back.files == 2 && back.added == 14 && back.removed == 3);
    r.turn = 0;
    yc_review_put(s, sizeof s, &r);
    CHECK(s[0] == 0 && !yc_review_get(s, &back) && back.turn == 0);
    /* lint step 3: a fifth count, the new problems, and their list after a newline; four counts still read */
    yc_review rp = { 2, 1, 3, 0, 4 }, rb;
    char sp[64];
    yc_review_put(sp, sizeof sp, &rp);
    CHECK(!strcmp(sp, "2 1 3 0 4") && yc_review_get(sp, &rb) && rb.problems == 4 && rb.turn == 2);
    CHECK(yc_review_get("2 1 3 0 4\nbroken.c\t2\t1\t0\t)\treturn (1;\n", &rb) && rb.problems == 4 &&
          !strncmp(yc_review_list("2 1 3 0 4\nbroken.c\t2"), "broken.c", 8));
    CHECK(yc_review_get("5 1 1 1", &rb) && rb.problems == 0 && !*yc_review_list("5 1 1 1"));
    /* not one: none, and nothing of it kept */
    const char *bad[] = { NULL, "", "3 2 14", "3 2 14 3 9 9", "0 1 1 1", "-1 1 1 1", "3 x 1 1", "3 2 14 3x", "99999999999 1 1 1" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(!yc_review_get(bad[i], &back) && back.turn == 0 && back.files == 0);
    char tiny[4];
    r = (yc_review){ 12345, 1, 2, 3 };
    yc_review_put(tiny, sizeof tiny, &r);   /* cut, never past its end */
    CHECK(strlen(tiny) == 3);
}

void test_items(void) {
    reviews();
    /* short: whole */
    CHECK(yc_out_cut("abc", 3) == NULL);
    char *big = malloc(YC_OUT_KEEP + 1);
    memset(big, 'x', YC_OUT_KEEP);
    big[YC_OUT_KEEP] = 0;
    CHECK(yc_out_cut(big, YC_OUT_KEEP) == NULL);
    free(big);
    /* long, of lines and of three byte characters: cut between them, head and tail kept, the rest counted */
    yb_buf b = { 0 };
    for (int i = 0; i < 2000; i++) yb_buf_puts(&b, i % 3 ? "line \xe4\xb8\xad\xe6\x96\x87 of output\n" : "\xe2\x8b\xaf\xe2\x8b\xaf\xe2\x8b\xaf");
    char *cut = yc_out_cut(b.p, b.len);
    CHECK(cut != NULL);
    if (cut) {
        CHECK(strlen(cut) < YC_OUT_HEAD + YC_OUT_TAIL + 200);
        CHECK(utf8_ok(cut));
        CHECK(!strncmp(cut, b.p, 64));                                         /* its start */
        CHECK(!strcmp(cut + strlen(cut) - 32, b.p + b.len - 32));               /* its end */
        CHECK(strstr(cut, "bytes not shown") != NULL);
        free(cut);
    }
    yb_buf_free(&b);
    /* no newline at all, one long line of two byte characters */
    yb_buf_free(&b);
    for (int i = 0; i < 6000; i++) yb_buf_puts(&b, "\xc3\xa9");
    cut = yc_out_cut(b.p, b.len);
    CHECK(cut && utf8_ok(cut));
    free(cut);
    yb_buf_free(&b);

    /* the index */
    yc_index_entry e = { 77, 4, 2, 1, 0x123456789ull, 1500, 12, 6000 }, g;
    yb_buf ix = { 0 };
    yc_index_put(&ix, &e);
    yc_index_put(&ix, &e);
    CHECK(ix.len == 2 * YC_INDEX_ENTRY && yc_index_count(ix.len) == 2);
    CHECK(yc_index_get(ix.p, ix.len, 1, &g) && g.seq == 77 && g.kind == 4 && g.status == 2 && g.resolved == 1 && g.ver == 0x123456789ull &&
          g.text_len == 1500 && g.lines == 12 && g.out_full == 6000);
    CHECK(!yc_index_get(ix.p, ix.len, 2, &g) && !yc_index_get(ix.p, ix.len - 1, 1, &g));
    yb_buf_free(&ix);

    /* what became of the accounts that woke a turn: in a number on its message, whole in the index; one that reads the byte only sees what it did before */
    const yc_woke k = { true, true, 9, 5, 3, 1 }, full = { true, false, 400, 127, 128, 1000 };
    yc_woke w = yc_woke_get(yc_woke_put(&k));
    CHECK(w.woke && w.says && w.came == 9 && w.passed == 5 && w.back == 3 && w.off == 1);
    w = yc_woke_get(yc_woke_put(&full));
    CHECK(w.woke && !w.says && w.came == 127 && w.passed == 127 && w.back == 127 && w.off == 127 && yc_woke_put(&full) > 0);
    CHECK(!yc_woke_put(&(yc_woke){ false, true, 3, 1, 1, 1 }) && !yc_woke_get(0).woke && !yc_woke_get(-1).woke && !yc_woke_get(2).says && !yc_woke_get(4).came);
    e.resolved = yc_woke_put(&full);
    yc_index_put(&ix, &e);
    e.resolved = -1;
    yc_index_put(&ix, &e);
    e.resolved = 1;
    CHECK(ix.len == 2 * YC_INDEX_ENTRY && yc_index_get(ix.p, ix.len, 0, &g) && g.resolved == yc_woke_put(&full) && (unsigned char)ix.p[6] == (yc_woke_put(&full) & 0xff));
    CHECK(yc_index_get(ix.p, ix.len, 1, &g) && g.resolved == 0);
    yb_buf_free(&ix);

    /* a page: two items, the second with no title and a text with a NUL in it */
    yb_buf pg = { 0 };
    yc_page_put(&pg, &e, "hello", 5, "Read a.c", "{}", "out", "{\"v\":1}");
    yc_index_entry e2 = e;
    e2.seq = 78;
    yc_page_put(&pg, &e2, "a\0b", 3, NULL, NULL, NULL, NULL);
    size_t at = 0;
    yc_page_item it;
    CHECK(yc_page_next(pg.p, pg.len, &at, &it) && it.e.seq == 77 && !strcmp(it.text, "hello") && it.text_n == 5 && !strcmp(it.title, "Read a.c") &&
          !strcmp(it.input, "{}") && !strcmp(it.output, "out") && !strcmp(it.detail, "{\"v\":1}"));
    CHECK(yc_page_next(pg.p, pg.len, &at, &it) && it.e.seq == 78 && it.text_n == 3 && it.text[2] == 'b' && !it.title && !it.input && !it.output && !it.detail);
    CHECK(!yc_page_next(pg.p, pg.len, &at, &it) && at == pg.len);
    /* cut short anywhere: never past the end, and never an item that is not whole */
    int whole = 0;
    for (size_t n = 0; n < pg.len; n++) {
        size_t a2 = 0;
        int k = 0;
        while (yc_page_next(pg.p, n, &a2, &it)) { k++; CHECK(a2 <= n); }
        whole += k == 2;
    }
    CHECK(whole == 0);
    /* a length that says more than there is */
    pg.p[YC_INDEX_ENTRY] = (char)0xF0;
    at = 0;
    CHECK(!yc_page_next(pg.p, pg.len, &at, &it));
    yb_buf_free(&pg);
    CHECK(yc_count_lines("a\nb\n", 4) == 2 && yc_count_lines(NULL, 0) == 0 && yc_count_lines("x", 1) == 0);
}
