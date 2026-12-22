/* Files on a server (ssh.h; servers.md SV13), over sshsftp.c.
 *
 * Small things (a folder listed, made, something renamed, removed) share a connection a server and a conversation (0: the
 * person), kept KEEP_IDLE for the next one. A transfer has a connection of its own: stopping it is ending that.
 *
 * Sent: read here a piece at a time on the IO lane, written there to ".ycode-<random>.part" beside its place with at most
 * AHEAD requests unanswered, its size looked at, then renamed over: there is never half a file under the name. Stopped, or
 * the connection lost: the part is removed (over another connection when it was lost; what is left is said). Fetched: the
 * same the other way round, the part here noted in <data>/ssh/tmp so a core that died is tidied up after. Neither has more
 * than about 2 MB of a file in memory. */
#include "core/ssh/ssh.h"
#include "core/lanes.h"
#include "core/res.h"
#include "base/sha256.h"
#include "os/fs.h"
#include "proto/browse.h"
#include <stdlib.h>
#include <string.h>

#define KEEPS 8               /* connections kept; all busy: refused */
#define KEEP_OPS 3            /* small things at once on one */
#define KEEP_IDLE 60.0
#define OP_SECONDS 60.0       /* one small thing's most, the person's answering not counted */
#define READDIRS 4            /* asked for at once */
#define STATS 16              /* links looked at, at once */
#define COUNT_MAX 50000       /* of a folder past YC_SF_ENTRIES: counted up to here */
#define AHEAD 32              /* a transfer's requests unanswered */
#define PIECE (8 * YC_SFTP_BLOCK)   /* read from this disk at a time, at most 2 such waiting to go */
#define STALL 90.0            /* nothing moved */
#define CLEAN_SECONDS 20.0    /* for the part's removal */
#define DIRS 24               /* folders' lists kept for RK_SRVDIR; the one used longest ago goes */
#define TICK 250

static uv_timer_t tick;
static bool tick_made;
static void ticking(void);

static uint32_t hexes(char *out17) {   /* 16 hex digits */
    unsigned char r[8];
    if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) abort();
    for (int i = 0; i < 8; i++) yb_snprintf(out17 + i * 2, 3, "%02x", r[i]);
    return r[0];
}

/* "~/x" as SFTP has it: from the login's home, where it begins */
static const char *there(const char *p) { return !p || !*p || !strcmp(p, "~") || !strcmp(p, "~/") ? "." : !strncmp(p, "~/", 2) ? p + 2 : p; }

/* ---- small things ---- */

typedef struct keep { struct keep *next; char server[24]; int64_t thread; bool quiet; yc_sftp *s; int busy; double idle; } keep;
static keep *keeps;

enum { S_WHERE, S_OPENING, S_READING, S_LINKS, S_LOOK, S_DO, S_WHY };
struct yc_sfop {
    yc_sfop *next;
    keep *k;
    int op, step, out;        /* out: its requests unanswered */
    char *path, *to;
    yc_sfdone done;
    void *u;
    yc_sfanswer a;
    char handle[256]; size_t nhandle;
    bool eof;
    int at;                   /* LINKS: the next entry looked at */
    int links;
    struct { uint32_t id; int e; } st[STATS];
    double until;
};
static yc_sfop *ops;

static void answer_free(yc_sfanswer *a) { for (int i = 0; i < a->n; i++) free(a->e[i].name); free(a->e); free(a->path); }

static void op_end(yc_sfop *o) {
    for (yc_sfop **p = &ops; *p; p = &(*p)->next) if (*p == o) { *p = o->next; break; }
    if (o->k) { o->k->busy--; o->k->idle = yb_now(); }
    if (o->done) o->done(o->u, &o->a);
    answer_free(&o->a);
    free(o->path);
    free(o->to);
    free(o);
}

static void keep_gone(void *u, const yc_sferr *e) {
    keep *k = u;
    for (keep **p = &keeps; *p; p = &(*p)->next) if (*p == k) { *p = k->next; break; }
    for (yc_sfop *o = ops, *n; o; o = n) {
        n = o->next;
        if (o->k != k) continue;
        o->k = NULL;
        o->a.err = *e;
        op_end(o);
        n = ops;   /* (its caller may have started another) */
    }
    free(k);
}

static void op_got(void *u, const yc_sftp_msg *m);
static uint32_t op_path(yc_sfop *o, int type, const char *path) {
    yb_buf b = { 0 };
    uint32_t id = yc_sftp_next_id(o->k->s);
    yc_sftp_put_path(&b, type, id, path);
    o->out++;
    yc_sftp_ask(o->k->s, &b, id, op_got, o);
    return id;
}
static void op_handle(yc_sfop *o, int type) {
    yb_buf b = { 0 };
    uint32_t id = yc_sftp_next_id(o->k->s);
    yc_sftp_put_handle(&b, type, id, (yc_sftp_str){ o->handle, o->nhandle });
    o->out++;
    yc_sftp_ask(o->k->s, &b, id, op_got, o);
}

static void entries_add(yc_sfop *o, const yc_sftp_msg *m) {
    yc_sftp_str it = m->text, name;
    yc_sftp_attrs a;
    while (yc_sftp_next_name(&it, &name, &a)) {
        if ((name.n == 1 && name.p[0] == '.') || (name.n == 2 && !memcmp(name.p, "..", 2)) || !name.n) continue;
        if (o->a.n == YC_SF_ENTRIES || name.n > 255 || memchr(name.p, '\n', name.n) || memchr(name.p, '/', name.n) || !yb_utf8_valid(name.p, name.n)) { o->a.more++; continue; }
        if (o->a.n % 256 == 0) o->a.e = yb_realloc(o->a.e, (size_t)(o->a.n + 256) * sizeof *o->a.e);
        yc_sfentry *e = &o->a.e[o->a.n++];
        *e = (yc_sfentry){ .name = yb_strndup(name.p, name.n), .kind = yc_sftp_is_dir(&a) ? YB_FS_DIR : yc_sftp_is_file(&a) ? YB_FS_FILE : YB_FS_OTHER, .size = a.size, .mtime = a.mtime, .mode = a.mode, .link = yc_sftp_is_link(&a) };
        o->links += e->link;
    }
}

static int by_kind_name(const void *x, const void *y) {
    const yc_sfentry *a = x, *b = y;
    if ((a->kind == YB_FS_DIR) != (b->kind == YB_FS_DIR)) return a->kind == YB_FS_DIR ? -1 : 1;
    int c = strcasecmp(a->name, b->name);
    return c ? c : strcmp(a->name, b->name);
}

static void links_next(yc_sfop *o) {
    int now = 0;
    for (int i = 0; i < STATS; i++) now += o->st[i].id != 0;
    for (; o->links > 0 && o->at < o->a.n && now < STATS; o->at++) {
        if (!o->a.e[o->at].link || o->a.err.code) continue;
        o->links--;
        char *p = yb_printf("%s%s%s", o->a.path, o->a.path[strlen(o->a.path) - 1] == '/' ? "" : "/", o->a.e[o->at].name);
        int s = 0;
        while (o->st[s].id) s++;
        o->st[s].e = o->at;
        o->st[s].id = op_path(o, YC_SFTP_STAT, p);
        now++;
        free(p);
    }
    if (o->out) return;
    if (o->a.n) yb_qsort(o->a.e, (size_t)o->a.n, sizeof *o->a.e, by_kind_name);
    op_end(o);
}

static void op_do(yc_sfop *o) {   /* what was asked for, but a list */
    o->step = S_DO;
    if (o->op == YC_SF_REMOVE) { op_path(o, o->eof ? YC_SFTP_RMDIR : YC_SFTP_REMOVE, o->path); return; }   /* (eof here: it is a folder) */
    yb_buf b = { 0 };
    uint32_t id = yc_sftp_next_id(o->k->s);
    if (o->op == YC_SF_MKDIR) yc_sftp_put_mkdir(&b, id, o->path); else yc_sftp_put_rename(&b, id, o->path, o->to, false);
    o->out++;
    yc_sftp_ask(o->k->s, &b, id, op_got, o);
}

static void op_got(void *u, const yc_sftp_msg *m) {
    yc_sfop *o = u;
    o->out--;
    bool good = m->type == YC_SFTP_STATUS && m->code == YC_SFTP_OK;
    yc_sftp_str it = m->text, name;
    yc_sftp_attrs a;
    switch (o->step) {
    case S_WHERE:
        if (m->type != YC_SFTP_NAME || !yc_sftp_next_name(&it, &name, &a) || !name.n || name.n >= YC_SF_PATH || !yb_utf8_valid(name.p, name.n) || memchr(name.p, '\n', name.n)) { yc_sferr_of(&o->a.err, m); op_end(o); return; }
        o->a.path = yb_strndup(name.p, name.n);
        o->step = S_OPENING;
        op_path(o, YC_SFTP_OPENDIR, o->a.path);
        return;
    case S_OPENING:
        if (m->type != YC_SFTP_HANDLE) { yc_sferr_of(&o->a.err, m); if (o->a.err.code != YC_SF_MISSING && o->a.err.code != YC_SF_SERVER) { op_end(o); return; } o->step = S_WHY; op_path(o, YC_SFTP_STAT, o->a.path); return; }   /* (a file: "no such file" is what it says) */
        memcpy(o->handle, m->text.p, m->text.n);
        o->nhandle = m->text.n;
        o->step = S_READING;
        for (int i = 0; i < READDIRS; i++) op_handle(o, YC_SFTP_READDIR);
        return;
    case S_READING:
        if (m->type == YC_SFTP_NAME) entries_add(o, m);
        else { o->eof = true; if (!(m->type == YC_SFTP_STATUS && m->code == YC_SFTP_EOF)) yc_sferr_of(&o->a.err, m); }
        if (o->a.more > COUNT_MAX) o->eof = true;
        if (!o->eof) { op_handle(o, YC_SFTP_READDIR); return; }
        if (o->out) return;
        o->step = S_LINKS;
        if (o->links > YC_SF_LINKS) o->links = YC_SF_LINKS;
        op_handle(o, YC_SFTP_CLOSE);
        links_next(o);
        return;
    case S_LINKS:
        for (int i = 0; i < STATS; i++) {
            if (o->st[i].id != m->id) continue;
            o->st[i].id = 0;
            yc_sfentry *e = &o->a.e[o->st[i].e];
            if (m->type == YC_SFTP_ATTRS) { e->kind = yc_sftp_is_dir(&m->attrs) ? YB_FS_DIR : yc_sftp_is_file(&m->attrs) ? YB_FS_FILE : YB_FS_OTHER; e->size = m->attrs.size; }
        }
        links_next(o);
        return;
    case S_LOOK:   /* REMOVE: a folder, or not */
        if (m->type != YC_SFTP_ATTRS) { yc_sferr_of(&o->a.err, m); op_end(o); return; }
        o->eof = yc_sftp_is_dir(&m->attrs);
        op_do(o);
        return;
    case S_DO:
        if (good) { op_end(o); return; }
        yc_sferr_of(&o->a.err, m);
        if (o->a.err.code != YC_SF_SERVER) { op_end(o); return; }
        if (o->op == YC_SF_REMOVE) { if (o->eof) o->a.err.code = YC_SF_NOT_EMPTY; op_end(o); return; }
        o->step = S_WHY;   /* "Failure" is what version 3 has for a name that is taken */
        op_path(o, YC_SFTP_LSTAT, o->op == YC_SF_MKDIR ? o->path : o->to);
        return;
    case S_WHY:
        if (m->type == YC_SFTP_ATTRS && o->op != YC_SF_LIST) o->a.err.code = YC_SF_EXISTS;
        else if (m->type == YC_SFTP_ATTRS && !yc_sftp_is_dir(&m->attrs)) { o->a.err.code = YC_SF_NOT_DIR; o->a.err.line[0] = 0; }
        op_end(o);
        return;
    }
}

static uv_timer_t late;   /* "never from inside the call": a refused one's answer */
static struct { yc_sfdone done; void *u; } lates[96];   /* (more than an agent's jobs may be) */
static int nlates;
static bool late_made;
static void on_late(uv_timer_t *t) {
    (void)t;
    while (nlates) {
        yc_sfdone d = lates[0].done;
        void *u = lates[0].u;
        memmove(lates, lates + 1, sizeof lates[0] * (size_t)--nlates);
        yc_sfanswer a = { .err = { .code = YC_SF_BUSY } };
        d(u, &a);
    }
}
static void refuse_later(yc_sfdone done, void *u) {
    if (!done || nlates == 96) return;
    lates[nlates].done = done;
    lates[nlates++].u = u;
    if (!late_made) { uv_timer_init(&CORE.loop, &late); late_made = true; }
    uv_timer_start(&late, on_late, 0, 0);
}

yc_sfop *yc_sfop_start(int op, const char *server, int64_t thread, const char *path, const char *to, bool quiet, yc_sfdone done, void *u) {
    keep *k = keeps;
    int n = 0;
    for (keep *x = keeps; x; x = x->next) n++;
    while (k && (strcmp(k->server, server) || k->thread != thread || k->quiet != quiet || k->busy >= KEEP_OPS)) k = k->next;
    if (!k) {
        if (n >= KEEPS) {   /* an idle one's place */
            keep *old = NULL;
            for (keep *x = keeps; x; x = x->next) if (!x->busy && (!old || x->idle < old->idle)) old = x;
            if (!old) { refuse_later(done, u); return NULL; }
            for (keep **p = &keeps; *p; p = &(*p)->next) if (*p == old) { *p = old->next; break; }
            yc_sftp_end(old->s);
            free(old);
        }
        k = yb_calloc(1, sizeof *k);
        yb_snprintf(k->server, sizeof k->server, "%s", server);
        k->thread = thread;
        k->quiet = quiet;
        const char *why = NULL;
        k->s = yc_sftp_start(server, thread, NULL, quiet, keep_gone, k, &why);
        if (!k->s) { free(k); refuse_later(done, u); return NULL; }
        k->next = keeps;
        keeps = k;
    }
    k->busy++;
    yc_sfop *o = yb_calloc(1, sizeof *o);
    o->k = k;
    o->op = op;
    o->path = yb_strdup(there(path));
    o->to = to ? yb_strdup(there(to)) : NULL;
    o->done = done;
    o->u = u;
    o->until = yb_now() + OP_SECONDS;
    o->next = ops;
    ops = o;
    if (op == YC_SF_LIST) { o->step = S_WHERE; op_path(o, YC_SFTP_REALPATH, o->path); }
    else if (op == YC_SF_REMOVE) { o->step = S_LOOK; op_path(o, YC_SFTP_LSTAT, o->path); }
    else op_do(o);
    ticking();
    return o;
}

void yc_sfop_drop(yc_sfop *o) { if (o) o->done = NULL; }

/* ---- RK_SRVDIR: "<server> \x1f <path>", the lines of proto/browse.h ---- */

typedef struct { char *key; char *blob; size_t n; char *err; bool fresh, busy, again; double used, got; } dirlist;   /* again: changed while it was being listed */
static dirlist dirs[DIRS];

static void dir_got(void *u, const yc_sfanswer *a) {
    dirlist *d = &dirs[(intptr_t)u];
    d->busy = false;
    free(d->blob);
    free(d->err);
    d->blob = d->err = NULL;
    if (a->err.code) d->err = yc_sferr_text(&a->err);
    else {
        yb_buf b = { 0 };
        yb_buf_puts(&b, a->path);
        yb_buf_puts(&b, "\n");
        for (int hidden = 0; hidden < 2; hidden++) {
            if (hidden) yb_buf_puts(&b, ".\n");
            for (int i = 0; i < a->n; i++) {
                const yc_sfentry *e = &a->e[i];
                if ((e->name[0] == '.') != hidden) continue;
                if (e->kind == YB_FS_DIR) yc_browse_put_folder(&b, e->name, e->mtime, true);
                else yc_browse_put_file(&b, e->name, e->mtime, e->size);
            }
        }
        if (a->more) { char m[32]; yb_snprintf(m, sizeof m, "m\t%d\n", a->more); yb_buf_puts(&b, m); }
        d->n = b.len;
        d->blob = yb_buf_take(&b);
    }
    d->fresh = !d->again;
    d->again = false;
    d->got = yb_now();
    yc_res_invalidate((yc_rkey){ RK_SRVDIR, 0, 0, d->key });
}

char *yc_res_srvdir_now(yc_rkey key, size_t *n, char **err) {
    const char *sep = key.path ? strchr(key.path, '\x1f') : NULL;
    char server[24];
    if (!sep || (size_t)(sep - key.path) >= sizeof server) { *err = yb_strdup(YB_T("core-srv-gone")); return NULL; }
    yb_snprintf(server, sizeof server, "%.*s", (int)(sep - key.path), key.path);
    if (!yc_srv_get(server)) { *err = yb_strdup(YB_T("core-srv-gone")); return NULL; }
    int at = -1, old = -1;
    for (int i = 0; i < DIRS; i++) {
        if (dirs[i].key && !strcmp(dirs[i].key, key.path)) at = i;
        if (!dirs[i].busy && (old < 0 || !dirs[i].key || (dirs[old].key && dirs[i].used < dirs[old].used))) old = i;
    }
    if (at < 0) {
        if (old < 0) { *err = yb_strdup(YB_T("core-srv-busy")); return NULL; }
        at = old;
        free(dirs[at].key); free(dirs[at].blob); free(dirs[at].err);
        dirs[at] = (dirlist){ .key = yb_strdup(key.path) };
    }
    dirlist *d = &dirs[at];
    d->used = yb_now();
    if (d->fresh && d->used - d->got < 5) {   /* what was just listed; asked for again after this: listed again */
        d->fresh = false;
        if (d->err) { *err = d->err; d->err = NULL; return NULL; }
        *n = d->n;
        char *b = d->blob;
        d->blob = NULL;
        return b;
    }
    if (!d->busy) { d->busy = true; yc_sfop_start(YC_SF_LIST, server, 0, sep + 1, NULL, false, dir_got, (void *)(intptr_t)at); }
    return NULL;
}

/* a folder changed by us: listed again where it is shown */
static void dir_changed(const char *server, const char *path) {
    char *dir = yb_strdup(path), *sl = strrchr(dir, '/');
    if (sl) sl[sl == dir ? 1 : 0] = 0; else { free(dir); dir = yb_strdup(""); }
    char *key = yb_printf("%s\x1f%s", server, dir);
    for (int i = 0; i < DIRS; i++) if (dirs[i].busy && !strcmp(dirs[i].key, key)) dirs[i].again = true;
    yc_res_invalidate((yc_rkey){ RK_SRVDIR, 0, 0, key });
    free(key);
    free(dir);
}

/* ---- the person's changes on a server (CMD_SRV_FILE): recorded, a failure said ---- */

typedef struct { int64_t log; double at; char server[24]; char *path, *to; } change;
static void change_done(void *u, const yc_sfanswer *a) {
    change *c = u;
    char *t = a->err.code ? yc_sferr_text(&a->err) : NULL;
    yc_srvlog_end(c->log, t ? YC_SRVLOG_FAILED : YC_SRVLOG_DONE, 0, (yb_now() - c->at) * 1000, 0, NULL, 0, NULL, 0, t);
    if (t) yc_toast(t, 2);
    free(t);
    dir_changed(c->server, c->path);
    if (c->to) dir_changed(c->server, c->to);
    free(c->path);
    free(c->to);
    free(c);
}
static void change_start(int op, const yc_srv *s, const char *path, const char *to) {
    if (!path || !*path || strlen(path) >= YC_SF_PATH || (op == YC_SF_RENAME && (!to || !*to || strlen(to) >= YC_SF_PATH))) return;
    change *c = yb_calloc(1, sizeof *c);
    char *text = op == YC_SF_RENAME ? yb_printf("mv %s %s", path, to) : yb_printf("%s %s", op == YC_SF_MKDIR ? "mkdir" : "rm", path);
    yc_srvlog_row r = { .srv = s, .kind = YC_SRVLOG_FILE, .by = YC_SRVLOG_BY_PERSON, .text = text };
    c->log = yc_srvlog_begin(&r, YC_SRVLOG_RUNNING);
    free(text);
    c->at = yb_now();
    yb_snprintf(c->server, sizeof c->server, "%s", s->id);
    c->path = yb_strdup(path);
    c->to = yb_strdup(op == YC_SF_RENAME ? to : NULL);
    yc_sfop_start(op, s->id, 0, path, to, false, change_done, c);
}

/* ---- transfers ---- */

enum { X_WAIT, X_SOURCE /* its file here looked at and opened (up) */, X_CONNECT, X_STAT, X_WHERE, X_PLACE /* the part here made (down) */, X_OPEN, X_MODE, X_DATA, X_CLOSE, X_CHECK,
       X_ROOM /* the old one removed first: a server without posix-rename */, X_NAME, X_PUT /* the part here renamed (down) */, X_CLEAN, X_OVER };
typedef struct { uint32_t id; uint64_t at; uint32_t n, have; char *b; bool used; } slot;

struct yc_xfer {
    yc_xfer *next;
    int id, state, step;
    char server[24], *name;
    int64_t thread;
    bool up, over, stopping;
    char *remote, *local, *under, *final;   /* final: where it goes there once links are followed */
    uint64_t want_size; int64_t want_mtime;
    void (*done)(void *u, const yc_xfer *x);
    void *u;
    yc_sferr err;
    uint64_t size, bytes;
    double at, began, ended, moved, clean_until;
    int64_t log;
    int mode;                 /* the one it gets */
    bool there_now;           /* something is replaced */
    /* running */
    yc_sftp *s;
    char handle[256]; size_t nhandle;
    char *part;               /* the unfinished file's path (there, or here) */
    char mark[17];            /* its note in <data>/ssh/tmp */
    bool made;                /* the part was asked for */
    bool io;                  /* a pool task has it: not freed, the file's fields not touched */
    int fd;
    yb_sha256 sha;
    char sum[65];
    uint64_t to;              /* up: read from this disk so far; down: asked for so far */
    uint64_t sent;            /* up: given to ssh */
    char *piece[2]; size_t npiece[2]; size_t apiece;   /* up: read, the first being sent (apiece of it is) */
    bool eof;
    slot v[AHEAD];
    int out;
    uint64_t base;            /* down: whole up to here */
    uint64_t end;             /* down: where it ended (UINT64_MAX not yet) */
    yb_buf w;                 /* down: whole, not yet written here */
    bool cleaning, naming;    /* the part's removal over another connection; the end came while it was being renamed */
    char *left;
};
static yc_xfer *xfers;        /* oldest first */
static int next_xfer;
static bool told_dirty;

static void xtold(void) { told_dirty = true; ticking(); }

enum { IO_SOURCE, IO_READ, IO_PLACE, IO_WRITE, IO_PUT, IO_DROP };
typedef struct {
    yc_xfer *x;
    int what;
    char *data_dir;
    char *b; size_t n;        /* READ: got; WRITE: to be written */
    size_t want;
    uint64_t at;
    yc_sferr e;
} iojob;

static void local_err(yc_sferr *e, int err) { e->code = YC_SF_LOCAL; yb_snprintf(e->line, sizeof e->line, "%s", yb_fs_err_text(err)); }

/* path (a file that is there, or one in a folder that is) inside `under`, links followed */
bool yc_sf_inside(const char *path, const char *under, bool exists) {
    uv_fs_t a, b;
    char *dir = yb_strdup(path);
    if (!exists) { char *s = strrchr(dir, '/'), *s2 = strrchr(dir, '\\'); if (s2 > s) s = s2; if (!s) { free(dir); return false; } s[1] = 0; }
    bool ok = uv_fs_realpath(NULL, &a, dir, NULL) == 0 && a.ptr;
    if (ok) {
        ok = uv_fs_realpath(NULL, &b, under, NULL) == 0 && b.ptr;
        if (ok) { size_t n = strlen(b.ptr); const char *p = a.ptr; ok = !strncmp(p, b.ptr, n) && (!p[n] || p[n] == '/' || p[n] == '\\'); }
        uv_fs_req_cleanup(&b);
    }
    uv_fs_req_cleanup(&a);
    free(dir);
    return ok;
}

static void io_close(yc_xfer *x) { uv_fs_t q; if (x->fd >= 0) { uv_fs_close(NULL, &q, x->fd, NULL); uv_fs_req_cleanup(&q); } x->fd = -1; }

static void io_drop(iojob *j) {
    yc_xfer *x = j->x;
    io_close(x);
    if (!x->up && x->part && x->mark[0]) {
        yb_fs_remove(x->part, NULL);
        char *m = yb_printf("%s/ssh/tmp/%s", j->data_dir, x->mark);
        yb_fs_remove(m, NULL);
        free(m);
        x->mark[0] = 0;
    }
}

static void io_work(void *u) {
    iojob *j = u;
    yc_xfer *x = j->x;
    uv_fs_t q;
    int r;
    switch (j->what) {
    case IO_SOURCE: {
        if (x->under && !yc_sf_inside(x->local, x->under, true)) { yb_fs_kind k = yb_fs_kind_of(x->local, true); if (k == YB_FS_NONE) local_err(&j->e, UV_ENOENT); else { j->e.code = YC_SF_LOCAL; yb_snprintf(j->e.line, sizeof j->e.line, "%s", YB_T("core-srvf-outside")); } return; }
        r = uv_fs_stat(NULL, &q, x->local, NULL);
        uv_stat_t s = q.statbuf;
        uv_fs_req_cleanup(&q);
        if (r < 0) { local_err(&j->e, r); return; }
        if ((s.st_mode & 0170000) == 0040000) { j->e.code = YC_SF_IS_DIR; return; }
        if ((s.st_mode & 0170000) != 0100000) { j->e.code = YC_SF_NOT_FILE; return; }   /* (a pipe would never open) */
        if (s.st_size > YC_SF_BYTES) { j->e.code = YC_SF_LARGE; return; }
        x->fd = uv_fs_open(NULL, &q, x->local, UV_FS_O_RDONLY | UV_FS_O_NONBLOCK, 0, NULL);
        uv_fs_req_cleanup(&q);
        if (x->fd < 0) { local_err(&j->e, x->fd); return; }
        r = uv_fs_fstat(NULL, &q, x->fd, NULL);
        uv_stat_t o = q.statbuf;
        uv_fs_req_cleanup(&q);
        if (r < 0 || o.st_ino != s.st_ino || o.st_size != s.st_size || (x->want_mtime && (o.st_size != x->want_size || o.st_mtim.tv_sec != x->want_mtime))) { j->e.code = YC_SF_CHANGED; return; }
        x->size = o.st_size;
        x->mode = (int)(o.st_mode & 0777);
        return;
    }
    case IO_READ: {
        j->b = yb_malloc(j->want ? j->want : 1);
        while (j->n < j->want) {
            uv_buf_t b = uv_buf_init(j->b + j->n, (unsigned)(j->want - j->n));
            r = uv_fs_read(NULL, &q, x->fd, &b, 1, (int64_t)(j->at + j->n), NULL);
            uv_fs_req_cleanup(&q);
            if (r < 0) { local_err(&j->e, r); return; }
            if (!r) { j->e.code = YC_SF_CHANGED; return; }   /* (shorter than it was) */
            j->n += (size_t)r;
        }
        yb_sha256_add(&x->sha, j->b, j->n);
        if (x->want_mtime && j->at + j->n == x->size) {   /* what the person allowed, to its end */
            r = uv_fs_fstat(NULL, &q, x->fd, NULL);
            if (r < 0 || q.statbuf.st_size != x->want_size || q.statbuf.st_mtim.tv_sec != x->want_mtime) j->e.code = YC_SF_CHANGED;
            uv_fs_req_cleanup(&q);
        }
        return;
    }
    case IO_PLACE: {
        yb_fs_kind k = yb_fs_kind_of(x->local, false);
        if (k == YB_FS_DIR || (k == YB_FS_LINK && yb_fs_kind_of(x->local, true) == YB_FS_DIR)) { j->e.code = YC_SF_IS_DIR; return; }
        if (k != YB_FS_NONE && !x->over) { j->e.code = YC_SF_EXISTS; return; }
        if (x->under && (!yc_sf_inside(x->local, x->under, false) || k == YB_FS_LINK)) { j->e.code = YC_SF_LOCAL; yb_snprintf(j->e.line, sizeof j->e.line, "%s", YB_T("core-srvf-outside")); return; }
        char *dir = yb_strdup(x->local), *s = strrchr(dir, '/'), *s2 = strrchr(dir, '\\');
        if (s2 > s) s = s2;
        if (s) s[1] = 0; else dir[0] = 0;
        char *marks = yb_printf("%s/ssh/tmp", j->data_dir), *m;
        yb_fs_mkdirs(marks, YB_FS_PRIVATE, NULL);
        hexes(x->mark);
        x->part = yb_printf("%s.ycode-%s.part", dir, x->mark);
        m = yb_printf("%s/%s", marks, x->mark);
        int err = 0;
        if (!yb_fs_write_atomic(m, x->part, strlen(x->part), YB_FS_FILE_PRIVATE, &err)) local_err(&j->e, err);
        else {
            x->fd = uv_fs_open(NULL, &q, x->part, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_EXCL, x->mode | 0600, NULL);
            uv_fs_req_cleanup(&q);
            if (x->fd < 0) { local_err(&j->e, x->fd); io_drop(j); }
        }
        free(m); free(marks); free(dir);
        return;
    }
    case IO_WRITE:
        for (size_t at = 0; at < j->n;) {
            uv_buf_t b = uv_buf_init(j->b + at, (unsigned)(j->n - at));
            r = uv_fs_write(NULL, &q, x->fd, &b, 1, -1, NULL);
            uv_fs_req_cleanup(&q);
            if (r <= 0) { local_err(&j->e, r ? r : UV_EIO); return; }
            at += (size_t)r;
        }
        yb_sha256_add(&x->sha, j->b, j->n);
        return;
    case IO_PUT: {
        int err = 0;
        r = uv_fs_fsync(NULL, &q, x->fd, NULL);
        uv_fs_req_cleanup(&q);
        io_close(x);
        if (r < 0) local_err(&j->e, r);
        else if (!x->over && yb_fs_kind_of(x->local, false) != YB_FS_NONE) j->e.code = YC_SF_EXISTS;   /* (since) */
        else if (!yb_fs_rename(x->part, x->local, &err)) local_err(&j->e, err);
        io_drop(j);
        return;
    }
    case IO_DROP: io_drop(j); return;
    }
}

static void step(yc_xfer *x);
static void xend(yc_xfer *x);
static void fail(yc_xfer *x, const yc_sferr *e);
static void fail_code(yc_xfer *x, int code) { yc_sferr e = { .code = code }; fail(x, &e); }

static void io_after(void *u, bool ran);
static void io_start(yc_xfer *x, int what, char *b, size_t n) {
    iojob *j = yb_calloc(1, sizeof *j);
    j->x = x;
    j->what = what;
    j->data_dir = CORE.data_dir;
    if (what == IO_READ) { j->want = n; j->at = x->to; } else { j->b = b; j->n = n; }
    x->io = true;
    char key[24];
    yb_snprintf(key, sizeof key, "xfer-%d", x->id);
    yb_task_opts t = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = key };
    yb_sched(&t, io_work, io_after, j);
}

static void io_after(void *u, bool ran) {
    iojob *j = u;
    yc_xfer *x = j->x;
    x->io = false;
    x->moved = yb_now();
    if (!ran && !j->e.code) j->e.code = YC_SF_STOPPED;
    if (j->what == IO_WRITE) free(j->b);
    if (x->step >= X_CLEAN) { if (j->what == IO_READ) free(j->b); free(j); xend(x); return; }
    if (j->e.code) { if (j->what == IO_READ) free(j->b); yc_sferr e = j->e; free(j); fail(x, &e); return; }
    if (j->what == IO_READ) {
        int i = x->piece[0] ? 1 : 0;
        x->piece[i] = j->b;
        x->npiece[i] = j->n;
        x->to += j->n;
        x->eof = x->to == x->size;
    }
    free(j);
    step(x);
}

/* ---- its connection ---- */

static void xgone(void *u, const yc_sferr *e) {
    yc_xfer *x = u;
    x->s = NULL;
    if (x->step >= X_CLEAN) { xend(x); return; }
    fail(x, e);
}

static void xgot(void *u, const yc_sftp_msg *m);
static void ask1(yc_xfer *x, yb_buf *b, uint32_t id) { yc_sftp_ask(x->s, b, id, xgot, x); }
static void ask_path(yc_xfer *x, int type, const char *path) {
    yb_buf b = { 0 };
    uint32_t id = yc_sftp_next_id(x->s);
    yc_sftp_put_path(&b, type, id, path);
    ask1(x, &b, id);
}
static void ask_handle(yc_xfer *x, int type) {
    yb_buf b = { 0 };
    uint32_t id = yc_sftp_next_id(x->s);
    yc_sftp_put_handle(&b, type, id, (yc_sftp_str){ x->handle, x->nhandle });
    ask1(x, &b, id);
}

static void data_got(void *u, const yc_sftp_msg *m);

/* up: what is read goes, as far as requests may be open; the next piece read meanwhile */
static void push(yc_xfer *x) {
    while (x->piece[0] && x->out < AHEAD) {
        int k = 0;
        while (x->v[k].used) k++;
        size_t n = x->npiece[0] - x->apiece;
        if (n > YC_SFTP_BLOCK) n = YC_SFTP_BLOCK;
        yb_buf b = { 0 };
        uint32_t id = yc_sftp_next_id(x->s);
        yc_sftp_put_write(&b, id, (yc_sftp_str){ x->handle, x->nhandle }, x->sent, x->piece[0] + x->apiece, (uint32_t)n);
        x->v[k] = (slot){ .id = id, .n = (uint32_t)n, .used = true };
        x->out++;
        x->sent += n;
        x->apiece += n;
        if (x->apiece == x->npiece[0]) {
            free(x->piece[0]);
            x->piece[0] = x->piece[1];
            x->npiece[0] = x->npiece[1];
            x->piece[1] = NULL;
            x->apiece = 0;
        }
        yc_sftp_ask(x->s, &b, id, data_got, x);
    }
    if (!x->eof && !x->io && !x->piece[1] && x->to < x->size) { uint64_t rest = x->size - x->to; io_start(x, IO_READ, NULL, rest < PIECE ? (size_t)rest : PIECE); }
    if (x->bytes == x->size && !x->out && !x->io) { x->step = X_CLOSE; ask_handle(x, YC_SFTP_CLOSE); }
}

static void read_at(yc_xfer *x, slot *s) {
    yb_buf b = { 0 };
    s->id = yc_sftp_next_id(x->s);
    yc_sftp_put_read(&b, s->id, (yc_sftp_str){ x->handle, x->nhandle }, s->at + s->have, s->n - s->have);
    x->out++;
    yc_sftp_ask(x->s, &b, s->id, data_got, x);
}

/* down: blocks asked for ahead of what is whole; what is whole written here in its order */
static void pull(yc_xfer *x) {
    for (;;) {
        slot *s = &x->v[(x->base / YC_SFTP_BLOCK) % AHEAD];
        if (!s->used || s->at != x->base || (s->have < s->n && s->at + s->have < x->end)) break;
        if (s->have) yb_buf_append(&x->w, s->b, s->have);
        x->base += s->have;
        x->bytes = x->base;
        s->used = false;
        if (s->have < s->n) break;   /* (the end) */
    }
    if (x->w.len && !x->io) { size_t n = x->w.len; io_start(x, IO_WRITE, yb_buf_take(&x->w), n); }
    uint64_t most = x->size ? x->size : YC_SF_BYTES + 1;   /* (one that tells no size, /proc's: to where it ends) */
    while (x->end == UINT64_MAX && x->to < most && x->to < x->base + (uint64_t)AHEAD * YC_SFTP_BLOCK && x->w.len < 2 * PIECE) {
        slot *s = &x->v[(x->to / YC_SFTP_BLOCK) % AHEAD];
        if (s->used) break;
        uint64_t n = most - x->to;
        s->at = x->to;
        s->n = n < YC_SFTP_BLOCK ? (uint32_t)n : YC_SFTP_BLOCK;
        s->have = 0;
        s->used = true;
        if (!s->b) s->b = yb_malloc(YC_SFTP_BLOCK);
        x->to += s->n;
        read_at(x, s);
    }
    if (x->out || x->io || x->w.len) return;
    if (x->base > YC_SF_BYTES) { fail_code(x, YC_SF_LARGE); return; }
    if (x->size && x->base != x->size) { fail_code(x, YC_SF_SIZE); return; }
    x->step = X_PUT;
    x->size = x->base;
    io_start(x, IO_PUT, NULL, 0);
}

static void data_got(void *u, const yc_sftp_msg *m) {
    yc_xfer *x = u;
    x->moved = yb_now();
    x->out--;
    if (x->step != X_DATA) return;
    slot *s = NULL;
    for (int i = 0; i < AHEAD && !s; i++) if (x->v[i].used && x->v[i].id == m->id) s = &x->v[i];
    if (!s) return;
    told_dirty = true;
    yc_sferr e;
    if (x->up) {
        s->used = false;
        if (m->type != YC_SFTP_STATUS || m->code != YC_SFTP_OK) { yc_sferr_of(&e, m); fail(x, &e); return; }
        x->bytes += s->n;
        push(x);
        return;
    }
    if (m->type == YC_SFTP_DATA && m->text.n && m->text.n <= s->n - s->have) {
        memcpy(s->b + s->have, m->text.p, m->text.n);
        s->have += (uint32_t)m->text.n;
        if (s->have < s->n) { if (s->at + s->have < x->end) read_at(x, s); }   /* (less than asked for: the rest again) */
    } else if (m->type == YC_SFTP_STATUS && m->code == YC_SFTP_EOF) { if (s->at + s->have < x->end) x->end = s->at + s->have; }
    else { yc_sferr_of(&e, m); fail(x, &e); return; }
    pull(x);
}

static void named(yc_xfer *x) {
    x->state = YC_XFER_DONE;
    x->step = X_OVER;
    xend(x);
}

static void xgot(void *u, const yc_sftp_msg *m) {
    yc_xfer *x = u;
    x->moved = yb_now();
    bool good = m->type == YC_SFTP_STATUS && m->code == YC_SFTP_OK;
    yc_sferr e;
    yc_sferr_of(&e, m);
    switch (x->step) {
    case X_STAT:
        if (x->up) {
            if (m->type == YC_SFTP_ATTRS) {
                if (yc_sftp_is_dir(&m->attrs)) { fail_code(x, YC_SF_IS_DIR); return; }
                if (!x->over) { fail_code(x, YC_SF_EXISTS); return; }
                if (!yc_sftp_is_file(&m->attrs)) { fail_code(x, YC_SF_NOT_FILE); return; }
                x->there_now = true;
                if (m->attrs.has_mode) x->mode = (int)(m->attrs.mode & 07777);
                x->step = X_WHERE;   /* through a link: the file it names is replaced, the link stays */
                ask_path(x, YC_SFTP_REALPATH, x->remote);
                return;
            }
            if (e.code != YC_SF_MISSING) { fail(x, &e); return; }
        } else {
            if (m->type != YC_SFTP_ATTRS) { fail(x, &e); return; }
            if (yc_sftp_is_dir(&m->attrs)) { fail_code(x, YC_SF_IS_DIR); return; }
            if (!yc_sftp_is_file(&m->attrs)) { fail_code(x, YC_SF_NOT_FILE); return; }
            if (m->attrs.size > YC_SF_BYTES) { fail_code(x, YC_SF_LARGE); return; }
            x->size = m->attrs.size;
            x->mode = m->attrs.has_mode ? (int)(m->attrs.mode & 0777) : 0644;
        }
        break;
    case X_WHERE: {
        yc_sftp_str it = m->text, name;
        yc_sftp_attrs a;
        if (m->type != YC_SFTP_NAME || !yc_sftp_next_name(&it, &name, &a) || !name.n || memchr(name.p, 0, name.n)) { if (m->type == YC_SFTP_NAME) e.code = YC_SF_SERVER; fail(x, &e); return; }
        free(x->final);
        x->final = yb_strndup(name.p, name.n);
        break;
    }
    case X_OPEN:
        if (m->type != YC_SFTP_HANDLE) { if (x->up) x->made = false; fail(x, &e); return; }
        memcpy(x->handle, m->text.p, m->text.n);
        x->nhandle = m->text.n;
        break;
    case X_MODE: break;   /* (one that would not take it: the file is there with its default) */
    case X_CLOSE: if (!good) { fail(x, &e); return; } break;
    case X_CHECK:
        if (m->type != YC_SFTP_ATTRS) { fail(x, &e); return; }
        if (m->attrs.has_size && m->attrs.size != x->size) { fail_code(x, YC_SF_SIZE); return; }
        break;
    case X_ROOM: if (!good && e.code != YC_SF_MISSING) { fail(x, &e); return; } break;
    case X_NAME:
        if (!good) { if (e.code == YC_SF_SERVER && !x->there_now) e.code = YC_SF_EXISTS; fail(x, &e); return; }
        x->made = false;
        named(x);
        return;
    default: return;
    }
    step(x);
}

/* the step just done is x->step: the next one */
static void step(yc_xfer *x) {
    yb_buf b = { 0 };
    uint32_t id;
    const char *why = NULL;
    switch (x->step) {
    case X_WAIT:
        x->state = YC_XFER_RUNNING;
        x->began = x->moved = yb_now();
        if (x->up) { x->step = X_SOURCE; io_start(x, IO_SOURCE, NULL, 0); return; }
        /* fall through */
    case X_SOURCE:
        x->step = X_CONNECT;
        x->s = yc_sftp_start(x->server, x->thread, x->up ? x->local : x->remote, false, xgone, x, &why);
        if (!x->s) { yc_sferr e = { .code = YC_SF_LOGIN }; yb_snprintf(e.line, sizeof e.line, "%s", why ? why : ""); fail(x, &e); return; }
        x->step = X_STAT;
        ask_path(x, YC_SFTP_STAT, x->remote);
        return;
    case X_STAT: case X_WHERE:
        if (!x->up) { x->step = X_PLACE; io_start(x, IO_PLACE, NULL, 0); return; }
        {
            char h[17];
            hexes(h);
            const char *sl = strrchr(x->final, '/');
            x->part = yb_printf("%.*s.ycode-%s.part", sl ? (int)(sl + 1 - x->final) : 0, x->final, h);
        }
        /* fall through */
    case X_PLACE:
        x->step = X_OPEN;
        id = yc_sftp_next_id(x->s);
        if (x->up) { yc_sftp_put_open(&b, id, x->part, YC_SFTP_F_WRITE | YC_SFTP_F_CREATE | YC_SFTP_F_EXCL, (x->mode & 0777) | 0600); x->made = true; }
        else yc_sftp_put_open(&b, id, x->remote, YC_SFTP_F_READ, -1);
        ask1(x, &b, id);
        return;
    case X_OPEN:
        if (x->up && x->there_now) {   /* the replaced file's mode, whatever the login's umask */
            x->step = X_MODE;
            id = yc_sftp_next_id(x->s);
            yc_sftp_put_chmod(&b, id, (yc_sftp_str){ x->handle, x->nhandle }, x->mode);
            ask1(x, &b, id);
            return;
        }
        /* fall through */
    case X_MODE:
        x->step = X_DATA;
        x->end = UINT64_MAX;
        /* fall through */
    case X_DATA: if (x->up) push(x); else pull(x); return;
    case X_CLOSE: x->step = X_CHECK; ask_path(x, YC_SFTP_STAT, x->part); return;
    case X_CHECK:
        if (x->there_now && !yc_sftp_renames_over(x->s)) { x->step = X_ROOM; ask_path(x, YC_SFTP_REMOVE, x->final); return; }
        /* fall through */
    case X_ROOM:
        x->step = X_NAME;
        id = yc_sftp_next_id(x->s);
        yc_sftp_put_rename(&b, id, x->part, x->final, x->over && yc_sftp_renames_over(x->s));
        ask1(x, &b, id);
        return;
    case X_PUT: named(x); return;
    }
}

/* ---- its end ---- */

/* lost or stopped while it was being renamed, and the part is not there: it has its name */
static void was_named(yc_xfer *x) { x->state = YC_XFER_DONE; memset(&x->err, 0, sizeof x->err); x->bytes = x->size; }

static void cleaned(void *u, const yc_sfanswer *a) {
    yc_xfer *x = u;
    x->cleaning = x->made = false;
    if (a->err.code == YC_SF_MISSING && x->naming) was_named(x);
    else if (a->err.code && a->err.code != YC_SF_MISSING) x->left = yb_strdup(x->part);
    xend(x);
}
static void part_removed(void *u, const yc_sftp_msg *m) {
    yc_xfer *x = u;
    x->made = false;
    if (x->naming && m->type == YC_SFTP_STATUS && m->code == YC_SFTP_NO_FILE) was_named(x);
    else if (m->type != YC_SFTP_STATUS || (m->code != YC_SFTP_OK && m->code != YC_SFTP_NO_FILE)) x->left = yb_strdup(x->part);
    if (x->step == X_CLEAN) xend(x);
}

static void fail(yc_xfer *x, const yc_sferr *e) {
    if (x->step >= X_CLEAN) return;
    x->naming = x->step == X_NAME;
    x->step = X_CLEAN;
    x->err = *e;
    if (x->stopping) x->err.code = YC_SF_STOPPED;
    x->state = x->err.code == YC_SF_STOPPED ? YC_XFER_STOPPED : YC_XFER_FAILED;
    if (x->up && x->made && !CORE.quitting) {
        if (x->s && yc_sftp_up(x->s)) {
            x->clean_until = yb_now() + CLEAN_SECONDS;
            yb_buf b = { 0 };
            uint32_t id = yc_sftp_next_id(x->s);
            yc_sftp_put_path(&b, YC_SFTP_REMOVE, id, x->part);
            yc_sftp_ask(x->s, &b, id, part_removed, x);
        } else if (!x->s) {   /* over another connection, with what is known: nobody is asked for it */
            x->cleaning = true;
            yc_sfop_start(YC_SF_REMOVE, x->server, x->thread, x->part, NULL, true, cleaned, x);
        }
    }
    xend(x);
}

static void pump(void);

/* over when nothing of it is still going on */
static void xend(yc_xfer *x) {
    if (x->step == X_CLEAN && x->made && ((x->s && x->clean_until > 0) || x->cleaning)) return;
    if (x->made && !x->left) x->left = yb_strdup(x->part);
    if (x->s) { yc_sftp_end(x->s); x->s = NULL; }
    if (x->io) { if (x->step != X_CLEAN) x->step = X_CLEAN; return; }   /* (io_after comes back here) */
    if (x->fd >= 0 || (!x->up && x->mark[0])) { x->step = X_CLEAN; x->made = false; io_start(x, IO_DROP, NULL, 0); return; }
    if (x->ended) return;
    x->step = X_OVER;
    x->ended = yb_now();
    if (x->state == YC_XFER_DONE) {
        unsigned char h[32];
        yb_sha256_done(&x->sha, h);
        for (int i = 0; i < 32; i++) yb_snprintf(x->sum + i * 2, 3, "%02x", h[i]);
    }
    for (int i = 0; i < AHEAD; i++) { free(x->v[i].b); x->v[i].b = NULL; }
    for (int i = 0; i < 2; i++) { free(x->piece[i]); x->piece[i] = NULL; }
    yb_buf_free(&x->w);
    if (x->log) {
        char *t = x->err.code ? yc_sferr_text(&x->err) : NULL;
        yc_srvlog_end(x->log, x->state == YC_XFER_DONE ? YC_SRVLOG_DONE : x->state == YC_XFER_STOPPED ? YC_SRVLOG_STOPPED : YC_SRVLOG_FAILED, 0, x->began > 0 ? (x->ended - x->began) * 1000 : 0, (int64_t)x->bytes, NULL, 0, NULL, 0, t);
        free(t);
    }
    if (x->up) dir_changed(x->server, x->remote);
    void (*done)(void *, const yc_xfer *) = x->done;
    x->done = NULL;
    xtold();
    if (done) done(x->u, x);
    pump();
}

yc_xfer_info yc_xfer_tell(const yc_xfer *x) {
    double to = x->ended ? x->ended : yb_now();
    return (yc_xfer_info){ x->id, x->state, x->up, x->size, x->bytes, x->began ? to - x->began : 0, &x->err, x->sum, x->remote, x->local, x->left };
}

static void xfree(yc_xfer *x) {
    for (yc_xfer **p = &xfers; *p; p = &(*p)->next) if (*p == x) { *p = x->next; break; }
    free(x->name); free(x->remote); free(x->local); free(x->under); free(x->final); free(x->part); free(x->left);
    free(x);
}

static void pump(void) {
    if (CORE.quitting) return;
    int all = 0;
    for (yc_xfer *x = xfers; x; x = x->next) all += x->state == YC_XFER_RUNNING || (x->step != X_WAIT && !x->ended);
    for (yc_xfer *x = xfers, *n; x && all < YC_SF_ALL_MAX; x = n) {
        n = x->next;
        if (x->step != X_WAIT || x->ended) continue;
        int here = 0;
        for (yc_xfer *y = xfers; y; y = y->next) here += y->step != X_WAIT && !y->ended && !strcmp(y->server, x->server);
        if (here >= YC_SF_SERVER_MAX) continue;
        all++;
        step(x);
    }
    int over = 0;
    for (yc_xfer *x = xfers; x; x = x->next) over += x->ended > 0;
    for (yc_xfer *x = xfers, *n; x && over > YC_SF_KEPT; x = n) { n = x->next; if (x->ended) { xfree(x); over--; } }
}

int yc_xfer_new(const yc_xfer_opts *o, const char **why) {
    const yc_srv *s = yc_srv_get(o->server);
    int waiting = 0;
    for (yc_xfer *x = xfers; x; x = x->next) waiting += x->step == X_WAIT && !x->ended;
    if (!s) { *why = YB_T("core-srv-gone"); return 0; }
    if (waiting >= YC_SF_QUEUE) { *why = YB_T("core-srvf-full"); return 0; }
    yc_xfer *x = yb_calloc(1, sizeof *x);
    x->id = ++next_xfer;
    yb_snprintf(x->server, sizeof x->server, "%s", s->id);
    x->name = yb_strdup(s->name);
    x->thread = o->thread;
    x->up = o->up;
    x->over = o->over;
    x->remote = yb_strdup(there(o->remote));
    x->final = yb_strdup(x->remote);
    x->local = yb_strdup(o->local);
    x->under = yb_strdup(o->under);
    x->want_size = o->want_size;
    x->want_mtime = o->want_mtime;
    x->done = o->done;
    x->u = o->u;
    x->fd = -1;
    x->at = yb_now();
    yb_sha256_init(&x->sha);
    if (!x->thread) {
        char *text = o->up ? yb_printf("%s \xe2\x86\x92 %s", x->local, x->remote) : yb_printf("%s \xe2\x86\x92 %s", x->remote, x->local);
        yc_srvlog_row r = { .srv = s, .kind = o->up ? YC_SRVLOG_UPLOAD : YC_SRVLOG_DOWNLOAD, .by = YC_SRVLOG_BY_PERSON, .text = text };
        x->log = yc_srvlog_begin(&r, YC_SRVLOG_RUNNING);
        free(text);
    }
    yc_xfer **p = &xfers;
    while (*p) p = &(*p)->next;
    *p = x;
    int id = x->id;
    xtold();
    pump();
    return id;
}

const yc_xfer *yc_xfer_get(int id) { for (yc_xfer *x = xfers; x; x = x->next) if (x->id == id) return x; return NULL; }

void yc_xfer_stop(int id) {
    yc_xfer *x = xfers;
    while (x && x->id != id) x = x->next;
    if (!x || x->ended || x->step >= X_CLEAN) return;
    x->stopping = true;
    if (x->step == X_WAIT) { x->state = YC_XFER_STOPPED; x->err.code = YC_SF_STOPPED; x->step = X_OVER; xend(x); return; }
    fail_code(x, YC_SF_STOPPED);
}

char *yc_res_srvxfers_now(yc_rkey key, size_t *n, char **err) {
    (void)key; (void)err;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *top = yyjson_mut_obj(d), *a;
    yyjson_mut_doc_set_root(d, top);
    int going = 0;
    a = yyjson_mut_obj_add_arr(d, top, "list");
    for (yc_xfer *x = xfers; x; x = x->next) {
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, a);
        bool going1 = !x->ended;
        going += going1;
        yyjson_mut_obj_add_int(d, o, "id", x->id);
        yyjson_mut_obj_add_strcpy(d, o, "server", x->server);
        yyjson_mut_obj_add_strcpy(d, o, "name", x->name);
        yyjson_mut_obj_add_int(d, o, "thread", x->thread);
        yyjson_mut_obj_add_bool(d, o, "up", x->up);
        yyjson_mut_obj_add_strcpy(d, o, "remote", x->remote);
        yyjson_mut_obj_add_strcpy(d, o, "local", x->local);
        yyjson_mut_obj_add_uint(d, o, "size", x->size);
        yyjson_mut_obj_add_uint(d, o, "bytes", x->bytes);
        yyjson_mut_obj_add_int(d, o, "state", going1 ? (x->step == X_WAIT ? YC_XFER_WAITING : YC_XFER_RUNNING) : x->state);
        yyjson_mut_obj_add_real(d, o, "secs", x->began ? (x->ended ? x->ended : yb_now()) - x->began : 0);
        if (x->err.code && !going1) { char *t = yc_sferr_text(&x->err); yyjson_mut_obj_add_strcpy(d, o, "error", t); free(t); yyjson_mut_obj_add_bool(d, o, "exists", x->err.code == YC_SF_EXISTS); }
        if (x->left) yyjson_mut_obj_add_strcpy(d, o, "left", x->left);
    }
    yyjson_mut_obj_add_int(d, top, "going", going);
    char *json = yyjson_mut_write(d, 0, NULL), *out = yb_strdup(json ? json : "{}");
    free(json);
    yyjson_mut_doc_free(d);
    *n = strlen(out);
    return out;
}

/* ---- CMD_SRV_FILE ---- */

void yc_srvfile_command(int op, const char *server, const char *path, const char *other, int id, bool over) {
    if (op == YC_SRVF_STOP) { yc_xfer_stop(id); return; }
    if (op == YC_SRVF_CLEAR) {
        for (yc_xfer *x = xfers, *n; x; x = n) { n = x->next; if (x->ended && (!id || x->id == id)) xfree(x); }
        xtold();
        return;
    }
    const yc_srv *s = server ? yc_srv_get(server) : NULL;
    if (!s) { yc_toast(YB_T("core-srv-gone"), 2); return; }
    if (op == YC_SRVF_MKDIR || op == YC_SRVF_RENAME || op == YC_SRVF_REMOVE) { change_start(op == YC_SRVF_MKDIR ? YC_SF_MKDIR : op == YC_SRVF_RENAME ? YC_SF_RENAME : YC_SF_REMOVE, s, path, other); return; }
    if ((op != YC_SRVF_UPLOAD && op != YC_SRVF_DOWNLOAD) || !path || !*path || !other || !*other || strlen(path) >= YC_SF_PATH || strlen(other) >= YC_SF_PATH) return;
    const char *why = NULL;
    yc_xfer_opts o = { .server = s->id, .up = op == YC_SRVF_UPLOAD, .over = over, .remote = path, .local = other };
    if (!yc_xfer_new(&o, &why)) yc_toast(why, 2);
}

/* ---- time ---- */

static void on_tick(uv_timer_t *t) {
    double now = yb_now();
    bool any = false;
    for (keep *k = keeps, *n; k; k = n) {
        n = k->next;
        any = true;
        bool late_op = false;
        for (yc_sfop *o = ops; o; o = o->next) if (o->k == k) { if (yc_sftp_waits_person(k->s)) o->until += TICK / 1000.0; else late_op |= now > o->until; }
        if (!late_op && (k->busy || now - k->idle < KEEP_IDLE)) continue;
        yc_sftp_end(k->s);
        yc_sferr e = { .code = YC_SF_STALLED };
        keep_gone(k, &e);
        n = keeps;
    }
    bool ran = false;
    for (yc_xfer *x = xfers, *n; x; x = n) {
        n = x->next;
        if (x->ended || x->step == X_WAIT) continue;
        any = ran = true;
        if (x->s && yc_sftp_waits_person(x->s)) { x->moved = now; continue; }
        if (x->step == X_CLEAN) { if (x->clean_until > 0 && now > x->clean_until && x->s && x->made) { x->clean_until = 0; xend(x); break; } continue; }
        if (!x->io && now - x->moved > STALL) { fail_code(x, YC_SF_STALLED); break; }   /* (the list may have changed) */
    }
    if (told_dirty || ran) { told_dirty = false; yc_res_invalidate((yc_rkey){ RK_SRVXFERS, 0, 0, NULL }); }
    if (!any) uv_timer_stop(t);
}

static void ticking(void) {
    if (CORE.quitting) return;
    if (!tick_made) { uv_timer_init(&CORE.loop, &tick); uv_unref((uv_handle_t *)&tick); tick_made = true; }
    if (!uv_is_active((uv_handle_t *)&tick)) uv_timer_start(&tick, on_tick, TICK, TICK);
}

/* ---- at start, at the end ---- */

static void tidy_work(void *u) {
    char *dir = u;
    uv_fs_t q;
    uv_dirent_t e;
    if (uv_fs_scandir(NULL, &q, dir, 0, NULL) >= 0)
        while (uv_fs_scandir_next(&q, &e) != UV_EOF) {
            char *m = yb_printf("%s/%s", dir, e.name), *end = yb_printf(".ycode-%s.part", e.name), *p;
            size_t n = 0;
            if (strlen(e.name) == 16 && (p = yb_fs_read(m, YC_SF_PATH * 2, &n)) != NULL) {
                size_t k = strlen(end);
                if (n > k && !strcmp(p + n - k, end)) yb_fs_remove(p, NULL);   /* (only a name of ours) */
                free(p);
            }
            yb_fs_remove(m, NULL);
            free(m);
            free(end);
        }
    uv_fs_req_cleanup(&q);
}
static void tidy_after(void *u, bool ran) { (void)ran; free(u); }

void yc_sshfile_open(void) {
    yb_task_opts t = { .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND };
    yb_sched(&t, tidy_work, tidy_after, yb_printf("%s/ssh/tmp", CORE.data_dir));
}

void yc_sshfile_shutdown(void) {
    if (tick_made && !uv_is_closing((uv_handle_t *)&tick)) uv_close((uv_handle_t *)&tick, NULL);
    if (late_made && !uv_is_closing((uv_handle_t *)&late)) uv_close((uv_handle_t *)&late, NULL);
    for (yc_xfer *x = xfers, *n; x; x = n) { n = x->next; if (!x->ended && x->step != X_WAIT && x->step < X_CLEAN) { x->stopping = true; fail_code(x, YC_SF_STOPPED); n = x->next; } }
}
