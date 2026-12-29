/* What the CLIs' login commands print (core/agent/logintext.c): any bytes, as they come piece by piece. What is taken is
 * whole, plain and within its limit, since it goes to the window and the address to the browser. */
#include "core/agent/logintext.h"
#include "base/util.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > (32u << 10)) return 0;
    char *text = malloc(size ? size : 1);   /* (its own block: a read past its end is seen) */
    memcpy(text, data, size);
    yc_login_said s;
    yc_login_read(text, size, &s);
    if (s.url) {
        if (strncmp(s.url, "https://", 8) || strlen(s.url) > YC_LOGIN_URL_MAX) abort();
        for (const char *p = s.url; *p; p++) if ((unsigned char)*p <= 0x20 || (unsigned char)*p >= 0x7f) abort();
    } else if (s.user_code || s.wants_code) abort();
    if (s.user_code && (strlen(s.user_code) > 32 || strlen(s.user_code) < 6)) abort();
    free(s.url); free(s.user_code);
    static const char *const CLI[] = { "agy", "grok", "none" };
    for (int i = 0; i < 3; i++) for (int status = 0; status < 2; status++) {
        char *email = NULL;
        int in = yc_login_state(CLI[i], status, text, size, &email);
        if (in < -1 || in > 1 || (email && (in != 1 || strlen(email) > 200 || !yb_utf8_valid(email, strlen(email))))) abort();
        free(email);
    }
    yc_login_lost(text, size);
    yc_net_dropped(text, size);
    char *why = yc_login_why(text, size);
    if (why && (!*why || strlen(why) > YC_LOGIN_WHY_MAX || !yb_utf8_valid(why, strlen(why)))) abort();
    free(why);
    free(text);
    return 0;
}
