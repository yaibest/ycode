/* Routes and pairing links (proto/envroute.h): any bytes. One that reads has a port in range, a host that fits and
 * is no longer than the input, a 16-digit platform, a number above 0, a code of letters, digits and '-'. */
#include "proto/envroute.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    char in[1024];
    size_t m = n < sizeof in - 1 ? n : sizeof in - 1;
    memcpy(in, d, m);
    in[m] = 0;
    char host[64], pid[17], code[32];
    int port = 0;
    uint8_t psk[32];
    unsigned long long number = 0;
    if (yc_route_direct(in, host, sizeof host, &port, psk) && (port < 1 || port > 65535 || strlen(host) >= sizeof host || strlen(host) > m)) abort();
    char hosts[YC_OFFLINE_ADDRS][64];
    int nh = yc_route_offline(in, hosts, &port, psk);
    if (nh < 0 || nh > YC_OFFLINE_ADDRS || (nh && (port < 1 || port > 65535))) abort();
    for (int i = 0; i < nh; i++) if (!hosts[i][0] || strlen(hosts[i]) >= sizeof hosts[i] || strpbrk(hosts[i], ",|")) abort();
    if (yc_route_npf(in, pid, &number) && (strlen(pid) != 16 || !number)) abort();
    if (yc_pair_link(in, pid, &number, code)) {
        if (strlen(pid) != 16 || !number || !*code || strlen(code) > 31) abort();
        for (const char *c = code; *c; c++) if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == '-')) abort();
    }
    return 0;
}
