/* What the ways of making HTTP requests share (os/http.h): the ends' names, which way. */
#include "os/http.h"
#include "base/app.h"
#include "os/wss.h"
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
const yb_http_impl *yb_http_nsurlsession(void);   /* http_mac.m */
#elif defined(_WIN32)
const yb_http_impl *yb_http_winhttp(void);        /* http_win.c */
#endif

const char *yb_net_err_name(int err) {
    static const char *const NAMES[YB_NET_ERRS] = { "ok", "dns", "connect", "proxy", "tls", "timeout", "too-large", "protocol", "cancelled", "unavailable", "busy" };
    return err >= 0 && err < YB_NET_ERRS ? NAMES[err] : "?";
}

bool yb_net_err_transient(int err) { return err == YB_NET_DNS || err == YB_NET_CONNECT || err == YB_NET_TIMEOUT || err == YB_NET_BUSY; }

const yb_http_impl *yb_http_native(void) {
#if defined(__APPLE__)
    return yb_http_nsurlsession();
#elif defined(_WIN32)
    return yb_http_winhttp();
#else
    return yb_http_curl();
#endif
}

const yb_http_impl *yb_http_default(void) {
    const char *w = yb_app_env("HTTP");
    if (w && !strcmp(w, "curl")) return yb_http_curl();
    return yb_http_native();
}

#if !defined(__APPLE__) && !defined(_WIN32)
const yb_wss_impl *yb_wss_native(void) { return NULL; }   /* Linux: none yet (network.md N9: libwebsockets and Mbed TLS, later) */
#endif
