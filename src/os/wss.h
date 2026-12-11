/* WebSocket clients on this platform (docs/design/os/network.md N9; the rules first set in
 * docs/design/bot/channel-interface.md): one connection out, whole messages back.
 *   wss_mac.m   NSURLSessionWebSocketTask: the system's proxies and certificate trust, as http_mac.m
 *   wss_win.c   WinHTTP's WebSocket: the system's proxies and certificate store, as http_win.c
 *   Linux       none yet (libwebsockets and Mbed TLS when Linux is run for real): yc_wss_native() is NULL
 * The core uses it only through core/net/ws.h, which keeps the URL rules, deadlines, logs and counts. What each way
 * must do (tests/unit/test_net.c runs the same cases through each):
 *   - a server's ping answered with a pong by itself; a message in fragments handed on whole;
 *   - a message past max_message: the connection closed (1009), on_closed(TOO_LARGE);
 *   - its send queue at most YC_WSS_QUEUE bytes: send returns false when a message would take it past;
 *   - a certificate not trusted: the connection fails (TLS); never a way around it;
 *   - a redirect at the handshake is not followed (PROTOCOL); a proxy refusing the tunnel is PROXY;
 *   - callbacks on any thread, one at a time for a connection, in order: on_open once (or never), on_message zero or
 *     more times, on_closed exactly once; nothing after on_closed; none from inside start, send, close;
 *   - close sends a close frame and waits for the other side's (on_closed comes then: OK and its code); cancel drops
 *     the connection (on_closed CANCELLED, unless another end was already on its way);
 *   - the handle stays valid until release, which the owner calls once after on_closed. */
#ifndef YC_OS_WSS_H
#define YC_OS_WSS_H

#include "os/http.h"
#include <stdbool.h>
#include <stddef.h>

#define YC_WSS_QUEUE (1u << 20)        /* bytes waiting to be sent, at most */

typedef struct {
    const char *url;                   /* wss:// (ws:// to this computer), checked by core/net */
    const yc_http_header *headers;     /* the handshake's own (a token) */
    int nheaders;
    const char *proxy;                 /* as yc_http_request's */
    int connect_ms;                    /* a backstop; core/net's deadline comes first */
    size_t max_message;                /* a message's bytes at most */
} yc_wss_request;

typedef struct {
    void (*on_open)(void *u);
    void (*on_message)(void *u, const char *p, size_t n, bool binary);
    /* err YC_NET_* (OK: a close both sides agreed on, code and reason the other side's or ours); why the outside words */
    void (*on_closed)(void *u, int err, int code, const char *reason, const char *why);
} yc_wss_callbacks;

typedef struct yc_wss yc_wss;

typedef struct {
    const char *name;   /* "nsurlsession", "winhttp" */
    yc_wss *(*start)(const yc_wss_request *r, const yc_wss_callbacks *cb, void *u);   /* never NULL */
    bool (*send)(yc_wss *w, const void *data, size_t n, bool binary);                 /* false: not open, or the queue full */
    void (*close)(yc_wss *w, int code, const char *reason);
    void (*cancel)(yc_wss *w);
    void (*release)(yc_wss *w);
} yc_wss_impl;

const yc_wss_impl *yc_wss_native(void);   /* NULL: none on this platform */

#endif
