/* The relay nodes probed from this host (docs/design/remote/platform.md "中转节点：按套餐、探测、切换"; the platform's
 * nodes.go): the helper (host.c) asks the platform for the nodes (relay_nodes: its account's plan says which are in
 * it), this sends each one's UDP relay address YC_PROBE_COUNT probes of 16 bytes ("YCPROBE1" + nonce) a little apart,
 * and the answers ("YCPROBR" | load | nonce) give the round trip (the median) and the loss. The result goes to
 * remote/nodes.json (the settings page's list, through RK_REMOTE) and, as a report, back to the platform (the user
 * page shows it). One round at a time; the helper's loop only. */
#include "core/remote/hostprobe.h"
#include "base/util.h"
#include "os/fs.h"
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YC_PROBE_NODES 64        /* nodes probed a round; the rest left out (and not listed) */
#define YC_PROBE_COUNT 5         /* probes a node */
#define YC_PROBE_GAP_MS 200      /* between a node's probes */
#define YC_PROBE_WAIT_MS 1500    /* after the last probe, for the late answers */

typedef struct {
    char id[48], name[96], region[64], region_en[64], region_zh[64], addr[64];
    bool in_plan, online;
    int load;                    /* the platform's (percent), then the node's own answer's */
    struct sockaddr_storage sa;
    bool have_sa;
    double sent[YC_PROBE_COUNT]; /* yb_now() at each send; 0 not sent */
    double rtt[YC_PROBE_COUNT];  /* ms; < 0 no answer */
} node;

static struct {
    uv_loop_t *loop;
    char path[1024];
    bool busy, init;
    uv_udp_t sock;
    uv_timer_t timer;
    node nodes[YC_PROBE_NODES];
    int n, sent_rounds;
    uint8_t salt[6];             /* this round's: answers of an older round are not counted */
    yc_probe_done done;
    void *user;
    /* the last round's results (a list refreshed between rounds keeps them), and the account's choice as the
     * platform last said it */
    struct { char id[48]; int rtt, loss; } last[YC_PROBE_NODES];
    int nlast;
    char pref[48], pref_name[96], pref_prev[48], pref_by[96], pref_state[16];
    int64_t pref_at;
} P;

void yc_probe_init(uv_loop_t *loop, const char *data_dir) {
    P.loop = loop;
    yb_snprintf(P.path, sizeof P.path, "%s/remote/nodes.json", data_dir);
}

static void on_alloc(uv_handle_t *h, size_t want, uv_buf_t *b) {
    (void)h; (void)want;
    static char buf[64];         /* (an answer is 16 bytes: anything longer is not one) */
    *b = uv_buf_init(buf, sizeof buf);
}

static void on_recv(uv_udp_t *u, ssize_t nread, const uv_buf_t *b, const struct sockaddr *from, unsigned flags) {
    (void)u; (void)from; (void)flags;
    if (nread != 16 || memcmp(b->base, "YCPROBR", 7) || !P.busy) return;
    const uint8_t *nonce = (const uint8_t *)b->base + 8;   /* node index, probe, salt */
    int i = nonce[0], k = nonce[1];
    if (i >= P.n || k >= YC_PROBE_COUNT || memcmp(nonce + 2, P.salt, sizeof P.salt) || P.nodes[i].sent[k] == 0 || P.nodes[i].rtt[k] >= 0) return;
    P.nodes[i].rtt[k] = (yb_now() - P.nodes[i].sent[k]) * 1000.0;
    P.nodes[i].load = (uint8_t)b->base[7] <= 100 ? (uint8_t)b->base[7] : 100;
}

static int cmp_d(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

static void cp(char *dst, size_t cap, yyjson_val *v);
static bool parse_addr(const char *s, struct sockaddr_storage *out);

/* nodes.json from P.nodes: the round's own results (probed), or the last round's for the same node */
static void write_nodes(bool probed, char **report_out) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL), *r = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d), *ro = yyjson_mut_obj(r), *rarr = yyjson_mut_arr(r);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_doc_set_root(r, ro);
    yyjson_mut_obj_add_int(d, o, "at", (int64_t)yb_now());
    yyjson_mut_obj_add_strcpy(d, o, "pref", P.pref);
    yyjson_mut_obj_add_strcpy(d, o, "pref_name", P.pref_name);
    yyjson_mut_obj_add_strcpy(d, o, "pref_prev", P.pref_prev);
    yyjson_mut_obj_add_strcpy(d, o, "pref_by", P.pref_by);
    yyjson_mut_obj_add_strcpy(d, o, "pref_state", P.pref_state);
    yyjson_mut_obj_add_int(d, o, "pref_at", P.pref_at);
    int nlast = 0;
    for (int i = 0; i < P.n; i++) {
        node *x = &P.nodes[i];
        int rtt = -1, loss = 100;
        if (probed) {
            double got[YC_PROBE_COUNT];
            int ng = 0;
            for (int k = 0; k < YC_PROBE_COUNT; k++) if (x->sent[k] > 0 && x->rtt[k] >= 0) got[ng++] = x->rtt[k];
            yb_qsort(got, (size_t)ng, sizeof *got, cmp_d);
            rtt = ng ? (int)(got[ng / 2] + 0.5) : -1;
            loss = x->have_sa ? (YC_PROBE_COUNT - ng) * 100 / YC_PROBE_COUNT : 100;
            yb_snprintf(P.last[nlast].id, sizeof P.last[0].id, "%s", x->id);
            P.last[nlast].rtt = rtt; P.last[nlast].loss = loss; nlast++;
        } else for (int k = 0; k < P.nlast; k++) if (!strcmp(P.last[k].id, x->id)) { rtt = P.last[k].rtt; loss = P.last[k].loss; }
        yyjson_mut_val *e = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, e, "id", x->id);
        yyjson_mut_obj_add_strcpy(d, e, "name", x->name);
        if (x->region[0]) yyjson_mut_obj_add_strcpy(d, e, "region", x->region);
        if (x->region_en[0]) yyjson_mut_obj_add_strcpy(d, e, "region_en", x->region_en);
        if (x->region_zh[0]) yyjson_mut_obj_add_strcpy(d, e, "region_zh", x->region_zh);
        yyjson_mut_obj_add_bool(d, e, "in_plan", x->in_plan);
        yyjson_mut_obj_add_bool(d, e, "online", x->online);
        yyjson_mut_obj_add_int(d, e, "load", x->load);
        yyjson_mut_obj_add_int(d, e, "rtt_ms", rtt);
        yyjson_mut_obj_add_int(d, e, "loss", loss);
        yyjson_mut_arr_append(arr, e);
        if (probed && x->have_sa) {
            yyjson_mut_val *re = yyjson_mut_obj(r);
            yyjson_mut_obj_add_strcpy(r, re, "id", x->id);
            yyjson_mut_obj_add_int(r, re, "rtt_ms", rtt);
            yyjson_mut_obj_add_int(r, re, "loss", loss);
            yyjson_mut_arr_append(rarr, re);
        }
    }
    yyjson_mut_obj_add_val(d, o, "nodes", arr);
    yyjson_mut_obj_add_val(r, ro, "results", rarr);
    if (probed) P.nlast = nlast;
    size_t len = 0;
    char *json = yyjson_mut_write(d, 0, &len), *report = yyjson_mut_write(r, 0, NULL);
    if (json) yb_fs_write_atomic(P.path, json, len, YB_FS_FILE_PRIVATE, NULL);
    free(json);
    yyjson_mut_doc_free(d); yyjson_mut_doc_free(r);
    if (report_out) *report_out = report; else free(report);
}

static void finish(void) {
    uv_udp_recv_stop(&P.sock);
    char *report = NULL;
    write_nodes(true, &report);
    P.busy = false;
    if (P.done) P.done(P.user, report ? report : "{\"results\":[]}");
    free(report);
}

/* the platform's answer (relay_nodes, relay_pref_set: {pref..., nodes:[...]}, or its message with them in "data")
 * into P.nodes and the choice; false: no list in it */
static bool take_list(const char *reply, size_t len) {
    yyjson_doc *d = reply ? yyjson_read(reply, len, 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d);
    if (!yyjson_is_arr(yyjson_obj_get(root, "nodes")) && yyjson_is_obj(yyjson_obj_get(root, "data"))) root = yyjson_obj_get(root, "data");
    yyjson_val *arr = yyjson_obj_get(root, "nodes");
    if (!yyjson_is_arr(arr)) { yyjson_doc_free(d); return false; }
    cp(P.pref, sizeof P.pref, yyjson_obj_get(root, "pref"));
    cp(P.pref_name, sizeof P.pref_name, yyjson_obj_get(root, "pref_name"));
    cp(P.pref_prev, sizeof P.pref_prev, yyjson_obj_get(root, "pref_prev"));
    cp(P.pref_by, sizeof P.pref_by, yyjson_obj_get(root, "pref_by"));
    cp(P.pref_state, sizeof P.pref_state, yyjson_obj_get(root, "pref_state"));
    P.pref_at = yyjson_get_sint(yyjson_obj_get(root, "pref_at"));
    memset(P.nodes, 0, sizeof P.nodes);
    P.n = 0;
    size_t idx, max;
    yyjson_val *e;
    yyjson_arr_foreach(arr, idx, max, e) {
        if (P.n >= YC_PROBE_NODES) break;
        node *x = &P.nodes[P.n];
        cp(x->id, sizeof x->id, yyjson_obj_get(e, "id"));
        if (!x->id[0]) continue;
        cp(x->name, sizeof x->name, yyjson_obj_get(e, "name"));
        cp(x->region, sizeof x->region, yyjson_obj_get(e, "region"));
        cp(x->region_en, sizeof x->region_en, yyjson_obj_get(e, "region_en"));
        cp(x->region_zh, sizeof x->region_zh, yyjson_obj_get(e, "region_zh"));
        cp(x->addr, sizeof x->addr, yyjson_obj_get(e, "probe"));
        x->in_plan = yyjson_get_bool(yyjson_obj_get(e, "in_plan"));
        x->online = yyjson_get_bool(yyjson_obj_get(e, "online"));
        x->load = (int)yyjson_get_int(yyjson_obj_get(e, "load"));
        x->have_sa = x->online && x->addr[0] && parse_addr(x->addr, &x->sa);
        for (int k = 0; k < YC_PROBE_COUNT; k++) x->rtt[k] = -1;
        P.n++;
    }
    yyjson_doc_free(d);
    return true;
}

bool yc_probe_list(const char *reply, size_t len) {
    if (P.busy || !P.loop || !take_list(reply, len)) return false;   /* (a round running writes its own when over) */
    write_nodes(false, NULL);
    return true;
}

static void on_sent(uv_udp_send_t *s, int status) { (void)status; free(s); }

/* each tick: the next probe of every node, then the wait for the last answers */
static void on_tick(uv_timer_t *t) {
    (void)t;
    if (P.sent_rounds >= YC_PROBE_COUNT) { finish(); return; }
    int k = P.sent_rounds++;
    for (int i = 0; i < P.n; i++) {
        node *x = &P.nodes[i];
        if (!x->have_sa) continue;
        uv_udp_send_t *s = malloc(sizeof *s + 16);
        if (!s) abort();
        char *pkt = (char *)(s + 1);
        memcpy(pkt, "YCPROBE1", 8);
        pkt[8] = (char)i; pkt[9] = (char)k;
        memcpy(pkt + 10, P.salt, sizeof P.salt);
        uv_buf_t b = uv_buf_init(pkt, 16);
        x->sent[k] = yb_now();
        if (uv_udp_send(s, &P.sock, &b, 1, (const struct sockaddr *)&x->sa, on_sent) != 0) { free(s); x->sent[k] = 0; }
    }
    uv_timer_start(&P.timer, on_tick, P.sent_rounds >= YC_PROBE_COUNT ? YC_PROBE_WAIT_MS : YC_PROBE_GAP_MS, 0);
}

/* "1.2.3.4:3478" or "[::1]:3478" */
static bool parse_addr(const char *s, struct sockaddr_storage *out) {
    char host[64];
    const char *colon = strrchr(s, ':');
    if (!colon || colon == s || strlen(s) >= sizeof host) return false;
    int port = atoi(colon + 1);
    if (port <= 0 || port > 65535) return false;
    if (s[0] == '[') {
        if (colon[-1] != ']') return false;
        yb_snprintf(host, sizeof host, "%.*s", (int)(colon - s - 2), s + 1);
        return uv_ip6_addr(host, port, (struct sockaddr_in6 *)out) == 0;
    }
    yb_snprintf(host, sizeof host, "%.*s", (int)(colon - s), s);
    return uv_ip4_addr(host, port, (struct sockaddr_in *)out) == 0;
}

static void cp(char *dst, size_t cap, yyjson_val *v) {
    const char *s = yyjson_get_str(v);
    yb_snprintf(dst, cap, "%s", s ? s : "");
    for (char *c = dst; *c; c++) if ((unsigned char)*c < 0x20) *c = ' ';
}

bool yc_probe_run(const char *reply, size_t len, yc_probe_done done, void *user) {
    if (P.busy || !P.loop) return false;
    if (!take_list(reply, len)) return false;
    if (!P.init) {
        struct sockaddr_in any;
        uv_ip4_addr("0.0.0.0", 0, &any);
        if (uv_udp_init(P.loop, &P.sock) != 0 || uv_udp_bind(&P.sock, (const struct sockaddr *)&any, 0) != 0) return false;
        uv_timer_init(P.loop, &P.timer);
        P.init = true;
    }
    uv_random(NULL, NULL, P.salt, sizeof P.salt, 0, NULL);
    P.busy = true;
    P.sent_rounds = 0;
    P.done = done;
    P.user = user;
    uv_udp_recv_start(&P.sock, on_alloc, on_recv);
    on_tick(NULL);
    return true;
}

void yc_probe_close(void) {
    if (!P.init) return;
    uv_timer_stop(&P.timer);
    uv_close((uv_handle_t *)&P.timer, NULL);
    uv_close((uv_handle_t *)&P.sock, NULL);
    P.init = P.busy = false;
}
