/* HTTP through NSURLSession (os/http.h; docs/design/os/network.md N4): the system's proxies (PAC, WPAD) and
 * certificate trust (the keychain, a company's roots too), HTTP/2, connections kept. Ephemeral sessions: no cookies,
 * no cache, no stored credentials. A session per proxy choice (the system's, none, one named), made once.
 * Callbacks come on the delegate's serial queue; core/net brings them to its loop. ARC (-fobjc-arc). */
#import <Foundation/Foundation.h>
#include "os/http.h"
#include "base/app.h"
#include "os/http_mac.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

struct yb_http {
    void *task;                  /* NSURLSessionDataTask, retained (CFBridgingRetain) */
    yb_http_callbacks cb;
    void *u;
    bool done, released;         /* done: set on the delegate's queue; read by pause, cancel (the loop) as a hint only */
};

@interface YCHttpDelegate : NSObject <NSURLSessionDataDelegate>
@end

static NSMutableDictionary<NSNumber *, NSValue *> *g_tasks;   /* taskIdentifier -> yb_http *; @synchronized(g_tasks) */
static NSMutableDictionary<NSString *, NSURLSession *> *g_sessions;   /* by proxy choice; made on the loop's thread only */
static YCHttpDelegate *g_delegate;
static NSOperationQueue *g_queue;

static yb_http *handle_of(NSURLSessionTask *t) {
    @synchronized(g_tasks) { return (yb_http *)[g_tasks[@(t.taskIdentifier)] pointerValue]; }
}

int yb_mac_net_class(NSError *e, bool *cancelled) {
    *cancelled = false;
    if ([e.domain isEqualToString:NSURLErrorDomain]) {
        switch (e.code) {
        case NSURLErrorCancelled: *cancelled = true; return YB_NET_CANCELLED;
        case NSURLErrorTimedOut: return YB_NET_TIMEOUT;
        case NSURLErrorCannotFindHost: case NSURLErrorDNSLookupFailed: return YB_NET_DNS;
        case NSURLErrorCannotConnectToHost: case NSURLErrorNetworkConnectionLost: case NSURLErrorNotConnectedToInternet:
        case NSURLErrorInternationalRoamingOff: case NSURLErrorDataNotAllowed: case NSURLErrorCallIsActive:
            return YB_NET_CONNECT;
        case NSURLErrorSecureConnectionFailed: case NSURLErrorServerCertificateHasBadDate: case NSURLErrorServerCertificateUntrusted:
        case NSURLErrorServerCertificateHasUnknownRoot: case NSURLErrorServerCertificateNotYetValid: case NSURLErrorClientCertificateRejected:
        case NSURLErrorClientCertificateRequired:
            return YB_NET_TLS;
        case NSURLErrorDataLengthExceedsMaximum: return YB_NET_TOO_LARGE;
        default: return YB_NET_PROTOCOL;   /* (BadServerResponse, an ATS refusal -1022, a bad URL ...) */
        }
    }
    if ([e.domain isEqualToString:(__bridge NSString *)kCFErrorDomainCFNetwork]) {
        long c = (long)e.code;
        if (c == kCFErrorHTTPProxyConnectionFailure || c == kCFErrorHTTPBadProxyCredentials || c == kCFErrorHTTPSProxyConnectionFailure ||
            c == kCFErrorPACFileError || c == kCFErrorPACFileAuth || c == kCFErrorHTTPConnectionLost || (c >= 100 && c <= 125) /* SOCKS */)
            return c == kCFErrorHTTPConnectionLost ? YB_NET_CONNECT : YB_NET_PROXY;
    }
    return YB_NET_PROTOCOL;
}

@implementation YCHttpDelegate

- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t willPerformHTTPRedirection:(NSHTTPURLResponse *)r
        newRequest:(NSURLRequest *)req completionHandler:(void (^)(NSURLRequest *))done {
    (void)s; (void)t; (void)r; (void)req;
    done(nil);   /* never followed here: the 3xx is the response, core/net decides */
}

- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didReceiveChallenge:(NSURLAuthenticationChallenge *)ch
        completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))done {
    (void)s; (void)t;
    NSString *m = ch.protectionSpace.authenticationMethod;
    if ([m isEqualToString:NSURLAuthenticationMethodServerTrust] || ch.protectionSpace.isProxy)
        done(NSURLSessionAuthChallengePerformDefaultHandling, nil);   /* the system's trust; a proxy by its own logon */
    else
        done(NSURLSessionAuthChallengeRejectProtectionSpace, nil);    /* no server authentication: the 401 comes back */
}

- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveResponse:(NSURLResponse *)resp
        completionHandler:(void (^)(NSURLSessionResponseDisposition))done {
    (void)s;
    yb_http *h = handle_of(t);
    if (h && !h->done && [resp isKindOfClass:[NSHTTPURLResponse class]]) {
        NSHTTPURLResponse *r = (NSHTTPURLResponse *)resp;
        yb_buf b = { 0 };
        char line[64];
        yb_snprintf(line, sizeof line, "HTTP/1.1 %ld \r\n", (long)r.statusCode);
        yb_buf_puts(&b, line);
        yb_buf *bp = &b;
        [r.allHeaderFields enumerateKeysAndObjectsUsingBlock:^(id k, id v, BOOL *stop) {
            (void)stop;
            const char *ks = [[k description] UTF8String], *vs = [[v description] UTF8String];
            if (!ks || !vs || strpbrk(ks, "\r\n") || strpbrk(vs, "\r\n")) return;
            yb_buf_puts(bp, ks);
            yb_buf_puts(bp, ": ");
            yb_buf_puts(bp, vs);
            yb_buf_puts(bp, "\r\n");
        }];
        yb_buf_puts(&b, "\r\n");
        h->cb.on_head(h->u, (int)r.statusCode, b.p, b.len);
        yb_buf_free(&b);
    }
    done(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveData:(NSData *)data {
    (void)s;
    yb_http *h = handle_of(t);
    if (!h || h->done) return;
    [data enumerateByteRangesUsingBlock:^(const void *bytes, NSRange range, BOOL *stop) {
        (void)stop;
        h->cb.on_data(h->u, bytes, range.length);
    }];
}

- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didCompleteWithError:(NSError *)e {
    (void)s;
    yb_http *h = handle_of(t);
    @synchronized(g_tasks) { [g_tasks removeObjectForKey:@(t.taskIdentifier)]; }
    if (!h || h->done) return;
    h->done = true;
    if (!e) { h->cb.on_done(h->u, YB_NET_OK, 0, NULL); return; }
    bool cancelled;
    int err = yb_mac_net_class(e, &cancelled);
    NSString *why = e.localizedDescription;
    h->cb.on_done(h->u, err, (long)e.code, cancelled ? NULL : why.UTF8String);
}

@end

/* "http://host:port", "socks5://host:port": the session's proxy dictionary; nil when it is not one of those */
static NSDictionary *proxy_dict(const char *proxy) {
    NSURL *u = [NSURL URLWithString:@(proxy)];
    if (!u.host) return nil;
    NSString *scheme = u.scheme.lowercaseString;
    if ([scheme hasPrefix:@"socks"]) {
        return @{ (__bridge NSString *)kCFNetworkProxiesSOCKSEnable: @1, (__bridge NSString *)kCFNetworkProxiesSOCKSProxy: u.host,
                  (__bridge NSString *)kCFNetworkProxiesSOCKSPort: u.port ?: @1080 };
    }
    if (![scheme isEqualToString:@"http"] && ![scheme isEqualToString:@"https"]) return nil;
    NSNumber *port = u.port ?: @80;
    return @{ (__bridge NSString *)kCFNetworkProxiesHTTPEnable: @1, (__bridge NSString *)kCFNetworkProxiesHTTPProxy: u.host,
              (__bridge NSString *)kCFNetworkProxiesHTTPPort: port, @"HTTPSEnable": @1, @"HTTPSProxy": u.host, @"HTTPSPort": port };
}

NSURLSessionConfiguration *yb_mac_session_config(const char *proxy, NSString **bad) {
    NSURLSessionConfiguration *c = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    c.HTTPCookieStorage = nil;
    c.HTTPShouldSetCookies = NO;
    c.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
    c.URLCache = nil;
    c.URLCredentialStorage = nil;
    c.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    c.TLSMinimumSupportedProtocolVersion = tls_protocol_version_TLSv12;
    c.timeoutIntervalForResource = 7 * 24 * 3600;   /* (core/net's deadlines are the ones that count) */
    c.HTTPMaximumConnectionsPerHost = 6;
    if (proxy && !*proxy) c.connectionProxyDictionary = @{};   /* none */
    else if (proxy) {
        NSDictionary *d = proxy_dict(proxy);
        if (!d) { *bad = [NSString stringWithFormat:@"not a proxy: %s", proxy]; return nil; }
        c.connectionProxyDictionary = d;
    }
    return c;
}

static NSURLSession *session_for(const char *proxy, NSString **bad) {
    NSString *key = !proxy ? @"" : !*proxy ? @"-" : @(proxy);
    NSURLSession *s = g_sessions[key];
    if (s) return s;
    NSURLSessionConfiguration *c = yb_mac_session_config(proxy, bad);
    if (!c) return nil;
    s = [NSURLSession sessionWithConfiguration:c delegate:g_delegate delegateQueue:g_queue];
    g_sessions[key] = s;
    return s;
}

static void fail_later(yb_http *h, int err, NSString *why) {
    char *copy = yb_strdup(why.UTF8String);
    [g_queue addOperationWithBlock:^{   /* (on the delegate's queue, as every end: never from inside start) */
        h->done = true;
        h->cb.on_done(h->u, err, 0, copy);
        free(copy);
    }];
}

static yb_http *ns_start(const yb_http_request *r, const yb_http_callbacks *cb, void *u) {
    @autoreleasepool {
        if (!g_queue) {
            g_tasks = [NSMutableDictionary dictionary];
            g_sessions = [NSMutableDictionary dictionary];
            g_delegate = [YCHttpDelegate new];
            g_queue = [NSOperationQueue new];
            g_queue.maxConcurrentOperationCount = 1;
            g_queue.name = [NSString stringWithFormat:@"%s.http", YB_APP.id];
        }
        yb_http *h = calloc(1, sizeof *h);
        if (!h) abort();
        h->cb = *cb;
        h->u = u;
        NSString *bad = nil;
        NSURLSession *s = session_for(r->proxy, &bad);
        NSURL *url = [NSURL URLWithString:@(r->url)];
        if (!s || !url) { fail_later(h, s ? YB_NET_PROTOCOL : YB_NET_PROXY, bad ?: @"not a URL"); return h; }
        NSMutableURLRequest *q = [NSMutableURLRequest requestWithURL:url];
        q.HTTPMethod = @(r->method && *r->method ? r->method : "GET");
        q.timeoutInterval = r->max_ms > 0 ? r->max_ms / 1000.0 : 600;   /* (between bytes; a backstop) */
        q.HTTPShouldHandleCookies = NO;
        for (int i = 0; i < r->nheaders; i++) [q addValue:@(r->headers[i].value) forHTTPHeaderField:@(r->headers[i].name)];
        if (r->body) q.HTTPBody = [NSData dataWithBytes:r->body length:r->nbody];
        NSURLSessionDataTask *t = [s dataTaskWithRequest:q];
        h->task = (void *)CFBridgingRetain(t);
        @synchronized(g_tasks) { g_tasks[@(t.taskIdentifier)] = [NSValue valueWithPointer:h]; }
        [t resume];
        return h;
    }
}

static void ns_pause(yb_http *h, bool paused) {
    if (!h->task || h->done) return;
    NSURLSessionDataTask *t = (__bridge NSURLSessionDataTask *)h->task;
    if (paused) [t suspend];
    else [t resume];
}

static void ns_cancel(yb_http *h) {
    if (!h->task || h->done) return;
    NSURLSessionDataTask *t = (__bridge NSURLSessionDataTask *)h->task;
    [t resume];   /* (a suspended task's cancel is said only once it runs) */
    [t cancel];
}

static void ns_release(yb_http *h) {
    if (h->task) {
        NSURLSessionDataTask *t = (NSURLSessionDataTask *)CFBridgingRelease(h->task);
        if (!h->done) {   /* released early: the owner is gone, nothing more said to it */
            @synchronized(g_tasks) { [g_tasks removeObjectForKey:@(t.taskIdentifier)]; }
            [t cancel];
        }
        h->task = NULL;
    }
    /* the delegate's queue may still be inside a callback of an early release: freed after it */
    if (!h->done) [g_queue addOperationWithBlock:^{ free(h); }];
    else free(h);
}

static const yb_http_impl NS_IMPL = { "nsurlsession", ns_start, ns_pause, ns_cancel, ns_release };
const yb_http_impl *yb_http_nsurlsession(void) { return &NS_IMPL; }
