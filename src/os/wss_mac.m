/* WebSocket through NSURLSessionWebSocketTask (os/wss.h; docs/design/os/network.md N9): the sessions are configured
 * as http_mac.m's (yb_mac_session_config: the system's proxies, certificate trust, no cookies or cache), one per proxy
 * choice. The system answers pings and puts fragments together; maximumMessageSize is the message limit.
 * A connection's state is an object (YCWss) the blocks keep alive: a receive or send finishing after the owner let go
 * touches nothing freed. Callbacks come on the delegate's serial queue. ARC (-fobjc-arc). */
#import <Foundation/Foundation.h>
#include "os/wss.h"
#include "base/app.h"
#include "os/http_mac.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

@interface YCWss : NSObject {
@public
    yb_wss_callbacks cb;
    void *u;
    NSURLSessionWebSocketTask *task;
    size_t queued;               /* bytes sent but not done (@synchronized(self)) */
    BOOL open, ended, closing;   /* (@synchronized(self)) */
    int close_code;              /* ours, when we closed */
    BOOL named_proxy;            /* a proxy given (not the system's) */
}
@end
@implementation YCWss
@end

@interface YCWssDelegate : NSObject <NSURLSessionWebSocketDelegate>
@end

static NSMutableDictionary<NSNumber *, YCWss *> *g_conns;   /* taskIdentifier -> its state; @synchronized(g_conns) */
static NSMutableDictionary<NSString *, NSURLSession *> *g_sessions;   /* made on the loop's thread only */
static YCWssDelegate *g_delegate;
static NSOperationQueue *g_queue;

static YCWss *conn_of(NSURLSessionTask *t) {
    @synchronized(g_conns) { return g_conns[@(t.taskIdentifier)]; }
}

/* the end, once (on the delegate's queue) */
static void end_it(YCWss *b, int err, int code, NSString *reason, NSString *why) {
    @synchronized(b) {
        if (b->ended) return;
        b->ended = YES;
        b->open = NO;
    }
    if (b->task) @synchronized(g_conns) { [g_conns removeObjectForKey:@(b->task.taskIdentifier)]; }
    b->cb.on_closed(b->u, err, code, reason.UTF8String, why.UTF8String);
}

static void receive_next(YCWss *b) {
    [b->task receiveMessageWithCompletionHandler:^(NSURLSessionWebSocketMessage *m, NSError *e) {
        @synchronized(b) { if (b->ended) return; }
        if (e) {   /* (the task's own end follows; a message too long is said here, it says only "cancelled") */
            if ([e.domain isEqualToString:NSPOSIXErrorDomain] && e.code == EMSGSIZE) {
                [b->task cancelWithCloseCode:NSURLSessionWebSocketCloseCodeMessageTooBig reason:nil];
                end_it(b, YB_NET_TOO_LARGE, 1009, nil, e.localizedDescription);
            }
            return;
        }
        if (m.type == NSURLSessionWebSocketMessageTypeString) {
            NSData *d = [m.string dataUsingEncoding:NSUTF8StringEncoding];
            b->cb.on_message(b->u, d.bytes, d.length, false);
        } else {
            b->cb.on_message(b->u, m.data.bytes, m.data.length, true);
        }
        receive_next(b);
    }];
}

@implementation YCWssDelegate

- (void)URLSession:(NSURLSession *)s webSocketTask:(NSURLSessionWebSocketTask *)t didOpenWithProtocol:(NSString *)protocol {
    (void)s; (void)protocol;
    YCWss *b = conn_of(t);
    if (!b) return;
    @synchronized(b) {
        if (b->ended) return;
        b->open = YES;
    }
    b->cb.on_open(b->u);
    receive_next(b);
}

- (void)URLSession:(NSURLSession *)s webSocketTask:(NSURLSessionWebSocketTask *)t didCloseWithCode:(NSURLSessionWebSocketCloseCode)code
            reason:(NSData *)reason {
    (void)s;
    YCWss *b = conn_of(t);
    if (!b) return;
    NSString *r = reason.length ? [[NSString alloc] initWithData:reason encoding:NSUTF8StringEncoding] : nil;
    end_it(b, YB_NET_OK, (int)code, r, nil);
}

- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didCompleteWithError:(NSError *)e {
    (void)s;
    YCWss *b = conn_of(t);
    if (!b) return;
    bool cancelled = false;
    int err = e ? yb_mac_net_class(e, &cancelled) : YB_NET_OK;
    BOOL closing;
    int code;
    @synchronized(b) { closing = b->closing; code = b->close_code; }
    if (closing && (!e || cancelled)) { end_it(b, YB_NET_OK, code, nil, nil); return; }   /* our close, done */
    if (!e) { end_it(b, YB_NET_CONNECT, 1006, nil, @"the connection ended"); return; }
    if (!cancelled && [t.response isKindOfClass:[NSHTTPURLResponse class]]) {   /* the handshake answered, not with 101 */
        long st = (long)((NSHTTPURLResponse *)t.response).statusCode;
        if (st && st != 101) { end_it(b, YB_NET_PROTOCOL, 1006, nil, [NSString stringWithFormat:@"the handshake was answered HTTP %ld", st]); return; }
    }
    BOOL was_open;
    @synchronized(b) { was_open = b->open; }
    /* a named proxy refusing the tunnel shows as "the connection was lost" before the handshake: the proxy's doing */
    if (!was_open && b->named_proxy && err == YB_NET_CONNECT) err = YB_NET_PROXY;
    end_it(b, err, 1006, nil, cancelled ? nil : e.localizedDescription);
}

- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t willPerformHTTPRedirection:(NSHTTPURLResponse *)r
        newRequest:(NSURLRequest *)req completionHandler:(void (^)(NSURLRequest *))done {
    (void)s; (void)t; (void)r; (void)req;
    done(nil);   /* a handshake is not redirected */
}

- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didReceiveChallenge:(NSURLAuthenticationChallenge *)ch
        completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))done {
    (void)s; (void)t;
    if ([ch.protectionSpace.authenticationMethod isEqualToString:NSURLAuthenticationMethodServerTrust] || ch.protectionSpace.isProxy)
        done(NSURLSessionAuthChallengePerformDefaultHandling, nil);
    else
        done(NSURLSessionAuthChallengeRejectProtectionSpace, nil);
}

@end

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

static yb_wss *ns_start(const yb_wss_request *r, const yb_wss_callbacks *cb, void *u) {
    @autoreleasepool {
        if (!g_queue) {
            g_conns = [NSMutableDictionary dictionary];
            g_sessions = [NSMutableDictionary dictionary];
            g_delegate = [YCWssDelegate new];
            g_queue = [NSOperationQueue new];
            g_queue.maxConcurrentOperationCount = 1;
            g_queue.name = [NSString stringWithFormat:@"%s.wss", YB_APP.id];
        }
        YCWss *b = [YCWss new];
        b->cb = *cb;
        b->u = u;
        b->named_proxy = r->proxy && *r->proxy;
        NSString *bad = nil;
        NSURLSession *s = session_for(r->proxy, &bad);
        NSURL *url = [NSURL URLWithString:@(r->url)];
        if (!s || !url) {
            int err = s ? YB_NET_PROTOCOL : YB_NET_PROXY;
            NSString *why = bad ?: @"not a URL";
            [g_queue addOperationWithBlock:^{ end_it(b, err, 1006, nil, why); }];
            return (yb_wss *)CFBridgingRetain(b);
        }
        NSMutableURLRequest *q = [NSMutableURLRequest requestWithURL:url];
        q.timeoutInterval = r->connect_ms > 0 ? r->connect_ms / 1000.0 : 30;
        for (int i = 0; i < r->nheaders; i++) [q addValue:@(r->headers[i].value) forHTTPHeaderField:@(r->headers[i].name)];
        b->task = [s webSocketTaskWithRequest:q];
        b->task.maximumMessageSize = (NSInteger)(r->max_message ? r->max_message : (1u << 20));
        @synchronized(g_conns) { g_conns[@(b->task.taskIdentifier)] = b; }
        [b->task resume];
        return (yb_wss *)CFBridgingRetain(b);
    }
}

static bool ns_send(yb_wss *w, const void *data, size_t n, bool binary) {
    YCWss *b = (__bridge YCWss *)w;
    NSURLSessionWebSocketMessage *m;
    if (binary) m = [[NSURLSessionWebSocketMessage alloc] initWithData:[NSData dataWithBytes:data length:n]];
    else {
        NSString *str = [[NSString alloc] initWithBytes:data length:n encoding:NSUTF8StringEncoding];
        if (!str) return false;   /* (a text message must be UTF-8) */
        m = [[NSURLSessionWebSocketMessage alloc] initWithString:str];
    }
    @synchronized(b) {
        if (!b->open || b->ended || b->closing || b->queued + n > YB_WSS_QUEUE) return false;
        b->queued += n;
    }
    [b->task sendMessage:m completionHandler:^(NSError *e) {
        (void)e;   /* (a failed send ends the connection: its end says it) */
        @synchronized(b) { b->queued -= n; }
    }];
    return true;
}

static void ns_close(yb_wss *w, int code, const char *reason) {
    YCWss *b = (__bridge YCWss *)w;
    @synchronized(b) {
        if (b->ended || b->closing || !b->task) return;
        b->closing = YES;
        b->close_code = code;
    }
    NSData *r = reason && *reason ? [NSData dataWithBytes:reason length:strlen(reason) < 120 ? strlen(reason) : 120] : nil;
    [b->task cancelWithCloseCode:(NSURLSessionWebSocketCloseCode)code reason:r];
}

static void ns_cancel(yb_wss *w) {
    YCWss *b = (__bridge YCWss *)w;
    @synchronized(b) { if (b->ended) return; }
    [b->task cancel];
}

static void ns_release(yb_wss *w) {
    YCWss *b = (YCWss *)CFBridgingRelease(w);
    BOOL ended;
    @synchronized(b) { ended = b->ended; b->ended = YES; }   /* (released early: nothing more said) */
    if (!ended && b->task) {
        @synchronized(g_conns) { [g_conns removeObjectForKey:@(b->task.taskIdentifier)]; }
        [b->task cancel];
    }
}

static const yb_wss_impl NS_WSS = { "nsurlsession", ns_start, ns_send, ns_close, ns_cancel, ns_release };
const yb_wss_impl *yb_wss_native(void) { return &NS_WSS; }
