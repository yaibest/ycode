/* Server-sent events (the HTML standard's "text/event-stream"; docs/design/os/network.md N8): bytes in as they come,
 * whole events out. Pure; a server's bytes, so tests/fuzz/fuzz_sse.c runs it.
 *   - lines end in LF, CRLF or CR (a CR at the end of one piece and an LF at the start of the next: one line end);
 *   - a UTF-8 BOM at the very start is dropped;
 *   - "field: value" (one space after the colon taken off), "field" alone (an empty value), ":comment" ignored;
 *   - data lines joined with "\n"; a blank line ends the event: said when it has data (an event field alone is not);
 *   - id and retry are kept out (not used); other fields ignored;
 *   - a line or an event's data past max bytes: -1, and the stream is over (TOO_LARGE). */
#ifndef YC_SSE_H
#define YC_SSE_H

#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>

#define YC_SSE_EVENT_MAX (1u << 20)   /* the default max: an event's data, a line */

typedef void (*yc_sse_fn)(void *u, const char *event, size_t nevent, const char *data, size_t ndata);

typedef struct {
    size_t max;          /* 0: YC_SSE_EVENT_MAX */
    yc_buf line, data, event;
    bool has_data, cr, started, broken;
    unsigned long events;
} yc_sse;

/* feeds n bytes; fn for each event finished. 0, or -1 (too large; it stays broken, later feeds do nothing) */
int yc_sse_feed(yc_sse *s, const char *p, size_t n, yc_sse_fn fn, void *u);
void yc_sse_free(yc_sse *s);   /* (an event not ended by a blank line is dropped, as the standard says) */

#endif
