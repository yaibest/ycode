/* The phone apps' library against a real host (plan 17 step 2's gate; tests/run.sh, docs/mobile.md "测试"): what an
 * app does, through include/ycode_client.h only, with the host's mock agent:
 *
 *   ycode_clientcheck <host> <port> <direct key> <data dir>
 *
 *   ycode_clientcheck desk <host> <port> <direct key> <data dir> screen|files
 *
 * asks for the remote desktop's grant and prints what ycc_desk_take gave ("desk: {...}"), or why not ("desk no: <id>").
 *
 *   ycode_clientcheck quick <host> <port> <direct key> <data dir>
 *
 * comes and goes eight times, let go of before the host has taken it to its core (a host with YCODE_TEST_HOST_SLOW), then
 * stays: it must still be there.
 *
 * The first adds the host as a direct environment, waits for its projects, starts a thread, answers its permission request,
 * reads the streamed answer item by item, then a slow turn is stopped. Prints "clientcheck: <step> ok" a line each and
 * "clientcheck: all ok" at the end; exit 1 at the first step that does not come within its time. */
#include "ycode_client.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

static ycc *C;
static int wakes;
static void on_wake(void *user) { (void)user; wakes++; }   /* (the test polls; an app would go to its main thread) */

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void nap(void) { struct timespec t = { 0, 20 * 1000 * 1000 }; nanosleep(&t, NULL); }

/* the apps read a document again only when its version is another than the one they hold (Client.swift, Client.kt: load), and
 * they hold it past the page's end: a key's versions only grow, also when it is let go of and used again (counted from 1
 * again, a new document could have the held one's version: the page then showed the old one for good) */
static void same_version(const char *key, uint64_t ver, const char *j, size_t n) {
    static struct { char key[64]; uint64_t ver, hash; } held[32];
    uint64_t h = 1469598103934665603u;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)j[i]) * 1099511628211u;
    int at = 0;
    while (at < 32 && held[at].key[0] && strcmp(held[at].key, key)) at++;
    if (at == 32) return;   /* (more keys than are followed: not looked at) */
    if (held[at].key[0] && (ver < held[at].ver || (ver == held[at].ver && held[at].hash != h))) {
        printf("clientcheck: FAILED: \"%s\" is at version %llu after %llu\n", key, (unsigned long long)ver, (unsigned long long)held[at].ver);
        exit(1);
    }
    snprintf(held[at].key, sizeof held[at].key, "%s", key);
    held[at].ver = ver;
    held[at].hash = h;
}

static yyjson_doc *doc(const char *key) {
    size_t n = 0;
    uint64_t ver = 0;
    char *j = ycc_view(C, key, &n, &ver);
    if (!j) return NULL;
    same_version(key, ver, j, n);
    yyjson_doc *d = yyjson_read(j, n, 0);
    ycc_free(j);
    return d;
}

static void cmd(const char *json) { if (!ycc_cmd(C, json, strlen(json))) { printf("clientcheck: a command refused\n"); exit(1); } }

static void fail(const char *step) {
    printf("clientcheck: %s FAILED\n", step);
    yyjson_doc *d = doc("app");
    char *s = d ? yyjson_write(d, 0, NULL) : NULL;
    printf("clientcheck: app %s\n", s ? s : "(none)");
    free(s);
    yyjson_doc_free(d);
    exit(1);
}

/* waits until test(key's root) says yes, at most secs */
static bool wait_for(const char *key, double secs, bool (*test)(yyjson_val *root, void *u), void *u) {
    double end = now_s() + secs;
    while (now_s() < end) {
        char ch[16][YCC_KEY_MAX];
        ycc_changes(C, ch, 16);
        yyjson_doc *d = doc(key);
        bool ok = d && test(yyjson_doc_get_root(d), u);
        yyjson_doc_free(d);
        if (ok) return true;
        nap();
    }
    return false;
}

static bool linked(yyjson_val *r, void *u) { (void)u; yyjson_val *l = yyjson_obj_get(r, "link"); return !strcmp(yyjson_get_str(yyjson_obj_get(l, "state")) ? yyjson_get_str(yyjson_obj_get(l, "state")) : "", "up") && yyjson_is_obj(yyjson_obj_get(r, "host")); }
static bool unlinked(yyjson_val *r, void *u) { return !linked(r, u); }
static bool thread_count(yyjson_val *r, void *u) { yyjson_val *t = yyjson_obj_get(r, "threads"); if (!yyjson_is_arr(t)) return false; *(int *)u = (int)yyjson_arr_size(t); return true; }
static bool thread_count_at_least(yyjson_val *r, void *u) { yyjson_val *t = yyjson_obj_get(r, "threads"); return yyjson_is_arr(t) && (int)yyjson_arr_size(t) >= *(int *)u; }
static bool has_project(yyjson_val *r, void *u) { yyjson_val *p = yyjson_arr_get(yyjson_obj_get(r, "projects"), 0); if (!p) return false; *(long long *)u = yyjson_get_sint(yyjson_obj_get(p, "id")); return true; }
static bool has_thread(yyjson_val *r, void *u) { yyjson_val *t = yyjson_arr_get(yyjson_obj_get(r, "threads"), 0); if (!t) return false; *(long long *)u = yyjson_get_sint(yyjson_obj_get(t, "id")); return true; }
static bool asks(yyjson_val *r, void *u) { yyjson_val *a = yyjson_obj_get(r, "ask"); if (!yyjson_is_obj(a)) return false; *(long long *)u = yyjson_get_sint(yyjson_obj_get(a, "seq")); return true; }
static bool idle_after(yyjson_val *r, void *u) {
    int turns = *(int *)u;
    const char *st = yyjson_get_str(yyjson_obj_get(r, "status"));
    return st && !strcmp(st, "idle") && yyjson_get_int(yyjson_obj_get(r, "turns")) >= turns && !yyjson_is_obj(yyjson_obj_get(r, "ask"));
}
static bool running(yyjson_val *r, void *u) { (void)u; const char *st = yyjson_get_str(yyjson_obj_get(r, "status")); return st && !strcmp(st, "running") && !yyjson_is_obj(yyjson_obj_get(r, "ask")); }
static bool indexed(yyjson_val *r, void *u) { *(long long *)u = yyjson_get_sint(yyjson_obj_get(r, "count")); return yyjson_get_bool(yyjson_obj_get(r, "indexed")) && *(long long *)u > 0; }

typedef struct { const char *want; } text_want;
static bool item_text(yyjson_val *r, void *u) {
    const char *t = yyjson_get_str(yyjson_obj_get(r, "text"));
    return yyjson_get_bool(yyjson_obj_get(r, "loaded")) && t && strstr(t, ((text_want *)u)->want);
}

/* the thread's items shown (as an app's list would: the last page's entries, each item's key): the first text item
 * whose text has want, within secs */
static bool answer_has(long long thread, const char *want, double secs) {
    double end = now_s() + secs;
    char key[YCC_KEY_MAX], used[64][YCC_KEY_MAX];
    int nused = 0;
    bool found = false;
    while (now_s() < end && !found) {
        long long count = 0;
        snprintf(key, sizeof key, "thread:%lld", thread);
        if (!wait_for(key, 5, indexed, &count)) break;
        int page = (int)((count - 1) / 64);
        snprintf(key, sizeof key, "page:%lld:%d", thread, page);
        bool fresh = true;
        for (int i = 0; i < nused; i++) if (!strcmp(used[i], key)) fresh = false;
        if (fresh && nused < 64) { ycc_use(C, key); snprintf(used[nused++], YCC_KEY_MAX, "%s", key); }
        yyjson_doc *d = doc(key);
        yyjson_val *e, *entries = d ? yyjson_obj_get(yyjson_doc_get_root(d), "entries") : NULL;
        size_t i, max;
        yyjson_arr_foreach(entries, i, max, e) {
            if (yyjson_get_int(yyjson_obj_get(e, "kind")) != 2) continue;   /* IT_TEXT */
            char ik[YCC_KEY_MAX];
            snprintf(ik, sizeof ik, "item:%lld:%lld", thread, (long long)yyjson_get_sint(yyjson_obj_get(e, "seq")));
            fresh = true;
            for (int k = 0; k < nused; k++) if (!strcmp(used[k], ik)) fresh = false;
            if (fresh && nused < 64) { ycc_use(C, ik); snprintf(used[nused++], YCC_KEY_MAX, "%s", ik); }
            text_want w = { want };
            if (wait_for(ik, 0.3, item_text, &w)) found = true;
        }
        yyjson_doc_free(d);
        if (!found) nap();
    }
    for (int i = 0; i < nused; i++) ycc_drop(C, used[i]);
    return found;
}

/* waits until key's document (as text) holds needle, at most secs */
static bool wait_text(const char *key, const char *needle, double secs) {
    double end = now_s() + secs;
    while (now_s() < end) {
        char ch[16][YCC_KEY_MAX];
        ycc_changes(C, ch, 16);
        size_t n = 0;
        char *j = ycc_view(C, key, &n, NULL);
        bool ok = j && strstr(j, needle);
        ycc_free(j);
        if (ok) return true;
        nap();
    }
    return false;
}

static long long int_of(const char *key, const char *field) {
    yyjson_doc *d = doc(key);
    long long v = d ? yyjson_get_sint(yyjson_obj_get(yyjson_doc_get_root(d), field)) : 0;
    yyjson_doc_free(d);
    return v;
}

/* a view for as long as the check needs it */
static bool see(const char *key, const char *needle, double secs) { ycc_use(C, key); bool ok = wait_text(key, needle, secs); ycc_drop(C, key); return ok; }

/* the terminal's bytes until they hold needle (they are an echo of what was typed too: the command's output is what is
 * looked for, so needle is what only the output has) */
static bool term_sees(long long root, const char *needle, double secs, bool *exited) {
    static char got[1 << 16];
    static size_t have;
    double end = now_s() + secs;
    while (now_s() < end) {
        int status = 0;
        char buf[4096];
        size_t n = ycc_term_read(C, root, 0, buf, sizeof buf, exited, &status);
        if (n) {
            if (have + n >= sizeof got) have = 0;
            memcpy(got + have, buf, n);
            have += n;
            got[have] = 0;
            if (strstr(got, needle)) return true;
        } else if (*exited) return false;
        else nap();
    }
    return false;
}

/* the host away long enough for libnpf's delays to grow (through a platform: a call refused at once, its delay doubling
 * to 2 minutes; direct: a call is tried for some 14 s and gets through once the host is back), back, and "reconnect":
 * tried now, not after the delay (docs/remote.md "重连"). YCODE_CHECK_YCODE (the ycode to run) and YCODE_CHECK_HOST_DATA
 * (the host's data folder) from tests/run.sh; without them this step is left out */
/* the host's ycode run with these words: YCODE_CHECK_HOST_CMD (a host elsewhere: "ssh 102windev C:\\...\\ycode.exe"),
 * else YCODE_CHECK_YCODE on the data folder YCODE_CHECK_HOST_DATA; out (cap) its output when asked for */
static bool host_run(const char *words, char *out, size_t cap) {
    const char *hc = getenv("YCODE_CHECK_HOST_CMD"), *yb = getenv("YCODE_CHECK_YCODE"), *hd = getenv("YCODE_CHECK_HOST_DATA");
    char sh[2048];
    if (hc) snprintf(sh, sizeof sh, "%s %s 2>&1", hc, words);
    else snprintf(sh, sizeof sh, "YCODE_DATA_DIR='%s' '%s' %s 2>&1", hd, yb, words);
    FILE *f = popen(sh, "r");
    if (!f) return false;
    size_t n = 0;
    char buf[1024];
    for (size_t k; (k = fread(buf, 1, sizeof buf, f)) > 0;)
        if (out && n + 1 < cap) { size_t c = k < cap - 1 - n ? k : cap - 1 - n; memcpy(out + n, buf, c); n += c; }
    if (out) out[n] = 0;
    return pclose(f) == 0;
}

static void host_away_and_back(void) {
    const char *hc = getenv("YCODE_CHECK_HOST_CMD"), *yb = getenv("YCODE_CHECK_YCODE"), *hd = getenv("YCODE_CHECK_HOST_DATA");
    if (!hc && (!yb || !hd)) { printf("clientcheck: host away and back: left out (no YCODE_CHECK_YCODE)\n"); return; }
    double ta = now_s();
    if (!host_run("remote disable", NULL, 0)) fail("remote disable");
    if (!wait_for("app", 60, unlinked, NULL)) fail("down with the host away");
    printf("clientcheck: host away: down seen in %.0f ms\n", (now_s() - ta) * 1000);
    double away = now_s();
    while (now_s() - away < 24) nap();   /* (libnpf's delays past 8 s by now) */
    if (!host_run("remote enable", NULL, 0)) fail("remote enable");
    /* back: listening, and on a platform online again (its status) */
    for (double back = now_s(); now_s() - back < 30;) {
        char buf[2048] = "";
        host_run("remote status", buf, sizeof buf);
        bool platform = strstr(buf, "\"platform\":\"") != NULL;
        if (!platform ? now_s() - back > 1.5 : strstr(buf, "\"online\":true") != NULL) break;
        nap();
    }
    yyjson_doc *d = doc("app");
    bool up = d && linked(yyjson_doc_get_root(d), NULL);
    yyjson_doc_free(d);
    if (up) { printf("clientcheck: host away and back: up before it was asked (libnpf's own retry)\n"); return; }
    double tk = now_s();
    cmd("{\"op\":\"reconnect\"}");
    if (!wait_for("app", 6, linked, NULL)) fail("up at once after reconnect");
    printf("clientcheck: host away and back, reconnect ok (%.0f ms after it)\n", (now_s() - tk) * 1000);
}

/* the host's core killed while an approval waits, and started again: the new core closed the approval, and the phone, with
 * its row on the screen, must show that (its versions begin again: client/model.c, EV_HELLO) */
static bool shown_open(yyjson_val *r, void *u) { (void)u; return yyjson_get_bool(yyjson_obj_get(r, "loaded")) && !yyjson_get_int(yyjson_obj_get(r, "resolved")); }
static bool shown_closed(yyjson_val *r, void *u) { (void)u; return yyjson_get_bool(yyjson_obj_get(r, "loaded")) && yyjson_get_int(yyjson_obj_get(r, "resolved")); }
static void core_again(long long thread, const char *key) {
    const char *yb = getenv("YCODE_CHECK_YCODE"), *hd = getenv("YCODE_CHECK_HOST_DATA");
    if (!yb || !hd) { printf("clientcheck: the core started again: left out (no YCODE_CHECK_YCODE)\n"); return; }
    char c[1200], ik[YCC_KEY_MAX], pk[YCC_KEY_MAX];
    long long seq = 0, count = 0;
    snprintf(c, sizeof c, "{\"op\":\"prompt\",\"thread\":%lld,\"text\":\"left waiting\"}", thread);
    cmd(c);
    if (!wait_for(key, 15, asks, &seq)) fail("third permission");
    if (!wait_for(key, 5, indexed, &count)) fail("the thread's index");
    snprintf(ik, sizeof ik, "item:%lld:%lld", thread, seq);
    snprintf(pk, sizeof pk, "page:%lld:%d", thread, (int)((count - 1) / 64));
    ycc_drop(C, key);   /* (opened anew, as after the app was in another thread: its rows from the pages, not from what came live) */
    for (int i = 0; i < 400; i++) { char ch[16][YCC_KEY_MAX]; ycc_changes(C, ch, 16); nap(); }
    ycc_use(C, key);
    ycc_use(C, pk);
    ycc_use(C, ik);
    if (!wait_for(ik, 10, shown_open, NULL)) fail("the approval's row");
    snprintf(c, sizeof c, "%s/run/core.pid", hd);
    FILE *f = fopen(c, "r");
    int pid = 0;
    if (!f || fscanf(f, "%d", &pid) != 1 || pid <= 1) fail("the host's core");
    fclose(f);
    kill(pid, SIGKILL);
    if (!wait_for("app", 60, unlinked, NULL)) fail("down with the core gone");
    if (!host_run("remote enable", NULL, 0)) fail("the core started again");
    double t0 = now_s();
    cmd("{\"op\":\"reconnect\"}");
    if (!wait_for("app", 40, linked, NULL)) fail("up with the new core");
    double tu = now_s();
    if (!wait_for(ik, 15, shown_closed, NULL)) fail("the approval the new core closed still asks");
    printf("clientcheck: the core started again: up in %.0f ms, the approval closed ok (%.0f ms after)\n", (tu - t0) * 1000, (now_s() - tu) * 1000);
    ycc_drop(C, ik);
    ycc_drop(C, pk);
}

/* ycode_clientcheck pair <pairing link> <platform config file> <data dir>: paired through the platform, then the host
 * away and back as above */
static int pair_main(char **argv) {
    ycc_options o = { .data_dir = argv[4], .name = "clientcheck-pair", .build = "test", .wake = on_wake };
    C = ycc_open(&o);
    if (!C) { printf("clientcheck: open FAILED\n"); return 1; }
    ycc_use(C, "app");
    ycc_use(C, "projects");
    FILE *f = fopen(argv[3], "r");
    static char config[65536];
    size_t n = f ? fread(config, 1, sizeof config - 1, f) : 0;
    if (f) fclose(f);
    config[n] = 0;
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *ob = yyjson_mut_obj(md);
    yyjson_mut_doc_set_root(md, ob);
    yyjson_mut_obj_add_str(md, ob, "op", "pair");
    yyjson_mut_obj_add_str(md, ob, "link", argv[2]);
    yyjson_mut_obj_add_str(md, ob, "config", config);
    char *json = yyjson_mut_write(md, 0, NULL);
    yyjson_mut_doc_free(md);
    double t0 = now_s();
    cmd(json);
    free(json);
    if (!wait_for("app", 30, linked, NULL)) fail("paired, connected");
    printf("clientcheck: paired through the platform, connected ok (%.0f ms)\n", (now_s() - t0) * 1000);
    long long project = 0;
    if (!wait_for("projects", 10, has_project, &project)) fail("projects");
    host_away_and_back();
    if (!wait_for("projects", 10, has_project, &project)) fail("projects after");
    ycc_close(C);
    printf("clientcheck: all ok\n");
    return 0;
}

static bool desk_over(yyjson_val *r, void *u) {
    const char *st = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(r, "ask"), "state"));
    if (!st || !strcmp(st, "waiting")) return false;
    *(const char **)u = !strcmp(st, "ready") ? "ready" : "no";
    return true;
}
static int desk_main(char **argv) {
    ycc_options o = { .data_dir = argv[5], .name = "clientcheck-desk", .build = "test", .wake = on_wake };
    C = ycc_open(&o);
    if (!C) { printf("clientcheck: open FAILED\n"); return 1; }
    ycc_use(C, "app");
    ycc_use(C, "desk");
    char c[512];
    snprintf(c, sizeof c, "{\"op\":\"env_add_direct\",\"name\":\"host\",\"host\":\"%s\",\"port\":%s,\"key\":\"%s\"}", argv[2], argv[3], argv[4]);
    cmd(c);
    snprintf(c, sizeof c, "{\"op\":\"desk_open\",\"seq\":1,\"want\":\"%s\"}", argv[6]);   /* (at once: it waits for the link itself) */
    cmd(c);
    const char *how = NULL;
    if (!wait_for("desk", 30, desk_over, &how)) fail("desk");
    if (!strcmp(how, "ready")) {
        size_t n = 0;
        char *g = ycc_desk_take(C, 1, &n);
        printf("desk: %s\n", g ? g : "(none)");
        if (g && ycc_desk_take(C, 1, &n)) printf("desk: twice FAILED\n");
        ycc_free(g);
    } else {
        yyjson_doc *d = doc("desk");
        printf("desk no: %s\n", yyjson_get_str(yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(d), "ask"), "why")));
        yyjson_doc_free(d);
    }
    ycc_close(C);
    return 0;
}

static bool current_env(yyjson_val *r, void *u) { const char *id = yyjson_get_str(yyjson_obj_get(r, "current")); if (id && *id) snprintf(u, 64, "%s", id); return id && *id; }
static bool desk_known(yyjson_val *r, void *u) { (void)u; return yyjson_get_bool(yyjson_obj_get(r, "known")); }

/* let go of by the person and connected again at once: what the pages show of the computer is asked for again */
static void again(void) {
    char id[64] = "", c[128];
    ycc_use(C, "desk");
    if (!wait_for("envs", 5, current_env, id)) fail("again: the computer");
    if (!wait_for("desk", 10, desk_known, NULL)) fail("again: a resource");
    for (int i = 0; i < 12; i++) {   /* (its page gone meanwhile, and there again before the link, about when it comes, or after) */
        snprintf(c, sizeof c, "{\"op\":\"env_disconnect\",\"id\":\"%s\"}", id);
        cmd(c);
        if (!wait_for("app", 5, unlinked, NULL)) fail("again: let go of");
        snprintf(c, sizeof c, "{\"op\":\"env_connect\",\"id\":\"%s\"}", id);
        cmd(c);
        if (i % 4) {
            for (int k = i % 4; k > 1; k--) nap();
            ycc_drop(C, "desk");
            for (int k = i / 4; k > 0; k--) nap();
            ycc_use(C, "desk");
        }
        if (!wait_for("app", 20, linked, NULL)) fail("again: connect");
        if (!wait_for("desk", 10, desk_known, NULL)) { printf("clientcheck: round %d\n", i); fail("again: the resource"); }
    }
    ycc_drop(C, "desk");
    printf("clientcheck: let go of and connected again ok\n");
}

static int quick_main(char **argv) {
    ycc_options o = { .data_dir = argv[5], .name = "clientcheck-quick", .build = "test", .wake = on_wake };
    C = ycc_open(&o);
    if (!C) { printf("clientcheck: open FAILED\n"); return 1; }
    ycc_use(C, "app");
    ycc_use(C, "envs");
    char id[64] = "", c[512];
    snprintf(c, sizeof c, "{\"op\":\"env_add_direct\",\"name\":\"host\",\"host\":\"%s\",\"port\":%s,\"key\":\"%s\"}", argv[2], argv[3], argv[4]);
    cmd(c);
    if (!wait_for("envs", 5, current_env, id)) fail("quick: the computer");
    for (int i = 0; i < 8; i++) {
        for (int k = 0; k < 2 + i * 2; k++) nap();
        snprintf(c, sizeof c, "{\"op\":\"env_disconnect\",\"id\":\"%s\"}", id);
        cmd(c);
        if (!wait_for("app", 5, unlinked, NULL)) fail("quick: let go of");
        snprintf(c, sizeof c, "{\"op\":\"env_connect\",\"id\":\"%s\"}", id);
        cmd(c);
    }
    double t0 = now_s();
    if (!wait_for("app", 30, linked, NULL)) fail("quick: connect");
    printf("clientcheck: come and gone, then connected ok (%.0f ms)\n", (now_s() - t0) * 1000);
    ycc_close(C);
    printf("clientcheck: all ok\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 6 && !strcmp(argv[1], "quick")) return quick_main(argv);
    if (argc == 7 && !strcmp(argv[1], "desk")) return desk_main(argv);
    if (argc < 5) { fprintf(stderr, "usage: ycode_clientcheck host port key datadir | pair link config datadir\n"); return 2; }
    if (!strcmp(argv[1], "pair")) return pair_main(argv);
    ycc_options o = { .data_dir = argv[4], .name = "clientcheck", .build = "test", .wake = on_wake };
    C = ycc_open(&o);
    if (!C) { printf("clientcheck: open FAILED\n"); return 1; }
    if (ycc_open(&o)) { printf("clientcheck: a second open FAILED (it should be refused)\n"); return 1; }
    ycc_use(C, "app");
    ycc_use(C, "envs");
    ycc_use(C, "projects");
    char c[512];
    snprintf(c, sizeof c, "{\"op\":\"env_add_direct\",\"name\":\"host\",\"host\":\"%s\",\"port\":%s,\"key\":\"%s\"}", argv[1], argv[2], argv[3]);
    double t0 = now_s();
    cmd(c);
    if (!wait_for("app", 20, linked, NULL)) fail("connect");
    printf("clientcheck: connect ok (%.0f ms)\n", (now_s() - t0) * 1000);
    long long project = 0;
    if (!wait_for("projects", 10, has_project, &project)) fail("projects");
    printf("clientcheck: projects ok\n");
    again();
    if (!wait_for("projects", 10, has_project, &project)) fail("projects again");
    snprintf(c, sizeof c, "threads:%lld", project);
    char tkey[YCC_KEY_MAX];
    snprintf(tkey, sizeof tkey, "%s", c);
    ycc_use(C, tkey);
    snprintf(c, sizeof c, "{\"op\":\"new_thread\",\"project\":%lld,\"agent\":\"mock\",\"text\":\"hello from the phone\"}", project);
    cmd(c);
    long long thread = 0;
    if (!wait_for(tkey, 15, has_thread, &thread)) fail("new thread");
    printf("clientcheck: new thread ok\n");
    char key[YCC_KEY_MAX];
    snprintf(key, sizeof key, "thread:%lld", thread);
    ycc_use(C, key);
    long long seq = 0;
    if (!wait_for(key, 15, asks, &seq)) fail("permission asked");
    snprintf(c, sizeof c, "{\"op\":\"permission\",\"thread\":%lld,\"seq\":%lld,\"option\":\"allow\"}", thread, seq);
    cmd(c);
    int turns = 1;
    if (!wait_for(key, 15, idle_after, &turns)) fail("turn done");
    printf("clientcheck: permission answered, turn done ok\n");
    if (!answer_has(thread, "Done. I wrote", 10)) fail("streamed answer");
    printf("clientcheck: answer read ok\n");
    /* step 4: the folder the thread works in -- its files, a preview, what the turn changed, a search, a terminal */
    long long root = int_of(key, "root");
    if (root <= 0) fail("the thread's root");
    char rk[YCC_KEY_MAX];
    snprintf(rk, sizeof rk, "dir:%lld:", root);
    if (!see(rk, "\"README.md\"", 10)) fail("the folder's files");
    snprintf(rk, sizeof rk, "file:%lld:README.md", root);
    if (!see(rk, "\"t\":\"# hproj\"", 10)) fail("a file's preview");
    snprintf(rk, sizeof rk, "changes:%lld:1", thread);
    char wk[YCC_KEY_MAX];
    snprintf(wk, sizeof wk, "wchanges:%lld", root);
    bool turn_changes = see(rk, "mock-output.txt", 10);
    if (!turn_changes && !see(wk, "mock-output.txt", 5)) fail("what the turn changed");
    snprintf(rk, sizeof rk, turn_changes ? "diff:%lld:1:mock-output.txt" : "wdiff:%lld:mock-output.txt", turn_changes ? thread : root);
    if (!see(rk, "hello from the mock agent", 10)) fail("a diff");
    snprintf(rk, sizeof rk, "files:%lld:readme", root);
    if (!see(rk, "README.md", 10)) fail("a file search");
    printf("clientcheck: files, preview, changes (%s), diff, search ok\n", turn_changes ? "the turn's" : "the folder's");
    snprintf(rk, sizeof rk, "term:%lld:0", root);
    ycc_use(C, rk);
    if (!ycc_term_open(C, root, 0, 80, 24)) fail("open a terminal");
    const char *line = "echo ycc-term-$((6*7))\n";
    bool exited = false;
    double tt = now_s();
    if (!wait_text(rk, "\"open\":true", 10)) fail("the terminal's view");
    ycc_term_input(C, root, 0, line, strlen(line));
    if (!term_sees(root, "ycc-term-42", 15, &exited)) fail("a command in the terminal");
    printf("clientcheck: terminal ok (%.0f ms)\n", (now_s() - tt) * 1000);
    char tk[64];   /* the folder's shells running (RK_TERMS): this one, as every window sees it */
    snprintf(tk, sizeof tk, "terms:%lld", root);
    ycc_use(C, tk);
    if (!wait_text(tk, "\"idx\":0", 10)) fail("the folder's shells");
    ycc_drop(C, tk);
    printf("clientcheck: the folder's shells ok\n");
    ycc_term_input(C, root, 0, "exit\n", 5);
    for (double end = now_s() + 10; now_s() < end && !exited;) { char b[4096]; int st; if (!ycc_term_read(C, root, 0, b, sizeof b, &exited, &st)) nap(); }
    if (!exited || !wait_text(rk, "\"exited\":true", 5)) fail("the terminal's end");
    ycc_drop(C, rk);
    printf("clientcheck: terminal ended ok\n");
    const char *text = "a long text pasted on the phone\n";
    if (!ycc_attach(C, thread, 0, 77, 1, NULL, text, strlen(text))) fail("attach");
    if (!wait_text("app", "\"seq\":77,\"path\":\"", 10)) fail("attached");
    printf("clientcheck: attached ok\n");
    snprintf(c, sizeof c, "{\"op\":\"prompt\",\"thread\":%lld,\"text\":\"a slow one\"}", thread);
    cmd(c);
    if (!wait_for(key, 15, asks, &seq)) fail("second permission");
    snprintf(c, sizeof c, "{\"op\":\"permission\",\"thread\":%lld,\"seq\":%lld,\"option\":\"allow\"}", thread, seq);
    cmd(c);
    if (!wait_for(key, 10, running, NULL)) fail("slow turn running");
    snprintf(c, sizeof c, "{\"op\":\"stop\",\"thread\":%lld}", thread);
    double ts = now_s();
    cmd(c);
    turns = 2;
    if (!wait_for(key, 10, idle_after, &turns)) fail("stopped");
    printf("clientcheck: stop ok (%.0f ms)\n", (now_s() - ts) * 1000);
    core_again(thread, key);
    cmd("{\"op\":\"no such op\"}");
    char *st = ycc_stats(C);
    printf("clientcheck: stats %s wakes=%d\n", st, wakes);
    ycc_free(st);
    double tc = now_s();
    ycc_close(C);
    printf("clientcheck: close ok (%.0f ms)\n", (now_s() - tc) * 1000);
    /* opened again: the catalog kept, connected again by itself (the current environment) */
    C = ycc_open(&o);
    ycc_use(C, "app");
    ycc_use(C, "projects");
    if (!wait_for("app", 20, linked, NULL)) fail("reconnect after reopen");
    if (!wait_for("projects", 10, has_project, &project)) fail("projects after reopen");
    printf("clientcheck: reopened, connected again ok\n");
    ycc_close(C);
    /* the host's core closes this device's connection while the libnpf session stays up (a link quiet past the core's
     * REMOTE_DEAD, mended by libnpf: 2026-12-17): the link asks for the service again on the same session, by itself.
     * tests/run.sh starts the host's core with YCODE_TEST_REMOTE_DROP=clientcheck-drop (2 s after the first hello) */
    o.name = "clientcheck-drop";
    C = ycc_open(&o);
    ycc_use(C, "app");
    ycc_use(C, "projects");
    if (!wait_for("app", 20, linked, NULL)) fail("connect before the drop");
    if (!wait_for("app", 8, unlinked, NULL)) fail("the drop seen");
    double td = now_s();
    if (!wait_for("app", 15, linked, NULL)) fail("up again after the drop");
    printf("clientcheck: dropped by the host's core, up again ok (%.0f ms)\n", (now_s() - td) * 1000);
    if (!wait_for("projects", 10, has_project, &project)) fail("projects after the drop");
    snprintf(c, sizeof c, "threads:%lld", project);
    snprintf(tkey, sizeof tkey, "%s", c);
    ycc_use(C, tkey);
    int before = -1;
    if (!wait_for(tkey, 10, thread_count, &before)) fail("threads after the drop");
    snprintf(c, sizeof c, "{\"op\":\"new_thread\",\"project\":%lld,\"agent\":\"mock\",\"text\":\"after the drop\"}", project);
    cmd(c);
    int want = before + 1;
    if (!wait_for(tkey, 15, thread_count_at_least, &want)) fail("a command after the drop");
    printf("clientcheck: a command after the drop ok\n");
    host_away_and_back();
    ycc_close(C);
    printf("clientcheck: all ok\n");
    return 0;
}
