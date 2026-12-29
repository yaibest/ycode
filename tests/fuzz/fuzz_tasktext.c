/* What a background task's command printed (core/agent/tasktext.c), made text for its agent and its card: any bytes in; out comes valid
 * UTF-8 with no control bytes but a line's and a tab's, no longer than what went in; and the message around it names where it is. The
 * first byte says how the task stands. */
#include "core/agent/tasks.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1) return 0;
    char *out = yc_task_plain((const char *)data + 1, size - 1);
    const size_t n = strlen(out);
    if (n > size - 1 || !yb_utf8_valid(out, n)) abort();
    for (size_t i = 0; i < n; i++) if (((unsigned char)out[i] < 0x20 && out[i] != '\n' && out[i] != '\t') || out[i] == 0x7f) abort();
    yc_task k;
    memset(&k, 0, sizeof k);
    k.id = 7;
    k.title = "the tests"; k.cmd = "make test"; k.dir = "/";
    k.out = out;
    k.size = data[0] & 1 ? (int64_t)size : (int64_t)YC_TASK_TAIL + 1;
    k.every = data[0] & 2 ? 60 : 0;
    k.looks = data[0] & 4 ? 3 : 0;
    k.slow = (data[0] & 8) != 0;
    k.state = YC_TASK_OVER;
    k.how = data[0] >> 4;
    k.began = 1000; k.ended = 63000; k.until = 90000;
    size_t at = 0, len = 0;
    char *s = yc_task_ended(&k, "/d/7.log", true, &at, &len);
    if (at > strlen(s) || len > strlen(s) - at || !yb_utf8_valid(s, strlen(s))) abort();
    if (len && (s[at] != '`' || s[at + len - 1] != '`')) abort();   /* (its fence whole) */
    free(s);
    free(yc_task_stands(&k, "/d/7.log", 64000));
    free(yc_task_line(&k, 64000));
    free(out);
    return 0;
}
