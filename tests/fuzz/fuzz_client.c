/* The phone apps' library on its own thread's side (plan 17): a command as any bytes (client/cmds.c), and events as
 * a core might send them -- any kinds, ids, strings, indexes and pages -- applied to the read model (client/model.c)
 * and every view written out (client/views.c). Nothing may read past what it was given; every document must be JSON;
 * the model's bounds hold. The input: a first byte picks the command half or the events half. */
#include "client/cmds.h"
#include "client/model.h"
#include "client/res.h"
#include "client/views.h"
#include "proto/items.h"
#include "proto/msg.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static const uint8_t *P;
static size_t N, AT;
static unsigned byte(void) { return AT < N ? P[AT++] : 0; }
static int64_t small(void) { return (int64_t)(byte() % 8); }   /* ids that meet each other */
static char *str(void) {
    size_t n = byte();
    if (n == 255) return NULL;
    if (n > N - AT) n = N - AT;
    char *s = malloc(n + 1);
    memcpy(s, P + AT, n);
    s[n] = 0;   /* (a NUL inside cuts it, as a C string from the wire would be) */
    AT += n;
    return s;
}

static const int KINDS[] = { EV_PROJECT, EV_PROJECT_GONE, EV_PROJECT_SUMMARY, EV_THREAD, EV_THREAD_GONE, EV_STATUS, EV_SUMMARY,
                             EV_MARKS, EV_CONFIG, EV_USAGE, EV_QUEUE, EV_ITEM, EV_APPEND, EV_TRUNCATE, EV_TOAST, EV_HELLO,
                             EV_LINK, EV_NOTIFIER, EV_ATTACHED, EV_RES };

static void sent(yc_msg *m) { yc_msg_free(m); }

static void check(const char *key) {
    size_t n = 0;
    char *j = ycc_view_build(key, &n);
    yyjson_doc *d = yyjson_read(j, n, 0);
    if (!d || !yyjson_is_obj(yyjson_doc_get_root(d))) abort();
    yyjson_doc_free(d);
    free(j);
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (!n) return 0;
    if (d[0] & 1) {
        ycc_op op;
        if (!ycc_cmd_parse((const char *)d + 1, n - 1, &op)) {
            if (op.kind == YCC_OP_CORE && (!op.msg || op.msg->kind <= 0)) abort();
            ycc_op_free(&op);
        }
        return 0;
    }
    P = d; N = n; AT = 1;
    ui_res_test_reset();
    ui_res_hooks(sent);
    cmodel_reset();
    cmodel_res_kinds();
    for (int round = 0; AT < N && round < 64; round++) {
        yc_msg *m = yc_msg_new(KINDS[byte() % (sizeof KINDS / sizeof KINDS[0])]);
        m->project = small(); m->thread = small(); m->seq = (int)small();
        m->i1 = (int)(int8_t)byte(); m->i2 = (int)(int8_t)byte(); m->i3 = (int)(int8_t)byte();
        m->ver = byte(); m->base = (uint64_t)byte() << (byte() % 56);
        m->s1 = str(); m->s2 = str(); m->s3 = str(); m->s4 = str();
        if (m->kind == EV_RES) {   /* an index or a page for a thread the views use */
            m->i1 = byte() & 1 ? RK_ITEMS : RK_PAGE;
            m->i2 = (int)(byte() % 2);
            m->i3 = RES_SNAP + (int)(byte() % 5);
            char *b = str();
            m->blob = b; m->nblob = b ? strlen(b) : 0;
            free(m->s1); m->s1 = NULL;
            ui_res_frame_begin();
            cmodel_use_thread(m->thread, YC_PRIO_VISIBLE);
            cmodel_use_page(m->thread, m->i2, YC_PRIO_VISIBLE);
            ui_res_frame_end(round);
            ui_res_apply(m);
        } else cmodel_apply(m);
        yc_msg_free(m);
        ui_res_frame_begin();
        for (int64_t t = 0; t < 8; t++) { cmodel_use_item(t, (int)(byte() % 8), YC_PRIO_VISIBLE); }
        ui_res_frame_end(round + 0.5);
        if (byte() % 4 == 0) cmodel_trim();
    }
    if (cmodel_project_count() > YCC_PROJECTS || cmodel_thread_count() > YCC_THREADS || cmodel_app()->ntoasts > YCC_TOASTS) abort();
    check("app"); check("projects"); check("agents");
    char key[64];
    for (int i = 0; i < 8; i++) {
        snprintf(key, sizeof key, "threads:%d", i); check(key);
        snprintf(key, sizeof key, "thread:%d", i); check(key);
        snprintf(key, sizeof key, "page:%d:0", i); check(key);
        for (int s = 0; s < 8; s++) { snprintf(key, sizeof key, "item:%d:%d", i, s); check(key); }
    }
    cmodel_dirty_clear();
    cmodel_reset();
    ui_res_test_reset();
    return 0;
}
