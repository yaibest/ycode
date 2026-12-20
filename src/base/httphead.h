/* An HTTP response's head (status line and headers), as curl writes it before the body (`include`) and as the network
 * layer hands it on (docs/design/os/network.md N3): finding where it ends, its status, a header's value. Pure; the
 * bytes come from a server, so tests/fuzz/fuzz_httphead.c runs it. */
#ifndef YB_HTTPHEAD_H
#define YB_HTTPHEAD_H

#include <stdbool.h>
#include <stddef.h>

#define YB_HTTP_HEAD_LIMIT (64u << 10)   /* a head's bytes; a longer one is refused (TOO_LARGE) */

/* p's first n bytes hold a whole head: 1 (*status its code, *head_len its bytes with the blank line), 0 not yet
 * (more bytes needed, and n is under the limit), -1 not a head ("HTTP/x NNN" missing, a line not "Name: value",
 * past YB_HTTP_HEAD_LIMIT). Lines end in CRLF or LF. */
int yb_http_head_parse(const char *p, size_t n, int *status, size_t *head_len);
/* a header's value in a head (the status line and the blank line may be there or not): the first with that name
 * (any case), its spaces around taken off; NULL none. *len its bytes (it is not NUL-ended) */
const char *yb_http_head_get(const char *head, size_t n, const char *name, size_t *len);

#endif
