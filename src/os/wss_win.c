/* WebSocket through WinHTTP, asynchronous (os/wss.h; docs/design/os/network.md N9): the handshake as http_win.c's
 * requests (the system's proxies, its certificate store, a proxy's 407 answered once with the signed-in user's logon),
 * then WinHttpWebSocketCompleteUpgrade. WinHTTP answers pings itself; fragments are put together here. One send at a
 * time is out (WinHTTP's rule): the rest wait in our queue, YC_WSS_QUEUE bytes at most. Closing: our close frame
 * (WinHttpWebSocketShutdown) and the other side's in the receive that is always pending.
 * Callbacks on WinHTTP's threads. A handle lives until its owner released it and WinHTTP closed every handle that
 * carries it: references (the owner's, the request's, the WebSocket's). */
#ifdef _WIN32
#include "os/wss.h"
#include "base/app.h"
#include "os/win32.h"
#include "base/util.h"
#include <winhttp.h>
#include <stdlib.h>
#include <string.h>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

#define WS_READ (64u << 10)

typedef struct sendq { struct sendq *next; char *data; DWORD n; bool binary; } sendq;

struct yc_wss {
    CRITICAL_SECTION cs;      /* everything below; callbacks are called holding it (re-entrant) */
    LONG refs;
    HINTERNET connect, request, ws;
    yc_wss_callbacks cb;
    void *u;
    char *rbuf;
    yc_buf msg;               /* a message while its fragments come */
    size_t max;
    sendq *q, *q_tail;
    size_t queued;
    bool sending, open, ended, closing, secure, named_proxy, closing_handles, request_closing;
    int auth_tries, close_code;
    int fail_err;             /* an end found before WinHTTP said one (the send refused): said when the request closes */
    char *fail_why;
};

static CRITICAL_SECTION g_lock;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static HINTERNET g_auto, g_none;
static struct { char *proxy; HINTERNET s; } g_named[8];

static void CALLBACK on_status(HINTERNET hi, DWORD_PTR ctx, DWORD status, LPVOID info, DWORD len);
static BOOL CALLBACK init_once(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; InitializeCriticalSection(&g_lock); return TRUE; }

static HINTERNET open_session(DWORD access, const wchar_t *proxy) {
    wchar_t *agent = yc_wide(YC_APP.id);
    HINTERNET s = WinHttpOpen(agent, access, proxy ? proxy : WINHTTP_NO_PROXY_NAME, proxy ? L"<local>" : WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    free(agent);
    if (!s) return NULL;
    DWORD protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos)) {
        protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos);
    }
    WinHttpSetStatusCallback(s, on_status, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0);
    return s;
}

static HINTERNET session_for(const char *proxy, const char **why) {
    InitOnceExecuteOnce(&g_once, init_once, NULL, NULL);
    EnterCriticalSection(&g_lock);
    HINTERNET s = NULL;
    if (!proxy) {
        if (!g_auto) g_auto = open_session(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL);
        if (!g_auto) g_auto = open_session(WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL);
        s = g_auto;
    } else if (!*proxy) {
        if (!g_none) g_none = open_session(WINHTTP_ACCESS_TYPE_NO_PROXY, NULL);
        s = g_none;
    } else {
        const char *hp = strstr(proxy, "://");
        if (hp && strncmp(proxy, "http://", 7) && strncmp(proxy, "https://", 8)) { *why = "WinHTTP takes only http proxies (no SOCKS)"; LeaveCriticalSection(&g_lock); return NULL; }
        hp = hp ? hp + 3 : proxy;
        int free_at = -1;
        for (int i = 0; i < 8 && !s; i++) {
            if (g_named[i].proxy && !strcmp(g_named[i].proxy, proxy)) s = g_named[i].s;
            else if (!g_named[i].proxy && free_at < 0) free_at = i;
        }
        if (!s && free_at >= 0) {
            char *name = yc_strndup(hp, strcspn(hp, "/"));
            wchar_t *w = yc_wide(name);
            s = open_session(WINHTTP_ACCESS_TYPE_NAMED_PROXY, w);
            free(w);
            free(name);
            if (s) { g_named[free_at].proxy = yc_strdup(proxy); g_named[free_at].s = s; }
        } else if (!s) *why = "too many proxies";
    }
    LeaveCriticalSection(&g_lock);
    return s;
}

/* ---- the end ---- */

static void unref(yc_wss *h) {
    if (InterlockedDecrement(&h->refs) == 0) {
        DeleteCriticalSection(&h->cs);
        for (sendq *s = h->q, *n; s; s = n) { n = s->next; free(s->data); free(s); }
        yc_buf_free(&h->msg);
        free(h->rbuf);
        free(h->fail_why);
        free(h);
    }
}

static char *win_text(DWORD err) {
    wchar_t w[512];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, GetModuleHandleW(L"winhttp.dll"), err, 0, w,
                             sizeof w / sizeof w[0], NULL);
    while (n && (w[n - 1] == L'\r' || w[n - 1] == L'\n' || w[n - 1] == L' ' || w[n - 1] == L'.')) w[--n] = 0;
    char *u = n ? yc_utf8(w) : NULL;
    char *out = yc_printf("WinHTTP %lu%s%s", (unsigned long)err, u ? ": " : "", u ? u : "");
    free(u);
    return out;
}

static int class_of(DWORD err, bool named_proxy, bool open) {
    switch (err) {
    case ERROR_WINHTTP_OPERATION_CANCELLED: return YC_NET_CANCELLED;
    case ERROR_WINHTTP_TIMEOUT: return YC_NET_TIMEOUT;
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return named_proxy ? YC_NET_PROXY : YC_NET_DNS;
    case ERROR_WINHTTP_CANNOT_CONNECT: return named_proxy && !open ? YC_NET_PROXY : YC_NET_CONNECT;
    case ERROR_WINHTTP_CONNECTION_ERROR: return YC_NET_CONNECT;
    case ERROR_WINHTTP_SECURE_FAILURE: case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID: case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_INVALID_CA: case ERROR_WINHTTP_SECURE_CERT_REV_FAILED: case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
    case ERROR_WINHTTP_SECURE_INVALID_CERT: case ERROR_WINHTTP_SECURE_CERT_REVOKED: case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE:
    case ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED:
        return YC_NET_TLS;
    case ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR: case ERROR_WINHTTP_AUTODETECTION_FAILED: case ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT:
    case ERROR_WINHTTP_BAD_AUTO_PROXY_SCRIPT: case ERROR_WINHTTP_LOGIN_FAILURE:
        return YC_NET_PROXY;
    default: return open ? YC_NET_CONNECT : YC_NET_PROTOCOL;   /* (an open connection broken: the connection's) */
    }
}

static DWORD WINAPI close_work(void *p) { WinHttpCloseHandle((HINTERNET)p); return 0; }
static void close_soon(HINTERNET x) { if (x && !QueueUserWorkItem(close_work, x, WT_EXECUTEDEFAULT)) WinHttpCloseHandle(x); }

/* every handle of it closed (on the pool: HANDLE_CLOSING never from inside a call of ours) (cs held) */
static void close_handles(yc_wss *h) {
    if (h->closing_handles) return;
    h->closing_handles = true;
    close_soon(h->ws);
    if (!h->request_closing) { h->request_closing = true; close_soon(h->request); }
}

/* the end, once (cs held) */
static void end_it(yc_wss *h, int err, int code, const char *reason, const char *why) {
    if (h->ended) return;
    h->ended = true;
    h->open = false;
    h->cb.on_closed(h->u, err, code, reason, why);
    close_handles(h);
}

static void end_err(yc_wss *h, DWORD e) {   /* (cs held) */
    char *t = win_text(e);
    int err = class_of(e, h->named_proxy, h->open);
    end_it(h, err, 1006, NULL, err == YC_NET_CANCELLED ? NULL : t);
    free(t);
}

/* ---- the socket ---- */

static void receive_next(yc_wss *h) {   /* (cs held) */
    if (h->ended || !h->ws) return;
    DWORD r = WinHttpWebSocketReceive(h->ws, h->rbuf, WS_READ, NULL, NULL);
    if (r != NO_ERROR) end_err(h, r);
}

static void send_next(yc_wss *h) {   /* (cs held) */
    if (h->sending || !h->q || h->ended || !h->ws) return;
    sendq *s = h->q;
    h->sending = true;
    DWORD r = WinHttpWebSocketSend(h->ws, s->binary ? WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE : WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, s->data, s->n);
    if (r != NO_ERROR) { h->sending = false; end_err(h, r); }
}

static void sent(yc_wss *h) {   /* (cs held) */
    sendq *s = h->q;
    h->sending = false;
    if (!s) return;
    h->q = s->next;
    if (!h->q) h->q_tail = NULL;
    h->queued -= s->n;
    free(s->data);
    free(s);
    send_next(h);
}

static void read_done(yc_wss *h, const WINHTTP_WEB_SOCKET_STATUS *st) {   /* (cs held) */
    if (h->ended) return;
    WINHTTP_WEB_SOCKET_BUFFER_TYPE t = st->eBufferType;
    if (t == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
        USHORT code = 1005;
        char reason[128];
        DWORD got = 0;
        if (WinHttpWebSocketQueryCloseStatus(h->ws, &code, reason, sizeof reason - 1, &got) != NO_ERROR) got = 0;
        reason[got] = 0;
        if (!h->closing) WinHttpWebSocketShutdown(h->ws, code, NULL, 0);   /* their close answered */
        end_it(h, YC_NET_OK, h->closing && code == 1005 ? h->close_code : code, got ? reason : NULL, NULL);
        return;
    }
    if (h->msg.len + st->dwBytesTransferred > h->max) {
        WinHttpWebSocketShutdown(h->ws, 1009, NULL, 0);
        end_it(h, YC_NET_TOO_LARGE, 1009, NULL, NULL);
        return;
    }
    yc_buf_append(&h->msg, h->rbuf, st->dwBytesTransferred);
    if (t == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE || t == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
        h->cb.on_message(h->u, h->msg.p ? h->msg.p : "", h->msg.len, t == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE);
        h->msg.len = 0;
    }
    receive_next(h);
}

static bool send_req(yc_wss *h) {
    return WinHttpSendRequest(h->request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, (DWORD_PTR)h) != 0;
}

static void headers_came(yc_wss *h) {   /* (cs held) */
    DWORD status = 0, sz = sizeof status;
    WinHttpQueryHeaders(h->request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    if (status == 407 && h->auth_tries++ == 0) {
        DWORD supported = 0, first = 0, target = 0;
        if (WinHttpQueryAuthSchemes(h->request, &supported, &first, &target)) {
            DWORD scheme = supported & WINHTTP_AUTH_SCHEME_NEGOTIATE ? WINHTTP_AUTH_SCHEME_NEGOTIATE : supported & WINHTTP_AUTH_SCHEME_NTLM ? WINHTTP_AUTH_SCHEME_NTLM : 0;
            DWORD low = WINHTTP_AUTOLOGON_SECURITY_LEVEL_LOW;
            if (scheme && WinHttpSetOption(h->request, WINHTTP_OPTION_AUTOLOGON_POLICY, &low, sizeof low) &&
                WinHttpSetCredentials(h->request, WINHTTP_AUTH_TARGET_PROXY, scheme, NULL, NULL, NULL) && send_req(h))
                return;
        }
    }
    if (h->secure) {   /* an answer with no server certificate is the proxy's own (its tunnel refused) */
        PCCERT_CONTEXT cert = NULL;
        DWORD cn = sizeof cert;
        if (!WinHttpQueryOption(h->request, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &cn) || !cert) {
            char *why = yc_printf("the proxy answered HTTP %lu", (unsigned long)status);
            end_it(h, YC_NET_PROXY, 1006, NULL, why);
            free(why);
            return;
        }
        CertFreeCertificateContext(cert);
    }
    if (status != 101) {
        char *why = yc_printf("the handshake was answered HTTP %lu", (unsigned long)status);
        end_it(h, YC_NET_PROTOCOL, 1006, NULL, why);
        free(why);
        return;
    }
    InterlockedIncrement(&h->refs);   /* the WebSocket handle's */
    h->ws = WinHttpWebSocketCompleteUpgrade(h->request, (DWORD_PTR)h);
    if (!h->ws) { InterlockedDecrement(&h->refs); end_err(h, GetLastError()); return; }
    h->request_closing = true;
    close_soon(h->request);   /* (done with: its HANDLE_CLOSING lets its reference go) */
    h->open = true;
    h->cb.on_open(h->u);
    receive_next(h);
    send_next(h);
}

static void CALLBACK on_status(HINTERNET hi, DWORD_PTR ctx, DWORD status, LPVOID info, DWORD len) {
    (void)len;
    yc_wss *h = (yc_wss *)ctx;
    if (!h) return;
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        EnterCriticalSection(&h->cs);
        bool was_ws = hi == h->ws, was_req = hi == h->request;
        if (was_ws) h->ws = NULL;
        if (was_req) h->request = NULL;
        /* the WebSocket gone, or the request before it opened: its end, unless said (a cancel, or the send refused) */
        if (!h->ended && (was_ws || (was_req && !h->open))) end_it(h, h->fail_err ? h->fail_err : YC_NET_CANCELLED, 1006, NULL, h->fail_why);
        bool last_handle = !h->request && !h->ws;
        HINTERNET c = last_handle ? h->connect : NULL;
        if (last_handle) h->connect = NULL;
        LeaveCriticalSection(&h->cs);
        if (c) WinHttpCloseHandle(c);
        unref(h);
        return;
    }
    EnterCriticalSection(&h->cs);
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        if (!h->ended && !WinHttpReceiveResponse(h->request, NULL)) end_err(h, GetLastError());
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        if (!h->ended) headers_came(h);
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        if (hi == h->ws && info) read_done(h, info);
        break;
    case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE:
        if (hi == h->ws) sent(h);
        break;
    case WINHTTP_CALLBACK_STATUS_SHUTDOWN_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_CLOSE_COMPLETE:
        break;   /* (the other side's close comes in the receive) */
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: {
        WINHTTP_ASYNC_RESULT *r = info;
        if (!h->ended) {
            if (h->closing && h->open) end_it(h, YC_NET_OK, h->close_code, NULL, NULL);   /* (ours, and the connection went) */
            else end_err(h, r->dwError);
        }
        break;
    }
    default: break;
    }
    LeaveCriticalSection(&h->cs);
}

/* ---- the interface ---- */

typedef struct { yc_wss *h; int err; char *why; } fail_job;
static DWORD WINAPI later_fail(void *p) {
    fail_job *f = p;
    EnterCriticalSection(&f->h->cs);
    end_it(f->h, f->err, 1006, NULL, f->why);
    LeaveCriticalSection(&f->h->cs);
    unref(f->h);   /* (no request handle: its reference) */
    free(f->why);
    free(f);
    return 0;
}

static yc_wss *fail_soon(yc_wss *h, int err, const char *why) {
    fail_job *f = calloc(1, sizeof *f);
    if (!f) abort();
    f->h = h;
    f->err = err;
    f->why = yc_strdup(why);
    if (h->connect) { WinHttpCloseHandle(h->connect); h->connect = NULL; }
    if (!QueueUserWorkItem(later_fail, f, WT_EXECUTEDEFAULT)) later_fail(f);
    return h;
}

static yc_wss *win_start(const yc_wss_request *r, const yc_wss_callbacks *cb, void *u) {
    yc_wss *h = calloc(1, sizeof *h);
    if (!h) abort();
    InitializeCriticalSection(&h->cs);
    h->refs = 2;   /* the owner's, the request handle's */
    h->cb = *cb;
    h->u = u;
    h->max = r->max_message ? r->max_message : (1u << 20);
    h->named_proxy = r->proxy && *r->proxy;
    h->rbuf = malloc(WS_READ);
    if (!h->rbuf) abort();
    const char *why = NULL;
    HINTERNET s = session_for(r->proxy, &why);
    if (!s) return fail_soon(h, YC_NET_PROXY, why ? why : "WinHTTP: no session");
    /* WinHTTP cracks http(s) URLs: ws(s) said as them */
    char *as_http = !strncmp(r->url, "wss://", 6) ? yc_printf("https://%s", r->url + 6) : !strncmp(r->url, "ws://", 5) ? yc_printf("http://%s", r->url + 5) : yc_strdup(r->url);
    wchar_t *wurl = yc_wide(as_http);
    free(as_http);
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = uc.dwSchemeLength = (DWORD)-1;
    if (!wurl || !WinHttpCrackUrl(wurl, 0, 0, &uc)) { free(wurl); return fail_soon(h, YC_NET_PROTOCOL, "WinHTTP: not a URL"); }
    wchar_t *host = calloc(uc.dwHostNameLength + 1, sizeof(wchar_t));
    wchar_t *path = calloc(uc.dwUrlPathLength + uc.dwExtraInfoLength + 2, sizeof(wchar_t));
    if (!host || !path) abort();
    memcpy(host, uc.lpszHostName, uc.dwHostNameLength * sizeof(wchar_t));
    if (uc.dwUrlPathLength) memcpy(path, uc.lpszUrlPath, uc.dwUrlPathLength * sizeof(wchar_t));
    else path[0] = L'/';
    if (uc.dwExtraInfoLength) memcpy(path + wcslen(path), uc.lpszExtraInfo, uc.dwExtraInfoLength * sizeof(wchar_t));
    h->secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    h->connect = WinHttpConnect(s, host, uc.nPort, 0);
    if (h->connect)
        h->request = WinHttpOpenRequest(h->connect, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, h->secure ? WINHTTP_FLAG_SECURE : 0);
    free(host); free(path); free(wurl);
    if (!h->request) { DWORD e = GetLastError(); char *t = win_text(e); fail_soon(h, class_of(e, h->named_proxy, false), t); free(t); return h; }
    DWORD_PTR ctx = (DWORD_PTR)h;
    WinHttpSetOption(h->request, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, sizeof ctx);
    WinHttpSetOption(h->request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0);
    DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
    WinHttpSetOption(h->request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off);
    DWORD high = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
    WinHttpSetOption(h->request, WINHTTP_OPTION_AUTOLOGON_POLICY, &high, sizeof high);
    int connect_ms = r->connect_ms > 0 ? r->connect_ms : 30000;
    WinHttpSetTimeouts(h->request, connect_ms, connect_ms, connect_ms, 0);   /* (receives wait as long as the connection lives) */
    yc_buf hb = { 0 };
    for (int i = 0; i < r->nheaders; i++) {
        yc_buf_puts(&hb, r->headers[i].name);
        yc_buf_puts(&hb, ": ");
        yc_buf_puts(&hb, r->headers[i].value);
        yc_buf_puts(&hb, "\r\n");
    }
    if (hb.len) {
        wchar_t *wh = yc_wide(hb.p);
        WinHttpAddRequestHeaders(h->request, wh, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        SecureZeroMemory(wh, wcslen(wh) * sizeof(wchar_t));
        free(wh);
        SecureZeroMemory(hb.p, hb.len);
    }
    yc_buf_free(&hb);
    EnterCriticalSection(&h->cs);
    if (!send_req(h)) {   /* its end said when the request handle closes (on the pool, not from inside start) */
        DWORD e = GetLastError();
        h->fail_err = class_of(e, h->named_proxy, false);
        h->fail_why = win_text(e);
        h->request_closing = true;
        close_soon(h->request);
    }
    LeaveCriticalSection(&h->cs);
    return h;
}

static bool win_send(yc_wss *h, const void *data, size_t n, bool binary) {
    EnterCriticalSection(&h->cs);
    bool ok = h->open && !h->ended && !h->closing && h->queued + n <= YC_WSS_QUEUE && n <= 0xffffffffu;
    if (ok && !binary) {   /* a text message must be UTF-8 */
        ok = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, (int)n, NULL, 0) > 0 || n == 0;
    }
    if (ok) {
        sendq *s = calloc(1, sizeof *s);
        if (!s) abort();
        s->data = malloc(n ? n : 1);
        if (!s->data) abort();
        memcpy(s->data, data, n);
        s->n = (DWORD)n;
        s->binary = binary;
        if (h->q_tail) h->q_tail->next = s;
        else h->q = s;
        h->q_tail = s;
        h->queued += n;
        send_next(h);
    }
    LeaveCriticalSection(&h->cs);
    return ok;
}

static void win_close(yc_wss *h, int code, const char *reason) {
    EnterCriticalSection(&h->cs);
    if (!h->ended && h->open && !h->closing) {
        h->closing = true;
        h->close_code = code;
        DWORD rn = reason ? (DWORD)strlen(reason) : 0;
        if (rn > 120) rn = 120;
        DWORD r = WinHttpWebSocketShutdown(h->ws, (USHORT)code, (PVOID)reason, rn);   /* (the other side's close comes in the receive) */
        if (r != NO_ERROR && r != ERROR_IO_PENDING) end_err(h, r);
    }
    LeaveCriticalSection(&h->cs);
}

static void win_cancel(yc_wss *h) {
    EnterCriticalSection(&h->cs);
    if (!h->ended) close_handles(h);   /* (HANDLE_CLOSING says CANCELLED) */
    LeaveCriticalSection(&h->cs);
}

static void win_release(yc_wss *h) {
    EnterCriticalSection(&h->cs);
    h->ended = true;   /* (released early: nothing more said) */
    close_handles(h);
    LeaveCriticalSection(&h->cs);
    unref(h);
}

static const yc_wss_impl WIN_WSS = { "winhttp", win_start, win_send, win_close, win_cancel, win_release };
const yc_wss_impl *yc_wss_native(void) { return &WIN_WSS; }

#endif
