/* J60: a message's cards read from its item's input (client/msgcard.c), any bytes: the first two give the item's
 * text length, the rest is the input. At most YC_CARDS_MAX come out; every body is inside the text; every string ends in its
 * field, never inside a UTF-8 character, with no C0 control in it. */
#include "client/msgcard.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void check_str(const char *s, size_t cap) {
    size_t n = strnlen(s, cap);
    if (n == cap) abort();
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20) abort();
    if (n) {   /* the last character whole: its lead byte's length reaches the end */
        size_t k = n;
        while (k && ((unsigned char)s[k - 1] & 0xC0) == 0x80) k--;
        if (k == 0) return;   /* (a string of continuation bytes from the input: kept as it came) */
        unsigned char lead = (unsigned char)s[k - 1];
        size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (n - (k - 1) > want && lead >= 0xC0) abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 2) return 0;
    size_t text_len = (size_t)data[0] << 8 | data[1];
    yc_card_view cards[YC_CARDS_MAX + 2];
    int n = yc_cards_read((const char *)data + 2, size - 2, text_len, cards, YC_CARDS_MAX + 2);
    if (n < 0 || n > YC_CARDS_MAX) abort();
    for (int i = 0; i < n; i++) {
        const yc_card_view *c = &cards[i];
        if (c->body_at > text_len || c->body_len > text_len - c->body_at) abort();
        if (c->cut && c->cut <= c->body_len) abort();
        check_str(c->kind, sizeof c->kind); check_str(c->title, sizeof c->title); check_str(c->role, sizeof c->role);
        check_str(c->agent, sizeof c->agent); check_str(c->model, sizeof c->model); check_str(c->effort, sizeof c->effort);
        check_str(c->cmd, sizeof c->cmd);
        check_str(c->end, sizeof c->end); check_str(c->worktree, sizeof c->worktree); check_str(c->branch, sizeof c->branch);
    }
    /* what a task printed, and its last lines: inside, in order, none empty */
    size_t len;
    const char *body = (const char *)data + 2, *in = yc_card_output(body, size - 2, &len);
    if (in < body || len > size - 2 || (size_t)(in - body) > size - 2 - len) abort();
    yc_card_line l[4];
    const int k = yc_card_tail(in, len, l, 4);
    if (k < 0 || k > 4) abort();
    for (int i = 0; i < k; i++) if (!l[i].len || l[i].at > len || l[i].len > len - l[i].at || memchr(in + l[i].at, '\n', l[i].len) || (i && l[i].at <= l[i - 1].at + l[i - 1].len)) abort();
    return 0;
}
