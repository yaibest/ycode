/* What http_mac.m shares with wss_mac.m (Objective-C only): a session's configuration (ephemeral, no cookies, cache or
 * stored credentials, TLS 1.2 at least, the proxy chosen: NULL the system's, "" none, else that one; nil and *bad when
 * it cannot be one) and an NSError as a YC_NET_* class (*cancelled when it was a cancel). */
#ifndef YC_HTTP_MAC_H
#define YC_HTTP_MAC_H
#import <Foundation/Foundation.h>
#include <stdbool.h>

NSURLSessionConfiguration *yc_mac_session_config(const char *proxy, NSString **bad);
int yc_mac_net_class(NSError *e, bool *cancelled);

#endif
