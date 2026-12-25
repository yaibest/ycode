/* A bot's own skills kept (docs/design/bot/reach.md BR2). It writes <its folder>/skills/<name>/ as any file (that copy is in its
 * git); its sessions load the live copy, <data>/roles/bot_<id>/skills/<name>/, which only the core writes. After a turn (and
 * before one, for what its owner changed by hand between turns) the two are compared, a name at a time, by skillrule.c's
 * yc_bsk_decide: the owner's turn's go live and a note in the conversation can undo them; another's wait for the owner
 * (<...>/waiting/<name>, what they looked at is what they agree to); what is wrong with one is told to the bot once.
 *
 * <...>/own.json is the record, a name each: which live ones are the bot's (one its owner installed is never touched),
 * what waits, what was said before, what can be undone (<...>/was/<name>, the version before the last change). One the
 * owner turned off is in skills-off/ instead of skills/. All of it is read and written on the IO lane under the bot's
 * serial key ("bot:<id>", with its memory's jobs), the record last; the loop keeps only a count and the list its sessions
 * are told of (skills_view). Not a lock: a bot with full access can write the live copy itself. */
#include "core/core_internal.h"
#include "core/agent/skills.h"
#include "core/bot/skillrule.h"
#include "core/bot/botpack.h"
#include "core/lanes.h"
#include "core/res.h"
#include "base/util.h"
#include "os/copy.h"
#include "os/fs.h"
#include "os/trash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include <yyjson.h>

#define RECS_MAX 128          /* names in the record; past it a new one is not looked at (the ones put away go first: WAS_MAX) */
#define WAS_MAX 32            /* of those put away: past it the oldest cannot be undone any more */
#define TREE_DEPTH 20         /* yb_fs_rmtree's */
#define VIEW_MAX 64           /* skills a session is told of, a line each */
#define REC_READ (256u << 10)

enum { WAS_NONE, WAS_NEW, WAS_CHANGED, WAS_GONE };   /* the last change: undone by taking it out, by the version before, by putting it back */

typedef struct {
    char name[YC_BSK_NAME + 1];
    bool own;
    uint64_t sig;
    int64_t at;                     /* its last change: with the name, that change's id (undo) */
    int was;                        /* WAS_* */
    bool waits;
    uint64_t wait_sig;
    int64_t wait_at, wait_thread;
    char wait_from[120];            /* the conversation it came from */
    bool refused, refused_other;
    uint64_t refused_sig;
    int why;
} rec;

typedef struct { rec r[RECS_MAX]; int n; } recs;

typedef enum { OP_LOOK, OP_COMMAND, OP_VIEW } op_kind;
enum { SAID_NEW, SAID_CHANGED, SAID_GONE, SAID_WAITS, SAID_REFUSED };

typedef struct {
    op_kind op;
    int64_t bot, thread, now;
    bool owner;
    bool again;                     /* OP_LOOK before a turn: what the owner did by hand: no note */
    char *folder, *base, *from;
    int cmd;                        /* OP_COMMAND: YC_BSKCMD_* */
    char *name;
    int64_t at;
    /* out */
    struct { char name[YC_BSK_NAME + 1]; int what, why; int64_t at; } said[YC_BSK_MAX];
    int nsaid;
    yb_buf told;                    /* for the bot: what is wrong with what it wrote */
    char *view, *err, *trashed;
    int waits;
    bool live, changed;
} job;

/* the loop's: a bot each */
typedef struct kept { int64_t bot; int waits; char *view, *told; struct kept *next; } kept;
static kept *all;

static kept *kept_of(int64_t bot, bool make) {
    for (kept *k = all; k; k = k->next) if (k->bot == bot) return k;
    if (!make) return NULL;
    kept *k = calloc(1, sizeof *k);
    if (!k) abort();
    k->bot = bot;
    k->next = all;
    return all = k;
}

static char *base_of(int64_t bot) { return yb_printf("%s/roles/bot_%lld", CORE.data_dir, (long long)bot); }

/* ---- on the pool: a skill's folder read ---- */
typedef struct { char *rel; uint64_t h; bool script; } tree_file;
typedef struct { tree_file f[YC_BSK_FILES]; int n, why; uint64_t bytes, sig; bool there; } tree;

static void tree_free(tree *t) { for (int i = 0; i < t->n; i++) free(t->f[i].rel); t->n = 0; }

static uint64_t mix(uint64_t h, const void *p, size_t n) {   /* FNV-1a */
    const unsigned char *s = p;
    for (size_t i = 0; i < n; i++) h = (h ^ s[i]) * 1099511628211ull;
    return h;
}

static void walk(const char *dir, const char *rel, tree *t, int depth) {
    if (depth > YC_BSK_DEPTH) { t->why = YC_BSKW_DEEP; return; }
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); t->why = YC_BSKW_UNREAD; return; }
    uv_dirent_t e;
    while (!t->why && uv_fs_scandir_next(&req, &e) != UV_EOF) {
        if (!strcmp(e.name, ".git") || !strcmp(e.name, ".DS_Store")) continue;
        char *p = yb_printf("%s/%s", dir, e.name), *r = rel ? yb_printf("%s/%s", rel, e.name) : yb_strdup(e.name);
        yb_fs_kind k = yb_fs_kind_of(p, false);
        if (k == YB_FS_DIR) walk(p, r, t, depth + 1);
        else if (k != YB_FS_FILE) t->why = k == YB_FS_NONE ? YC_BSKW_UNREAD : YC_BSKW_LINK;
        else if (t->n == YC_BSK_FILES) t->why = YC_BSKW_FILES;
        else {
            size_t n = 0;
            int err = 0;
            char *text = yb_fs_read_err(p, YC_BSK_BYTES, &n, &err);
            if (!text) t->why = err == UV_EFBIG ? YC_BSKW_BYTES : YC_BSKW_UNREAD;
            else {
                uint64_t len = n;
                tree_file *f = &t->f[t->n++];
                f->rel = r;
                f->script = yc_skill_is_script(p);
                f->h = mix(mix(mix(14695981039346656037ull, r, strlen(r) + 1), &len, sizeof len), text, n);
                r = NULL;
                t->sig += f->h * 0x9E3779B97F4A7C15ull;   /* (added up: the order a folder is listed in does not count) */
                if ((t->bytes += n) > YC_BSK_BYTES) t->why = YC_BSKW_BYTES;
            }
            free(text);
        }
        free(p); free(r);
    }
    uv_fs_req_cleanup(&req);
}

static void look(const char *dir, const char *name, tree *t) {   /* its files, their signature, what is wrong with it (tree_free) */
    memset(t, 0, sizeof *t);
    yb_fs_kind k = yb_fs_kind_of(dir, false);
    if (k != YB_FS_DIR && k != YB_FS_LINK) return;
    t->there = true;
    if (k == YB_FS_LINK) { t->why = YC_BSKW_LINK; return; }
    walk(dir, NULL, t, 0);
    if (t->why) return;
    char *md = yb_printf("%s/SKILL.md", dir);
    size_t n = 0;
    int err = 0;
    char *text = yb_fs_read_err(md, YC_BSK_MD, &n, &err);
    t->why = text ? yc_bsk_meta(name, text, n, NULL, 0) : err == UV_EFBIG ? YC_BSKW_MD_BIG : yb_fs_exists(md) ? YC_BSKW_UNREAD : YC_BSKW_NO_MD;
    free(text); free(md);
}

/* ---- the record ---- */
static uint64_t hex_of(yyjson_val *v) { const char *s = yyjson_get_str(v); return s ? strtoull(s, NULL, 16) : 0; }

static bool name_ok(const char *s) {   /* a folder's name: what the scan gives; the record's and a command's too */
    size_t n = s ? strlen(s) : 0;
    return n && n <= YC_BSK_NAME && s[0] != '.' && !strpbrk(s, "/\\:\n\r\t\x1f");
}

static void recs_read(const char *base, recs *R) {
    memset(R, 0, sizeof *R);
    char *p = yb_printf("%s/own.json", base);
    size_t n = 0, i, max;
    char *text = yb_fs_read(p, REC_READ, &n);
    free(p);
    yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
    yyjson_val *arr = yyjson_obj_get(yyjson_doc_get_root(d), "skills"), *o;
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, max, o) {
        const char *name = yyjson_get_str(yyjson_obj_get(o, "name"));
        if (R->n == RECS_MAX || !name_ok(name)) continue;
        rec *r = &R->r[R->n++];
        yb_snprintf(r->name, sizeof r->name, "%s", name);
        r->own = yyjson_is_true(yyjson_obj_get(o, "own"));
        r->sig = hex_of(yyjson_obj_get(o, "sig"));
        r->at = yyjson_get_sint(yyjson_obj_get(o, "at"));
        r->was = (int)yyjson_get_int(yyjson_obj_get(o, "was"));
        yyjson_val *w = yyjson_obj_get(o, "waits"), *no = yyjson_obj_get(o, "refused");
        if (yyjson_is_obj(w)) {
            r->waits = true;
            r->wait_sig = hex_of(yyjson_obj_get(w, "sig"));
            r->wait_at = yyjson_get_sint(yyjson_obj_get(w, "at"));
            r->wait_thread = yyjson_get_sint(yyjson_obj_get(w, "thread"));
            const char *from = yyjson_get_str(yyjson_obj_get(w, "from"));
            yb_snprintf(r->wait_from, sizeof r->wait_from, "%s", from ? from : "");
        }
        if (yyjson_is_obj(no)) {
            r->refused = true;
            r->refused_sig = hex_of(yyjson_obj_get(no, "sig"));
            r->refused_other = yyjson_is_true(yyjson_obj_get(no, "other"));
            r->why = (int)yyjson_get_int(yyjson_obj_get(no, "why"));
        }
    }
    yyjson_doc_free(d);
    free(text);
}

static void add_hex(yyjson_mut_doc *d, yyjson_mut_val *o, const char *k, uint64_t v) {
    char s[24];
    yb_snprintf(s, sizeof s, "%016llx", (unsigned long long)v);
    yyjson_mut_obj_add_strcpy(d, o, k, s);
}

static bool recs_write(const char *base, const recs *R) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *arr = yyjson_mut_obj_add_arr(d, root, "skills");
    yyjson_mut_doc_set_root(d, root);
    for (int i = 0; i < R->n; i++) {
        const rec *r = &R->r[i];
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_str(d, o, "name", r->name);
        yyjson_mut_obj_add_bool(d, o, "own", r->own);
        add_hex(d, o, "sig", r->sig);
        yyjson_mut_obj_add_sint(d, o, "at", r->at);
        yyjson_mut_obj_add_int(d, o, "was", r->was);
        if (r->waits) {
            yyjson_mut_val *w = yyjson_mut_obj_add_obj(d, o, "waits");
            add_hex(d, w, "sig", r->wait_sig);
            yyjson_mut_obj_add_sint(d, w, "at", r->wait_at);
            yyjson_mut_obj_add_sint(d, w, "thread", r->wait_thread);
            yyjson_mut_obj_add_str(d, w, "from", r->wait_from);
        }
        if (r->refused) {
            yyjson_mut_val *no = yyjson_mut_obj_add_obj(d, o, "refused");
            add_hex(d, no, "sig", r->refused_sig);
            yyjson_mut_obj_add_bool(d, no, "other", r->refused_other);
            yyjson_mut_obj_add_int(d, no, "why", r->why);
        }
    }
    size_t n = 0;
    char *s = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, &n), *p = yb_printf("%s/own.json", base);
    yyjson_mut_doc_free(d);
    bool ok = s && yb_fs_mkdirs(base, YB_FS_SHARED, NULL) && yb_fs_write_atomic(p, s, n, YB_FS_FILE_SHARED, NULL);
    free(s); free(p);
    return ok;
}

static rec *rec_of(recs *R, const char *name, bool make) {
    for (int i = 0; i < R->n; i++) if (!strcmp(R->r[i].name, name)) return &R->r[i];
    if (!make || R->n == RECS_MAX) return NULL;
    rec *r = &R->r[R->n++];
    memset(r, 0, sizeof *r);
    yb_snprintf(r->name, sizeof r->name, "%s", name);
    return r;
}

/* ---- the folders ---- */
static char *in(const char *base, const char *sub, const char *name) { return yb_printf("%s/%s/%s", base, sub, name); }

static char *live_path(const char *base, const char *name, bool *off) {   /* where its live copy is, or would go */
    char *p = in(base, "skills-off", name);
    bool o = yb_fs_kind_of(p, false) == YB_FS_DIR;
    if (off) *off = o;
    if (o) return p;
    free(p);
    return in(base, "skills", name);
}

static void away(const char *path) { yb_fs_rmtree(path, TREE_DEPTH, NULL); }

/* from's files at to, whole or not at all (a copy beside it, renamed); t what was copied, looked at (tree_free) */
static bool copy_whole(const char *base, const char *from, const char *name, const char *to, tree *t) {
    char *tmp = yb_printf("%s/.tmp", base), *up = yb_strdup(to), *slash = strrchr(up, '/');
    if (slash) *slash = 0;
    away(tmp);
    memset(t, 0, sizeof *t);
    bool ok = yb_fs_mkdirs(up, YB_FS_SHARED, NULL) && yc_skill_copy_tree(from, tmp, YC_BSK_FILES, YC_BSK_BYTES);
    if (ok) { look(tmp, name, t); ok = t->there && !t->why; }
    if (ok) { away(to); ok = yb_fs_rename(tmp, to, NULL); }
    if (!ok) away(tmp);
    free(tmp); free(up);
    return ok;
}

static int64_t stamp(const job *j, const rec *r) { return j->now > r->at ? j->now : r->at + 1; }

static void said(job *j, const char *name, int what, int why, int64_t at) {
    if (j->nsaid == YC_BSK_MAX) return;
    yb_snprintf(j->said[j->nsaid].name, sizeof j->said[0].name, "%s", name);
    j->said[j->nsaid].what = what;
    j->said[j->nsaid].at = at;
    j->said[j->nsaid++].why = why;
}

/* from's version live, the one before kept for an undo */
static bool make_live(job *j, recs *R, rec *r, const char *from) {
    char *next = in(j->base, "next", r->name), *live = live_path(j->base, r->name, NULL), *was = in(j->base, "was", r->name);
    char *d1 = yb_printf("%s/skills", j->base), *d2 = yb_printf("%s/was", j->base);
    tree t;
    rec before = *r;
    bool had = r->own && yb_fs_exists(live), ok = copy_whole(j->base, from, r->name, next, &t) && yb_fs_mkdirs(d1, YB_FS_SHARED, NULL) && yb_fs_mkdirs(d2, YB_FS_SHARED, NULL);
    if (ok) {
        r->own = true;
        r->sig = t.sig;
        r->at = stamp(j, r);
        r->was = had ? WAS_CHANGED : WAS_NEW;
        away(was);
        if (!had) recs_write(j->base, R);   /* (first: a live one the record does not know is its owner's) */
        ok = (!had || yb_fs_rename(live, was, NULL)) && yb_fs_rename(next, live, NULL);
        if (!ok) { if (had) yb_fs_rename(was, live, NULL); *r = before; }
    }
    if (!ok) away(next);
    tree_free(&t);
    if (ok) j->live = true;
    free(next); free(live); free(was); free(d1); free(d2);
    return ok;
}

static bool put_away(job *j, rec *r) {   /* the live copy out, kept for an undo */
    char *live = live_path(j->base, r->name, NULL), *was = in(j->base, "was", r->name), *d = yb_printf("%s/was", j->base);
    away(was);
    bool ok = yb_fs_mkdirs(d, YB_FS_SHARED, NULL) && yb_fs_rename(live, was, NULL);
    if (ok) { r->own = false; r->at = stamp(j, r); r->was = WAS_GONE; j->live = true; }
    free(live); free(was); free(d);
    return ok;
}

static bool put_back(job *j, rec *r) {   /* the bot's folder gets the live copy again */
    char *live = live_path(j->base, r->name, NULL), *work = in(j->folder, "skills", r->name);
    tree t;
    bool ok = copy_whole(j->base, live, r->name, work, &t);
    tree_free(&t);
    free(live); free(work);
    return ok;
}

static void unwait(job *j, rec *r) {
    if (!r->waits) return;
    char *w = in(j->base, "waiting", r->name);
    away(w);
    free(w);
    r->waits = false;
    r->wait_from[0] = 0;
}

static int counted(const recs *R, const rec *but) {   /* its own, live or waiting to be */
    int n = 0;
    for (int i = 0; i < R->n; i++) n += &R->r[i] != but && (R->r[i].own || R->r[i].waits);
    return n;
}

static void tell_bot(job *j, const char *name, const char *what) {
    char *line = yb_printf("- %s: %s\n", name, what);
    yb_buf_puts(&j->told, line);
    free(line);
}

static void look_at_all(job *j, recs *R) {
    char *dir = yb_printf("%s/skills", j->folder);
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
            if (e.name[0] == '.') continue;
            char *p = yb_printf("%s/%s", dir, e.name);
            yb_fs_kind k = yb_fs_kind_of(p, false);
            free(p);
            if (k != YB_FS_DIR && k != YB_FS_LINK) continue;   /* (a file beside them: not one) */
            if (!name_ok(e.name)) { char cut[YC_BSK_NAME + 1]; yb_snprintf(cut, sizeof cut, "%s", e.name); tell_bot(j, cut, yc_bsk_why_words(YC_BSKW_NAME)); }
            else rec_of(R, e.name, true);
        }
    }
    uv_fs_req_cleanup(&req);
    for (int i = 0; i < R->n; i++) {
        rec *r = &R->r[i];
        char *work = in(j->folder, "skills", r->name), *live = live_path(j->base, r->name, NULL);
        bool there = yb_fs_exists(live);
        if (r->own && !there) r->own = false;   /* (its live copy gone from under the record) */
        tree t;
        look(work, r->name, &t);
        yc_bsk_state s = { .there = t.there, .sig = t.sig, .why = t.why, .own = r->own, .installed = there && !r->own, .live_sig = r->sig, .waits = r->waits, .wait_sig = r->wait_sig,
                           .refused = r->refused, .refused_other = r->refused_other, .refused_sig = r->refused_sig, .full = counted(R, r) >= YC_BSK_MAX, .owner = j->owner };
        yc_bsk_do d = yc_bsk_decide(&s);
        tree_free(&t);
        bool owned = r->own;
        if (d.unrefuse) r->refused = false;
        if (d.unwait) unwait(j, r);
        if (d.act == YC_BSKD_TAKE) { if (make_live(j, R, r, work)) said(j, r->name, owned ? SAID_CHANGED : SAID_NEW, 0, r->at); }
        else if (d.act == YC_BSKD_GONE) { if (put_away(j, r)) said(j, r->name, SAID_GONE, 0, r->at); }
        else if (d.act == YC_BSKD_PUT_BACK) put_back(j, r);
        else if (d.act == YC_BSKD_REFUSE) {
            r->refused = true; r->refused_other = d.other; r->refused_sig = s.sig; r->why = d.why;
            tell_bot(j, r->name, yc_bsk_why_words(d.why));
            said(j, r->name, SAID_REFUSED, d.why, 0);
        } else if (d.act == YC_BSKD_WAIT) {
            char *w = in(j->base, "waiting", r->name);
            tree c;
            if (copy_whole(j->base, work, r->name, w, &c)) {
                bool first = !r->waits;
                r->wait_at = j->now > r->wait_at ? j->now : r->wait_at + 1;
                r->waits = true; r->wait_sig = c.sig; r->wait_thread = j->thread;
                yb_snprintf(r->wait_from, sizeof r->wait_from, "%s", j->from ? j->from : "");
                if (first) said(j, r->name, SAID_WAITS, 0, 0);
            }
            tree_free(&c);
            free(w);
        }
        free(work); free(live);
    }
    free(dir);
}

/* the ones with nothing left to say taken out; of those put away the newest WAS_MAX kept */
static void tidy(job *j, recs *R) {
    for (;;) {
        int n = 0, old = -1;
        for (int i = 0; i < R->n; i++) if (R->r[i].was == WAS_GONE) { n++; if (old < 0 || R->r[i].at < R->r[old].at) old = i; }
        if (n <= WAS_MAX) break;
        char *was = in(j->base, "was", R->r[old].name);
        away(was);
        free(was);
        R->r[old].was = WAS_NONE;
    }
    int k = 0;
    for (int i = 0; i < R->n; i++) {
        rec *r = &R->r[i];
        if (r->own || r->waits || r->refused || r->was) { if (k != i) R->r[k] = *r; k++; }
    }
    R->n = k;
}

/* ---- the owner's: from the window, the phone ---- */
static void command_work(job *j, recs *R) {
    rec *r = rec_of(R, j->name, false);
    bool off, ok = true;
    char *live = live_path(j->base, j->name, &off), *work = in(j->folder, "skills", j->name);
    bool there = yb_fs_exists(live), installed = there && !(r && r->own);
    if (j->cmd == YC_BSKCMD_ACCEPT || j->cmd == YC_BSKCMD_REFUSE) {
        if (!r || !r->waits || (j->at && r->wait_at != j->at)) j->err = yc_t("core-bot-skill-moved", j->name, NULL);   /* (what they looked at is not what waits) */
        else if (j->cmd == YC_BSKCMD_ACCEPT) {
            char *w = in(j->base, "waiting", r->name);
            if (installed) j->err = yc_t("core-bot-skill-taken", j->name, NULL);
            else if ((ok = make_live(j, R, r, w))) unwait(j, r);
            free(w);
        } else {
            tree t;
            look(work, r->name, &t);
            bool same = t.there && t.sig == r->wait_sig;   /* (written again since: its next look finds it) */
            tree_free(&t);
            unwait(j, r);
            if (same) { if (r->own) ok = put_back(j, r); else away(work); }
        }
    } else if (j->cmd == YC_BSKCMD_OFF || j->cmd == YC_BSKCMD_ON) {
        char *to = in(j->base, j->cmd == YC_BSKCMD_OFF ? "skills-off" : "skills", j->name), *d = yb_printf("%s/%s", j->base, j->cmd == YC_BSKCMD_OFF ? "skills-off" : "skills");
        if (there && off != (j->cmd == YC_BSKCMD_OFF)) { ok = yb_fs_mkdirs(d, YB_FS_SHARED, NULL) && !yb_fs_exists(to) && yb_fs_rename(live, to, NULL); j->live = ok; }
        free(to); free(d);
    } else if (j->cmd == YC_BSKCMD_DELETE) {
        if (installed) {
            char err[256] = "";
            ok = yb_trash(live, err, sizeof err) == 0;
            if (ok) { j->live = true; j->trashed = in(j->base, "skills", j->name); }   /* (skills.json knows it by where it was installed) */
        } else if (r && r->own && (ok = put_away(j, r))) { unwait(j, r); r->refused = false; away(work); }
    } else if (j->cmd == YC_BSKCMD_UNDO) {
        if (!r || !r->was || r->at != j->at || (r->was != WAS_GONE && !r->own) || (r->was == WAS_GONE && there)) j->err = yc_t("core-bot-skill-moved", j->name, NULL);
        else {
            char *was = in(j->base, "was", r->name);
            if (r->was == WAS_NEW) { away(live); r->own = false; if (!r->waits) away(work); }
            else {
                if (r->was == WAS_CHANGED) away(live);
                ok = yb_fs_rename(was, live, NULL);
                tree t;
                look(live, r->name, &t);
                r->own = ok; r->sig = t.sig;
                tree_free(&t);
                if (ok && !r->waits) put_back(j, r);
            }
            r->was = WAS_NONE;
            r->at = stamp(j, r);
            j->live = true;
            free(was);
        }
    }
    if (!ok && !j->err) j->err = yc_t("core-bot-skill-failed", j->name, NULL);
    free(live); free(work);
}

static void view_make(job *j, const recs *R) {   /* the live ones, as a session is told of them */
    char *dir = yb_printf("%s/skills", j->base);
    yb_buf b = { 0 };
    uv_fs_t req;
    int k = 0;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF && k < VIEW_MAX) {
            if (!name_ok(e.name)) continue;
            char *md = yb_printf("%s/%s/SKILL.md", dir, e.name), desc[600] = "";
            size_t n = 0;
            char *text = yb_fs_read(md, YC_BSK_MD, &n);
            if (text) {
                yc_bsk_meta(e.name, text, n, desc, sizeof desc);
                int64_t at = 0;
                for (int i = 0; i < R->n; i++) if (R->r[i].own && !strcmp(R->r[i].name, e.name)) at = R->r[i].at;
                char *line = yb_printf("%s\x1f%lld\x1f%s\x1f%s\n", e.name, (long long)at, md, desc);
                yb_buf_puts(&b, line);
                free(line);
                k++;
            }
            free(text); free(md);
        }
    }
    uv_fs_req_cleanup(&req);
    free(dir);
    j->view = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
}

static void job_work(void *u) {
    job *j = u;
    if (!j->folder) return;
    recs *R = malloc(sizeof *R), *was = malloc(sizeof *was);
    if (!R || !was) abort();
    recs_read(j->base, R);
    memcpy(was, R, sizeof *R);
    if (j->op == OP_LOOK && yb_fs_exists(j->folder)) look_at_all(j, R);
    else if (j->op == OP_COMMAND) command_work(j, R);
    tidy(j, R);
    j->changed = j->live || R->n != was->n || memcmp(R->r, was->r, sizeof *R->r * (size_t)R->n);
    if (j->changed && !recs_write(j->base, R) && !j->err) j->err = yc_t("core-bot-skill-failed", "own.json", NULL);
    for (int i = 0; i < R->n; i++) j->waits += R->r[i].waits;
    view_make(j, R);
    free(R); free(was);
}

/* ---- back on the loop ---- */
static void job_free(job *j) {
    free(j->folder); free(j->base); free(j->from); free(j->name); free(j->view); free(j->err); free(j->trashed);
    yb_buf_free(&j->told);
    free(j);
}

static const char *why_id(int why) {   /* (inside a message: translated in it) */
    static const char *const W[YC_BSKW_KINDS] = {
        [YC_BSKW_NO_MD] = YB_T_REF "core-bot-skill-why-no-md", [YC_BSKW_NO_META] = YB_T_REF "core-bot-skill-why-no-meta", [YC_BSKW_NAME] = YB_T_REF "core-bot-skill-why-name",
        [YC_BSKW_MD_BIG] = YB_T_REF "core-bot-skill-why-md-big", [YC_BSKW_FILES] = YB_T_REF "core-bot-skill-why-files", [YC_BSKW_BYTES] = YB_T_REF "core-bot-skill-why-bytes",
        [YC_BSKW_LINK] = YB_T_REF "core-bot-skill-why-link", [YC_BSKW_DEEP] = YB_T_REF "core-bot-skill-why-deep", [YC_BSKW_TAKEN] = YB_T_REF "core-bot-skill-why-taken",
        [YC_BSKW_FULL] = YB_T_REF "core-bot-skill-why-full" };
    return why > 0 && why < YC_BSKW_KINDS && W[why] ? W[why] : "";
}

static void note(const job *j, yc_thread *t) {   /* in the conversation whose turn it was: what it learned, which can be undone */
    static const char *const ID[] = { "core-bot-skill-new", "core-bot-skill-changed", "core-bot-skill-gone", "core-bot-skill-waits", "core-bot-skill-refused" };
    for (int i = 0; i < j->nsaid; i++) {
        int what = j->said[i].what;
        char title[YC_BSK_NAME + 60], *text = yc_t(ID[what], j->said[i].name, what == SAID_REFUSED ? why_id(j->said[i].why) : NULL);
        yb_snprintf(title, sizeof title, "skill:%lld:%s", (long long)j->said[i].at, j->said[i].name);   /* (0: it waits) */
        yc_add_note_titled(t, IT_INFO, what == SAID_REFUSED ? NULL : title, text);
        free(text);
    }
}

static void job_after(void *u, bool ran) {
    job *j = u;
    if (ran && yc_bot_project(j->bot) > 0) {
        kept *k = kept_of(j->bot, true);
        k->waits = j->waits;
        if (j->view) { free(k->view); k->view = j->view; j->view = NULL; }
        if (j->told.len) { free(k->told); k->told = yb_buf_take(&j->told); }
        yc_thread *t = j->thread > 0 && !j->again ? yc_thread_get(j->thread) : NULL;
        if (t) note(j, t);
        if (j->err) yc_toast(j->err, 2);
        if (j->trashed) { yc_skill_forget_path(j->trashed); j->trashed = NULL; }
        if (j->live) yc_skills_catalog_refresh();   /* (Claude's plugin folder, Codex's extra root, ACP's list) */
        if (j->changed) {
            yc_res_invalidate_kind(RK_BOT_SKILLS);
            yc_bot_home_changed(j->bot);
            yc_bot_changed(j->bot);
        }
    }
    job_free(j);
}

static job *job_new(op_kind op, int64_t bot) {
    job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->op = op;
    j->bot = bot;
    j->folder = yc_bot_folder(bot);
    j->base = base_of(bot);
    j->now = yc_bot_now();
    return j;
}

static void run(job *j) {
    char *key = yb_printf("bot:%lld", (long long)j->bot);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = key }, job_work, job_after, j);
    free(key);
}

/* before a turn, no other running in its folder: what changed since the last one is its owner's own doing */
void yc_botskill_before_turn(yc_thread *t, int64_t bot) {
    job *j = job_new(OP_LOOK, bot);
    j->owner = j->again = true;
    j->thread = t->id;
    run(j);
}

void yc_botskill_turn_ended(yc_thread *t, int64_t bot, bool owner) {
    job *j = job_new(OP_LOOK, bot);
    j->owner = owner;
    j->thread = t->id;
    j->from = yb_strdup(t->title ? t->title : "");
    run(j);
}

void yc_botskill_load(int64_t bot, bool cut) {   /* at start; cut: a turn was cut off, what it wrote is not taken as the owner's */
    job *j = job_new(cut ? OP_LOOK : OP_VIEW, bot);
    j->from = cut ? yb_strdup(YC_T("core-memory-cut-off")) : NULL;
    run(j);
}

void yc_botskill_taken(int64_t bot) {   /* a bot that came from another computer: its folder has its skills, its owner's doing */
    job *j = job_new(OP_LOOK, bot);
    j->owner = j->again = true;
    run(j);
}

static bool runs(const char *path) {   /* its owner may run it (Windows: says nothing) */
    uv_fs_t s;
    bool x = uv_fs_stat(NULL, &s, path, NULL) == 0 && (s.statbuf.st_mode & 0100);
    uv_fs_req_cleanup(&s);
    return x;
}

/* on the pool, under the bot's key: the live ones, each file of them, into p; how many could not be taken (a link in one) */
int yc_botskill_pack(int64_t bot, yc_botpack *p) {
    char *base = base_of(bot);
    recs *R = malloc(sizeof *R);
    if (!R || !(p->skills = calloc(YC_PACK_SKILLS, sizeof *p->skills))) abort();
    recs_read(base, R);
    int left = 0;
    for (int off = 0; off < 2; off++) {
        char *dir = yb_printf("%s/%s", base, off ? "skills-off" : "skills");
        uv_fs_t req;
        uv_dirent_t e;
        if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0)
            while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
                if (e.name[0] == '.') continue;
                char *d = yb_printf("%s/%s", dir, e.name);
                tree t;
                look(d, e.name, &t);
                const rec *r = rec_of(R, e.name, false);
                if (t.there && (t.why || !name_ok(e.name) || p->nskills == YC_PACK_SKILLS)) left++;
                else if (t.there) {
                    yc_pack_skill *s = &p->skills[p->nskills++];
                    s->name = yb_strdup(e.name);
                    s->own = r && r->own;
                    s->off = off;
                    for (int i = 0; i < t.n; i++) {
                        char *f = yb_printf("%s/%s", d, t.f[i].rel);
                        size_t n = 0;
                        char *text = yb_fs_read(f, YC_BSK_BYTES, &n);
                        if (text) yc_pack_add(&s->f, &s->nf, t.f[i].rel, text, n, runs(f));
                        free(text); free(f);
                    }
                }
                tree_free(&t);
                free(d);
            }
        uv_fs_req_cleanup(&req);
        free(dir);
    }
    free(R); free(base);
    return left;
}

void yc_botskill_command(int64_t bot, int op, const char *name, int64_t at) {   /* CMD_BOT_SKILL */
    if (yc_bot_project(bot) <= 0 || !name_ok(name)) return;
    job *j = job_new(OP_COMMAND, bot);
    j->cmd = op;
    j->name = yb_strdup(name);
    j->at = at;
    run(j);
}

void yc_botskill_forget_bot(int64_t bot) {   /* its live copies, its record: to the trash (an id may be used again) */
    for (kept **pp = &all; *pp; pp = &(*pp)->next)
        if ((*pp)->bot == bot) { kept *k = *pp; *pp = k->next; free(k->view); free(k->told); free(k); break; }
    char *key = yb_printf("bot:%lld", (long long)bot);
    yc_folder_to_trash(base_of(bot), key);
    free(key);
}

void yc_botskill_free(void) { while (all) { kept *k = all; all = k->next; free(k->view); free(k->told); free(k); } }

int yc_botskill_waiting(int64_t bot) { kept *k = kept_of(bot, false); return k ? k->waits : 0; }

/* ---- what its sessions are told ---- */
static kept *of_thread(const yc_thread *t) {   /* t is the bot itself in its own folder (not another role working there) */
    const char *ref = t && !t->worktree ? yc_bot_role(t->project) : NULL;
    return ref && t->role && !strcmp(ref, t->role) ? kept_of(yc_bot_of_project(t->project), false) : NULL;
}

void yc_botskill_seen(yc_thread *t) {   /* a session starting: it loads what is live now */
    kept *k = of_thread(t);
    if (k && k->view) yb_replace(&t->skills_seen, k->view);
}

/* for its system prompt: what it has, each with when to use it. Its CLI lists them too, but one with many skills lists names
 * alone (Codex, seen 12-25: a skill it had written was there and never used) */
char *yc_botskill_list(yc_thread *t) {
    kept *k = of_thread(t);
    return k ? yc_bsk_list(k->view) : NULL;
}

/* before a message: what is live that its session (running) did not start with, and what is wrong with what it wrote */
char *yc_botskill_delta(yc_thread *t) {
    kept *k = of_thread(t);
    if (!k) return NULL;
    char *d = t->drv && k->view ? yc_bsk_delta(t->skills_seen, k->view) : NULL, *s = d;
    if (t->drv && k->view) yb_replace(&t->skills_seen, k->view);
    if (k->told) {
        s = yb_printf("[ycode: in your skills/, not taken as skills of yours:\n%s]\n\n%s", k->told, d ? d : "");
        free(k->told);
        k->told = NULL;
        free(d);
    }
    return s;
}

/* ---- RK_BOT_SKILLS (the IO lane; extra the bot's folder) ---- */
#define TEXT_MOST (256u << 10)   /* one's files shown whole up to this; past it cut, said */

static char *read_file(const char *dir, const char *rel, size_t *n) {
    char *p = yb_printf("%s/%s", dir, rel), *s = yb_fs_read(p, YC_BSK_BYTES, n);
    free(p);
    if (!s) *n = 0;
    return s;
}

static bool is_text(const char *s, size_t n) { return s && !memchr(s, 0, n) && yb_utf8_valid(s, n); }

static const tree_file *file_in(const tree *t, const char *rel) { for (int i = 0; i < t->n; i++) if (!strcmp(t->f[i].rel, rel)) return &t->f[i]; return NULL; }

/* what is different, file by file, SKILL.md first: a new one whole, a changed one with its lines marked */
static void changes_text(const char *old_dir, const tree *old, const char *dir, const tree *now, yb_buf *b, yyjson_mut_doc *d, yyjson_mut_val *files) {
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < now->n; i++) {
        const tree_file *f = &now->f[i], *was = old ? file_in(old, f->rel) : NULL;
        if (!strcmp(f->rel, "SKILL.md") != (pass == 0)) continue;
        bool same = was && was->h == f->h;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, files);
        yyjson_mut_obj_add_strcpy(d, o, "path", f->rel);
        yyjson_mut_obj_add_bool(d, o, "script", f->script);
        yyjson_mut_obj_add_int(d, o, "state", same ? 0 : was ? 2 : 1);
        if (same) continue;
        size_t n = 0, on = 0;
        char *text = read_file(dir, f->rel, &n), *before = was ? read_file(old_dir, f->rel, &on) : NULL, *diff = NULL;
        if (pass) { char *h = yb_printf("%s==== %s ====\n", b->len ? "\n" : "", f->rel); yb_buf_puts(b, h); free(h); }
        if (!is_text(text, n)) yb_buf_puts(b, "(not text)\n");
        else if (before && is_text(before, on) && (diff = yc_bsk_diff(before, on, text, n))) yb_buf_puts(b, diff);
        else { yb_buf_append(b, text, n); if (n && text[n - 1] != '\n') yb_buf_puts(b, "\n"); }
        free(text); free(before); free(diff);
    }
    for (int i = 0; old && i < old->n; i++) {
        if (file_in(now, old->f[i].rel)) continue;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, files);
        yyjson_mut_obj_add_strcpy(d, o, "path", old->f[i].rel);
        yyjson_mut_obj_add_int(d, o, "state", 3);
    }
}

static void add_desc(yyjson_mut_doc *d, yyjson_mut_val *o, const char *dir, const char *name) {
    size_t n = 0;
    char *md = read_file(dir, "SKILL.md", &n), desc[600];
    yc_bsk_meta(name, md, md ? n : 0, desc, sizeof desc);
    yyjson_mut_obj_add_strcpy(d, o, "desc", desc);
    free(md);
}

static void add_waiting(yyjson_mut_doc *d, yyjson_mut_val *arr, const char *base, const rec *r) {
    char *dir = in(base, "waiting", r->name);
    yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
    yyjson_mut_obj_add_strcpy(d, o, "name", r->name);
    yyjson_mut_obj_add_sint(d, o, "at", r->wait_at);
    yyjson_mut_obj_add_sint(d, o, "thread", r->wait_thread);
    yyjson_mut_obj_add_strcpy(d, o, "from", r->wait_from);
    yyjson_mut_obj_add_bool(d, o, "change", r->own);
    add_desc(d, o, dir, r->name);
    free(dir);
}

void yc_botskill_waiting_json(yyjson_mut_doc *d, yyjson_mut_val *arr, int64_t bot) {   /* RK_BOT_HOME's, on the pool */
    recs *R = malloc(sizeof *R);
    if (!R) abort();
    char *base = base_of(bot);
    recs_read(base, R);
    for (int i = 0; i < R->n; i++) if (R->r[i].waits) add_waiting(d, arr, base, &R->r[i]);
    free(base);
    free(R);
}

static void add_live(yyjson_mut_doc *d, yyjson_mut_val *arr, const char *base, const char *folder, const recs *R, bool off) {
    char *dir = yb_printf("%s/%s", base, off ? "skills-off" : "skills");
    uv_fs_t req;
    int k = 0;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF && k < RECS_MAX) {
            char *p = yb_printf("%s/%s", dir, e.name);
            if (name_ok(e.name) && yb_fs_kind_of(p, false) == YB_FS_DIR) {
                const rec *r = NULL;
                for (int i = 0; i < R->n && !r; i++) if (R->r[i].own && !strcmp(R->r[i].name, e.name)) r = &R->r[i];
                yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
                yyjson_mut_obj_add_strcpy(d, o, "name", e.name);
                yyjson_mut_obj_add_bool(d, o, "own", r != NULL);
                yyjson_mut_obj_add_bool(d, o, "off", off);
                int64_t at = r ? r->at : 0;
                if (!r) {   /* (its owner's: when it was put there) */
                    uv_fs_t st;
                    if (uv_fs_stat(NULL, &st, p, NULL) == 0) at = (int64_t)st.statbuf.st_mtim.tv_sec;
                    uv_fs_req_cleanup(&st);
                }
                yyjson_mut_obj_add_sint(d, o, "at", at);
                yyjson_mut_obj_add_bool(d, o, "undo", r && (r->was == WAS_NEW || r->was == WAS_CHANGED));
                char *file = r && folder ? yb_printf("%s/skills/%s/SKILL.md", folder, e.name) : yb_printf("%s/SKILL.md", p);
                yyjson_mut_obj_add_strcpy(d, o, "path", file);
                free(file);
                add_desc(d, o, p, e.name);
                k++;
            }
            free(p);
        }
    }
    uv_fs_req_cleanup(&req);
    free(dir);
}

YC_RES_COMPUTE(yc_res_bot_skills) {
    (void)root; (void)err;
    char *base = base_of(key.id);
    recs *R = malloc(sizeof *R);
    if (!R) abort();
    recs_read(base, R);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (key.path && *key.path) {   /* one: what waits of it, against the live one; else the live one */
        rec *r = name_ok(key.path) ? rec_of(R, key.path, false) : NULL;
        bool waits = r && r->waits;
        char *live = name_ok(key.path) ? live_path(base, key.path, NULL) : NULL, *dir = waits ? in(base, "waiting", key.path) : live ? yb_strdup(live) : NULL;
        tree now, old;
        memset(&now, 0, sizeof now);
        memset(&old, 0, sizeof old);
        if (dir) look(dir, key.path, &now);
        if (waits && r->own) look(live, key.path, &old);
        yb_buf b = { 0 };
        yyjson_mut_obj_add_strcpy(d, o, "name", key.path);
        yyjson_mut_obj_add_bool(d, o, "there", now.there);
        yyjson_mut_obj_add_bool(d, o, "waits", waits);
        yyjson_mut_obj_add_bool(d, o, "change", old.there);
        yyjson_mut_obj_add_sint(d, o, "at", waits ? r->wait_at : r ? r->at : 0);
        yyjson_mut_obj_add_strcpy(d, o, "from", waits ? r->wait_from : "");
        yyjson_mut_val *files = yyjson_mut_obj_add_arr(d, o, "files");
        if (now.there) changes_text(live, old.there ? &old : NULL, dir, &now, &b, d, files);
        bool cut = b.len > TEXT_MOST;
        yyjson_mut_obj_add_strncpy(d, o, "text", b.p ? b.p : "", cut ? yb_utf8_cut(b.p, b.len, TEXT_MOST) : b.len);
        yyjson_mut_obj_add_bool(d, o, "cut", cut);
        yb_buf_free(&b);
        tree_free(&now); tree_free(&old);
        free(live); free(dir);
    } else {
        yyjson_mut_val *live = yyjson_mut_obj_add_arr(d, o, "skills"), *waiting = yyjson_mut_obj_add_arr(d, o, "waiting"), *gone = yyjson_mut_obj_add_arr(d, o, "gone"),
                       *refused = yyjson_mut_obj_add_arr(d, o, "refused");
        add_live(d, live, base, extra, R, false);
        add_live(d, live, base, extra, R, true);
        for (int i = 0; i < R->n; i++) {
            const rec *r = &R->r[i];
            if (r->waits) add_waiting(d, waiting, base, r);
            if (r->was == WAS_GONE && !r->own) { yyjson_mut_val *g = yyjson_mut_arr_add_obj(d, gone); yyjson_mut_obj_add_strcpy(d, g, "name", r->name); yyjson_mut_obj_add_sint(d, g, "at", r->at); }
            if (r->refused) { yyjson_mut_val *g = yyjson_mut_arr_add_obj(d, refused); yyjson_mut_obj_add_strcpy(d, g, "name", r->name); yyjson_mut_obj_add_int(d, g, "why", r->why); }
        }
    }
    char *out = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    free(R); free(base);
    return out;
}
