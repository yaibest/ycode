/* The link to a remote environment through libnpf (link_npf.c; docs/design/remote/transport.md). YCODE_NPF builds. */
#ifndef YC_UI_LINK_NPF_H
#define YC_UI_LINK_NPF_H
#include "proto/link.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern const yc_link_impl YC_LINK_NPF;
/* before its start: a direct environment's host, port and pre-shared key; dir its libnpf data folder */
void yc_link_npf_target(const char *host, int port, const uint8_t psk[32], const char *dir);
/* where it is: "starting", "waiting" (no session yet), "asking", "connected", "incompatible", "no service", libnpf's words */
void yc_link_npf_status(char *out, size_t cap, bool *failed);

#endif
