#ifdef _WIN32
#include "os/win32.h"
#include "os/env.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

wchar_t *yb_wide(const char *s) {
    if (!s) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc(sizeof(wchar_t) * (size_t)n);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

char *yb_utf8(const wchar_t *w) {
    if (!w) return NULL;
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = malloc((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}

/* MSVCRT: backslashes are literal unless they precede a quote; then they double. */
static void quote_arg(yb_buf *b, const char *a) {
    if (*a && !strpbrk(a, " \t\n\v\"")) { yb_buf_puts(b, a); return; }
    yb_buf_puts(b, "\"");
    for (const char *p = a;; p++) {
        int slashes = 0;
        while (*p == '\\') { slashes++; p++; }
        if (!*p) { for (int i = 0; i < slashes * 2; i++) yb_buf_puts(b, "\\"); break; }
        if (*p == '"') { for (int i = 0; i < slashes * 2 + 1; i++) yb_buf_puts(b, "\\"); yb_buf_puts(b, "\""); }
        else { for (int i = 0; i < slashes; i++) yb_buf_puts(b, "\\"); yb_buf_append(b, p, 1); }
    }
    yb_buf_puts(b, "\"");
}

wchar_t *yb_command_line(char **argv) {
    yb_buf b = { 0 };
    for (int i = 0; argv[i]; i++) {
        if (i) yb_buf_puts(&b, " ");
        quote_arg(&b, argv[i]);
    }
    char *s = yb_buf_take(&b);
    wchar_t *w = yb_wide(s);
    free(s);
    return w;
}

wchar_t *yb_env_block(char **extra) { return yb_env_block_drop(NULL, extra); }

wchar_t *yb_env_block_drop(const char *const *drop, char **extra) {
    char **env = yb_env_edit(drop, extra);
    yb_buf b = { 0 };
    for (int i = 0; env[i]; i++) yb_buf_append(&b, env[i], strlen(env[i]) + 1);
    yb_buf_append(&b, "", 1);
    yb_env_free_list(env);
    /* convert the whole double-NUL block */
    int n = MultiByteToWideChar(CP_UTF8, 0, b.p, (int)b.len, NULL, 0);
    wchar_t *w = malloc(sizeof(wchar_t) * (size_t)n);
    MultiByteToWideChar(CP_UTF8, 0, b.p, (int)b.len, w, n);
    yb_buf_free(&b);
    return w;
}

HANDLE yb_kill_job(void) {
    HANDLE job = CreateJobObjectW(NULL, NULL);
    if (!job) return NULL;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
    memset(&info, 0, sizeof info);
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof info);
    return job;
}
#endif
