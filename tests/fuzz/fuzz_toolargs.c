/* What a bot says to its own tools (core/bot/toolargs.c): any bytes as the arguments' JSON (the first byte picks the
 * tool), and as a time. Either JSON within what the records take, or a sentence; never both, never neither. */
#include "core/bot/toolargs.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

static void to_local(int64_t t, struct tm *out) { yb_localtime(t, out); }
static int64_t from_local(struct tm *tm) { return (int64_t)mktime(tm); }

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static const yb_cron_clock clock = { to_local, from_local };
    if (size < 2 || size > (256u << 10)) return 0;
    int64_t now = 1766500000;
    char *text = malloc(size);
    if (!text) abort();
    memcpy(text, data + 1, size - 1);
    text[size - 1] = 0;
    if (data[0] % 4 == 3) { if (yc_when_parse(text, now, &clock) < -now * 4) abort(); free(text); return 0; }
    yyjson_doc *d = yyjson_read(text, size - 1, 0);
    char *err = NULL, *out = data[0] % 4 == 2 ? yc_ask_args(yyjson_doc_get_root(d), &err) : yc_auto_args(yyjson_doc_get_root(d), data[0] % 4 == 1, now, &clock, &err);
    if (!out == !err) abort();
    if (out) {
        yyjson_doc *o = yyjson_read(out, strlen(out), 0);
        if (!yyjson_is_obj(yyjson_doc_get_root(o))) abort();
        yyjson_doc_free(o);
    } else if (strlen(err) < 10 || !yb_utf8_valid(err, strlen(err))) abort();
    yc_arg_id(yyjson_doc_get_root(d), "id");
    char *no = NULL, *who = yc_purpose_arg(yyjson_doc_get_root(d), &no);
    if (!who == !no || (who && !*who)) abort();
    free(who); free(no);
    free(out); free(err); free(text);
    yyjson_doc_free(d);
    return 0;
}
