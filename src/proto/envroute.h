/* How an environment is reached, written as text (docs/design/remote/remote.md "环境目录"; plan 17): the routes kept in
 * an environment catalog and the pairing links a person pastes or scans. Both sides of a remote connection's client
 * read them -- the window (ui/env.c) and the phone apps' client (client/store.c) -- so they are here. Pure; they trust
 * nothing (fuzz_envroute). */
#ifndef YC_PROTO_ENVROUTE_H
#define YC_PROTO_ENVROUTE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* "direct:<host>:<port>:<key, 64 hex>" (the offline direct route, plan 09 step 2): the host may be IPv6 (colons), so it
 * is read from the right. False: not one (host longer than cap, a port out of 1..65535, the key not 64 hex digits) */
bool yc_route_direct(const char *route, char *host, size_t cap, int *port, uint8_t psk[32]);
/* a platform environment's kept offline direct key, "<address>,<address>...|<port>|<64 hex digits>" (EV_DIRECT_KEY,
 * docs/remote.md "离线直连"): the first YC_OFFLINE_ADDRS addresses -> how many, 0 not one (an address too long is left out) */
#define YC_OFFLINE_ADDRS 8
int yc_route_offline(const char *direct, char host[YC_OFFLINE_ADDRS][64], int *port, uint8_t psk[32]);

/* "npf:<platform id, 16 hex>:<number>": an environment on a platform by the host's number. False: not one */
bool yc_route_npf(const char *route, char platform[17], unsigned long long *number);

/* a pairing link "ycode://pair/<platform id, 16 hex>/<number>/<code>" (a share code or a pairing password: letters,
 * digits and '-', at most 31). False: not one (or the number 0) */
bool yc_pair_link(const char *link, char platform[17], unsigned long long *number, char code[32]);

#endif
