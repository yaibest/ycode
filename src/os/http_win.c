/* HTTP through WinHTTP, asynchronous (os/http.h; docs/design/os/network.md N4): the system's proxies (automatic:
 * WinINet's settings, PAC, WPAD; Windows 8.1 and later), its certificate store (Schannel; no revocation check unless
 * asked, so no "revocation server offline" on a company network), a proxy's NTLM / Negotiate by the signed-in
 * user's own logon (a 407 answered once with the default credentials). Redirects, cookies off; decompression and
 * HTTP/2 on where the system has them. A session (WinHttpOpen) per proxy choice, made once.
 * Callbacks come on WinHTTP's threads. A handle lives until its owner released it and WinHTTP closed the request
 * (HANDLE_CLOSING): two references. */
#ifdef _WIN32
#include "os/http.h"
#include "base/app.h"
#include "os/win32.h"
#include "base/util.h"
#include <winhttp.h>
#include <stdlib.h>
#include <string.h>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif
#ifndef WINHTTP_OPTION_DECOMPRESSION
#define WINHTTP_OPTION_DECOMPRESSION 118
#define WINHTTP_DECOMPRESSION_FLAG_ALL 0x00000003
#endif
#ifndef WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL
#define WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL 133
#define WINHTTP_PROTOCOL_FLAG_HTTP2 0x1
#endif
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

#define WIN_READ (64u << 10)

struct yb_http {
    CRITICAL_SECTION cs;          /* the flags below; callbacks are called holding it (it is re-entrant: pause from on_data) */
    LONG refs;                    /* the owner's, WinHTTP's request handle's */
    HINTERNET connect, request;
    yb_http_callbacks cb;
    void *u;
    char *buf;
    const char *body;             /* the caller's, until on_done */
    DWORD nbody;
    bool done, paused, reading, cancelled, named_proxy, closing, secure;
    long long expect;             /* Content-Length when the body is not compressed (-1: not told): a body cut short is an error */
    long long got;
    int auth_tries;
    int fail_err;                 /* an end found before WinHTTP said one (the send refused): said at HANDLE_CLOSING */
    DWORD fail_code;
};

static CRITICAL_SECTION g_lock;   /* the sessions */
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static HINTERNET g_auto, g_none;
static struct { char *proxy; HINTERNET s; } g_named[8];

static void CALLBACK on_status(HINTERNET hi, DWORD_PTR ctx, DWORD status, LPVOID info, DWORD len);

static BOOL CALLBACK init_once(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; InitializeCriticalSection(&g_lock); return TRUE; }

static HINTERNET open_session(DWORD access, const wchar_t *proxy) {
    wchar_t *agent = yb_wide(YB_APP.id);
    HINTERNET s = WinHttpOpen(agent, access, proxy ? proxy : WINHTTP_NO_PROXY_NAME, proxy ? L"<local>" : WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    free(agent);
    if (!s) return NULL;
    DWORD protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos)) {   /* (1.3 unknown to an older system) */
        protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos);
    }
    DWORD dec = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(s, WINHTTP_OPTION_DECOMPRESSION, &dec, sizeof dec);   /* (8.1 and later; else bodies come as sent) */
    DWORD h2 = WINHTTP_PROTOCOL_FLAG_HTTP2;
    WinHttpSetOption(s, WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL, &h2, sizeof h2);   /* (10 1607 and later) */
    WinHttpSetStatusCallback(s, on_status, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0);
    return s;
}

/* NULL proxy: the system's; "": none; "http://host:port": that one (*why when it cannot be one: SOCKS has no place in WinHTTP) */
static HINTERNET session_for(const char *proxy, const char **why) {
    InitOnceExecuteOnce(&g_once, init_once, NULL, NULL);
    EnterCriticalSection(&g_lock);
    HINTERNET s = NULL;
    if (!proxy) {
        if (!g_auto) g_auto = open_session(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL);
        if (!g_auto) g_auto = open_session(WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL);   /* (before 8.1: the netsh proxy) */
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
            char *name = yb_strndup(hp, strcspn(hp, "/"));
            wchar_t *w = yb_wide(name);
            s = open_session(WINHTTP_ACCESS_TYPE_NAMED_PROXY, w);
            free(w);
            free(name);
            if (s) { g_named[free_at].proxy = yb_strdup(proxy); g_named[free_at].s = s; }
        } else if (!s) {
            *why = "too many proxies";
        }
    }
    LeaveCriticalSection(&g_lock);
    return s;
}

/* ---- the end ---- */

static void unref(yb_http *h) {
    if (InterlockedDecrement(&h->refs) == 0) {
        DeleteCriticalSection(&h->cs);
        free(h->buf);
        free(h);
    }
}

static char *win_text(DWORD err) {
    wchar_t w[512];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, GetModuleHandleW(L"winhttp.dll"), err, 0, w,
                             sizeof w / sizeof w[0], NULL);
    while (n && (w[n - 1] == L'\r' || w[n - 1] == L'\n' || w[n - 1] == L' ' || w[n - 1] == L'.')) w[--n] = 0;
    char *u = n ? yb_utf8(w) : NULL;
    char *out = yb_printf("WinHTTP %lu%s%s", (unsigned long)err, u ? ": " : "", u ? u : "");
    free(u);
    return out;
}

static int class_of(DWORD err, bool named_proxy) {
    switch (err) {
    case ERROR_WINHTTP_OPERATION_CANCELLED: return YB_NET_CANCELLED;
    case ERROR_WINHTTP_TIMEOUT: return YB_NET_TIMEOUT;
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return named_proxy ? YB_NET_PROXY : YB_NET_DNS;
    case ERROR_WINHTTP_CANNOT_CONNECT: return named_proxy ? YB_NET_PROXY : YB_NET_CONNECT;
    case ERROR_WINHTTP_CONNECTION_ERROR: return YB_NET_CONNECT;
    case ERROR_WINHTTP_SECURE_FAILURE: case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID: case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
    case ERROR_WINHTTP_SECURE_INVALID_CA: case ERROR_WINHTTP_SECURE_CERT_REV_FAILED: case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
    case ERROR_WINHTTP_SECURE_INVALID_CERT: case ERROR_WINHTTP_SECURE_CERT_REVOKED: case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE:
    case ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED:
        return YB_NET_TLS;
    case ERROR_WINHTTP_AUTO_PROXY_SERVICE_ERROR: case ERROR_WINHTTP_AUTODETECTION_FAILED: case ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT:
    case ERROR_WINHTTP_BAD_AUTO_PROXY_SCRIPT: case ERROR_WINHTTP_LOGIN_FAILURE:
        return YB_NET_PROXY;
    case ERROR_WINHTTP_HEADER_SIZE_OVERFLOW: return YB_NET_TOO_LARGE;
    default: return YB_NET_PROTOCOL;   /* (INVALID_SERVER_RESPONSE, a bad URL ...) */
    }
}

/* the end, once (cs held) */
static void finish(yb_http *h, int err, DWORD code) {
    if (h->done) return;
    h->done = true;
    char *why = err == YB_NET_OK || err == YB_NET_CANCELLED ? NULL : code ? win_text(code) : NULL;
    h->cb.on_done(h->u, err, (long)code, why);
    free(why);
}

/* what is there, then a read of that much: a read of a whole buffer would wait for it to fill (a stream's events) */
static void read_next(yb_http *h) {   /* (cs held) */
    if (h->done || h->paused || h->reading || h->cancelled) return;
    h->reading = true;
    if (!WinHttpQueryDataAvailable(h->request, NULL)) { h->reading = false; DWORD e = GetLastError(); finish(h, class_of(e, h->named_proxy), e); }
}

static void body_ended(yb_http *h) {   /* (cs held) */
    if (h->expect >= 0 && h->got < h->expect) {   /* the connection closed before the body was whole */
        h->done = true;
        char *why = yb_printf("WinHTTP: the connection closed after %lld of %lld bytes", h->got, h->expect);
        h->cb.on_done(h->u, YB_NET_CONNECT, 0, why);
        free(why);
        return;
    }
    finish(h, YB_NET_OK, 0);
}

static bool send_req(yb_http *h) {
    return WinHttpSendRequest(h->request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, (LPVOID)h->body, h->nbody, h->nbody, (DWORD_PTR)h) != 0;
}

static void headers_came(yb_http *h) {   /* (cs held) */
    DWORD status = 0, sz = sizeof status;
    WinHttpQueryHeaders(h->request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    if (status == 407 && h->auth_tries++ == 0) {   /* the proxy wants to know who: the signed-in user's own logon, once */
        DWORD supported = 0, first = 0, target = 0;
        if (WinHttpQueryAuthSchemes(h->request, &supported, &first, &target)) {
            DWORD scheme = supported & WINHTTP_AUTH_SCHEME_NEGOTIATE ? WINHTTP_AUTH_SCHEME_NEGOTIATE : supported & WINHTTP_AUTH_SCHEME_NTLM ? WINHTTP_AUTH_SCHEME_NTLM : 0;
            DWORD low = WINHTTP_AUTOLOGON_SECURITY_LEVEL_LOW;
            if (scheme && WinHttpSetOption(h->request, WINHTTP_OPTION_AUTOLOGON_POLICY, &low, sizeof low) &&
                WinHttpSetCredentials(h->request, WINHTTP_AUTH_TARGET_PROXY, scheme, NULL, NULL, NULL) && send_req(h))
                return;
        }
    }
    DWORD n = 0;
    WinHttpQueryHeaders(h->request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, NULL, &n, WINHTTP_NO_HEADER_INDEX);
    wchar_t *w = n ? malloc(n + sizeof(wchar_t)) : NULL;
    char *head = NULL;
    if (w && WinHttpQueryHeaders(h->request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, w, &n, WINHTTP_NO_HEADER_INDEX)) {
        w[n / sizeof(wchar_t)] = 0;
        head = yb_utf8(w);
    }
    free(w);
    if (!head) head = yb_printf("HTTP/1.1 %lu \r\n\r\n", (unsigned long)status);
    if (h->secure) {   /* https with no server certificate: the answer is the proxy's own (its CONNECT refused), not the server's */
        PCCERT_CONTEXT cert = NULL;
        DWORD cn = sizeof cert;
        if (!WinHttpQueryOption(h->request, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &cn) || !cert) {
            h->done = true;
            char *why = yb_printf("the proxy answered HTTP %lu", (unsigned long)status);
            h->cb.on_done(h->u, YB_NET_PROXY, (long)status, why);
            free(why);
            free(head);
            return;
        }
        CertFreeCertificateContext(cert);
    }
    h->expect = -1;
    wchar_t enc[64];
    DWORD encn = sizeof enc;
    bool coded = WinHttpQueryHeaders(h->request, WINHTTP_QUERY_CONTENT_ENCODING, WINHTTP_HEADER_NAME_BY_INDEX, enc, &encn, WINHTTP_NO_HEADER_INDEX);
    wchar_t cls[32];
    DWORD cl = sizeof cls;
    if (!coded && WinHttpQueryHeaders(h->request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, cls, &cl, WINHTTP_NO_HEADER_INDEX))
        h->expect = _wcstoi64(cls, NULL, 10);
    h->cb.on_head(h->u, (int)status, head, strlen(head));
    free(head);
    read_next(h);
}

static void CALLBACK on_status(HINTERNET hi, DWORD_PTR ctx, DWORD status, LPVOID info, DWORD len) {
    (void)hi;
    yb_http *h = (yb_http *)ctx;
    if (!h) return;
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        EnterCriticalSection(&h->cs);
        if (!h->done) finish(h, h->fail_err ? h->fail_err : YB_NET_CANCELLED, h->fail_code);
        LeaveCriticalSection(&h->cs);
        if (h->connect) { WinHttpCloseHandle(h->connect); h->connect = NULL; }
        unref(h);
        return;
    }
    EnterCriticalSection(&h->cs);
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        if (!h->done && !WinHttpReceiveResponse(h->request, NULL)) { DWORD e = GetLastError(); finish(h, class_of(e, h->named_proxy), e); }
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        if (!h->done) headers_came(h);
        break;
    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE: {
        DWORD n = info ? *(DWORD *)info : 0;
        if (h->done) { h->reading = false; break; }
        if (!n) { h->reading = false; body_ended(h); break; }
        if (!WinHttpReadData(h->request, h->buf, n < WIN_READ ? n : WIN_READ, NULL)) { h->reading = false; DWORD e = GetLastError(); finish(h, class_of(e, h->named_proxy), e); }
        break;
    }
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        h->reading = false;
        if (h->done) break;
        if (!len) { body_ended(h); break; }
        h->got += len;
        h->cb.on_data(h->u, info, len);
        read_next(h);
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: {
        WINHTTP_ASYNC_RESULT *r = info;
        h->reading = false;
        finish(h, h->cancelled ? YB_NET_CANCELLED : class_of(r->dwError, h->named_proxy), r->dwError);
        break;
    }
    default: break;
    }
    LeaveCriticalSection(&h->cs);
}

/* ---- the interface ---- */

typedef struct { yb_http *h; int err; char *why; } fail_job;
static DWORD WINAPI later_fail_why(void *p) {
    fail_job *f = p;
    EnterCriticalSection(&f->h->cs);
    if (!f->h->done) { f->h->done = true; f->h->cb.on_done(f->h->u, f->err, 0, f->why); }
    LeaveCriticalSection(&f->h->cs);
    unref(f->h);
    free(f->why);
    free(f);
    return 0;
}

static yb_http *fail_soon(yb_http *h, int err, const char *why) {
    fail_job *f = calloc(1, sizeof *f);
    if (!f) abort();
    f->h = h;
    f->err = err;
    f->why = yb_strdup(why);
    if (h->connect) { WinHttpCloseHandle(h->connect); h->connect = NULL; }
    if (!QueueUserWorkItem(later_fail_why, f, WT_EXECUTEDEFAULT)) later_fail_why(f);   /* (never inside start, unless the pool refused) */
    return h;
}

/* WinHttpCloseHandle may say HANDLE_CLOSING on the calling thread, from inside the call: done on the pool instead, so
 * no callback comes from inside start, cancel or release */
static DWORD WINAPI close_work(void *p) { WinHttpCloseHandle((HINTERNET)p); return 0; }
static void close_soon(yb_http *h) {
    if (h->closing || !h->request) return;
    h->closing = true;
    if (!QueueUserWorkItem(close_work, h->request, WT_EXECUTEDEFAULT)) WinHttpCloseHandle(h->request);
}

static yb_http *win_start(const yb_http_request *r, const yb_http_callbacks *cb, void *u) {
    yb_http *h = calloc(1, sizeof *h);
    if (!h) abort();
    InitializeCriticalSection(&h->cs);
    h->refs = 2;
    h->cb = *cb;
    h->u = u;
    h->body = r->body;
    h->nbody = (DWORD)r->nbody;
    h->named_proxy = r->proxy && *r->proxy;
    h->buf = malloc(WIN_READ);
    if (!h->buf) abort();
    const char *why = NULL;
    HINTERNET s = session_for(r->proxy, &why);
    if (!s) return fail_soon(h, YB_NET_PROXY, why ? why : "WinHTTP: no session");
    wchar_t *wurl = yb_wide(r->url);
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = uc.dwSchemeLength = (DWORD)-1;
    if (!wurl || !WinHttpCrackUrl(wurl, 0, 0, &uc)) { free(wurl); return fail_soon(h, YB_NET_PROTOCOL, "WinHTTP: not a URL"); }
    wchar_t *host = calloc(uc.dwHostNameLength + 1, sizeof(wchar_t));
    wchar_t *path = calloc(uc.dwUrlPathLength + uc.dwExtraInfoLength + 2, sizeof(wchar_t));
    if (!host || !path) abort();
    memcpy(host, uc.lpszHostName, uc.dwHostNameLength * sizeof(wchar_t));
    if (uc.dwUrlPathLength) memcpy(path, uc.lpszUrlPath, uc.dwUrlPathLength * sizeof(wchar_t));
    else path[0] = L'/';
    if (uc.dwExtraInfoLength) memcpy(path + wcslen(path), uc.lpszExtraInfo, uc.dwExtraInfoLength * sizeof(wchar_t));
    bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    h->secure = secure;
    h->connect = WinHttpConnect(s, host, uc.nPort, 0);
    wchar_t *method = yb_wide(r->method && *r->method ? r->method : "GET");
    if (h->connect)
        h->request = WinHttpOpenRequest(h->connect, method, path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    free(method); free(host); free(path); free(wurl);
    if (!h->request) { DWORD e = GetLastError(); char *t = win_text(e); fail_soon(h, class_of(e, h->named_proxy), t); free(t); return h; }
    /* from here WinHTTP holds its reference until HANDLE_CLOSING */
    DWORD_PTR ctx = (DWORD_PTR)h;
    WinHttpSetOption(h->request, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, sizeof ctx);
    DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
    WinHttpSetOption(h->request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off);
    DWORD high = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;   /* no logon sent to a server by itself (a 407 says when for the proxy) */
    WinHttpSetOption(h->request, WINHTTP_OPTION_AUTOLOGON_POLICY, &high, sizeof high);
    int connect_ms = r->connect_ms > 0 ? r->connect_ms : 15000;
    int max_ms = r->max_ms > 0 ? r->max_ms : 600000;
    WinHttpSetTimeouts(h->request, connect_ms, connect_ms, max_ms, max_ms);
    yb_buf hb = { 0 };
    for (int i = 0; i < r->nheaders; i++) {
        yb_buf_puts(&hb, r->headers[i].name);
        yb_buf_puts(&hb, ": ");
        yb_buf_puts(&hb, r->headers[i].value);
        yb_buf_puts(&hb, "\r\n");
    }
    if (hb.len) {
        wchar_t *wh = yb_wide(hb.p);
        WinHttpAddRequestHeaders(h->request, wh, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        SecureZeroMemory(wh, wcslen(wh) * sizeof(wchar_t));   /* (a key in it) */
        free(wh);
        SecureZeroMemory(hb.p, hb.len);
    }
    yb_buf_free(&hb);
    EnterCriticalSection(&h->cs);
    if (!send_req(h)) {   /* said at HANDLE_CLOSING */
        h->fail_code = GetLastError();
        h->fail_err = class_of(h->fail_code, h->named_proxy);
        close_soon(h);
    }
    LeaveCriticalSection(&h->cs);
    return h;
}

static void win_pause(yb_http *h, bool paused) {
    EnterCriticalSection(&h->cs);
    if (!h->done && h->paused != paused) {
        h->paused = paused;
        if (!paused && h->request) read_next(h);
    }
    LeaveCriticalSection(&h->cs);
}

static void win_cancel(yb_http *h) {
    EnterCriticalSection(&h->cs);
    if (!h->done && !h->cancelled) { h->cancelled = true; close_soon(h); }   /* (REQUEST_ERROR or HANDLE_CLOSING says it: CANCELLED) */
    LeaveCriticalSection(&h->cs);
}

static void win_release(yb_http *h) {
    EnterCriticalSection(&h->cs);
    h->done = true;   /* (released early: nothing more said) */
    close_soon(h);    /* (after its end: the request handle still open, closed now) */
    LeaveCriticalSection(&h->cs);
    unref(h);
}

static const yb_http_impl WIN_IMPL = { "winhttp", win_start, win_pause, win_cancel, win_release };
const yb_http_impl *yb_http_winhttp(void) { return &WIN_IMPL; }

#endif
