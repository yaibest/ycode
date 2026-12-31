/* The phone apps' library without a host (plan 17): routes and pairing links (proto/envroute.c), commands
 * (client/cmds.c), the catalog (client/store.c), the read model and its views (client/model.c, views.c) fed events as
 * a core sends them. tests/run.sh runs it beside ycode_unit. */
#include "client/cmds.h"
#include "client/desk.h"
#include "client/model.h"
#include "client/res.h"
#include "client/store.h"
#include "client/term.h"
#include "present/toolrow.h"
#include "client/viewcache.h"
#include "client/views.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/cronsay.h"
#include "proto/envroute.h"
#include "proto/items.h"
#include "proto/link.h"
#include "proto/route.h"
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
    yb_snprintf(r, sizeof r, "direct:127.0.0.1:47555:%s", key);
    CHECK(yc_route_direct(r, host, sizeof host, &port, psk) && !strcmp(host, "127.0.0.1") && port == 47555 && psk[1] == 0x11 && psk[31] == 0xff);
    yb_snprintf(r, sizeof r, "direct:::1:80:%s", key);   /* IPv6, read from the right */
    CHECK(yc_route_direct(r, host, sizeof host, &port, psk) && !strcmp(host, "::1") && port == 80);
    yb_snprintf(r, sizeof r, "direct:h:0:%s", key);
    CHECK(!yc_route_direct(r, host, sizeof host, &port, psk));
    yb_snprintf(r, sizeof r, "direct:h:70000:%s", key);
    CHECK(!yc_route_direct(r, host, sizeof host, &port, psk));
    yb_snprintf(r, sizeof r, "direct:h:1x:%s", key);
    CHECK(!yc_route_direct(r, host, sizeof host, &port, psk));
    CHECK(!yc_route_direct("direct:h:80:abc", host, sizeof host, &port, psk));
    CHECK(!yc_route_direct("ssh:h", host, sizeof host, &port, psk));
    /* a platform environment's kept offline direct key */
    char off[900], addrs[YC_OFFLINE_ADDRS][64];
    const char *k64 = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    yb_snprintf(off, sizeof off, "192.168.1.36,10.0.0.2|47391|%s", k64);
    CHECK(yc_route_offline(off, addrs, &port, psk) == 2 && !strcmp(addrs[0], "192.168.1.36") && !strcmp(addrs[1], "10.0.0.2") && port == 47391 && psk[1] == 0x11 && psk[31] == 0xff);
    yb_snprintf(off, sizeof off, "1,2,3,4,,5,6,7,8,9,10|80|%s", k64);   /* (more than are tried; an empty one) */
    CHECK(yc_route_offline(off, addrs, &port, psk) == YC_OFFLINE_ADDRS && !strcmp(addrs[7], "8"));
    yb_snprintf(off, sizeof off, "|80|%s", k64);
    CHECK(!yc_route_offline(off, addrs, &port, psk));
    yb_snprintf(off, sizeof off, "h|80:81|%s", k64);
    CHECK(!yc_route_offline(off, addrs, &port, psk));
    yb_snprintf(off, sizeof off, "h|70000|%s", k64);
    CHECK(!yc_route_offline(off, addrs, &port, psk) && !yc_route_offline("h|80|abc", addrs, &port, psk) && !yc_route_offline("", addrs, &port, psk) && !yc_route_offline(NULL, addrs, &port, psk));
    yb_snprintf(r, sizeof r, "direct:%0200d:80:%s", 1, key);   /* a host longer than the room for it */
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
    CHECK(!parse("{\"op\":\"reviewed\",\"thread\":3,\"turn\":2}", &op) && op.msg->kind == CMD_REVIEWED && op.msg->thread == 3 && op.msg->i1 == 2);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"revert\",\"thread\":3,\"turn\":1,\"keep\":true,\"fresh\":true}", &op) && op.msg->kind == CMD_REVERT
          && op.msg->i1 == 1 && op.msg->seq == 3);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"revert\",\"thread\":3}", &op));
    CHECK(!parse("{\"op\":\"save_file\",\"root\":2,\"path\":\"a.c\",\"text\":\"x\\ny\"}", &op) && op.msg->kind == CMD_SAVE_FILE
          && op.msg->thread == 2 && op.msg->i1 == 3 && !strcmp(op.msg->s2, "x\ny"));
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"save_file\",\"root\":2,\"path\":\"a.c\",\"text\":\"x\\u0000y\"}", &op));
    CHECK(!parse("{\"op\":\"worktree\",\"thread\":4,\"do\":\"apply\",\"all\":true}", &op) && op.msg->kind == CMD_WORKTREE
          && op.msg->i1 == YC_WT_APPLY && op.msg->seq == 1);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"worktree\",\"thread\":4,\"do\":\"nope\"}", &op));
    CHECK(!parse("{\"op\":\"network_changed\"}", &op) && op.kind == YCC_OP_NETWORK);
    CHECK(!parse("{\"op\":\"quota_refresh\"}", &op) && op.msg->kind == CMD_QUOTA && !strcmp(op.msg->s1, ""));
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"delete_thread\",\"thread\":4,\"worktree\":2}", &op) && op.msg->kind == CMD_DELETE_THREAD && op.msg->i1 == 2);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"save_file\",\"root\":2,\"path\":\"\",\"text\":\"x\"}", &op));
    CHECK(!parse("{\"op\":\"prompt\",\"thread\":5,\"text\":\"hi\",\"steer\":true}", &op) && op.msg->i1 == 1);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"set_agent\",\"thread\":5,\"agent\":\"codex-cli\"}", &op) && op.msg->kind == CMD_SET_AGENT && !strcmp(op.msg->s1, "codex-cli"));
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
    CHECK(ycc_store_seen(id, "m1", NULL, 100) && ycc_store_seen(id, "m1", NULL, 101) && !ycc_store_seen(id, "m2", NULL, 102));
    /* the computer's own name taken while the person has not named it here; theirs kept after */
    {
        char a[YCC_ENV_ID];
        CHECK(!ycc_store_add(NULL, "direct:10.0.0.9:47391:" "0000000000000000000000000000000000000000000000000000000000000000", NULL, a));
        CHECK(!ycc_store_find(a)->named && !strcmp(ycc_store_find(a)->name, "10.0.0.9"));
        CHECK(ycc_store_seen(a, "m9", "Studio", 200) && !strcmp(ycc_store_find(a)->name, "Studio"));
        CHECK(!ycc_store_rename(a, "Mine") && ycc_store_seen(a, "m9", "Studio 2", 201) && !strcmp(ycc_store_find(a)->name, "Mine"));
        CHECK(!ycc_store_remove(a));
    }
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
    /* a pairing link's platform fetched by the app (?a=): taken only when it is the link's */
    size_t cn = 0;
    char *config = yb_fs_read(YCODE_SOURCE_DIR "/tests/fuzz/corpus/platform/config.json", 1 << 16, &cn);
    CHECK(config);
    if (config) {
        CHECK(!strcmp(ycc_store_add_platform_as(config, "0123456789abcdef", id2), "ycc-pair-platform-mismatch") && !ycc_store_platform_count());
        char pid[17];
        CHECK(!ycc_store_add_platform(config, pid) && !ycc_store_forget_platform(pid));
        CHECK(!ycc_store_add_platform_as(config, pid, id2) && !strcmp(id2, pid) && ycc_store_platform(pid));
        CHECK(!ycc_store_forget_platform(pid));
        free(config);
    }
    /* the computer's link with its platform's address after it still reads */
    {
        char p[17], code[32];
        unsigned long long num = 0;
        CHECK(yc_pair_link("ycode://pair/0123456789abcdef/42/ABCD-EFGH?a=plat.example.com", p, &num, code) && num == 42 && !strcmp(code, "ABCD-EFGH"));
    }
    ycc_store_close();
}

/* the app's Keychain stood in for: one name -> value */
static struct { char name[64], value[80]; int puts; } KC;
static bool kc_put(void *u, const char *name, const char *value) {
    (void)u; KC.puts++;
    if (!value) { if (!strcmp(KC.name, name)) KC.name[0] = KC.value[0] = 0; return true; }
    yb_snprintf(KC.name, sizeof KC.name, "%s", name); yb_snprintf(KC.value, sizeof KC.value, "%s", value);
    return true;
}
static bool kc_get(void *u, const char *name, char *out, size_t cap) {
    (void)u;
    if (strcmp(KC.name, name)) return false;
    yb_snprintf(out, cap, "%s", KC.value);
    return true;
}

/* the direct key kept in the stand-in Keychain, not in the file; back when read; gone when the computer is removed */
static void test_secrets(const char *dir) {
    char sub[600], file[700], id[YCC_ENV_ID];
    yb_snprintf(sub, sizeof sub, "%s/secrets", dir);
    const char *key = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    const char *route = "direct:127.0.0.1:1:00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    /* written before: the key in the file; moved at the next save */
    ycc_store_secrets(NULL, NULL, NULL);
    CHECK(ycc_store_open(sub) && !ycc_store_add("Mac", route, NULL, id));
    ycc_store_close();
    ycc_store_secrets(kc_put, kc_get, NULL);
    CHECK(ycc_store_open(sub) && ycc_store_find(id) && !strcmp(ycc_store_find(id)->route, route));
    CHECK(!ycc_store_rename(id, "Mac 2"));   /* (a save) */
    yb_snprintf(file, sizeof file, "%s/environments.json", sub);
    size_t n = 0;
    char *text = yb_fs_read(file, 1 << 20, &n);
    CHECK(text && !strstr(text, key) && strstr(text, YCC_SECRET_MARK) && !strcmp(KC.value, key));
    free(text);
    ycc_store_close();
    CHECK(ycc_store_open(sub) && ycc_store_find(id) && !strcmp(ycc_store_find(id)->route, route));
    CHECK(!ycc_store_remove(id) && !KC.name[0]);
    ycc_store_close();
    /* the key gone from the Keychain (a restore to another phone): the computer is not offered */
    CHECK(ycc_store_open(sub) && !ycc_store_add("Mac", route, NULL, id));
    ycc_store_close();
    KC.name[0] = 0;
    CHECK(ycc_store_open(sub) && ycc_store_count() == 0);
    ycc_store_close();
    ycc_store_secrets(NULL, NULL, NULL);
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
    m->project = 1; m->s1 = yb_strdup("demo"); m->s2 = yb_strdup("/p/demo"); m->i1 = 7;
    apply(m);
    CHECK(cmodel_is_dirty("projects") && !cmodel_is_dirty("threads:1"));
    {   /* its folder (a draft's "@" files are looked for there) */
        yyjson_doc *pd = view("projects");
        CHECK(yyjson_get_int(yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(pd), "projects"), 0), "root")) == 7);
        yyjson_doc_free(pd);
    }
    {   /* a project group and its members: one of the list, one off it; a broken line is none */
        m = ev(EV_PROJECT);
        m->project = 2; m->s1 = yb_strdup("Shop"); m->s2 = yb_strdup("/g/2"); m->i1 = 20; m->i3 = 1; m->seq = 1;
        apply(m);
        m = ev(EV_GROUP);
        m->project = 2; m->blob = yb_strdup("1\told name\nx\n9\tgone\n"); m->nblob = strlen(m->blob);
        apply(m);
        yyjson_doc *pd = view("projects");
        yyjson_val *ps = yyjson_obj_get(yyjson_doc_get_root(pd), "projects"), *g = NULL;
        for (size_t i = 0; i < yyjson_arr_size(ps); i++) if (yyjson_get_bool(yyjson_obj_get(yyjson_arr_get(ps, i), "group"))) g = yyjson_arr_get(ps, i);
        yyjson_val *ms = yyjson_obj_get(g, "members"), *a = yyjson_arr_get(ms, 0), *b = yyjson_arr_get(ms, 1);
        CHECK(yyjson_get_int(yyjson_obj_get(g, "id")) == 2 && yyjson_arr_size(ms) == 2);
        CHECK(yyjson_get_int(yyjson_obj_get(a, "root")) == 7 && !strcmp(yyjson_get_str(yyjson_obj_get(a, "name")), "demo"));
        CHECK(yyjson_get_int(yyjson_obj_get(b, "root")) == 0 && !strcmp(yyjson_get_str(yyjson_obj_get(b, "name")), "gone"));
        yyjson_doc_free(pd);
        m = ev(EV_PROJECT_GONE); m->project = 2;
        apply(m);
    }
    for (int i = 1; i <= 3; i++) {
        m = ev(EV_THREAD);
        m->thread = 10 + i; m->project = 1; m->s1 = yb_printf("t%d", i); m->s2 = yb_strdup("mock"); m->i2 = 1000 + i; m->i3 = 7;
        apply(m);
    }
    m = ev(EV_THREAD);   /* a sub-agent's own conversation: not listed */
    m->thread = 20; m->project = 1; m->s1 = yb_strdup("sub"); m->ver = 11;
    apply(m);
    CHECK(cmodel_is_dirty("threads:1") && cmodel_is_dirty("thread:12"));
    m = ev(EV_SUMMARY);
    m->thread = 12; m->i1 = 1; m->seq = 4; m->s1 = yb_strdup("Run ls"); m->s2 = yb_strdup("[{\"id\":\"allow\",\"name\":\"Allow\"}]");
    {
        char rv[64];
        yc_review_put(rv, sizeof rv, &(yc_review){ .turn = 3, .files = 2, .added = 9, .removed = 1 });
        m->s4 = yb_strdup(rv);
    }
    apply(m);
    {   /* the turn waiting for review, in the thread's view */
        yyjson_doc *td = view("thread:12");
        yyjson_val *rv = yyjson_obj_get(yyjson_doc_get_root(td), "review");
        CHECK(rv && yyjson_get_int(yyjson_obj_get(rv, "turn")) == 3 && yyjson_get_int(yyjson_obj_get(rv, "add")) == 9);
        yyjson_doc_free(td);
    }
    yyjson_doc *d = view("threads:1");
    yyjson_val *ts = yyjson_obj_get(yyjson_doc_get_root(d), "threads");
    CHECK(yyjson_arr_size(ts) == 3);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(ts, 0), "title")), "t3"));   /* the latest first */
    yyjson_val *t2 = yyjson_arr_get(ts, 1);
    CHECK(yyjson_get_int(yyjson_obj_get(yyjson_obj_get(t2, "ask"), "seq")) == 4);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(yyjson_obj_get(t2, "ask"), "options"), 0), "id")), "allow"));
    yyjson_doc_free(d);
    /* the home page: 12 waits (in "waiting", counted), the project's group has its 3 newest (YCC_INBOX_RECENT) of 3 */
    d = view("inbox");
    yyjson_val *ib = yyjson_doc_get_root(d);
    CHECK(yyjson_get_int(yyjson_obj_get(ib, "count_waiting")) == 1 && yyjson_arr_size(yyjson_obj_get(ib, "waiting")) == 1);
    CHECK(yyjson_get_int(yyjson_obj_get(ib, "count_running")) == 0 && yyjson_arr_size(yyjson_obj_get(ib, "review")) == 0);
    yyjson_val *ip = yyjson_arr_get(yyjson_obj_get(ib, "projects"), 0);
    CHECK(ip && yyjson_get_int(yyjson_obj_get(ip, "id")) == 1 && yyjson_get_int(yyjson_obj_get(ip, "count")) == 3);
    CHECK(yyjson_arr_size(yyjson_obj_get(ip, "threads")) == 3 && yyjson_get_int(yyjson_obj_get(ib, "count_threads")) == 3);
    yyjson_doc_free(d);
    /* archived and put off: out of the project's group, counted, in their own lists; back when unmarked */
    m = ev(EV_MARKS); m->thread = 11; m->i2 = 1; apply(m);
    m = ev(EV_MARKS); m->thread = 13; m->ver = 4102444800; apply(m);
    CHECK(cmodel_is_dirty("marked:archived") && cmodel_is_dirty("marked:later"));
    d = view("inbox");
    ib = yyjson_doc_get_root(d);
    CHECK(yyjson_get_int(yyjson_obj_get(ib, "count_threads")) == 1 && yyjson_get_int(yyjson_obj_get(ib, "count_archived")) == 1
          && yyjson_get_int(yyjson_obj_get(ib, "count_later")) == 1);
    yyjson_doc_free(d);
    d = view("marked:archived");
    ts = yyjson_obj_get(yyjson_doc_get_root(d), "threads");
    CHECK(yyjson_arr_size(ts) == 1 && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(ts, 0), "id")) == 11
          && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(ts, 0), "project_name")), "demo"));
    yyjson_doc_free(d);
    d = view("marked:later");
    ts = yyjson_obj_get(yyjson_doc_get_root(d), "threads");
    CHECK(yyjson_arr_size(ts) == 1 && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(ts, 0), "id")) == 13);
    yyjson_doc_free(d);
    m = ev(EV_MARKS); m->thread = 11; apply(m);
    m = ev(EV_MARKS); m->thread = 13; apply(m);
    /* found across projects: by the title's words or the project's name, any case */
    d = view("find:T2");
    ts = yyjson_obj_get(yyjson_doc_get_root(d), "threads");
    CHECK(yyjson_arr_size(ts) == 1 && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(ts, 0), "id")) == 12);
    yyjson_doc_free(d);
    d = view("find:demo t");
    CHECK(yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "threads")) == 3);
    yyjson_doc_free(d);
    d = view("find:nothing like it");
    CHECK(yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "threads")) == 0);
    yyjson_doc_free(d);
    /* "/" commands: the session's list once it came (before: its agent's last, not here yet) */
    d = view("slash:12:cmds:mock");
    CHECK(!yyjson_get_bool(yyjson_obj_get(yyjson_doc_get_root(d), "live")) && yyjson_is_null(yyjson_obj_get(yyjson_doc_get_root(d), "commands")));
    yyjson_doc_free(d);
    cmodel_dirty_clear();
    m = ev(EV_COMMANDS); m->thread = 12; m->s1 = yb_strdup("[{\"name\":\"review\",\"description\":\"Review\",\"group\":\"builtin\"}]"); apply(m);
    CHECK(cmodel_is_dirty("slash:12:cmds:mock") && !cmodel_is_dirty("slash:11:cmds:mock"));
    d = view("slash:12:cmds:mock");
    yyjson_val *sl = yyjson_doc_get_root(d);
    CHECK(yyjson_get_bool(yyjson_obj_get(sl, "live")) && !strcmp(yyjson_get_str(yyjson_obj_get(sl, "agent")), "mock")
          && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(sl, "commands"), 0), "name")), "review"));
    yyjson_doc_free(d);
    /* the index of thread 12 (as res would hand it in), then an item streamed into it */
    yb_buf idx = { 0 };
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
    m->thread = 12; m->seq = 3; m->i1 = IT_TEXT; m->s1 = yb_strdup("Hel"); m->ver = 3;
    apply(m);
    CHECK(cmodel_is_dirty("item:12:3") && cmodel_is_dirty("page:12:0") && cmodel_is_dirty("thread:12"));
    cmodel_dirty_clear();
    m = ev(EV_APPEND);
    m->thread = 12; m->seq = 3; m->s1 = yb_strdup("lo"); m->ver = 4;
    apply(m);
    CHECK(cmodel_is_dirty("item:12:3") && !cmodel_is_dirty("page:12:0") && !cmodel_is_dirty("threads:1"));   /* a token: only its item */
    d = view("item:12:3");
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "text")), "Hello"));
    yyjson_doc_free(d);
    /* going back: the first message starts turn 1; how the thread can go back, from EV_CHECKPOINTS */
    d = view("item:12:1");
    CHECK(yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "turn")) == 1);
    yyjson_doc_free(d);
    m = ev(EV_CHECKPOINTS); m->thread = 12; m->i1 = 1; m->i2 = YC_REVERT_NATIVE; m->i3 = 0; apply(m);
    m = ev(EV_AGENT_NEXT); m->thread = 12; m->s1 = yb_strdup("codex-cli"); m->s2 = yb_strdup("gpt-mini"); apply(m);
    d = view("thread:12");
    {
        yyjson_val *rv = yyjson_obj_get(yyjson_doc_get_root(d), "revert");
        CHECK(yyjson_get_bool(yyjson_obj_get(rv, "native")) && !yyjson_get_bool(yyjson_obj_get(rv, "fresh"))
              && !yyjson_get_bool(yyjson_obj_get(rv, "folder_busy")));
        yyjson_val *an = yyjson_obj_get(yyjson_doc_get_root(d), "agent_next");
        CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(an, "agent")), "codex-cli") && !strcmp(yyjson_get_str(yyjson_obj_get(an, "model")), "gpt-mini"));
    }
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
    for (int i = 0; i < YCC_TOASTS + 3; i++) { m = ev(EV_TOAST); m->s1 = yb_printf("core-x-%d", i); apply(m); }
    d = view("app");
    yyjson_val *toasts = yyjson_obj_get(yyjson_doc_get_root(d), "toasts");
    CHECK(yyjson_arr_size(toasts) == YCC_TOASTS && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(toasts, 0), "text")), "core-x-3"));
    yyjson_doc_free(d);
    m = ev(EV_TOAST);   /* a program's words that are not UTF-8: the document still is (U+FFFD for each stray byte) */
    m->s1 = yb_strdup("bad \xff\xc3 end \xed\xa0\x80");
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
    for (int i = 0; i < YCC_DIRTY + 1; i++) { char k[32]; yb_snprintf(k, sizeof k, "item:1:%d", i); cmodel_dirty(k); }
    CHECK(cmodel_is_dirty("projects"));
    cmodel_reset();
    ui_res_test_reset();
}


static void test_term(void) {
    ycc_term_reset();
    uint64_t holds = 9;
    int g = ycc_term_open_slot(5, 0, 0, &holds);
    CHECK(g > 0 && holds == 0);
    {   /* one started in a member of a group: said again when the link comes back */
        int64_t roots[4], ats[4];
        int idxs[4], gens[4];
        uint64_t hs[4], h = 0;
        ycc_term_open_slot(5, 3, 77, &h);
        CHECK(ycc_term_list(roots, idxs, ats, gens, hs, 4) == 2 && idxs[0] == 0 && ats[0] == 0 && idxs[1] == 3 && ats[1] == 77);
        ycc_term_close_slot(5, 3);
    }
    CHECK(ycc_term_open_slot(5, 0, 0, &holds) == g);   /* open already: the same one, attached again */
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
    ycc_term_exit(5, 0, g, 3, NULL, false);
    CHECK(ycc_term_info_of(5, 0, &ti) && ti.exited && ti.status == 3 && !ti.closed);
    uint64_t h2 = 0;
    int g2 = ycc_term_open_slot(5, 0, 0, &h2);   /* ended: opened again is a new one */
    CHECK(g2 > g && h2 == 0);
    for (int i = 1; i < YCC_TERMS_MAX; i++) ycc_term_open_slot(100 + i, 0, 0, &h2);
    CHECK(ycc_term_open_slot(999, 0, 0, &h2) == -1 && ycc_term_open_slot(5, 9, 0, &h2) == -1);   /* full; idx past YC_TERMS */
    ycc_term_exit(5, 0, g2, 0, NULL, true);   /* closed by a window: its tab goes */
    CHECK(ycc_term_info_of(5, 0, &ti) && ti.exited && ti.closed);
    ycc_term_close_slot(5, 0);
    CHECK(!ycc_term_info_of(5, 0, &ti));
    ycc_term_reset();
    /* the emulator's replies told from keys by their shape (SwiftTerm sends both the same way) */
    static const char *replies[] = { "\033[?62;22c", "\033[>1;10;0c", "\033[24;80R", "\033[1;1R", "\033[1;40R", "\033[?1;2;1R",
                                     "\033]11;rgb:1e1e/1e1e/1e1e\033\\", "\033]10;rgb:ffff/ffff/ffff\007", "\033P1+r696e646e=78\033\\",
                                     "\033[?2004;1$y", "\033[?0u", "\033[0n", "\033[8;24;80t", "\033[I", "\033[O",
                                     "\033]11;rgb:0/0/0\007\033[5;1R\033[?62c" };
    for (size_t i = 0; i < sizeof replies / sizeof replies[0]; i++) CHECK(ycc_term_looks_reply(replies[i], strlen(replies[i])));
    static const char *keys[] = { "a", "ls\r", "\033", "\033[A", "\033[1;5A", "\033[3~", "\033[Z", "\033OP", "\033[1;2R", "\033[1;5R",
                                  "\033[97;5u", "\033[<0;10;5M", "\033[?62;22", "\033]11;rgb:0/0/0", "\033[?62cx", "\033[200~hi\033[201~" };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) CHECK(!ycc_term_looks_reply(keys[i], strlen(keys[i])));
}

/* a resource as the core would send it, to a key the views use */
static uint64_t feed_ver = 7;
static void feed(int kind, int64_t id, int n, const char *path, const char *blob, size_t len) {
    yc_rkey k = { kind, id, n, path };
    ui_res_frame_begin();
    ui_res_use(k, YC_PRIO_VISIBLE);
    ui_res_frame_end(0);
    yc_msg *r = yc_msg_new(EV_RES);
    r->i1 = kind; r->thread = id; r->i2 = n; r->s1 = yb_strdup(path); r->i3 = RES_SNAP; r->ver = feed_ver;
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
    /* the simple editor's text whole, with its version */
    d = view("edit:3:src/main.c");
    o = yyjson_doc_get_root(d);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(o, "kind")), "text") && !strncmp(yyjson_get_str(yyjson_obj_get(o, "text")), "int main", 8)
          && yyjson_get_uint(yyjson_obj_get(o, "ver")) > 0);
    yyjson_doc_free(d);
    /* a picture: its size in the document, its pixels beside it; one short of its bytes not shown */
    {
        const char img[] = "2\t1\t4\t2\n" "\x01\x02\x03\x04\x05\x06\x07\x08";
        feed(RK_IMAGE, 3, 512, "a.png", img, sizeof img - 1);
        d = view("image:3:512:a.png");
        o = yyjson_doc_get_root(d);
        CHECK(yyjson_get_int(yyjson_obj_get(o, "w")) == 2 && yyjson_get_int(yyjson_obj_get(o, "width")) == 4);
        size_t bn = 0;
        void *px = ycc_view_take_bytes(&bn);
        CHECK(px && bn == 8 && ((unsigned char *)px)[7] == 8);
        free(px);
        yyjson_doc_free(d);
        feed(RK_IMAGE, 3, 256, "b.png", img, sizeof img - 2);
        d = view("image:3:256:b.png");
        CHECK(!yyjson_obj_get(yyjson_doc_get_root(d), "w") && !ycc_view_take_bytes(&bn));
        yyjson_doc_free(d);
        const char head[] = "5000000\t1\nline one\nline two\n";   /* a large file's start */
        feed(RK_FILEHEAD, 3, 262144, "big.log", head, sizeof head - 1);
        d = view("head:3:262144:big.log");
        o = yyjson_doc_get_root(d);
        CHECK(yyjson_get_int(yyjson_obj_get(o, "size")) == 5000000 && yyjson_get_bool(yyjson_obj_get(o, "cut"))
              && yyjson_arr_size(yyjson_obj_get(o, "lines")) == 2);
        yyjson_doc_free(d);
        const char ws[] = "deletable\t1\nchanged\t2\nahead\t3\nignored\t4\t8192\nbuild/out.o\n";   /* deleting a worktree */
        feed(RK_WTSUMMARY, 9, 0, NULL, ws, sizeof ws - 1);
        const char tl[] = "0\t1@12\t\n3\t2\tbuild (go)\n";   /* a folder's shells running (RK_TERMS), a window's too */
        feed(RK_TERMS, 9, 0, NULL, tl, sizeof tl - 1);
        d = view("terms:9");
        o = yyjson_doc_get_root(d);
        {
            yyjson_val *ts = yyjson_obj_get(o, "terms"), *t1 = yyjson_arr_get(ts, 1);
            CHECK(yyjson_arr_size(ts) == 2 && yyjson_get_int(yyjson_obj_get(t1, "idx")) == 3 && yyjson_get_int(yyjson_obj_get(t1, "num")) == 2
                  && !strcmp(yyjson_get_str(yyjson_obj_get(t1, "run")), "build (go)") && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(ts, 0), "num")) == 1
                  && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(ts, 0), "at")) == 12 && !yyjson_get_int(yyjson_obj_get(t1, "at")) && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(ts, 0), "run")), ""));
        }
        yyjson_doc_free(d);
        d = view("wtsum:9");
        o = yyjson_doc_get_root(d);
        CHECK(yyjson_get_bool(yyjson_obj_get(o, "deletable")) && yyjson_get_int(yyjson_obj_get(o, "ahead")) == 3
              && yyjson_get_int(yyjson_obj_get(o, "ignored_bytes")) == 8192 && yyjson_arr_size(yyjson_obj_get(o, "paths")) == 1);
        yyjson_doc_free(d);
        const char us[] = "{\"totals\":{\"in\":5,\"out\":7,\"req\":2},\"rank\":[]}";   /* usage as the core sums it */
        feed(RK_USAGE, 0, 0, "range=week;group=model", us, sizeof us - 1);
        d = view("usage:range=week;group=model");
        CHECK(yyjson_get_int(yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(d), "usage"), "totals"), "out")) == 7);
        yyjson_doc_free(d);
        const char qa[] = "{\"source\":\"cli\",\"plan\":\"Max\",\"windows\":[{\"name\":\"5h\",\"used_pct\":20}]}";   /* a plan */
        feed(RK_QUOTA, 0, 0, "claude-code", qa, sizeof qa - 1);
        d = view("quota:claude-code");
        CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(d), "quota"), "plan")), "Max"));
        yyjson_doc_free(d);
        d = view("image:3:99999:a.png");   /* (past YCC_IMAGE_SIDE: not a view) */
        CHECK(!ycc_view_take_bytes(&bn));
        yyjson_doc_free(d);
    }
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
    const char tf[] = "7\t2\t99\t0\t2\t3\t1\t0\t/x/api\n8\t2\t99\t5\t1\t1\t0\t0\t/y/trees/be side\n9\t1\t99\t0\t1\t1\t0\t0\t/x/web\n10\t2\t99\t0\t0\t0\t0\t1\t/x/missed\nbroken\n";
    feed(RK_TURNFOLDERS, 12, 0, NULL, tf, sizeof tf - 1);   /* what the turn changed in other folders (plan 26 step 3b): listed under their names */
    const char c7[] = "M\t1\t1\t0\tnew/b.txt\nA\t2\t0\t0\tc.txt\n", c8[] = "A\t1\t0\t0\tt.txt\n";
    feed(RK_CHANGES, 7, YC_TURN_FOLDER, NULL, c7, sizeof c7 - 1);
    feed(RK_CHANGES, 8, YC_TURN_FOLDER, NULL, c8, sizeof c8 - 1);
    d = view("changes:12:2");
    fs = yyjson_obj_get(yyjson_doc_get_root(d), "files");
    CHECK(yyjson_arr_size(fs) == 5 && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(fs, 2), "path")), "api/new/b.txt") &&
          !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_arr_get(fs, 4), "path")), "be side/t.txt"));
    yyjson_doc_free(d);
    feed(RK_DIFFFILE, 7, YC_TURN_FOLDER, "new/b.txt", df, sizeof df - 1);
    d = view("diff:12:2:api/new/b.txt");
    CHECK(yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "hunks")) >= 1 && !strcmp(yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "path")), "api/new/b.txt"));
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

/* a tool's row, the window's rule: the verb in its state's tense and its object; a finished command only itself; the
 * agent's own title as it is; what the detail adds */
static void test_toolrow(void) {
    ya_tool_row r;
    ya_tool_row_of("read", 4, "Read: src/a.c", YA_TASK_RUNNING, NULL, &r);
    CHECK(r.kind == YA_TK_READ && r.verb && !strcmp(r.verb, "chat-tool-read-now") && !strcmp(r.arg, "src/a.c") && r.shimmer && r.mark == 1);
    ya_tool_row_of("read", 4, "Read: src/a.c", YA_TASK_DONE, "{\"read\":{\"path\":\"a.c\",\"from\":10,\"lines\":5,\"total\":90}}", &r);
    CHECK(!strcmp(r.verb, "chat-tool-read-done") && !r.shimmer && r.mark == 2 && r.read_from == 10 && r.read_to == 14);
    ya_tool_row_of("execute", 7, "$ make -j8", YA_TASK_DONE, "{\"about\":\"Build it\",\"cmd\":{\"line\":\"make -j8\",\"exit\":2,\"ms\":1500}}", &r);
    CHECK(!r.verb && !strcmp(r.arg, "make -j8") && !strcmp(r.about, "Build it") && r.exit == 2 && r.ms == 1500);
    ya_tool_row_of("execute", 7, "$ make", YA_TASK_FAILED, NULL, &r);
    CHECK(r.verb && !strcmp(r.verb, "chat-tool-execute-failed") && r.mark == 3);
    ya_tool_row_of("edit", 4, "Updating the notes", YA_TASK_DONE, "{\"files\":[{\"path\":\"a\",\"add\":3,\"del\":1},{\"path\":\"b\",\"add\":2,\"del\":0}]}", &r);
    CHECK(!r.verb && !strcmp(r.arg, "Updating the notes") && r.files == 2 && r.added == 5 && r.removed == 1);
    ya_tool_row_of("agent\t12s\nRead a\nRead b", 20, "Task: look around", YA_TASK_RUNNING, "not json", &r);
    CHECK(r.kind == YA_TK_AGENT && r.steps == 2 && !strcmp(r.verb, "chat-tool-agent-now"));
    CHECK(ya_tool_kind("delete", 6) == YA_TK_EDIT && ya_tool_kind("whatever", 8) == YA_TK_OTHER && ya_tool_kind(NULL, 0) == YA_TK_OTHER);
}

/* a page's runs: two tools in a row are one, its first carries the counts; a user's message its turn's seconds */
static void test_runs(void) {
    cmodel_reset();
    cmodel_res_kinds();
    yc_msg *m = ev(EV_PROJECT);
    m->project = 1; m->s1 = yb_strdup("demo"); m->s2 = yb_strdup("/p/demo");
    apply(m);
    m = ev(EV_THREAD);
    m->thread = 30; m->project = 1; m->s1 = yb_strdup("runs"); m->s2 = yb_strdup("mock");
    apply(m);
    yb_buf idx = { 0 };
    yc_index_entry es[5] = { { .seq = 1, .kind = IT_USER, .status = 42, .ver = 1 }, { .seq = 2, .kind = IT_TOOL, .status = 2, .ver = 2 },
                             { .seq = 3, .kind = IT_TOOL, .status = 1, .ver = 3 }, { .seq = 4, .kind = IT_TOOL, .status = 3, .ver = 4 },
                             { .seq = 5, .kind = IT_TEXT, .ver = 5 } };
    for (int i = 0; i < 5; i++) yc_index_put(&idx, &es[i]);
    yc_msg *r = ev(EV_RES);
    r->i1 = RK_ITEMS; r->thread = 30; r->i3 = RES_SNAP; r->ver = 5; r->blob = idx.p; r->nblob = idx.len;
    idx.p = NULL;
    cmodel_use_thread(30, YC_PRIO_VISIBLE);
    ui_res_frame_end(0);
    ui_res_apply(r);
    yc_msg_free(r);
    yyjson_doc *d = view("page:30:0");
    yyjson_val *es0 = yyjson_obj_get(yyjson_doc_get_root(d), "entries");
    CHECK(yyjson_arr_size(es0) == 5);
    CHECK(yyjson_get_int(yyjson_obj_get(yyjson_arr_get(es0, 0), "secs")) == 42);
    yyjson_val *run = yyjson_obj_get(yyjson_arr_get(es0, 1), "run");
    CHECK(run && yyjson_get_int(yyjson_obj_get(run, "n")) == 3 && yyjson_get_int(yyjson_obj_get(run, "running")) == 3 && yyjson_get_int(yyjson_obj_get(run, "failed")) == 1);
    CHECK(yyjson_get_int(yyjson_obj_get(yyjson_arr_get(es0, 2), "in_run")) == 2 && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(es0, 3), "in_run")) == 2);
    CHECK(!yyjson_obj_get(yyjson_arr_get(es0, 4), "in_run"));
    yyjson_val *endv = yyjson_obj_get(yyjson_arr_get(es0, 4), "end");   /* the last, the thread idle: the turn's end */
    CHECK(endv && yyjson_get_int(yyjson_obj_get(endv, "turn")) == 1 && yyjson_get_int(yyjson_obj_get(endv, "secs")) == 42);
    yyjson_doc_free(d);
    /* rows (YCC_ROWS a piece): a run across two pieces is one -- the second's entries point to the first's head */
    m = ev(EV_THREAD);
    m->thread = 31; m->project = 1; m->s1 = yb_strdup("long run"); m->s2 = yb_strdup("mock");
    apply(m);
    yb_buf idx2 = { 0 };
    for (int i = 0; i < YCC_ROWS + 4; i++) {
        yc_index_entry e = { .seq = i + 1, .kind = i ? IT_TOOL : IT_USER, .status = i ? 2 : 0, .ver = (uint64_t)i + 1 };
        yc_index_put(&idx2, &e);
    }
    r = ev(EV_RES);
    r->i1 = RK_ITEMS; r->thread = 31; r->i3 = RES_SNAP; r->ver = YCC_ROWS + 4; r->blob = idx2.p; r->nblob = idx2.len;
    idx2.p = NULL;
    cmodel_use_thread(31, YC_PRIO_VISIBLE);
    ui_res_frame_end(0);
    ui_res_apply(r);
    yc_msg_free(r);
    d = view("rows:31:0");
    yyjson_val *r0 = yyjson_obj_get(yyjson_doc_get_root(d), "entries");
    CHECK(yyjson_arr_size(r0) == YCC_ROWS && yyjson_get_int(yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(r0, 1), "run"), "n")) == YCC_ROWS + 3);
    yyjson_doc_free(d);
    d = view("rows:31:1");
    yyjson_val *r1 = yyjson_obj_get(yyjson_doc_get_root(d), "entries");
    CHECK(yyjson_arr_size(r1) == 4 && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(r1, 0), "in_run")) == 2);
    yyjson_doc_free(d);
}

/* the display cache: kept and read back marked cached; another key is not it; a long one not kept; a computer forgotten */
static void test_vcache(const char *dir) {
    char d[600];
    yb_snprintf(d, sizeof d, "%s/vc", dir);
    ycc_vcache_open(d);
    const char *doc = "{\"v\":1,\"count\":3}";
    CHECK(ycc_vcache_wanted("thread:5") && ycc_vcache_wanted("inbox") && !ycc_vcache_wanted("app") && !ycc_vcache_wanted("term:1:0"));
    ycc_vcache_put("envA", "thread:5", doc, strlen(doc), 0, false);
    ycc_vcache_put("envA", "app", doc, strlen(doc), 0, false);   /* (not one it keeps) */
    size_t n = 0;
    char *got = ycc_vcache_get("envA", "thread:5", &n);
    CHECK(got && n == strlen(got) && !strcmp(got, "{\"cached\":true,\"v\":1,\"count\":3}"));
    yyjson_doc *jd = got ? yyjson_read(got, n, 0) : NULL;
    CHECK(jd && yyjson_get_bool(yyjson_obj_get(yyjson_doc_get_root(jd), "cached")));
    yyjson_doc_free(jd);
    free(got);
    CHECK(!ycc_vcache_get("envB", "thread:5", &n) && !ycc_vcache_get("envA", "thread:6", &n) && !ycc_vcache_get("envA", "app", &n));
    ycc_vcache_put("envA", "item:5:1", "{}", 2, 0, false);
    got = ycc_vcache_get("envA", "item:5:1", &n);
    jd = got ? yyjson_read(got, n, 0) : NULL;
    CHECK(jd && yyjson_is_obj(yyjson_doc_get_root(jd)));   /* ("{}" stays an object) */
    yyjson_doc_free(jd);
    free(got);
    /* written again within the throttle: the old one stays; last (the view let go of): written */
    ycc_vcache_put("envA", "thread:5", "{\"v\":2}", 7, 0, false);
    got = ycc_vcache_get("envA", "thread:5", &n);
    CHECK(got && strstr(got, "\"count\":3"));
    free(got);
    ycc_vcache_put("envA", "thread:5", "{\"v\":2}", 7, 0, true);
    got = ycc_vcache_get("envA", "thread:5", &n);
    CHECK(got && strstr(got, "\"v\":2") && !strstr(got, "count"));
    free(got);
    char *big = malloc(YCC_VCACHE_DOC + 8);
    memset(big, ' ', YCC_VCACHE_DOC + 7); big[0] = '{'; big[YCC_VCACHE_DOC + 6] = '}'; big[YCC_VCACHE_DOC + 7] = 0;
    ycc_vcache_put("envA", "page:5:0", big, YCC_VCACHE_DOC + 7, 0, true);
    CHECK(!ycc_vcache_get("envA", "page:5:0", &n));
    free(big);
    ycc_vcache_stats st;
    ycc_vcache_get_stats(&st);
    CHECK(st.files == 2 && st.writes == 3 && st.hits >= 4);
    ycc_vcache_close();
    ycc_vcache_open(d);   /* read back from the folder */
    got = ycc_vcache_get("envA", "thread:5", &n);
    CHECK(got != NULL);
    free(got);
    ycc_vcache_forget_env("envA");
    CHECK(!ycc_vcache_get("envA", "thread:5", &n));
    ycc_vcache_get_stats(&st);
    CHECK(st.files == 0 && st.bytes == 0);
    ycc_vcache_close();
}

/* sub-agents and background tasks (EV_SUMMARY's blob): the three lists in the thread's view, the sub-agent's own
 * conversation found by its row, the thread counted running while only they run, a task stopped */
static void test_activity(void) {
    cmodel_reset();
    cmodel_res_kinds();
    yc_msg *m = ev(EV_PROJECT);
    m->project = 1; m->s1 = yb_strdup("demo"); m->s2 = yb_strdup("/p/demo");
    apply(m);
    m = ev(EV_THREAD);
    m->thread = 40; m->project = 1; m->s1 = yb_strdup("main"); m->s2 = yb_strdup("mock-claude"); m->i2 = 100;
    apply(m);
    m = ev(EV_THREAD);   /* the sub-agent of row 5: not listed, found from it */
    m->thread = 41; m->project = 1; m->s1 = yb_strdup("look around"); m->s2 = yb_strdup("mock-claude"); m->ver = 40; m->seq = 5;
    apply(m);
    const char *blob = "b1\tbash\tsleep 120\ts\t/tmp/out\t600000\t1700000000000\n"
                       "!b0\tbash\tmake\t1\t1699999990000\t1700000001000\t0\n"
                       "@5\t1\t1700000000500\t0\t3\t1200\tlook around\tRead a.c\n";
    m = ev(EV_SUMMARY);
    m->thread = 40; m->blob = yb_strdup(blob); m->nblob = strlen(blob);
    apply(m);
    yyjson_doc *d = view("thread:40");
    yyjson_val *o = yyjson_doc_get_root(d);
    yyjson_val *bg = yyjson_arr_get(yyjson_obj_get(o, "background"), 0), *en = yyjson_arr_get(yyjson_obj_get(o, "background_ended"), 0),
               *sub = yyjson_arr_get(yyjson_obj_get(o, "subagents"), 0);
    CHECK(bg && !strcmp(yyjson_get_str(yyjson_obj_get(bg, "id")), "b1") && !strcmp(yyjson_get_str(yyjson_obj_get(bg, "what")), "sleep 120")
          && yyjson_get_bool(yyjson_obj_get(bg, "stoppable")) && yyjson_get_bool(yyjson_obj_get(bg, "output"))
          && yyjson_get_int(yyjson_obj_get(bg, "limit_ms")) == 600000 && yyjson_get_sint(yyjson_obj_get(bg, "since_ms")) == 1700000000000);
    CHECK(en && !strcmp(yyjson_get_str(yyjson_obj_get(en, "id")), "b0") && yyjson_get_int(yyjson_obj_get(en, "how")) == 1
          && yyjson_get_sint(yyjson_obj_get(en, "ended_ms")) == 1700000001000);
    CHECK(sub && yyjson_get_int(yyjson_obj_get(sub, "seq")) == 5 && yyjson_get_int(yyjson_obj_get(sub, "thread")) == 41
          && yyjson_get_int(yyjson_obj_get(sub, "steps")) == 3 && yyjson_get_int(yyjson_obj_get(sub, "tokens")) == 1200
          && !strcmp(yyjson_get_str(yyjson_obj_get(sub, "step")), "Read a.c"));
    CHECK(yyjson_get_int(yyjson_obj_get(o, "bg_tasks")) == 1 && yyjson_get_int(yyjson_obj_get(o, "bg_agents")) == 1);
    yyjson_doc_free(d);
    d = view("thread:41");   /* the sub-agent's own: its parent and row */
    CHECK(yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "parent")) == 40 && yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "parent_seq")) == 5);
    yyjson_doc_free(d);
    d = view("inbox");   /* idle, but its background works: running, as the window counts it; the sub-agent's own not listed */
    o = yyjson_doc_get_root(d);
    CHECK(yyjson_get_int(yyjson_obj_get(o, "count_running")) == 1 && yyjson_arr_size(yyjson_obj_get(o, "running")) == 1
          && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(o, "running"), 0), "id")) == 40);
    yyjson_doc_free(d);
    /* a long line, a broken one, nothing but separators: no harm */
    const char *odd = "\n\n@\t\t\n!\nx\n@99999999999999999999999\n";
    m = ev(EV_SUMMARY);
    m->thread = 40; m->blob = yb_strdup(odd); m->nblob = strlen(odd);
    apply(m);
    d = view("thread:40");
    CHECK(d && yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "subagents")) == 2);
    yyjson_doc_free(d);
    ycc_op op;
    CHECK(!parse("{\"op\":\"bg_stop\",\"thread\":40,\"id\":\"b1\"}", &op) && op.msg->kind == CMD_BG_STOP && op.msg->thread == 40 && !strcmp(op.msg->s1, "b1"));
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"bg_stop\",\"thread\":40}", &op));
}

/* the bots' part of what waits (EV_BOT's counts, RK_BOT_HOME), and answering it */
static void test_bots(void) {
    ui_res_test_reset();
    ui_res_hooks(sent);
    cmodel_reset();
    cmodel_dirty_clear();
    yc_msg *m = ev(EV_BOT);   /* one with nothing waiting: no resource asked for */
    m->ver = 1; m->project = 5; m->s1 = yb_strdup("Quiet"); m->i3 = 4; m->seq = 3;   /* (3 requests: its threads' own) */
    apply(m);
    CHECK(cmodel_bot_count() == 1 && cmodel_is_dirty("bots"));
    cmodel_dirty_clear();
    m = ev(EV_BOT); m->ver = 1; m->project = 5; m->s1 = yb_strdup("Quiet"); m->i3 = 5; m->seq = 2;
    apply(m);
    CHECK(!cmodel_is_dirty("bots"));   /* (nothing of it that shows) */
    uint64_t none = ycc_view_use("bots");
    yyjson_doc *d = view("bots");
    CHECK(ycc_view_ready() && yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "count")) == 0 && yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "waiting")) == 0);
    yyjson_doc_free(d);
    m = ev(EV_BOT); m->ver = 2; m->project = 6; m->s1 = yb_strdup("GitLab"); m->i3 = 4 | 1 << 8; m->seq = 3 << 8 | 1 << 16;
    apply(m);
    d = view("bots");
    CHECK(!ycc_view_ready() && yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "count")) == 5);
    yyjson_doc_free(d);
    const char *home =
           "{\"automations\":[{\"id\":7,\"name\":\"Nightly\",\"enabled\":false,\"fails\":3,\"last_note\":\"boom\"},{\"id\":8,\"name\":\"Off\",\"enabled\":false,\"fails\":0}],"
           "\"asks\":[{\"id\":21,\"kind\":0,\"thread\":40,\"question\":\"Merge?\",\"detail\":\"MR 5\",\"options\":[\"Yes\",\"No\"],\"state\":0,\"created\":9},"
           "{\"id\":22,\"kind\":1,\"question\":\"Watch\",\"payload\":{\"op\":\"create\",\"fields\":{\"prompt\":\"look\",\"schedule\":\"*/7 9-18 * * 1-5\",\"precheck\":\"glab\",\"check_when\":1}},\"state\":0},"
           "{\"id\":23,\"kind\":1,\"question\":\"Old\",\"payload\":{\"op\":\"delete\",\"id\":7},\"state\":0},"
           "{\"id\":20,\"kind\":0,\"question\":\"Before\",\"state\":1}],"
           "\"skills\":[{\"name\":\"weekly\",\"desc\":\"How the week is told\",\"at\":77,\"from\":\"Nightly\",\"change\":true}],"
           "\"memory\":[{\"id\":3,\"label\":\"Ann\",\"line\":\"- (user) short\",\"text\":\"short\"}]}";
    feed(RK_BOT_HOME, 2, 0, NULL, home, strlen(home));
    CHECK(ycc_view_use("bots") != none);
    d = view("bots");
    yyjson_val *l = yyjson_obj_get(yyjson_doc_get_root(d), "waiting"), *x = yyjson_arr_get(l, 0), *w;
    CHECK(ycc_view_ready() && yyjson_arr_size(l) == 6);
    CHECK(yyjson_equals_str(yyjson_obj_get(x, "kind"), "question") && yyjson_get_int(yyjson_obj_get(x, "id")) == 21 && yyjson_get_int(yyjson_obj_get(x, "bot")) == 2
          && yyjson_equals_str(yyjson_obj_get(x, "name"), "GitLab") && yyjson_arr_size(yyjson_obj_get(x, "options")) == 2 && yyjson_get_int(yyjson_obj_get(x, "thread")) == 40);
    x = yyjson_arr_get(l, 1);
    w = yyjson_obj_get(x, "when");
    CHECK(yyjson_equals_str(yyjson_obj_get(x, "kind"), "new") && yyjson_get_int(yyjson_obj_get(w, "day")) == YC_SAY_WORKDAYS && yyjson_get_int(yyjson_obj_get(w, "every")) == 7
          && yyjson_get_int(yyjson_obj_get(w, "h")) == 9 && yyjson_get_int(yyjson_obj_get(w, "h2")) == 18 && yyjson_get_bool(yyjson_obj_get(x, "changed")));
    CHECK(yyjson_equals_str(yyjson_obj_get(yyjson_arr_get(l, 2), "kind"), "delete") && !yyjson_obj_get(yyjson_arr_get(l, 2), "when"));
    x = yyjson_arr_get(l, 3);
    CHECK(yyjson_equals_str(yyjson_obj_get(x, "kind"), "stopped") && yyjson_get_int(yyjson_obj_get(x, "id")) == 7 && yyjson_equals_str(yyjson_obj_get(x, "detail"), "boom"));
    x = yyjson_arr_get(l, 4);
    CHECK(yyjson_equals_str(yyjson_obj_get(x, "kind"), "skill") && yyjson_equals_str(yyjson_obj_get(x, "title"), "weekly") && yyjson_get_sint(yyjson_obj_get(x, "at")) == 77
          && yyjson_get_sint(yyjson_obj_get(x, "id")) == 77 * 64 && yyjson_get_bool(yyjson_obj_get(x, "changed")));
    x = yyjson_arr_get(l, 5);
    CHECK(yyjson_equals_str(yyjson_obj_get(x, "kind"), "memory") && yyjson_equals_str(yyjson_obj_get(x, "title"), "short") && yyjson_equals_str(yyjson_obj_get(x, "from"), "Ann"));
    yyjson_doc_free(d);
    m = ev(EV_BOT_GONE); m->ver = 2;
    apply(m);
    d = view("bots");
    CHECK(cmodel_bot_count() == 1 && yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "waiting")) == 0);
    yyjson_doc_free(d);
    ycc_op op;
    CHECK(!parse("{\"op\":\"bot_answer\",\"id\":21,\"how\":\"reply\",\"option\":1}", &op) && op.msg->kind == CMD_BOT_ANSWER && op.msg->ver == 21 && op.msg->i1 == YC_ANSWER_REPLY && op.msg->i2 == 1);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"bot_answer\",\"id\":21,\"how\":\"reply\",\"text\":\"later\"}", &op) && op.msg->i2 == -1 && !strcmp(op.msg->s1, "later"));
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"bot_answer\",\"id\":22,\"how\":\"accept\"}", &op) && op.msg->i1 == YC_ANSWER_ACCEPT);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"bot_answer\",\"id\":21,\"how\":\"reply\"}", &op) && parse("{\"op\":\"bot_answer\",\"id\":21,\"how\":\"x\"}", &op) && parse("{\"op\":\"bot_answer\",\"how\":\"accept\"}", &op));
    CHECK(!parse("{\"op\":\"bot_memory\",\"bot\":2,\"id\":3,\"take\":true}", &op) && op.msg->kind == CMD_BOT_MEMORY && op.msg->ver == 2 && op.msg->i1 == YC_MEMCMD_ACCEPT && op.msg->i2 == 3);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"bot_memory\",\"bot\":2,\"id\":3}", &op));
    CHECK(!parse("{\"op\":\"bot_skill_refuse\",\"bot\":2,\"name\":\"weekly\",\"at\":77}", &op) && op.msg->kind == CMD_BOT_SKILL && op.msg->i1 == YC_BSKCMD_REFUSE && op.msg->thread == 77 && !strcmp(op.msg->s1, "weekly"));
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"bot_skill_refuse\",\"bot\":2,\"name\":\"weekly\"}", &op) && parse("{\"op\":\"bot_skill_refuse\",\"bot\":2,\"at\":77}", &op));
    CHECK(!parse("{\"op\":\"automation_on\",\"id\":7}", &op) && op.msg->kind == CMD_AUTOMATION_SET && op.msg->ver == 7 && !strcmp(op.msg->s1, "{\"enabled\":true}"));
    ycc_op_free(&op);
}

/* translation: a reply's started and stopped, a failed send's retried or sent as written, a setting set; the settings the
 * core sent come out as they came */
static void test_translate(void) {
    ycc_op op;
    CHECK(!parse("{\"op\":\"translate\",\"thread\":7,\"seq\":12,\"lang\":\"zh-CN\"}", &op) && op.msg->kind == CMD_TRANSLATE
          && op.msg->thread == 7 && op.msg->seq == 12 && !strcmp(op.msg->s1, "zh-CN") && op.msg->i1 == YC_TRANSLATE_START);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"translate\",\"thread\":7,\"seq\":12,\"lang\":\"zh-CN\",\"stop\":true}", &op) && op.msg->i1 == YC_TRANSLATE_STOP);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"translate\",\"thread\":7,\"seq\":12}", &op));
    CHECK(!parse("{\"op\":\"send_retry\",\"thread\":7,\"seq\":3}", &op) && op.msg->kind == CMD_TRANSLATE && op.msg->i1 == YC_TRANSLATE_SEND_RETRY);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"send_original\",\"thread\":7,\"seq\":3}", &op) && op.msg->i1 == YC_TRANSLATE_SEND_ORIGINAL);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"setting_set\",\"key\":\"translation.send\",\"value\":true}", &op) && op.msg->kind == CMD_SETTINGS_SET
          && !strcmp(op.msg->s1, "translation.send") && !strcmp(op.msg->s2, "true") && op.msg->seq > 0);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"setting_set\",\"key\":\"translation.sendLanguage\",\"value\":null}", &op) && !op.msg->s2);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"setting_set\",\"key\":\"translation.send\"}", &op));
    cmodel_reset();
    yc_msg *m = ev(EV_SETTINGS);
    m->s1 = yb_strdup("{\"translation.send\":true,\"translation.language\":\"ja\"}");
    apply(m);
    yyjson_doc *d = view("settings");
    yyjson_val *s = yyjson_obj_get(yyjson_doc_get_root(d), "settings");
    CHECK(yyjson_get_bool(yyjson_obj_get(s, "translation.send")) && !strcmp(yyjson_get_str(yyjson_obj_get(s, "translation.language")), "ja"));
    yyjson_doc_free(d);
    d = view("tr:7:12:zh-CN");   /* (no data yet: loading, its key's parts) */
    yyjson_val *o = yyjson_doc_get_root(d);
    CHECK(!strcmp(yyjson_get_str(yyjson_obj_get(o, "state")), "loading") && yyjson_get_int(yyjson_obj_get(o, "seq")) == 12
          && !strcmp(yyjson_get_str(yyjson_obj_get(o, "lang")), "zh-CN"));
    yyjson_doc_free(d);
}

/* a request that asks questions: the form parsed into the thread's ask; any other request's detail left as it is */
static void test_questions(void) {
    cmodel_reset();
    cmodel_res_kinds();
    yc_msg *m = ev(EV_PROJECT);
    m->project = 1; m->s1 = yb_strdup("demo"); m->s2 = yb_strdup("/p/demo");
    apply(m);
    m = ev(EV_THREAD);
    m->thread = 50; m->project = 1; m->s1 = yb_strdup("asks"); m->s2 = yb_strdup("mock-claude");
    apply(m);
    m = ev(EV_SUMMARY);
    m->thread = 50; m->i1 = 1; m->seq = 3; m->s1 = yb_strdup("Questions");
    m->s3 = yb_strdup("{\"" YC_QUESTIONS_KEY "\":[{\"id\":\"q1\",\"header\":\"Place\",\"question\":\"Where?\",\"multi\":false,\"other\":true,"
                      "\"secret\":false,\"options\":[{\"label\":\"Here\",\"description\":\"this folder\"},{\"label\":\"There\"}]}]}");
    apply(m);
    yyjson_doc *d = view("thread:50");
    yyjson_val *q = yyjson_arr_get(yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(d), "ask"), "questions"), 0);
    CHECK(q && !strcmp(yyjson_get_str(yyjson_obj_get(q, "id")), "q1") && yyjson_get_bool(yyjson_obj_get(q, "other"))
          && yyjson_arr_size(yyjson_obj_get(q, "options")) == 2);
    yyjson_doc_free(d);
    m = ev(EV_SUMMARY);   /* a command's request: no form; a broken form: none either */
    m->thread = 50; m->i1 = 1; m->seq = 4; m->s1 = yb_strdup("Run ls"); m->s3 = yb_strdup("{\"" YC_QUESTIONS_KEY "\":[{");
    apply(m);
    d = view("thread:50");
    CHECK(!yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(d), "ask"), "questions"));
    yyjson_doc_free(d);
}

static yyjson_val *at(yyjson_doc *d, const char *a, const char *b) {
    yyjson_val *x = yyjson_obj_get(yyjson_doc_get_root(d), a);
    return b ? yyjson_obj_get(x, b) : x;
}
static bool is(yyjson_val *v, const char *s) { return yyjson_equals_str(v, s); }
static void item_ev(int64_t thread, int seq, int kind, int status, const char *text, const char *title, const char *input, const char *output, const char *detail) {
    static uint64_t ver = 100;
    yc_msg *m = ev(EV_ITEM);
    m->thread = thread; m->seq = seq; m->i1 = kind; m->i2 = status; m->ver = ++ver;
    m->s1 = yb_strdup(text); m->s2 = yb_strdup(title); m->s3 = yb_strdup(input); m->s4 = yb_strdup(output);
    if (detail) { m->blob = yb_strdup(detail); m->nblob = strlen(detail); }
    apply(m);
}

/* plan 25 OT12: a call of ycode's own tools says what it was about and how that does now; work handed out is not in a run;
 * a message from another conversation has its cards; a request lists every argument */
/* who started a thread: a draft's own (the person's) is told from one its agent sent out right away, listed before it */
static void test_started_by(void) {
    cmodel_reset();
    cmodel_res_kinds();
    yc_msg *m = ev(EV_PROJECT);
    m->project = 1; m->s1 = yb_strdup("demo"); m->s2 = yb_strdup("/p/demo");
    apply(m);
    for (int i = 0; i < 2; i++) {
        m = ev(EV_THREAD);
        m->thread = 70 + i; m->project = 1; m->s1 = yb_strdup("t"); m->s2 = yb_strdup("mock");
        m->i2 = 100 + i;
        m->base = i ? 70 : 0;
        apply(m);
    }
    yyjson_doc *d = view("threads:1");
    yyjson_val *ts = yyjson_obj_get(yyjson_doc_get_root(d), "threads"), *a = yyjson_arr_get(ts, 0), *b = yyjson_arr_get(ts, 1);
    CHECK(yyjson_get_int(yyjson_obj_get(a, "id")) == 71 && yyjson_get_int(yyjson_obj_get(a, "by")) == 70);
    CHECK(yyjson_get_int(yyjson_obj_get(b, "id")) == 70 && yyjson_is_int(yyjson_obj_get(b, "by")) && yyjson_get_int(yyjson_obj_get(b, "by")) == 0);
    yyjson_doc_free(d);
}

static void test_own(void) {
    cmodel_reset();
    cmodel_res_kinds();
    yc_msg *m = ev(EV_PROJECT);
    m->project = 1; m->s1 = yb_strdup("demo"); m->s2 = yb_strdup("/p/demo");
    apply(m);
    static const char *const titles[] = { "asks for it", "does it" };
    for (int i = 0; i < 2; i++) {
        m = ev(EV_THREAD);
        m->thread = 60 + i; m->project = 1; m->s1 = yb_strdup(titles[i]); m->s2 = yb_strdup("mock");
        apply(m);
    }
    yb_buf idx = { 0 };
    for (int i = 0; i < 7; i++) {
        yc_index_entry e = { .seq = i + 1, .kind = i == 0 || i == 6 ? IT_USER : IT_TOOL, .status = i ? 2 : 0, .ver = 1 };
        yc_index_put(&idx, &e);
    }
    yc_msg *r = ev(EV_RES);
    r->i1 = RK_ITEMS; r->thread = 60; r->i3 = RES_SNAP; r->ver = 1; r->blob = idx.p; r->nblob = idx.len;
    cmodel_use_thread(60, YC_PRIO_VISIBLE);
    ui_res_frame_end(0);
    ui_res_apply(r);
    yc_msg_free(r);
    item_ev(60, 2, IT_TOOL, YA_TASK_DONE, "other", "mcp__ycode__list_threads", "{}", "two", "{\"own\":{\"t\":\"list_threads\",\"threads\":[61,99],\"more\":1}}");
    item_ev(60, 3, IT_TOOL, YA_TASK_DONE, "other", "mcp__ycode__read_thread", "{\"thread_id\":61}", "x", "{\"own\":{\"t\":\"read_thread\",\"thread\":61,\"name\":\"was\"}}");
    item_ev(60, 4, IT_TOOL, YA_TASK_DONE, "other", "mcp__ycode__start_thread", "{\"task\":\"go\"}", "Started thread 61", "{\"own\":{\"t\":\"start_thread\",\"thread\":61}}");
    item_ev(60, 5, IT_TOOL, YA_TASK_DONE, "read", "Read: a.c", NULL, NULL, NULL);
    item_ev(60, 6, IT_TOOL, YA_TASK_FAILED, "other", "mcp__ycode__read_thread", "{\"thread_id\":99}", "No such thread", "{\"own\":{\"t\":\"read_thread\",\"thread\":99,\"name\":\"old one\",\"end\":\"error\"}}");
    item_ev(60, 7, IT_USER, 0, "[ycode] a report\nAll done.", NULL, "[{\"kind\":\"report\",\"thread\":61,\"title\":\"then\",\"end\":\"done\",\"files\":2,\"body_at\":17,\"body_len\":9}]", NULL, NULL);
    yyjson_doc *d = view("page:60:0");
    yyjson_val *es = yyjson_obj_get(yyjson_doc_get_root(d), "entries");
    CHECK(yyjson_get_int(yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(es, 1), "run"), "n")) == 2 && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(es, 2), "in_run")) == 2);
    CHECK(yyjson_get_bool(yyjson_obj_get(yyjson_arr_get(es, 3), "handed")) && !yyjson_obj_get(yyjson_arr_get(es, 3), "in_run"));   /* (in sight, between two runs) */
    CHECK(yyjson_get_int(yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(es, 4), "run"), "n")) == 2 && yyjson_get_int(yyjson_obj_get(yyjson_arr_get(es, 5), "in_run")) == 5);
    yyjson_doc_free(d);
    d = view("item:60:3");
    CHECK(is(at(d, "row", "verb"), "chat-own-read-done") && is(at(d, "row", "name"), "does it") && yyjson_get_bool(at(d, "row", "arg_name")) && is(at(d, "row", "tk"), "agent"));
    CHECK(yyjson_get_int(at(d, "own", "thread")) == 61 && is(yyjson_obj_get(at(d, "own", "now"), "title"), "does it") && !yyjson_get_bool(at(d, "own", "card")));
    yyjson_doc_free(d);
    d = view("item:60:4");
    CHECK(yyjson_get_bool(at(d, "own", "card")) && is(at(d, "own", "line"), "go") && is(yyjson_obj_get(at(d, "own", "now"), "status"), "idle"));
    yyjson_doc_free(d);
    d = view("item:60:2");
    yyjson_val *l = at(d, "own", "threads");
    CHECK(yyjson_arr_size(l) == 2 && is(yyjson_obj_get(yyjson_arr_get(l, 0), "title"), "does it") && yyjson_get_bool(yyjson_obj_get(yyjson_arr_get(l, 1), "gone")) && yyjson_get_int(at(d, "row", "n")) == 3);
    yyjson_doc_free(d);
    d = view("item:60:6");
    CHECK(yyjson_is_null(at(d, "own", "now")) && is(at(d, "row", "verb"), "chat-own-read-fail") && is(at(d, "row", "arg"), "No such thread") && yyjson_get_int(at(d, "row", "mark")) == 3);
    yyjson_doc_free(d);
    d = view("item:60:5");
    CHECK(!at(d, "own", NULL) && is(at(d, "row", "verb"), "chat-tool-read-done"));
    yyjson_doc_free(d);
    d = view("item:60:7");
    yyjson_val *c = yyjson_arr_get(at(d, "cards", NULL), 0);
    CHECK(is(yyjson_obj_get(c, "kind"), "report") && is(yyjson_obj_get(c, "title"), "does it") && is(yyjson_obj_get(c, "text"), "All done.") && yyjson_get_int(yyjson_obj_get(c, "files")) == 2 && !yyjson_get_bool(yyjson_obj_get(c, "gone")));
    yyjson_doc_free(d);
    /* the conversation it is about does something else now: the view is to be written again; another's change: not */
    uint64_t was = ycc_view_use("item:60:4"), plain = ycc_view_use("item:60:5");
    CHECK(was && !plain && ycc_view_use("item:60:4") == was);
    m = ev(EV_STATUS);
    m->thread = 61; m->i1 = TH_RUNNING;
    apply(m);
    CHECK(ycc_view_use("item:60:4") != was);
    m = ev(EV_THREAD_GONE);
    m->thread = 61;
    apply(m);
    d = view("item:60:4");
    CHECK(!yyjson_get_bool(at(d, "own", "card")) && yyjson_is_null(at(d, "own", "now")) && yyjson_get_int(at(d, "row", "mark")) == 4);
    yyjson_doc_free(d);
    /* the content let go of: its entry is still no part of a run */
    cmodel_trim();
    d = view("page:60:0");
    CHECK(yyjson_get_bool(yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(d), "entries"), 3), "handed")));
    yyjson_doc_free(d);

    m = ev(EV_SUMMARY);
    m->thread = 60; m->i1 = 1; m->seq = 9; m->s1 = yb_strdup("mcp__ycode__start_thread");
    m->s3 = yb_strdup("Why it wants to\n\n{\"task\":\"Look at it\\nwell\",\"agent\":\"mock\",\"worktree\":false,\"odd\":[1]}");
    apply(m);
    d = view("thread:60");
    yyjson_val *own = yyjson_obj_get(at(d, "ask", NULL), "own"), *rows = yyjson_obj_get(own, "rows"), *x;
    CHECK(is(yyjson_obj_get(own, "kind"), "chat-own-ask-start") && is(yyjson_obj_get(own, "about"), "Look at it") && !yyjson_get_bool(yyjson_obj_get(own, "cut")));
    size_t i, n;
    int seen = 0;
    yyjson_arr_foreach(rows, i, n, x) {
        seen += is(yyjson_obj_get(x, "label"), "chat-own-ask-who") && is(yyjson_obj_get(x, "value"), "mock");
        seen += is(yyjson_obj_get(x, "label"), "chat-own-ask-where") && is(yyjson_obj_get(x, "text"), "chat-own-ask-where-folder");
        seen += is(yyjson_obj_get(x, "key"), "odd") && is(yyjson_obj_get(x, "value"), "[1]");
        seen += is(yyjson_obj_get(x, "label"), "chat-own-ask-task") && yyjson_get_bool(yyjson_obj_get(x, "block")) && i == n - 1;
    }
    CHECK(seen == 4);
    yyjson_doc_free(d);
    m = ev(EV_SUMMARY);   /* longer than a summary takes: said to be cut, till its item is here whole */
    m->thread = 60; m->i1 = 1; m->seq = 9; m->s1 = yb_strdup("mcp__ycode__send_to_thread"); m->s3 = yb_strdup("{\"thread_id\":60,\"message\":\"a lo");
    apply(m);
    d = view("thread:60");
    CHECK(yyjson_get_bool(yyjson_obj_get(yyjson_obj_get(at(d, "ask", NULL), "own"), "cut")));
    yyjson_doc_free(d);
    item_ev(60, 9, IT_PERMISSION, 0, "{\"thread_id\":60,\"message\":\"a long one\"}", "mcp__ycode__send_to_thread", NULL, NULL, NULL);
    d = view("thread:60");
    own = yyjson_obj_get(at(d, "ask", NULL), "own");
    CHECK(!yyjson_get_bool(yyjson_obj_get(own, "cut")) && is(yyjson_obj_get(own, "about"), "asks for it") && yyjson_get_int(yyjson_obj_get(own, "thread")) == 60 && yyjson_arr_size(yyjson_obj_get(own, "rows")) == 2);
    yyjson_doc_free(d);
    m = ev(EV_SUMMARY);   /* another server's tool: not ycode's words */
    m->thread = 60; m->i1 = 1; m->seq = 10; m->s1 = yb_strdup("mcp__other__read_thread"); m->s3 = yb_strdup("{\"thread_id\":60}");
    apply(m);
    d = view("thread:60");
    CHECK(yyjson_is_null(yyjson_obj_get(at(d, "ask", NULL), "own")));
    yyjson_doc_free(d);
    /* a message queued, from another conversation: its card read */
    m = ev(EV_QUEUE);
    m->thread = 60; m->s1 = yb_strdup("[{\"id\":1,\"text\":\"plain\"},{\"id\":2,\"text\":\"All done.\",\"cards\":\"[{\\\"kind\\\":\\\"report\\\",\\\"title\\\":\\\"then\\\",\\\"body_at\\\":0,\\\"body_len\\\":9}]\"}]");
    apply(m);
    d = view("thread:60");
    yyjson_val *q = at(d, "queue", NULL);
    CHECK(yyjson_arr_size(q) == 2 && !yyjson_obj_get(yyjson_arr_get(q, 0), "cards") && is(yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(yyjson_arr_get(q, 1), "cards"), 0), "title"), "then"));
    yyjson_doc_free(d);
}

/* a page asked for while the thread had fewer items than now, and an item whose content went before a view used it (a
 * conversation just opened: its last page comes with its index, the app's rows a moment later): the page does not have
 * the item, so it is asked for again, not taken for the whole and the row a placeholder for good */
static int pages_again;
static void sent_pages(yc_msg *m) {
    if (m->kind == CMD_SUB && m->i1 == RK_PAGE && (m->i3 & RES_FRESH)) pages_again++;
    yc_msg_free(m);
}
static void page_answer(int64_t thread, uint64_t ver, int nitems) {
    yb_buf b = { 0 };
    for (int i = 1; i <= nitems; i++) {
        yc_index_entry e = { .seq = i, .kind = i == 1 ? IT_USER : IT_TOOL, .status = i == 1 ? 0 : YA_TASK_DONE, .ver = (uint64_t)i };
        yc_page_put(&b, &e, i == 1 ? "go" : "other", i == 1 ? 2 : 5, NULL, NULL, NULL, NULL);
    }
    yc_msg *r = ev(EV_RES);
    r->i1 = RK_PAGE; r->thread = thread; r->i3 = RES_SNAP; r->ver = ver; r->blob = b.p; r->nblob = b.len;
    ui_res_apply(r);
    yc_msg_free(r);
}
static void frame_with(const char *a, const char *b) {   /* api.c's: the used views, res' frame ended, what was not used goes */
    ui_res_frame_begin();
    ycc_view_use(a);
    if (b) ycc_view_use(b);
    ui_res_frame_end(0);
    cmodel_trim();
}
static void test_short_page(void) {
    ui_res_test_reset();
    ui_res_hooks(sent_pages);
    cmodel_reset();
    cmodel_res_kinds();
    yc_msg *m = ev(EV_THREAD);
    m->thread = 70; m->project = 1; m->s1 = yb_strdup("new"); m->s2 = yb_strdup("mock");
    apply(m);
    frame_with("thread:70", NULL);
    yb_buf idx = { 0 };
    yc_index_entry e = { .seq = 1, .kind = IT_USER, .ver = 1 };
    yc_index_put(&idx, &e);
    yc_msg *r = ev(EV_RES);
    r->i1 = RK_ITEMS; r->thread = 70; r->i3 = RES_SNAP; r->ver = 1; r->blob = idx.p; r->nblob = idx.len;
    ui_res_apply(r);
    yc_msg_free(r);
    frame_with("thread:70", NULL);   /* (the last page asked for with it) */
    page_answer(70, 1, 1);
    m = ev(EV_ITEM);
    m->thread = 70; m->seq = 2; m->i1 = IT_TOOL; m->i2 = YA_TASK_DONE; m->ver = 2; m->s1 = yb_strdup("other");
    apply(m);
    CHECK(cmodel_item(cmodel_thread(70), 2)->loaded);
    frame_with("thread:70", NULL);
    frame_with("thread:70", NULL);
    CHECK(!cmodel_item(cmodel_thread(70), 2)->loaded);   /* (no view of its rows yet: its content went) */
    pages_again = 0;
    frame_with("thread:70", "item:70:2");
    CHECK(pages_again == 1);
    frame_with("thread:70", "item:70:2");
    CHECK(pages_again == 1);   /* (once, not each frame) */
    page_answer(70, 2, 2);
    CHECK(cmodel_item(cmodel_thread(70), 2)->loaded);
    frame_with("thread:70", "item:70:2");
    CHECK(pages_again == 1 && cmodel_item(cmodel_thread(70), 2)->loaded);
}

/* the host's core started again (another epoch), its versions from 1: an approval it closed must not stay asked, neither by
 * the entry held (its version the greater) nor by the old core's page, which wins while the new one is on its way */
static void approval(int kind, uint64_t ver, int resolved) {
    yb_buf b = { 0 };
    for (int i = 1; i <= 2; i++) {
        yc_index_entry e = { .seq = i, .kind = i == 1 ? IT_USER : IT_PERMISSION, .resolved = i == 2 && resolved, .ver = ver - 2 + (uint64_t)i };
        if (kind == RK_ITEMS) yc_index_put(&b, &e);
        else yc_page_put(&b, &e, i == 1 ? "go" : "", i == 1 ? 2 : 0, i == 1 ? NULL : "Run ls", NULL, NULL, NULL);
    }
    yc_msg *r = ev(EV_RES);
    r->i1 = kind; r->thread = 71; r->i3 = RES_SNAP; r->ver = ver; r->blob = b.p; r->nblob = b.len;
    ui_res_apply(r);
    yc_msg_free(r);
}
static void core_hello(uint64_t epoch) {
    yc_msg *m = ev(EV_HELLO);
    m->i1 = YC_PROTO_VERSION; m->ver = epoch; m->s1 = yb_strdup("{}");
    ui_res_apply(m);   /* (api.c's order) */
    apply(m);
}
static void test_new_core(void) {
    for (int late = 0; late < 2; late++) {   /* the new page right after the index, or some frames later */
        ui_res_test_reset();
        ui_res_hooks(sent_pages);
        cmodel_reset();
        cmodel_res_kinds();
        core_hello(5);
        yc_msg *m = ev(EV_THREAD);
        m->thread = 71; m->project = 1; m->s1 = yb_strdup("asks"); m->s2 = yb_strdup("mock"); m->i2 = 2;
        apply(m);
        frame_with("thread:71", NULL);
        approval(RK_ITEMS, 900, 0);
        frame_with("thread:71", "item:71:2");
        approval(RK_PAGE, 900, 0);
        frame_with("thread:71", "item:71:2");
        const cm_item *it = cmodel_item(cmodel_thread(71), 2);
        CHECK(it && it->loaded && !it->resolved && it->ver == 900);
        core_hello(5);   /* (the link again, the same core: nothing to drop) */
        CHECK(cmodel_item(cmodel_thread(71), 2)->ver == 900);
        core_hello(6);
        it = cmodel_item(cmodel_thread(71), 2);
        CHECK(it && it->loaded && it->title && !strcmp(it->title, "Run ls"));   /* (shown on meanwhile) */
        frame_with("thread:71", "item:71:2");
        approval(RK_ITEMS, 3, 1);
        CHECK(cmodel_item(cmodel_thread(71), 2)->resolved);
        for (int i = 0; i < 3 * late; i++) frame_with("thread:71", "item:71:2");
        CHECK(cmodel_item(cmodel_thread(71), 2)->resolved);
        approval(RK_PAGE, 3, 1);
        frame_with("thread:71", "item:71:2");
        it = cmodel_item(cmodel_thread(71), 2);
        CHECK(it && it->loaded && it->resolved && it->ver == 3);
        yyjson_doc *d = view("item:71:2");
        CHECK(yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "resolved")) == 1);
        yyjson_doc_free(d);
    }
}

/* ---- the remote desktop and the files (client/desk.c) ---- */

static void desk_res(const char *json) { feed_ver++; feed(RK_DESK, 0, 0, NULL, json, strlen(json)); }
static void desk_hello(const char *os, int scope) {
    yc_msg *m = yc_msg_new(EV_HELLO);
    m->i1 = 1;
    m->s1 = yb_printf("{\"machine\":\"m\",\"name\":\"Mac\",\"os\":\"%s\",\"scope\":%d}", os, scope);
    apply(m);
    m = yc_msg_new(EV_LINK);
    m->i1 = YC_LINK_UP;
    apply(m);
}
static yc_msg *desk_step(double now) { double due; return ycc_desk_step(true, "iPhone", now, &due); }
/* the "desk" view's part ("screen", "files", "ask") holds field: value */
static bool desk_says(const char *part, const char *field, const char *value) {
    yyjson_doc *d = view("desk");
    yyjson_val *v = yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(d), part), field);
    bool ok = value ? yyjson_is_str(v) && !strcmp(yyjson_get_str(v), value) : yyjson_is_null(v);
    yyjson_doc_free(d);
    return ok;
}
static void desk_answer(int seq, const char *give, const char *why, const char *route, const char *platform) {
    yc_msg *m = yc_msg_new(EV_DESK);
    m->seq = seq; m->i1 = give ? 1 : 0; m->s1 = yb_strdup(give); m->s2 = yb_strdup(why);
    ycc_desk_event(m, route, platform);
    yc_msg_free(m);
}

static void test_desk(void) {
    ui_res_test_reset();
    ui_res_hooks(sent);
    cmodel_reset();
    ycc_desk_reset();
    ycc_op op;
    CHECK(!parse("{\"op\":\"desk_open\",\"seq\":4,\"want\":\"files\"}", &op) && op.kind == YCC_OP_DESK && op.n == 4 && op.a);
    ycc_op_free(&op);
    CHECK(!parse("{\"op\":\"desk_open\",\"seq\":4,\"want\":\"screen\"}", &op) && op.kind == YCC_OP_DESK && !op.a);
    ycc_op_free(&op);
    CHECK(parse("{\"op\":\"desk_open\",\"seq\":0,\"want\":\"screen\"}", &op) && parse("{\"op\":\"desk_open\",\"seq\":4,\"want\":\"x\"}", &op) && parse("{\"op\":\"desk_open\",\"seq\":4}", &op));
    const char *key = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    char route[200], give[600], num[600];
    yb_snprintf(route, sizeof route, "direct:192.168.1.5:47391:%s", key);
    yb_snprintf(give, sizeof give, "{\"msg\":\"give\",\"id\":1,\"ok\":true,\"token\":\"%s\",\"perms\":127,\"ttl\":60,\"port\":47392,\"psk\":\"%s\"}", key, key);
    yb_snprintf(num, sizeof num, "{\"msg\":\"give\",\"id\":1,\"ok\":true,\"token\":\"%s\",\"perms\":65,\"ttl\":60,\"number\":123456789,\"code\":\"ABCD\"}", key);
    double now = yb_now();
    /* asked before the link and the resource are here: it waits, then goes */
    ycc_desk_ask(1, false);
    CHECK(!desk_step(now) && desk_says("ask", "state", "waiting"));
    desk_hello("macos", YC_SCOPE_FULL);
    CHECK(!desk_step(now));
    desk_res("{\"allow\":true,\"can\":true,\"running\":false,\"why\":\"\",\"perms\":127}");   /* its agent starting: waited for */
    CHECK(!desk_step(now) && desk_says("screen", "why", NULL));
    desk_res("{\"allow\":true,\"can\":true,\"running\":true,\"why\":\"\",\"perms\":127}");
    yc_msg *m = desk_step(now);
    CHECK(m && m->kind == CMD_DESK_OPEN && m->i2 == 127 && !strcmp(m->s2, "iPhone"));
    int seq = m ? m->seq : 0;
    yc_msg_free(m);
    CHECK(!desk_step(now));                                         /* once */
    desk_answer(seq + 1, give, NULL, route, NULL);                  /* another's answer */
    CHECK(desk_says("ask", "state", "waiting"));
    /* the link away and back: the answer is lost, so it is asked again under another number */
    m = yc_msg_new(EV_LINK); m->i1 = YC_LINK_CONNECTING; apply(m);
    CHECK(!desk_step(now));
    m = yc_msg_new(EV_LINK); m->i1 = YC_LINK_UP; apply(m);
    m = desk_step(now);
    CHECK(m && m->seq != seq);
    desk_answer(seq, give, NULL, route, NULL);
    CHECK(desk_says("ask", "state", "waiting"));
    seq = m ? m->seq : 0;
    yc_msg_free(m);
    desk_answer(seq, give, NULL, route, NULL);
    CHECK(desk_says("ask", "state", "ready"));
    size_t n = 0;
    char *doc = ycc_view_build("desk", &n);
    CHECK(!strstr(doc, "token") && !strstr(doc, key));              /* the secret is not in the view */
    free(doc);
    CHECK(!ycc_desk_take_give(2, &n));
    char *t = ycc_desk_take_give(1, &n);
    yyjson_doc *d = t ? yyjson_read(t, n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    CHECK(d && !strcmp(yyjson_get_str(yyjson_obj_get(o, "give")), give) && !strcmp(yyjson_get_str(yyjson_obj_get(o, "host")), "192.168.1.5") && yyjson_is_null(yyjson_obj_get(o, "platform")));
    yyjson_doc_free(d);
    free(t);
    CHECK(!ycc_desk_take_give(1, &n));                              /* once */
    /* the files, by number */
    ycc_desk_ask(2, true);
    m = desk_step(now);
    CHECK(m && m->i2 == 65);
    if (m) desk_answer(m->seq, num, NULL, "npf:0011223344556677:99", "{\"config\":1}");
    yc_msg_free(m);
    t = ycc_desk_take_give(2, &n);
    CHECK(t && strstr(t, "{\\\"config\\\":1}") && strstr(t, "\"host\":null"));
    free(t);
    /* a grant nobody takes goes after a while */
    ycc_desk_ask(3, true);
    m = desk_step(now);
    if (m) desk_answer(m->seq, give, NULL, route, NULL);
    yc_msg_free(m);
    CHECK(!desk_step(now + YCC_DESK_KEEP_S + 2) && desk_says("ask", "why", "core-desk-timeout") && !ycc_desk_take_give(3, &n));
    /* by a platform, the computer's desktop not on it yet; the files asked and not given */
    ycc_desk_ask(4, false);
    m = desk_step(yb_now());
    if (m) desk_answer(m->seq, give, NULL, "npf:0011223344556677:99", "{}");
    yc_msg_free(m);
    CHECK(desk_says("ask", "why", "core-desk-platform"));
    ycc_desk_ask(5, false);
    m = desk_step(yb_now());
    if (m) desk_answer(m->seq, NULL, "core-desk-screen", route, NULL);
    yc_msg_free(m);
    CHECK(desk_says("ask", "why", "core-desk-screen") && desk_says("ask", "state", "no"));
    /* no answer; no link; another computer */
    ycc_desk_ask(6, false);
    yc_msg_free(desk_step(yb_now()));
    CHECK(!desk_step(yb_now() + YCC_DESK_ASK_S + 1) && desk_says("ask", "why", "core-desk-timeout"));
    ycc_desk_ask(7, false);
    double due;
    CHECK(!ycc_desk_step(false, "x", yb_now(), &due) && desk_says("ask", "why", "ycc-not-connected"));
    ycc_desk_ask(8, false);
    ycc_desk_reset();
    CHECK(desk_says("ask", "why", "ycc-not-connected"));
    ycc_desk_cancel();
    yyjson_doc *cd = view("desk");
    CHECK(yyjson_is_null(yyjson_obj_get(yyjson_doc_get_root(cd), "ask")));
    yyjson_doc_free(cd);
    /* what cannot, and why */
    desk_res("{\"allow\":false,\"can\":true,\"running\":false,\"why\":\"\",\"perms\":127}");
    CHECK(desk_says("screen", "why", "ycc-desk-off") && desk_says("files", "why", "ycc-desk-off"));
    ycc_desk_ask(9, false);
    CHECK(!desk_step(yb_now()) && desk_says("ask", "why", "ycc-desk-off"));
    desk_res("{\"allow\":true,\"can\":true,\"running\":true,\"why\":\"\"}");                /* a core from before the files */
    CHECK(desk_says("screen", "why", NULL) && desk_says("files", "why", "ycc-desk-files-old"));
    ycc_desk_ask(10, false);
    m = desk_step(yb_now());
    CHECK(m && m->i2 == 63);
    yc_msg_free(m);
    desk_res("{\"allow\":true,\"can\":true,\"running\":true,\"why\":\"\",\"perms\":63}");   /* its Windows service is an older one's */
    CHECK(desk_says("files", "why", "core-desk-files-old"));
    desk_res("{\"allow\":true,\"can\":true,\"running\":false,\"why\":\"no luck\",\"perms\":127}");
    CHECK(desk_says("screen", "why", "core-desk-failed"));
    desk_res("{\"allow\":false,\"can\":false}");
    CHECK(desk_says("screen", "why", "core-desk-os"));
    desk_res("not json");
    CHECK(desk_says("screen", "why", NULL));
    /* a phone that may only look */
    desk_hello("windows", YC_SCOPE_VIEW);
    desk_res("{\"allow\":true,\"can\":true,\"running\":true,\"why\":\"\",\"perms\":127}");
    CHECK(desk_says("screen", "why", NULL) && desk_says("files", "why", "ycc-desk-files-view"));
    ycc_desk_ask(11, false);
    m = desk_step(yb_now());
    CHECK(m && m->i2 == 1);
    yc_msg_free(m);
    /* a core that does not know the resource: an older one, or Linux's */
    yc_msg *r = yc_msg_new(EV_RES);
    r->i1 = RK_DESK; r->i3 = RES_ERROR;
    r->blob = yb_strdup("core-no-resource"); r->nblob = strlen(r->blob);
    ui_res_apply(r);
    yc_msg_free(r);
    CHECK(desk_says("screen", "why", "ycc-desk-old"));
    desk_hello("linux", YC_SCOPE_FULL);
    CHECK(desk_says("screen", "why", "core-desk-os") && desk_says("files", "why", "core-desk-os"));
    ycc_desk_reset();
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    char dir[512];
    const char *tmp = getenv("TMPDIR");
    yb_snprintf(dir, sizeof dir, "%s/ycode-client-unit-%d", tmp && *tmp ? tmp : "/tmp", (int)uv_os_getpid());
    test_routes();
    test_cmds();
    test_store(dir);
    test_secrets(dir);
    test_model();
    test_term();
    test_res_views();
    test_highlight();
    test_toolrow();
    test_runs();
    test_activity();
    test_translate();
    test_bots();
    test_questions();
    test_started_by();
    test_own();
    test_short_page();
    test_new_core();
    test_desk();
    test_vcache(dir);
    char rm[600];
    yb_snprintf(rm, sizeof rm, "rm -rf '%s'", dir);
    if (system(rm)) {}
    printf("client unit: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
