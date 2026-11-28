/* Frames from a remote peer (proto/wire.h): any bytes. A frame that decodes must encode back to the
 * same bytes, and decode again to the same message. The same bytes as a thread's index and as a
 * page (proto/items.h, an EV_RES's data): read no further than they are, every string ended. */
#include "proto/items.h"
#include "proto/wire.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void items(const char *d, size_t n) {
    yc_index_entry e;
    for (int i = 0; yc_index_get(d, n, i, &e); i++) if (i >= yc_index_count(n)) abort();
    size_t at = 0, was = 0;
    yc_page_item it;
    while (yc_page_next(d, n, &at, &it)) {
        if (at <= was || at > n) abort();
        const char *s[4] = { it.text, it.title, it.input, it.output };
        for (int k = 0; k < 4; k++) if (s[k] && (s[k] < d || s[k] >= d + n || !memchr(s[k], 0, (size_t)(d + n - s[k])))) abort();
        was = at;
    }
    char *cut = yc_out_cut(d, n);
    if (cut && strlen(cut) > YC_OUT_HEAD + YC_OUT_TAIL + 128 && strlen(cut) > n) abort();
    free(cut);
}

static size_t got;
static void on_msg(void *u, yc_msg *m) { (void)u; got++; yc_msg_free(m); }

/* a socket's stream (proto/wire.h yc_wire_read): the same bytes in pieces of a size the input picks; as many frames
 * read as decoding them one after another gives, and no more */
static void stream(const uint8_t *data, size_t size) {
    if (!size) return;
    size_t step = (size_t)(data[0] % 97) + 1, whole = 0, at = 0;
    while (at < size) {
        yc_msg *m = NULL;
        size_t used = 0;
        if (yc_wire_decode((const char *)data + at, size - at, &m, &used) != 1) break;
        yc_msg_free(m);
        whole++;
        at += used;
    }
    yc_wire_reader r = { 0 };
    got = 0;
    bool ok = true;
    for (size_t i = 0; i < size && ok; i += step) ok = yc_wire_read(&r, (const char *)data + i, i + step > size ? size - i : step, on_msg, NULL);
    if (got != whole && ok) abort();   /* a stream that stayed whole gave each frame once */
    if (got < whole) abort();
    yc_wire_reader_free(&r);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    items((const char *)data, size);
    stream(data, size);
    size_t at = 0;
    while (at < size) {
        yc_msg *m = NULL;
        size_t used = 0;
        int r = yc_wire_decode((const char *)data + at, size - at, &m, &used);
        if (r != 1) break;
        size_t n = 0;
        char *again = yc_wire_encode(m, &n);
        if (!again || n != used || memcmp(again, data + at, n)) abort();
        yc_msg *back = NULL;
        size_t used2 = 0;
        if (yc_wire_decode(again, n, &back, &used2) != 1 || used2 != n) abort();
        free(again);
        yc_msg_free(back);
        yc_msg_free(m);
        at += used;
    }
    return 0;
}
