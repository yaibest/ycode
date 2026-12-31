/* The channels of a remote connection through libnpf (batch 9, docs/design/remote/transport.md "接法", "跨通道的顺序").
 * Between the core and the remote host's helper the bytes are records, each with its channel:
 *
 *   u8 channel ‖ u32 length (LE) ‖ that many bytes          channel YC_CH_MAIN .. YC_CH_PREFETCH: a stream's bytes
 *   u8 YC_CH_CREDIT ‖ u32 5 ‖ u8 channel ‖ u32 bytes         the helper handed that many of the channel's bytes to libnpf
 *
 * The helper sends each channel's bytes on a libnpf channel of its own (the main one is the service's), the core sends
 * a channel's bytes only within its credit (YC_CH_CREDIT_MAX not yet handed over), so no queue the core cannot see
 * builds up in the helper or in libnpf's 2 MB window. Which channel a frame goes on (yc_chan_pick): a terminal's
 * output on its own (a forwarded port's too: both answer a person); a file's bytes on the bulk one; a frame over YC_CH_BULK_FROM on the bulk one; and a key (a resource, a thread's items) that has a
 * frame on the bulk one not handed over yet keeps going there, so its delta never overtakes its snapshot. Pure. */
#ifndef YC_CHAN_H
#define YC_CHAN_H
#include "proto/msg.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { YC_CH_MAIN = 0, YC_CH_TERM, YC_CH_BULK, YC_CH_PREFETCH, YC_CH_COUNT, YC_CH_CREDIT = 0x80 };
#define YC_CH_CREDIT_MAX (256u << 10)   /* a channel's bytes the core has written and the helper not yet handed to libnpf */
#define YC_CH_BULK_FROM (64u << 10)     /* a frame larger than this goes on the bulk channel */
#define YC_CH_RECORD_MAX (YC_WIRE_MAX + 64)
#define YC_CH_STICKY 64                 /* keys followed on the bulk channel; past them every keyed frame goes there */

/* a record's head (5 bytes) */
void yc_chan_head(char out[5], int channel, uint32_t len);
/* the records in a byte stream, any pieces: each whole one handed to on (its channel, its bytes, lent). False: malformed
 * (an unknown channel, too long): the connection ends */
typedef struct { char *p; size_t len, cap; } yc_chan_reader;
bool yc_chan_read(yc_chan_reader *r, const char *data, size_t n, void (*on)(void *u, int channel, const char *p, size_t len), void *u);
void yc_chan_reader_free(yc_chan_reader *r);

/* what keeps a key on the bulk channel: for each, the bulk bytes not handed over that end where */
typedef struct { uint64_t key, upto; } yc_chan_sticky_key;
typedef struct {
    yc_chan_sticky_key keys[YC_CH_STICKY];
    int n;
    bool overflow;           /* more keys than followed: every keyed frame bulk until the channel is handed over whole */
    uint64_t written;        /* bulk bytes written so far (the end of each frame is its offset) */
    uint64_t handed;         /* bulk bytes the helper handed over so far (its credits) */
} yc_chan_sticky;

uint64_t yc_chan_key(const yc_msg *m);   /* the frame's key (0 none): a resource's key, a thread's items, a terminal */
/* the channel for a frame of n bytes (not noted: yc_chan_wrote, once it is written) */
int yc_chan_pick(const yc_chan_sticky *st, const yc_msg *m, size_t n);
void yc_chan_wrote(yc_chan_sticky *st, const yc_msg *m, size_t bytes);   /* a frame went on the bulk channel, bytes of it there */
void yc_chan_handed(yc_chan_sticky *st, uint64_t bytes);   /* a bulk credit: keys whose bytes are all handed over go back */

#endif
