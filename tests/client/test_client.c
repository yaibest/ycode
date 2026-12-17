/* The phone apps' library without a host (plan 17): routes and pairing links (proto/envroute.c), commands
 * (client/cmds.c), the catalog (client/store.c), the read model and its views (client/model.c, views.c) fed events as
 * a core sends them. tests/run.sh runs it beside ycode_unit. */
#include "client/cmds.h"
#include "client/model.h"
#include "client/res.h"
#include "client/store.h"
#include "client/term.h"
#include "client/views.h"
#include "base/util.h"
#include "proto/envroute.h"
#include "proto/items.h"
#include "proto/msg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include <yyjson.h>

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void test_routes(void) {
    char host[64], pid[17], code[32];
    int port = 0;
    uint8_t psk[32];
    unsigned long long number = 0;
    const char *key = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    char r[200];
    yc_snprintf(r, sizeof r, "direct:127.0.0.1:47555:%s", key);
    CHECK(yc_route_direct(r, host, sizeof host, &port, psk) && !strcmp(host, "127.0.0.1") && port == 47555 && psk[1] == 0x11 && psk[31] == 0xff);
    yc_snprintf(r, sizeof r, "direct:::1:80:%s", key);   /* IPv6, read from the right */
    CHECK(yc_route_direct(r, host, sizeof host, &port, psk) && !strcmp(host, "::1") && port == 80);
    yc_snprintf(r, sizeof r, "direct:h:0:%s", key);
    CHECK(!yc_route_direct(r, host, sizeof host, &port, psk));
    yc_snprintf(r, sizeof r, "direct:h:70000:%s", key);
    CHECK(!yc_route_direct(r, host, sizeof host, &port, psk));
    yc_snprintf(r, sizeof r, "direct:h:1x:%s", key);
    CHECK(!yc_route_direct(r, host, sizeof host, &port, psk));
    CHECK(!yc_route_direct("direct:h:80:abc", host, sizeof host, &port, psk));
    CHECK(!yc_route_direct("ssh:h", host, sizeof host, &port, psk));
    yc_snprintf(r, sizeof r, "direct:%0200d:80:%s", 1, key);   /* a host longer than the room for it */
    CHECK(!yc_route_direct(r, host, sizeof host, &port, psk));
    CHECK(yc_route_npf("npf:0123456789abcdef:42", pid, &number) && !strcmp(pid, "0123456789abcdef") && number == 42);
    CHECK(!yc_route_npf("npf:0123456789abcdef:0", pid, &number));
    CHECK(!yc_route_npf("npf:0123456789ABCDEF:4", pid, &number));
    CHECK(!yc_route_npf("npf:0123456789abcdef:99999999999999999999999", pid, &number));
    CHECK(yc_pair_link("ycode://pair/0123456789abcdef/7/AB12-CD34-EF56", pid, &number, code) && number == 7 && !strcmp(code, "AB12-CD34-EF56"));
    CHECK(yc_pair_link("ycode://pair/0123456789abcdef/7/AB12?x=1", pid, &number, code) && !strcmp(code, "AB12"));
    CHECK(!yc_pair_link("ycode://pair/0123456789abcdef/7/AB 12", pid, &number, code));
    CHECK(!yc_pair_link("ycode://pair/0123456789abcdef/0/AB12", pid, &number, code));
    CHECK(!yc_pair_link("ycode://pair/0123456789abcdef/7/", pid, &number, code));
    CHECK(!yc_pair_link("ycode://pair/0123/7/AB", pid, &number, code));
    CHECK(!yc_pair_link("ycode://pair/0123456789abcdef/7/0123456789012345678901234567890123", pid, &number, code));
}

static const char *parse(const char *json, ycc_op *op) { return ycc_cmd_parse(json, strlen(json), op); }

static void test_cmds(void) {
    ycc_op op;
    CHECK(!parse("{\"op\":\"prompt\",\"thread\":5,\"text\":\"hi\",\"files\":[\"/a\",\"/b\"]}", &op) && op.kind == YCC_OP_CORE
          && op.msg->kind == CMD_PROMPT && op.msg->thread == 5 && !strcmp(op.msg->s1, "hi") && !strcmp(op.msg->s2, "[\"/a\",\"/b\"]"));
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"prompt\",\"thread\":5,\"text\":\"hi\",\"files\":[1]}", &op) && !op.msg);
    CHECK(parse("{\"op\":\"prompt\",\"thread\":0,\"text\":\"hi\"}", &op));
    CHECK(parse("{\"op\":\"prompt\",\"thread\":5}", &op));
    CHECK(!parse("{\"op\":\"new_thread\",\"project\":2,\"agent\":\"mock\",\"text\":\"go\",\"options\":{\"model\":\"haiku\"},\"worktree\":true}", &op)
          && op.msg->kind == CMD_NEW_THREAD && op.msg->project == 2 && op.msg->i1 == 1 && !strcmp(op.msg->s2, "go") && strstr(op.msg->s4, "haiku"));
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"new_thread\",\"project\":2,\"agent\":\"mock\",\"options\":{\"x\":[1]}}", &op));
    CHECK(!parse("{\"op\":\"stop\",\"thread\":3}", &op) && op.msg->kind == CMD_CANCEL);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"force_stop\",\"thread\":3}", &op) && op.msg->kind == CMD_FORCE_STOP);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"permission\",\"thread\":3,\"seq\":9,\"option\":\"allow\"}", &op) && op.msg->seq == 9 && !strcmp(op.msg->s1, "allow"));
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"permission\",\"thread\":3,\"seq\":9,\"option\":null}", &op) && !op.msg->s1);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"permission\",\"thread\":3,\"seq\":9,\"option\":4}", &op));
    CHECK(!parse("{\"op\":\"mark\",\"thread\":3,\"what\":\"archive\",\"value\":1}", &op) && op.msg->i1 == YC_MARK_ARCHIVE && op.msg->seq == 1);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"mark\",\"thread\":3,\"what\":\"hide\",\"value\":1}", &op));
    CHECK(!parse("{\"op\":\"queue\",\"thread\":3,\"action\":\"resume\"}", &op) && op.msg->i1 == YC_QUEUE_RESUME);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"queue\",\"thread\":3,\"action\":\"edit\",\"id\":2}", &op));
    CHECK(!parse("{\"op\":\"env_add_direct\",\"host\":\"10.0.2.2\",\"port\":47555,\"key\":\"00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\"}", &op)
          && op.kind == YCC_OP_ENV_ADD && !strncmp(op.a, "direct:10.0.2.2:47555:", 22));
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"env_add_direct\",\"host\":\"a b\",\"port\":1,\"key\":\"00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\"}", &op));
    CHECK(!parse("{\"op\":\"env_rename\",\"id\":\"ab\",\"name\":\"Mac\"}", &op) && op.kind == YCC_OP_ENV_RENAME && !strcmp(op.b, "Mac"));
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"env_rename\",\"id\":\"ab\"}", &op));
    CHECK(!parse("{\"op\":\"env_disconnect\"}", &op) && op.kind == YCC_OP_ENV_DISCONNECT);
    CHECK(!strcmp(parse("{\"op\":\"nope\"}", &op), "ycc-cmd-unknown"));
    CHECK(parse("[1,2]", &op) && parse("not json", &op) && parse("{\"op\":\"prompt\",\"thread\":5,\"text\":\"a\\u0000b\"}", &op));
}

static void test_store(const char *dir) {
    CHECK(ycc_store_open(dir));
    CHECK(ycc_store_count() == 0 && !*ycc_store_current());
    char id[YCC_ENV_ID], id2[YCC_ENV_ID];
    const char *route = "direct:127.0.0.1:1:00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    CHECK(!ycc_store_add("Mac", route, NULL, id) && ycc_store_count() == 1);
    CHECK(!ycc_store_add(NULL, route, NULL, id2) && !strcmp(id, id2) && ycc_store_count() == 1);   /* the same route: that one */
    CHECK(!strcmp(ycc_store_add("x", "ssh:host", NULL, id2), "ycc-env-route-bad"));
    CHECK(!strcmp(ycc_store_add("x", "npf:0123456789abcdef:5", NULL, id2), "ycc-env-platform-unknown"));
    ycc_store_set_current(id);
    CHECK(ycc_store_seen(id, "m1", 100) && ycc_store_seen(id, "m1", 101) && !ycc_store_seen(id, "m2", 102));
    CHECK(!ycc_store_rename(id, "MacBook"));
    ycc_store_close();
    CHECK(ycc_store_open(dir));   /* read back */
    const ycc_env *e = ycc_store_find(id);
    CHECK(e && !strcmp(e->name, "MacBook") && !strcmp(e->machine, "m1") && e->last_at == 101 && !strcmp(ycc_store_current(), id));
    char npf[512];
    ycc_store_npf_dir(id, npf, sizeof npf);
    CHECK(strstr(npf, id) && strstr(npf, "/env/"));
    CHECK(!ycc_store_remove(id) && ycc_store_count() == 0 && !*ycc_store_current());
    CHECK(!strcmp(ycc_store_remove(id), "ycc-env-unknown"));
    CHECK(!strcmp(ycc_store_add_platform("{}", id2), "ycc-platform-bad"));
    ycc_store_close();
}

static yc_msg *ev(int kind) { yc_msg *m = yc_msg_new(kind); return m; }
static void apply(yc_msg *m) { cmodel_apply(m); yc_msg_free(m); }

static yyjson_doc *view(const char *key) {
    size_t n = 0;
    char *j = ycc_view_build(key, &n);
    yyjson_doc *d = yyjson_read(j, n, 0);
    free(j);
    return d;
}

static void sent(yc_msg *m) { yc_msg_free(m); }

static void test_model(void) {
    ui_res_test_reset();
    ui_res_hooks(sent);
    cmodel_reset();
    cmodel_res_kinds();
    cmodel_dirty_clear();
    yc_msg *m = ev(EV_PROJECT);
    m->project = 1; m->s1 = yc_strdup("demo"); m->s2 = yc_strdup("/p/demo"); m->i1 = 7;
    apply(m);
    CHECK(cmodel_is_dirty("projects") && !cmodel_is_dirty("threads:1"));
    for (int i = 1; i <= 3; i++) {
        m = ev(EV_THREAD);
        m->thread = 10 + i; m->project = 1; m->s1 = yc_printf("t%d", i); m->s2 = yc_strdup("mock"); m->i2 = 1000 + i; m->i3 = 7;
        apply(m);
    }
    m = ev(EV_THREAD);   /* a sub-agent's own conversation: not listed */
    m->thread = 20; m->project = 1; m->s1 = yc_strdup("sub"); m->ver = 11;
    apply(m);
    CHECK(cmodel_is_dirty("threads:1") && cmodel_is_dirty("thread:12"));
    m = ev(EV_SUMMARY);
    m->thread = 12; m->i1 = 1; m->seq = 4; m->s1 = yc_strdup("Run ls"); m->s2 = yc_strdup("[{\"id\":\"allow\",\"name\":\"Allow\"}]");
    apply(m);
    yyjson_doc *d = view("threads:1");
    yyjson_val *ts = yyjson_obj_get(yyjson_doc_get_root(d), "threads");
    CHECK(yyjson_arr_size(ts) == 3);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(ts, 0), "title")), "t3"));   /* the latest first */
    yyjson_val *t2 = yyjson_arr_get(ts, 1);
    CHECK(yyjson_get_int(yyjson_obj_get(yyjson_obj_get(t2, "ask"), "seq")) == 4);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(yyjson_obj_get(t2, "ask"), "options"), 0), "id")), "allow"));
    yyjson_doc_free(d);
    /* the index of thread 12 (as res would hand it in), then an item streamed into it */
    yc_buf idx = { 0 };
    yc_index_entry e1 = { .seq = 1, .kind = IT_USER, .ver = 1, .text_len = 2 }, e2 = { .seq = 2, .kind = IT_TEXT, .ver = 2 };
    yc_index_put(&idx, &e1);
    yc_index_put(&idx, &e2);
    yc_msg *r = ev(EV_RES);
    r->i1 = RK_ITEMS; r->thread = 12; r->i3 = RES_SNAP; r->ver = 2; r->blob = idx.p; r->nblob = idx.len;
    idx.p = NULL;
    cmodel_use_thread(12, YC_PRIO_VISIBLE);   /* (subscribed, as a used view would) */
    ui_res_frame_end(0);
    ui_res_apply(r);
    yc_msg_free(r);
    cmodel_dirty_clear();
    CHECK(cmodel_thread(12)->indexed && cmodel_thread(12)->nitems == 2);
    m = ev(EV_ITEM);
    m->thread = 12; m->seq = 3; m->i1 = IT_TEXT; m->s1 = yc_strdup("Hel"); m->ver = 3;
    apply(m);
    CHECK(cmodel_is_dirty("item:12:3") && cmodel_is_dirty("page:12:0") && cmodel_is_dirty("thread:12"));
    cmodel_dirty_clear();
    m = ev(EV_APPEND);
    m->thread = 12; m->seq = 3; m->s1 = yc_strdup("lo"); m->ver = 4;
    apply(m);
    CHECK(cmodel_is_dirty("item:12:3") && !cmodel_is_dirty("page:12:0") && !cmodel_is_dirty("threads:1"));   /* a token: only its item */
    d = view("item:12:3");
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "text")), "Hello"));
    yyjson_doc_free(d);
    d = view("page:12:0");
    CHECK(yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "entries")) == 3);
    yyjson_doc_free(d);
    d = view("thread:12");
    CHECK(yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "count")) == 3 && yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "last_seq")) == 3);
    yyjson_doc_free(d);
    /* not used since the last trim: the content goes, the entry stays */
    cmodel_trim();
    cmodel_trim();
    CHECK(!cmodel_item(cmodel_thread(12), 3)->loaded && cmodel_item(cmodel_thread(12), 3)->text_len == 5);
    /* an item one past a page: page 1, not page 0 */
    m = ev(EV_TRUNCATE);
    m->thread = 12; m->seq = 2; m->ver = 5;
    apply(m);
    CHECK(cmodel_thread(12)->nitems == 1);
    m = ev(EV_THREAD_GONE);
    m->thread = 11;
    apply(m);
    CHECK(!cmodel_thread(11) && cmodel_thread_count() == 3);
    for (int i = 0; i < YCC_TOASTS + 3; i++) { m = ev(EV_TOAST); m->s1 = yc_printf("core-x-%d", i); apply(m); }
    d = view("app");
    yyjson_val *toasts = yyjson_obj_get(yyjson_doc_get_root(d), "toasts");
    CHECK(yyjson_arr_size(toasts) == YCC_TOASTS && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(toasts, 0), "text")), "core-x-3"));
    yyjson_doc_free(d);
    m = ev(EV_TOAST);   /* a program's words that are not UTF-8: the document still is (U+FFFD for each stray byte) */
    m->s1 = yc_strdup("bad \xff\xc3 end \xed\xa0\x80");
    apply(m);
    d = view("app");
    toasts = d ? yyjson_obj_get(yyjson_doc_get_root(d), "toasts") : NULL;
    const char *bad = yyjson_get_str(yyjson_obj_get(yyjson_arr_get(toasts, yyjson_arr_size(toasts) - 1), "text"));
    CHECK(d && bad && !strncmp(bad, "bad \xef\xbf\xbd\xef\xbf\xbd end ", 11));
    yyjson_doc_free(d);
    d = view("nope:1");
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "error")), "ycc-view-unknown"));
    yyjson_doc_free(d);
    /* past YCC_DIRTY keys: everything dirty, never a key missed */
    cmodel_dirty_clear();
    for (int i = 0; i < YCC_DIRTY + 1; i++) { char k[32]; yc_snprintf(k, sizeof k, "item:1:%d", i); cmodel_dirty(k); }
    CHECK(cmodel_is_dirty("projects"));
    cmodel_reset();
    ui_res_test_reset();
}


static void test_term(void) {
    ycc_term_reset();
    uint64_t holds = 9;
    int g = ycc_term_open_slot(5, 0, &holds);
    CHECK(g > 0 && holds == 0);
    CHECK(ycc_term_open_slot(5, 0, &holds) == g);   /* open already: the same one, attached again */
    CHECK(ycc_term_data(5, 0, g, 0, "hello ", 6) && ycc_term_data(5, 0, g, 3, "lo world", 8));   /* sent again from 3: not twice */
    CHECK(!ycc_term_data(5, 0, g + 1, 14, "x", 1));   /* another generation's: not ours */
    char buf[64];
    uint64_t from = 0, ack = 0;
    bool exited = true;
    int status = -1, gen = 0;
    size_t n = ycc_term_take(5, 0, buf, sizeof buf, &from, &exited, &status, &ack, &gen);
    CHECK(n == 11 && !memcmp(buf, "hello world", 11) && from == 11 && !exited && gen == g);
    CHECK(ycc_term_take(5, 0, buf, sizeof buf, &from, &exited, &status, &ack, &gen) == 0);
    CHECK(ycc_term_data(5, 0, g, 20, "abc", 3));   /* a gap (11..20 lost): skipped, counted */
    ycc_term_info ti;
    CHECK(ycc_term_info_of(5, 0, &ti) && ti.received == 23 && ti.buffered == 3 && ti.dropped == 9);
    n = ycc_term_take(5, 0, buf, 2, &from, &exited, &status, &ack, &gen);   /* in pieces */
    CHECK(n == 2 && !memcmp(buf, "ab", 2));
    n = ycc_term_take(5, 0, buf, sizeof buf, &from, &exited, &status, &ack, &gen);
    CHECK(n == 1 && buf[0] == 'c');
    /* more than a credit unread: the oldest go, the rest is the latest, in order */
    char *big = malloc(YCC_TERM_KEEP + 100);
    for (size_t i = 0; i < YCC_TERM_KEEP + 100; i++) big[i] = (char)('a' + i % 26);
    CHECK(ycc_term_data(5, 0, g, 23, big, YCC_TERM_KEEP + 100));
    CHECK(ycc_term_info_of(5, 0, &ti) && ti.buffered == YCC_TERM_KEEP && ti.dropped == 109);
    n = ycc_term_take(5, 0, buf, 4, &from, &exited, &status, &ack, &gen);
    CHECK(n == 4 && !memcmp(buf, big + 100, 4));
    uint64_t last_ack = 0;
    char chunk[4096];
    while ((n = ycc_term_take(5, 0, chunk, sizeof chunk, &from, &exited, &status, &ack, &gen))) if (ack) last_ack = ack;
    CHECK(last_ack == 23 + YCC_TERM_KEEP + 100 && from == last_ack);   /* read to the end: acked to the end */
    free(big);
    ycc_term_exit(5, 0, g, 3, NULL);
    CHECK(ycc_term_info_of(5, 0, &ti) && ti.exited && ti.status == 3);
    uint64_t h2 = 0;
    int g2 = ycc_term_open_slot(5, 0, &h2);   /* ended: opened again is a new one */
    CHECK(g2 > g && h2 == 0);
    for (int i = 1; i < YCC_TERMS_MAX; i++) ycc_term_open_slot(100 + i, 0, &h2);
    CHECK(ycc_term_open_slot(999, 0, &h2) == -1 && ycc_term_open_slot(5, 9, &h2) == -1);   /* full; idx past YC_TERMS */
    ycc_term_close_slot(5, 0);
    CHECK(!ycc_term_info_of(5, 0, &ti));
    ycc_term_reset();
}

/* a resource as the core would send it, to a key the views use */
static void feed(int kind, int64_t id, int n, const char *path, const char *blob, size_t len) {
    yc_rkey k = { kind, id, n, path };
    ui_res_frame_begin();
    ui_res_use(k, YC_PRIO_VISIBLE);
    ui_res_frame_end(0);
    yc_msg *r = yc_msg_new(EV_RES);
    r->i1 = kind; r->thread = id; r->i2 = n; r->s1 = yc_strdup(path); r->i3 = RES_SNAP; r->ver = 7;
    r->blob = malloc(len + 1);
    memcpy(r->blob, blob, len);
    r->blob[len] = 0;
    r->nblob = len;
    ui_res_apply(r);
    yc_msg_free(r);
}

static void test_res_views(void) {
    ui_res_test_reset();
    ui_res_hooks(sent);
    cmodel_reset();
    yyjson_doc *d = view("dir:3:src");
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "state")), "loading"));   /* nothing yet: said so */
    yyjson_doc_free(d);
    const char dir[] = "d\tclient\nf\tREADME.md\nF\tbuild.log\nb\tgone\nx\tnot a kind\nshort\n";
    feed(RK_DIR, 3, 0, "src", dir, sizeof dir - 1);
    d = view("dir:3:src");
    yyjson_val *o = yyjson_doc_get_root(d), *en = yyjson_obj_get(o, "entries");
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(o, "state")), "ready") && yyjson_arr_size(en) == 4);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(en, 2), "kind")), "file") && yyjson_get_bool(yyjson_obj_get(yyjson_arr_get(en, 2), "ignored")));
    yyjson_doc_free(d);
    const char file[] = "0\t40\t1\t2\nint main(void) {\n    return 0; // done \xf0\x9f\x98\x80 x\n}\n";
    feed(RK_FILE, 3, 0, "src/main.c", file, sizeof file - 1);
    d = view("file:3:src/main.c");
    o = yyjson_doc_get_root(d);
    yyjson_val *ls = yyjson_obj_get(o, "lines");
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(o, "kind")), "text") && yyjson_arr_size(ls) == 3);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(ls, 0), "t")), "int main(void) {"));
    yyjson_val *k0 = yyjson_obj_get(yyjson_arr_get(ls, 0), "k");
    CHECK(yyjson_arr_size(k0) >= 3 && yyjson_get_uint(yyjson_arr_get(k0, 0)) == 0 && yyjson_get_uint(yyjson_arr_get(k0, 1)) == 3);   /* "int" */
    yyjson_val *k1 = yyjson_obj_get(yyjson_arr_get(ls, 1), "k");   /* the comment ends after the emoji: 2 UTF-16 units for it */
    size_t nk = yyjson_arr_size(k1);
    CHECK(nk >= 3 && yyjson_get_uint(yyjson_arr_get(k1, nk - 2)) == 4 + 6 + 1 + 1 + 1 + 1 + 8 + 2 + 2);
    yyjson_doc_free(d);
    const char ch[] = "M\t3\t1\t0\tsrc/a.c\n?\t2\t0\t1\tnew file.txt\nbroken line\n";
    feed(RK_CHANGES, 12, 2, NULL, ch, sizeof ch - 1);
    d = view("changes:12:2");
    yyjson_val *fs = yyjson_obj_get(yyjson_doc_get_root(d), "files");
    CHECK(yyjson_arr_size(fs) == 2 && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(fs, 1), "path")), "new file.txt"));
    CHECK(yyjson_get_bool(yyjson_obj_get(yyjson_arr_get(fs, 1), "staged")) && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(fs, 0), "added")) == 3);
    yyjson_doc_free(d);
    const char df[] = "6\t8\t-1\na\nb\nc\n\0a\nB\nc\nd\n\0";
    feed(RK_DIFFFILE, 12, 2, "src/a.c", df, sizeof df - 1);
    d = view("diff:12:2:src/a.c");
    yyjson_val *hs = yyjson_obj_get(yyjson_doc_get_root(d), "hunks");
    CHECK(yyjson_arr_size(hs) >= 1);
    yyjson_val *hl = yyjson_obj_get(yyjson_arr_get(hs, 0), "lines");
    int plus = 0, minus = 0;
    size_t i, max;
    yyjson_val *x;
    yyjson_arr_foreach(hl, i, max, x) { const char *t = yyjson_get_str(yyjson_obj_get(x, "t")); plus += *t == '+'; minus += *t == '-'; }
    CHECK(plus == 2 && minus == 1);
    yyjson_doc_free(d);
    const char bad[] = "900\t900\t-1\nshort";   /* lengths past what came: nothing, no read past it */
    feed(RK_DIFFFILE, 12, 2, "src/b.c", bad, sizeof bad - 1);
    d = view("diff:12:2:src/b.c");
    CHECK(d && yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "hunks")) == 0);
    yyjson_doc_free(d);
    const char idx[] = "src/client/api.c\nsrc/ui/main.c\nREADME.md\ndocs/api.md\n";
    feed(RK_FILEINDEX, 3, 0, NULL, idx, sizeof idx - 1);
    d = view("files:3:api");
    fs = yyjson_obj_get(yyjson_doc_get_root(d), "files");
    CHECK(yyjson_arr_size(fs) == 2);
    yyjson_doc_free(d);
    d = view("files:3:");
    CHECK(yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "files")) == 4);   /* no query: the first ones */
    yyjson_doc_free(d);
    const char br[] = "/Users/x\nProjects\nsrc\n.\n.config\nm\t3\n";
    feed(RK_BROWSE, 0, 0, "", br, sizeof br - 1);
    d = view("browse:");
    o = yyjson_doc_get_root(d);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(o, "dir")), "/Users/x") && yyjson_arr_size(yyjson_obj_get(o, "folders")) == 2 &&
          yyjson_arr_size(yyjson_obj_get(o, "hidden")) == 1 && yyjson_get_int(yyjson_obj_get(o, "more")) == 3);
    yyjson_doc_free(d);
    ui_res_test_reset();
}

static void test_highlight(void) {
    size_t n = 0;
    char *j = ycc_highlight_json("c", "int x = 1; /* a */\nreturn x;\n", 28, &n);
    yyjson_doc *d = yyjson_read(j, n, 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(o, "language")), "C") && yyjson_arr_size(yyjson_obj_get(o, "lines")) == 2);
    CHECK(yyjson_arr_size(yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(o, "lines"), 0), "k")) >= 6);   /* int, 1, the comment */
    yyjson_doc_free(d);
    free(j);
    j = ycc_highlight_json("py", "def f():\n    pass\n", 18, &n);   /* the fence's word as an extension */
    d = yyjson_read(j, n, 0);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "language")), "Python"));
    yyjson_doc_free(d);
    free(j);
    j = ycc_highlight_json("no-such-language", "x", 1, &n);
    d = yyjson_read(j, n, 0);
    CHECK(d && yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "lines")) == 1);
    yyjson_doc_free(d);
    free(j);
    j = ycc_highlight_json(NULL, NULL, 0, &n);
    CHECK(j && n > 0);
    free(j);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    char dir[512];
    const char *tmp = getenv("TMPDIR");
    yc_snprintf(dir, sizeof dir, "%s/ycode-client-unit-%d", tmp && *tmp ? tmp : "/tmp", (int)uv_os_getpid());
    test_routes();
    test_cmds();
    test_store(dir);
    test_model();
    test_term();
    test_res_views();
    test_highlight();
    char rm[600];
    yc_snprintf(rm, sizeof rm, "rm -rf '%s'", dir);
    if (system(rm)) {}
    printf("client unit: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
