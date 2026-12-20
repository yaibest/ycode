/* What the ways of making HTTP requests share (os/http.h): the ends' names, which way. */
#include "os/http.h"
#include "base/app.h"
#include "os/wss.h"
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
const yc_http_impl *yc_http_nsurlsession(void);   /* http_mac.m */
#elif defined(_WIN32)
const yc_http_impl *yc_http_winhttp(void);        /* http_win.c */
#endif

const char *yc_net_err_name(int err) {
    static const char *const NAMES[YC_NET_ERRS] = { "ok", "dns", "connect", "proxy", "tls", "timeout", "too-large", "protocol", "cancelled", "unavailable", "busy" };
    return err >= 0 && err < YC_NET_ERRS ? NAMES[err] : "?";
}

bool yc_net_err_transient(int err) { return err == YC_NET_DNS || err == YC_NET_CONNECT || err == YC_NET_TIMEOUT || err == YC_NET_BUSY; }

const yc_http_impl *yc_http_native(void) {
#if defined(__APPLE__)
    return yc_http_nsurlsession();
#elif defined(_WIN32)
    return yc_http_winhttp();
#else
    return yc_http_curl();
#endif
}

const yc_http_impl *yc_http_default(void) {
    const char *w = yc_app_env("HTTP");
    if (w && !strcmp(w, "curl")) return yc_http_curl();
    return yc_http_native();
}

#if !defined(__APPLE__) && !defined(_WIN32)
const yc_wss_impl *yc_wss_native(void) { return NULL; }   /* Linux: none yet (network.md N9: libwebsockets and Mbed TLS, later) */
#endif
