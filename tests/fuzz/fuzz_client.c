/* The phone apps' library on its own thread's side (plan 17): a command as any bytes (client/cmds.c), and events as
 * a core might send them -- any kinds, ids, strings, indexes and pages -- applied to the read model (client/model.c)
 * and every view written out (client/views.c). Nothing may read past what it was given; every document must be JSON;
 * the model's bounds hold. The input: a first byte picks the command half or the events half. */
#include "client/cmds.h"
#include "client/desk.h"
#include "client/model.h"
#include "client/res.h"
#include "client/term.h"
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
                             EV_LINK, EV_NOTIFIER, EV_ATTACHED, EV_RES, EV_TERM_DATA, EV_TERM_EXIT, EV_BOT, EV_BOT_GONE, EV_SPACES, EV_GROUP, EV_DESK };
/* the resources a view is made of (views.c res_key), each with the path its view key names */
static const struct { int kind, n; const char *path; } RES[] = { { RK_ITEMS, 0, NULL }, { RK_PAGE, 0, NULL }, { RK_PAGE, 1, NULL },
    { RK_DIR, 0, "" }, { RK_FILE, 0, "a.c" }, { RK_CHANGES, 1, NULL }, { RK_CHANGES, 0, NULL }, { RK_DIFFFILE, 1, "a.c" },
    { RK_DIFFFILE, 0, "a.c" }, { RK_FILEINDEX, 0, NULL }, { RK_BROWSE, 0, "" }, { RK_AGENTOPTS, 0, "mock" }, { RK_AGENTOPTS, 0, "pick:" }, { RK_AGENTOPTS, 1, "mock" }, { RK_BOT_HOME, 0, NULL },
    { RK_TURNFOLDERS, 0, NULL }, { RK_CHANGES, YC_TURN_FOLDER, NULL }, { RK_DIFFFILE, YC_TURN_FOLDER, "a.c" }, { RK_DESK, 0, NULL } };

static void sent(yc_msg *m) { yc_msg_free(m); }

static void check(const char *key) {
    size_t n = 0;
    char *j = ycc_view_build(key, &n);
    yyjson_doc *d = yyjson_read(j, n, 0);
    if (!d || !yyjson_is_obj(yyjson_doc_get_root(d))) abort();
    const char *err = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "error"));
    if (err && !strcmp(err, "ycc-view-unwritable")) { fprintf(stderr, "unwritable %s: %s\n", key, j); abort(); }   /* (the fallback is for a release; here it is a string not made UTF-8) */
    yyjson_doc_free(d);
    free(j);
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (!n) return 0;
    if ((d[0] & 3) == 2 && n > 1) {   /* a code block colored: any bytes, a language from the next byte */
        static const char *langs[] = { "c", "python", "ts", "sh", "md", "json", "rust", "html", "no-such", "" };
        size_t len = 0;
        char *j = ycc_highlight_json(langs[d[1] % 10], (const char *)d + 2, n - 2, &len);
        yyjson_doc *doc = yyjson_read(j, len, 0);
        if (!doc) abort();
        yyjson_doc_free(doc);
        free(j);
        return 0;
    }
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
        if (m->kind == EV_RES) {   /* a resource a view uses: an index, a page, a folder, a file, changes, a diff ... */
            int r = (int)(byte() % (sizeof RES / sizeof RES[0]));
            m->i1 = RES[r].kind;
            m->i2 = RES[r].n;
            m->i3 = RES_SNAP + (int)(byte() % 5);
            char *b = str();
            m->blob = b; m->nblob = b ? strlen(b) : 0;
            if (b && m->nblob && byte() % 3 == 0) { size_t cut = byte() % (m->nblob + 1); for (size_t q = 0; q < cut; q++) if (b[q] == '|') b[q] = 0; }   /* (NULs inside: a diff's three texts) */
            free(m->s1); m->s1 = yb_strdup(RES[r].path);
            if (m->i1 == RK_AGENTOPTS && RES[r].n) m->i2 = 0;   /* (a thread's options: the thread's id, no n) */
            else if (m->i1 == RK_AGENTOPTS || m->i1 == RK_BROWSE || m->i1 == RK_DESK) m->thread = 0;
            ui_res_frame_begin();
            cmodel_use_thread(m->thread, YC_PRIO_VISIBLE);
            cmodel_use_page(m->thread, m->i2, YC_PRIO_VISIBLE);
            ui_res_use((yc_rkey){ m->i1, m->thread, m->i2, m->s1 }, YC_PRIO_VISIBLE);
            ui_res_frame_end(round);
            ui_res_apply(m);
        } else if (m->kind == EV_DESK) {   /* a grant's answer: any text as the give, any route */
            static int asked;
            ycc_desk_ask(++asked, m->i2 & 1);
            double due;
            yc_msg *q = ycc_desk_step(true, "x", yb_now(), &due);
            if (q) m->seq = q->seq;
            yc_msg_free(q);
            m->i1 = 1;
            ycc_desk_event(m, m->i2 & 2 ? "direct:h:80:00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff" : m->s2, m->s3);
            size_t gn = 0;
            char *g = ycc_desk_take_give(asked, &gn);
            if (g) {
                yyjson_doc *gd = yyjson_read(g, gn, 0);
                if (!gd || !yyjson_is_str(yyjson_obj_get(yyjson_doc_get_root(gd), "give"))) abort();
                yyjson_doc_free(gd);
                free(g);
            }
        } else if (m->kind == EV_TERM_DATA || m->kind == EV_TERM_EXIT) {   /* a terminal's bytes: any offsets */
            uint64_t holds;
            int gen = ycc_term_open_slot(m->thread, m->i3 & 7, 0, &holds);
            m->ver = (uint64_t)byte() << (byte() % 24);
            if (m->kind == EV_TERM_DATA && m->s1) ycc_term_data(m->thread, m->i3 & 7, gen + (byte() % 4 == 0), m->ver, m->s1, strlen(m->s1));
            else ycc_term_exit(m->thread, m->i3 & 7, gen, m->i1, m->s1, m->i2 == 1);
            if (m->s1) (void)ycc_term_looks_reply(m->s1, strlen(m->s1));   /* (the app's bytes in another life: any) */
            char buf[512];
            uint64_t from, ack;
            bool ex;
            int st, g;
            if (byte() % 2) ycc_term_take(m->thread, m->i3 & 7, buf, sizeof buf, &from, &ex, &st, &ack, &g);
        } else {
            if (m->kind == EV_SUMMARY && byte() % 2) {   /* its blob: background tasks, those ended ("!"), sub-agents ("@") */
                static const char *const heads[] = { "", "!", "@" };
                char *b = str();
                if (b) {
                    char *withhead = yb_printf("%s%s", heads[byte() % 3], b);
                    for (char *q = withhead; *q; q++) if (*q == '|') *q = byte() % 2 ? '\t' : '\n';   /* (fields and lines) */
                    free(b);
                    m->blob = withhead;
                    m->nblob = strlen(withhead);
                }
            }
            if (m->kind == EV_BOT) { m->i3 = 4 | (int)byte() << 8; m->seq = (int)byte() << 8 | (int)byte() << 16; }   /* (what waits for its owner) */
            cmodel_apply(m);
        }
        yc_msg_free(m);
        ui_res_frame_begin();
        for (int64_t t = 0; t < 8; t++) { cmodel_use_item(t, (int)(byte() % 8), YC_PRIO_VISIBLE); }
        ui_res_frame_end(round + 0.5);
        if (byte() % 4 == 0) cmodel_trim();
    }
    if (cmodel_project_count() > YCC_PROJECTS || cmodel_thread_count() > YCC_THREADS || cmodel_bot_count() > YCC_BOTS || cmodel_app()->ntoasts > YCC_TOASTS) abort();
    check("desk"); check("settings"); check("app"); check("projects"); check("agents"); check("agentopts:mock"); check("pick"); check("browse:"); check("inbox"); (void)ycc_view_use("bots"); check("bots"); check("marked:archived"); check("marked:later"); check("slash:1:cmds:mock"); check("slash:0:cmds:"); check("edit:1:a.c"); check("find:a b"); check("find:"); check("image:1:512:a.png"); check("image:1:0:a.png"); check("head:1:262144:big.log"); check("wtsum:1"); check("usage:range=day;group=model"); check("quota:claude-code");
    char key[64];
    for (int i = 0; i < 8; i++) {
        snprintf(key, sizeof key, "threads:%d", i); check(key);
        snprintf(key, sizeof key, "thread:%d", i); check(key);
        snprintf(key, sizeof key, "page:%d:0", i); check(key);
        snprintf(key, sizeof key, "rows:%d:0", i); check(key);
        snprintf(key, sizeof key, "bgout:%d:b1", i); check(key);
        snprintf(key, sizeof key, "bgcmd:%d:b1", i); check(key);
        snprintf(key, sizeof key, "tr:%d:1:zh-CN", i); check(key);
        for (int s = 0; s < 8; s++) { snprintf(key, sizeof key, "item:%d:%d", i, s); check(key); }
        const char *more[] = { "topts:%d:mock", "dir:%d:", "file:%d:a.c", "changes:%d:1", "wchanges:%d", "diff:%d:1:a.c", "diff:%d:1:b/a.c", "wdiff:%d:a.c", "files:%d:a", "files:%d:", "term:%d:0", "terms:%d" };
        for (size_t q = 0; q < sizeof more / sizeof more[0]; q++) { snprintf(key, sizeof key, more[q], i); check(key); }
    }
    cmodel_dirty_clear();
    cmodel_reset();
    ycc_term_reset();
    ui_res_test_reset();
    return 0;
}
