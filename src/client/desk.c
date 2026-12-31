#include "client/desk.h"
#include "client/model.h"
#include "client/res.h"
#include "base/util.h"
#include "proto/envroute.h"
#include "proto/link.h"
#include "proto/route.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

/* libyremote's YR_PERM_* (proto/caps.h; not included: this library is built without it too) */
#define P_VIEW 1u
#define P_ALL 63u
#define P_FILES 64u

enum { ASK_NONE = 0, ASK_WAITING, ASK_READY, ASK_NO };

static struct {
    int state, seq;           /* seq: the app's */
    bool files, sent;
    int msg_seq;              /* CMD_DESK_OPEN's, each its own: an answer to one before is not this one's */
    double at;
    const char *step;         /* what it waits for, the reason when it takes too long */
    char why[200];
} A;
static int next_seq;

static struct {
    uv_mutex_t lock;          /* the grant: the loop puts it in, the app takes it */
    bool made;
    char *json;
    size_t n;
    int seq;
    double at;
} G;

static void wipe(char *p, size_t n) {
    if (!p) return;
    volatile char *v = p;     /* (a memset before free may be left out by the compiler) */
    while (n--) *v++ = 0;
    free(p);
}

static void give_put(char *json, size_t n, int seq) {
    if (!G.made) { uv_mutex_init(&G.lock); G.made = true; }   /* (ycc_open's reset: one thread yet) */
    uv_mutex_lock(&G.lock);
    char *old = G.json;
    size_t oldn = G.n;
    G.json = json; G.n = n; G.seq = seq; G.at = yb_now();
    uv_mutex_unlock(&G.lock);
    wipe(old, oldn);
}

char *ycc_desk_take_give(int seq, size_t *n) {
    char *out = NULL;
    if (!G.made) return NULL;
    uv_mutex_lock(&G.lock);
    if (G.json && G.seq == seq) { out = G.json; if (n) *n = G.n; G.json = NULL; G.n = 0; }
    uv_mutex_unlock(&G.lock);
    return out;
}

static void refuse(const char *why) {
    A.state = ASK_NO;
    A.sent = false;
    yb_snprintf(A.why, sizeof A.why, "%s", why && *why ? why : "core-desk-refused");
    cmodel_dirty("desk");
}

void ycc_desk_ask(int seq, bool files) {
    give_put(NULL, 0, 0);
    memset(&A, 0, sizeof A);
    A.state = ASK_WAITING;
    A.seq = seq;
    A.files = files;
    A.at = yb_now();
    A.step = "ycc-desk-no-link";
    cmodel_dirty("desk");
}

void ycc_desk_cancel(void) {
    give_put(NULL, 0, 0);
    memset(&A, 0, sizeof A);
    cmodel_dirty("desk");
}

void ycc_desk_reset(void) {
    give_put(NULL, 0, 0);
    if (A.state == ASK_WAITING) refuse("ycc-not-connected");
    else memset(&A, 0, sizeof A);
    cmodel_dirty("desk");
}

/* ---- what the computer has ---- */

typedef struct {
    bool known;               /* its hello and RK_DESK are here, and are what it says now */
    bool look;                /* this phone's grade is view: it only looks */
    bool wait;                /* allowed, its agent not up yet */
    unsigned perms;           /* the most a grant can let */
    const char *screen, *files;   /* why not (a message id), NULL: it can */
} have;

static yc_rkey desk_key(void) { yc_rkey k = { RK_DESK, 0, 0, NULL }; return k; }

static void both(have *h, const char *why) { h->screen = h->files = why; }

static have look(void) {
    have h = { false, false, false, P_ALL, NULL, NULL };
    const cm_app *a = cmodel_app();
    if (!a->hello) return h;
    yyjson_doc *hd = yyjson_read(a->hello, strlen(a->hello), 0);
    yyjson_val *ho = yyjson_doc_get_root(hd);
    h.look = yyjson_get_int(yyjson_obj_get(ho, "scope")) == YC_SCOPE_VIEW;
    const char *os = yyjson_get_str(yyjson_obj_get(ho, "os"));
    bool on_linux = os && !strcmp(os, "linux");
    yyjson_doc_free(hd);
    const ui_res *r = ui_res_peek(desk_key());
    if (!r) return h;
    if (r->state == RS_ERROR && !r->retrying) {   /* a core that does not know it: an older one, or one without a desktop (ycoded) */
        h.known = true;
        both(&h, on_linux ? "core-desk-os" : "ycc-desk-old");
        return h;
    }
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    if (yyjson_is_obj(o)) {
        h.known = r->state == RS_READY && !r->refreshing;
        yyjson_val *p = yyjson_obj_get(o, "perms");
        h.perms = p ? (unsigned)yyjson_get_uint(p) : P_ALL;
        const char *why = yyjson_get_str(yyjson_obj_get(o, "why"));
        if (!yyjson_get_bool(yyjson_obj_get(o, "can"))) both(&h, "core-desk-os");
        else if (!yyjson_get_bool(yyjson_obj_get(o, "allow"))) both(&h, "ycc-desk-off");
        else if (!yyjson_get_bool(yyjson_obj_get(o, "running"))) {
            if (why && *why) both(&h, "core-desk-failed");
            else h.wait = true;
        }
        if (!h.files) {
            if (h.look) h.files = "ycc-desk-files-view";
            else if (!(h.perms & P_FILES)) h.files = p ? "core-desk-files-old" : "ycc-desk-files-old";
        }
    }
    yyjson_doc_free(d);
    return h;
}

void ycc_desk_use(void) { if (A.state == ASK_WAITING) ui_res_use(desk_key(), YC_PRIO_VISIBLE); }

yc_msg *ycc_desk_step(bool linked, const char *name, double now, double *due) {
    *due = -1;
    if (G.made) {   /* a grant nobody took: good for nothing soon */
        uv_mutex_lock(&G.lock);
        double left = G.json ? G.at + YCC_DESK_KEEP_S - now : -1;
        bool old = G.json && left <= 0;
        uv_mutex_unlock(&G.lock);
        if (old) { give_put(NULL, 0, 0); if (A.state == ASK_READY) refuse("core-desk-timeout"); }
        else if (left > 0) *due = left;
    }
    if (A.state != ASK_WAITING) return NULL;
    if (!linked) { refuse("ycc-not-connected"); return NULL; }
    if (now - A.at > YCC_DESK_ASK_S) { refuse(A.step); return NULL; }
    *due = 1.0;
    if (cmodel_app()->link != YC_LINK_UP) { A.sent = false; A.step = "ycc-desk-no-link"; return NULL; }   /* (its answer went with the link: asked again) */
    if (A.sent) return NULL;
    A.step = "core-desk-timeout";
    have h = look();
    if (!h.known) return NULL;
    const char *why = A.files ? h.files : h.screen;
    if (why) { refuse(why); return NULL; }
    if (h.wait) { A.step = "core-desk-starting"; return NULL; }
    yc_msg *m = yc_msg_new(CMD_DESK_OPEN);
    m->seq = A.msg_seq = ++next_seq;
    m->s1 = yb_strdup("");   /* any key: the engine's node is not known here, and the grant is good once, for a minute */
    m->s2 = yb_strdup(name);
    m->i2 = h.look ? P_VIEW : A.files ? (P_VIEW | P_FILES) : (P_ALL | (h.perms & P_FILES));
    A.sent = true;
    return m;
}

void ycc_desk_event(const yc_msg *m, const char *route, const char *platform) {
    if (A.state != ASK_WAITING || !A.sent || m->seq != A.msg_seq) return;
    if (m->i1 != 1 || !m->s1) { refuse(m->s2); return; }
    size_t gn = strlen(m->s1);
    yyjson_doc *d = yyjson_read(m->s1, gn, 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    bool number = yyjson_get_uint(yyjson_obj_get(o, "number")) != 0 && yyjson_is_str(yyjson_obj_get(o, "code"));
    bool port = yyjson_get_uint(yyjson_obj_get(o, "port")) != 0 && yyjson_is_str(yyjson_obj_get(o, "psk"));
    unsigned perms = (unsigned)yyjson_get_uint(yyjson_obj_get(o, "perms"));
    yyjson_doc_free(d);
    char host[256] = "";
    int at = 0;
    uint8_t psk[32];
    bool direct = route && yc_route_direct(route, host, sizeof host, &at, psk);
    memset(psk, 0, sizeof psk);
    const char *why = NULL;
    if (A.files && !(perms & P_FILES)) why = "core-desk-files-old";
    else if (direct ? !port : !(platform && number)) why = direct ? "core-desk-refused" : "core-desk-platform";
    if (why) { refuse(why); return; }
    yyjson_mut_doc *w = yyjson_mut_doc_new(NULL);
    if (!w) abort();
    yyjson_mut_val *wo = yyjson_mut_obj(w);
    yyjson_mut_doc_set_root(w, wo);
    yyjson_mut_obj_add_strn(w, wo, "give", m->s1, gn);   /* (as it came: the engine reads it) */
    if (direct) yyjson_mut_obj_add_null(w, wo, "platform");
    else yyjson_mut_obj_add_str(w, wo, "platform", platform);
    if (direct) yyjson_mut_obj_add_str(w, wo, "host", host);
    else yyjson_mut_obj_add_null(w, wo, "host");
    size_t n = 0;
    char *json = yyjson_mut_write(w, 0, &n);
    yyjson_mut_doc_free(w);
    if (!json) { refuse("core-desk-refused"); return; }   /* (not UTF-8: not a grant) */
    give_put(json, n, A.seq);
    A.state = ASK_READY;
    cmodel_dirty("desk");
}

static void add_way(yyjson_mut_doc *d, yyjson_mut_val *o, const char *k, const char *why) {
    yyjson_mut_val *x = yyjson_mut_obj_add_obj(d, o, k);
    yyjson_mut_obj_add_bool(d, x, "ok", why == NULL);
    if (why) yyjson_mut_obj_add_str(d, x, "why", why);
    else yyjson_mut_obj_add_null(d, x, "why");
}

void ycc_desk_view(yyjson_mut_doc *d, yyjson_mut_val *o) {
    have h = look();
    yyjson_mut_obj_add_bool(d, o, "known", h.known);
    yyjson_mut_obj_add_bool(d, o, "look", h.look);
    add_way(d, o, "screen", h.screen);
    add_way(d, o, "files", h.files);
    if (A.state == ASK_NONE) { yyjson_mut_obj_add_null(d, o, "ask"); return; }
    yyjson_mut_val *a = yyjson_mut_obj_add_obj(d, o, "ask");
    yyjson_mut_obj_add_int(d, a, "seq", A.seq);
    yyjson_mut_obj_add_str(d, a, "want", A.files ? "files" : "screen");
    yyjson_mut_obj_add_str(d, a, "state", A.state == ASK_READY ? "ready" : A.state == ASK_NO ? "no" : "waiting");
    if (A.state == ASK_NO) yyjson_mut_obj_add_strcpy(d, a, "why", A.why);
    else yyjson_mut_obj_add_null(d, a, "why");
}
