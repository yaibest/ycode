/* What the CLIs' login commands print (logintext.h). */
#include "core/agent/logintext.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

/* without terminal escapes and control characters but the line ends: always ends in a NUL */
static char *plain(const char *s, size_t n, size_t *len) {
    char *out = malloc(n + 1);
    if (!out) abort();
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0x1b && i + 1 < n && s[i + 1] == '[') {   /* ESC [ ... a letter */
            for (i += 2; i < n && ((unsigned char)s[i] < 0x40 || (unsigned char)s[i] > 0x7e); i++) {}
        } else if (c == 0x1b && i + 1 < n && s[i + 1] == ']') {   /* ESC ] ... BEL, or ESC \ */
            for (i += 2; i < n && s[i] != 7 && s[i] != 0x1b; i++) {}
            if (i + 1 < n && s[i] == 0x1b && s[i + 1] == '\\') i++;
        } else if (c == '\n' || c == '\t' || (c >= 0x20 && c != 0x7f)) out[k++] = (char)c;
    }
    out[k] = 0;
    *len = k;
    return out;
}

static bool has(const char *text, const char *what) { return strstr(text, what) != NULL; }

void yc_login_read(const char *text, size_t n, yc_login_said *out) {
    memset(out, 0, sizeof *out);
    size_t len;
    char *t = plain(text, n, &len);
    const char *u = strstr(t, "https://");
    size_t ul = u ? strcspn(u, " \t\n\"'<>") : 0;
    bool ascii = true;
    for (size_t i = 0; i < ul; i++) ascii &= (unsigned char)u[i] < 0x80;
    if (u && u[ul] && ul > 12 && ul <= YC_LOGIN_URL_MAX && ascii) {
        out->url = yb_strndup(u, ul);
        for (const char *line = u + ul, *e; (e = strchr(line, '\n')); line = e + 1) {   /* a line that is only a code: "ABCD-1234" */
            const char *a = line, *b = e;
            while (a < b && (*a == ' ' || *a == '\t')) a++;
            while (b > a && (b[-1] == ' ' || b[-1] == '\t')) b--;
            size_t cl = (size_t)(b - a);
            if (cl >= 6 && cl <= 32 && strspn(a, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") >= cl && memchr(a, '-', cl) && a[0] != '-') {
                out->user_code = yb_strndup(a, cl);
                break;
            }
        }
        out->wants_code = has(u + ul, "aste the authorization code") || has(u + ul, "aste code");
    }
    free(t);
}

static char *email_in(const char *t) {   /* the first word with an @ in it, "you@example.com" */
    for (const char *at = strchr(t, '@'); at; at = strchr(at + 1, '@')) {
        const char *a = at, *b = at + 1;
        while (a > t && !strchr(" \t\n<>()\"',:", a[-1])) a--;
        while (*b && !strchr(" \t\n<>()\"',:", *b)) b++;
        while (b > at + 1 && b[-1] == '.') b--;
        if (a < at && b > at + 1 && b - a <= 200 && yb_utf8_valid(a, (size_t)(b - a))) return yb_strndup(a, (size_t)(b - a));
    }
    return NULL;
}

int yc_login_state(const char *cli, int64_t status, const char *text, size_t n, char **email) {
    *email = NULL;
    size_t len;
    char *t = plain(text, n, &len);
    int in = -1;
    if (cli && !strcmp(cli, "agy")) {   /* login --status: "Signed in as you@example.com (Google OAuth).", or an error that says how */
        if (has(t, "not signed in")) in = 0;
        else if (status == 0 && has(t, "igned in")) { in = 1; *email = email_in(t); }
    } else if (cli && !strcmp(cli, "grok")) {   /* models: "You are not authenticated." first, else the models */
        if (has(t, "not authenticated")) in = 0;
        else if (status == 0 && len) in = 1;
    }
    free(t);
    return in;
}

char *yc_login_why(const char *text, size_t n) {
    size_t len;
    char *t = plain(text, n, &len), *why = NULL;
    while (len && strchr(" \t\n", t[len - 1])) t[--len] = 0;
    if (len && yb_utf8_valid(t, len)) {
        const char *line = strrchr(t, '\n');
        line = line ? line + 1 : t;
        why = yb_strndup(line, yb_utf8_cut(line, strlen(line), YC_LOGIN_WHY_MAX));
    }
    free(t);
    return why;
}

static bool says(const char *text, size_t n, const char *const *words, size_t nwords) {   /* one of them, letters small */
    size_t len;
    char *t = plain(text, n < YC_LOGIN_LOST_MAX ? n : YC_LOGIN_LOST_MAX, &len);
    for (size_t i = 0; i < len; i++) if (t[i] >= 'A' && t[i] <= 'Z') t[i] |= 32;
    bool any = false;
    for (size_t i = 0; i < nwords && !any; i++) any = has(t, words[i]);
    free(t);
    return any;
}

bool yc_login_lost(const char *text, size_t n) {
    static const char *const WORDS[] = { "not logged in", "please run /login", "not signed in", "not authenticated", "authentication required", "authentication_error", "authentication_failed",
                                         "failed to authenticate", "token has expired", "refresh token", "401 unauthorized", "error: 401", "please log in", "log in again", "sign in again", "please sign in", "login required" };
    return says(text, n, WORDS, sizeof WORDS / sizeof WORDS[0]);
}

/* Claude Code's (Node's codes in brackets), Codex's (reqwest's), the APIs' for a server with no room */
bool yc_net_dropped(const char *text, size_t n) {
    static const char *const WORDS[] = { "econnreset", "econnrefused", "econnaborted", "enotfound", "eai_again", "etimedout", "enetunreach", "enetdown", "ehostunreach", "epipe", "socket hang up", "connection dropped",
                                         "connection error", "connection reset", "connection refused", "connection closed before", "fetch failed", "network error", "network is unreachable", "request timed out",
                                         "stream disconnected", "error sending request", "dns error", "tls handshake", "overloaded", "api error: 500", "api error: 502", "api error: 503", "api error: 504",
                                         "api error: 529", "502 bad gateway", "503 service unavailable", "504 gateway timeout" };
    return !yc_login_lost(text, n) && says(text, n, WORDS, sizeof WORDS / sizeof WORDS[0]);
}

int yc_net_wait(int tries) {
    static const int first[] = { 60, 120, 300, 600 };
    return tries < 0 || tries >= 24 ? 0 : tries < 4 ? first[tries] : 900;
}
