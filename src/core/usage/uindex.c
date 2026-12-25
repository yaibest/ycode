/* The usage statistics' index (usage.h; docs/design/product/usage.md Q3): which session files, and when; on the pool a
 * scan (stat only, against the cursors), then one batch at a time of new bytes, each written in one transaction with
 * its files' cursors (stopped in the middle: the cursors did not move, the next run goes on from there).
 *
 * The loop owns the work list and the counts; a task gets a copy of what it needs and gives back what it did. */
#include "base/util.h"
#include "core/core_internal.h"
#include "core/agent/isolate.h"
#include "core/usage/usage.h"
#include "core/lanes.h"
#include "core/res.h"
#include "os/env.h"
#include "os/proc.h"
#include "os/memzone.h"
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ZSTD_STATIC_LINKING_ONLY   /* ZSTD_customMem: its memory from the batch's zone */
#include <zstd.h>

#define FIRST_DELAY_MS 20000     /* the first look at start: after the start's own work */
#define READ_CHUNK (1u << 20)    /* a file is read this much at a time (the buffer reused) */
#define INVALIDATE_EVERY 2.0     /* seconds between telling the queries there is more, while indexing */
#define ZST_WINDOW_LOG 27
#define PRICES_WAIT 60.0         /* seconds the first batch waits for models.dev's table; then it goes unpriced (counted) */        /* a compressed file wanting a larger window is left out (counted) */

typedef struct { char *path; int src; int64_t size, mtime, todo; bool sub; } work;

static struct {
    bool inited, stopping, busy, again, rebuild;
    int state;
    work *list;
    int n, cap, next;            /* the work list; next: where the next batch starts */
    double last_scan, last_invalidate, round_start;
    yc_usage_stats st;
    uv_timer_t timer, wait;
    double wait_since;           /* a batch waiting for the prices since (0: none waited yet) */
    char *db;
} U;

void yc_usage_get_stats(yc_usage_stats *out) { *out = U.st; out->state = U.state; }

static void list_clear(void) {
    for (int i = 0; i < U.n; i++) free(U.list[i].path);
    U.n = U.next = 0;
}

/* ---- roots: where each CLI keeps its sessions (Q2), each profile's home too; on the loop ---- */

typedef struct { yb_buf b; int n; } roots;

static void add_root(roots *r, int src, const char *path) {
    if (!path || !*path || r->n >= YC_USAGE_ROOTS) return;
    char line[2048];
    yb_snprintf(line, sizeof line, "%d\t%s\n", src, path);
    if (strstr(r->b.p ? r->b.p : "", line)) return;   /* (the same written twice; real paths compared on the pool) */
    yb_buf_append(&r->b, line, strlen(line));
    r->n++;
}

static void add_list(roots *r, int src, const char *list, const char *sub) {   /* CLAUDE_CONFIG_DIR may name several, by commas */
    if (!list || !*list) return;
    char *copy = yb_strdup(list);
    for (char *s = copy, *e; s; s = e) {
        e = strchr(s, ',');
        if (e) *e++ = 0;
        while (*s == ' ') s++;
        if (*s) { char *p = yb_printf("%s/%s", s, sub); add_root(r, src, p); free(p); }
    }
    free(copy);
}

static void add_agy(roots *r, const char *gemini) {   /* the conversations folder of each antigravity... in a .gemini (the CLI's, the IDE's, its backups) */
    uv_fs_t req;
    uv_dirent_t ent;
    if (uv_fs_scandir(NULL, &req, gemini, 0, NULL) >= 0)
        while (uv_fs_scandir_next(&req, &ent) != UV_EOF)
            if (ent.type == UV_DIRENT_DIR && !strncmp(ent.name, "antigravity", 11)) { char *p = yb_printf("%s/%s/conversations", gemini, ent.name); add_root(r, YC_USRC_AGY, p); free(p); }
    uv_fs_req_cleanup(&req);
}

static char *roots_now(void) {
    roots r = { 0 };
    const char *home = getenv("YCODE_IMPORT_HOME");   /* tests: a home of their own */
    if (!home || !*home) home = yb_home_dir();
    if (!home) return NULL;
    char *p;
    if (!getenv("YCODE_IMPORT_HOME")) {
        add_list(&r, YC_USRC_CLAUDE, yb_env_get("CLAUDE_CONFIG_DIR"), "projects");
        const char *ch = yb_env_get("CODEX_HOME");
        if (ch && *ch) { p = yb_printf("%s/sessions", ch); add_root(&r, YC_USRC_CODEX, p); free(p); p = yb_printf("%s/archived_sessions", ch); add_root(&r, YC_USRC_CODEX, p); free(p); }
    }
    p = yb_printf("%s/.claude/projects", home); add_root(&r, YC_USRC_CLAUDE, p); free(p);
    p = yb_printf("%s/.config/claude/projects", home); add_root(&r, YC_USRC_CLAUDE, p); free(p);
    p = yb_printf("%s/.codex/sessions", home); add_root(&r, YC_USRC_CODEX, p); free(p);
    p = yb_printf("%s/.codex/archived_sessions", home); add_root(&r, YC_USRC_CODEX, p); free(p);
    p = yb_printf("%s/.omp/agent/sessions", home); add_root(&r, YC_USRC_OMP, p); free(p);
    p = yb_printf("%s/.pi/agent/sessions", home); add_root(&r, YC_USRC_OMP, p); free(p);
    const char *xdg = getenv("YCODE_IMPORT_HOME") ? NULL : yb_env_get("XDG_DATA_HOME");   /* OpenCode: its database */
    if (xdg && *xdg) { p = yb_printf("%s/opencode", xdg); add_root(&r, YC_USRC_OPENCODE, p); free(p); }
    p = yb_printf("%s/.local/share/opencode", home); add_root(&r, YC_USRC_OPENCODE, p); free(p);
    {   /* Antigravity: ~/.gemini's, ~/.config/antigravity's */
        p = yb_printf("%s/.gemini", home); add_agy(&r, p); free(p);
        p = yb_printf("%s/.config/antigravity/conversations", home); add_root(&r, YC_USRC_AGY, p); free(p);
    }
    for (int i = 0; yc_agent_nth(i); i++) {   /* each account's own config folder */
        const yc_agent *a = yc_agent_nth(i);
        if (!a->home) continue;
        if (a->driver == &YA_DRIVER_CLAUDE) { p = yb_printf("%s/projects", a->home); add_root(&r, YC_USRC_CLAUDE, p); free(p); }
        else if (a->driver == &YA_DRIVER_CODEX) {
            p = yb_printf("%s/sessions", a->home); add_root(&r, YC_USRC_CODEX, p); free(p);
            p = yb_printf("%s/archived_sessions", a->home); add_root(&r, YC_USRC_CODEX, p); free(p);
        } else if (a->iso && !strcmp(a->iso->cli, "agy")) { p = yb_printf("%s/.gemini", a->home); add_agy(&r, p); free(p); }
    }
    return r.b.p;
}

/* "session \t profile \t provider" for ycode's threads: whose account ran a session (Q5) */
static char *sessions_now(void) {
    yb_buf b = { 0 };
    int n = 0;
    for (yc_thread *t = CORE.threads; t && n < YC_USAGE_SESSIONS; t = t->next) {
        if (!t->session || !t->agent || strchr(t->session, '\t') || strchr(t->session, '\n')) continue;
        const yc_agent *a = yc_agent_find(t->agent);
        const char *prov = a && a->provider ? a->provider : "";
        char *line = yb_printf("%s\t%s\t%s\n", t->session, t->agent, strchr(prov, '\n') || strchr(prov, '\t') ? "" : prov);
        yb_buf_append(&b, line, strlen(line));
        free(line);
        n++;
    }
    return b.p;
}

/* ---- the scan (pool): the files under the roots that changed since their cursors ---- */

typedef struct {
    char *db, *roots;
    bool rebuild;
    work *list;
    int n, cap;
    unsigned long files, dropped;
    char *err;
} scan_job;

static bool ends_with(const char *s, const char *tail) {
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && !strcmp(s + a - b, tail);
}

static void scan_add(scan_job *j, const char *path, int src, const uv_stat_t *s, bool sub) {
    if (j->n == j->cap) {
        j->cap = j->cap ? j->cap * 2 : 256;
        j->list = realloc(j->list, (size_t)j->cap * sizeof *j->list);
        if (!j->list) abort();
    }
    j->list[j->n++] = (work){ yb_strdup(path), src, (int64_t)s->st_size, (int64_t)s->st_mtim.tv_sec, (int64_t)s->st_size, sub };
}

static void add_db_file(scan_job *j, const char *db, int src);

static void walk(scan_job *j, int src, const char *dir, int depth, bool sub) {
    if (depth > 8 || j->n + (int)j->dropped >= YC_USAGE_FILES * 2) return;
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t ent;
    while (uv_fs_scandir_next(&req, &ent) != UV_EOF) {
        if (ent.name[0] == '.') continue;
        char *p = yb_printf("%s/%s", dir, ent.name);
        if (ent.type == UV_DIRENT_DIR) walk(j, src, p, depth + 1, sub || !strcmp(ent.name, "subagents"));
        else if (ent.type == UV_DIRENT_FILE || ent.type == UV_DIRENT_UNKNOWN) {
            if (src == YC_USRC_AGY) { if (ends_with(ent.name, ".db")) add_db_file(j, p, YC_USRC_AGY); free(p); continue; }
            bool want = ends_with(ent.name, ".jsonl") || (src == YC_USRC_CODEX && ends_with(ent.name, ".jsonl.zst"));
            uv_fs_t st;
            if (want && uv_fs_stat(NULL, &st, p, NULL) == 0 && (st.statbuf.st_mode & S_IFMT) == S_IFREG) {
                j->files++;
                scan_add(j, p, src, &st.statbuf, sub);
            }
            if (want) uv_fs_req_cleanup(&st);
        }
        free(p);
    }
    uv_fs_req_cleanup(&req);
}

/* a database (and its WAL: a write there leaves the database file as it was): one work item, changed when either is */
static void add_db_file(scan_job *j, const char *db, int src) {
    char *wal = yb_printf("%s-wal", db);
    uv_fs_t st, sw;
    if (uv_fs_stat(NULL, &st, db, NULL) == 0) {
        uv_stat_t s = st.statbuf;
        if (uv_fs_stat(NULL, &sw, wal, NULL) == 0) {
            s.st_size += sw.statbuf.st_size;
            if (sw.statbuf.st_mtim.tv_sec > s.st_mtim.tv_sec) s.st_mtim = sw.statbuf.st_mtim;
        }
        uv_fs_req_cleanup(&sw);
        j->files++;
        scan_add(j, db, src, &s, false);
    }
    uv_fs_req_cleanup(&st);
    free(wal);
}

static void add_db(scan_job *j, const char *dir) {   /* OpenCode's */
    char *db = yb_printf("%s/opencode.db", dir);
    add_db_file(j, db, YC_USRC_OPENCODE);
    free(db);
}

static int cmp_work(const void *a, const void *b) {   /* a sub-agent's file after the main ones, then the newest first */
    const work *x = a, *y = b;
    if (x->sub != y->sub) return x->sub ? 1 : -1;
    return x->mtime < y->mtime ? 1 : x->mtime > y->mtime ? -1 : strcmp(x->path, y->path);
}

static void scan_work(void *u) {
    scan_job *j = u;
    if (j->rebuild) yc_udb_reset(j->db);
    yc_udb *db = yc_udb_open(j->db, true, &j->err);
    if (!db) return;
    /* the roots' real paths, each once (an account's folder linked to the CLI's own) */
    char *real[YC_USAGE_ROOTS] = { 0 };
    int nreal = 0;
    for (char *line = j->roots; line && *line;) {
        char *e = strchr(line, '\n');
        if (e) *e = 0;
        int src = atoi(line);
        const char *path = strchr(line, '\t');
        uv_fs_t rp;
        if (path && uv_fs_realpath(NULL, &rp, path + 1, NULL) == 0 && rp.ptr) {
            bool again = false;
            for (int i = 0; i < nreal; i++) again |= !strcmp(real[i], rp.ptr);
            if (!again && nreal < YC_USAGE_ROOTS) {
            real[nreal++] = yb_strdup(rp.ptr);
            if (src == YC_USRC_OPENCODE) add_db(j, rp.ptr);
            else walk(j, src, rp.ptr, 0, false);
        }
        }
        uv_fs_req_cleanup(&rp);
        line = e ? e + 1 : NULL;
    }
    for (int i = 0; i < nreal; i++) free(real[i]);
    /* against the cursors: what is unchanged goes; what remains is the bytes to read */
    sqlite3 *s = yc_udb_sql(db);
    int keep = 0;
    for (int i = 0; i < j->n; i++) {
        work *w = &j->list[i];
        yc_ufile f;
        bool known = yc_udb_file(db, w->path, &f);
        bool zst = ends_with(w->path, ".zst");
        if (known && f.size == w->size && f.mtime == w->mtime) { yc_ufile_clear(&f); free(w->path); continue; }
        w->todo = known && !zst && w->src != YC_USRC_OPENCODE && w->src != YC_USRC_AGY && f.off <= w->size ? w->size - f.off : w->size;
        yc_ufile_clear(&f);
        j->list[keep++] = *w;
    }
    j->n = keep;
    yb_qsort(j->list, (size_t)j->n, sizeof *j->list, cmp_work);
    if (j->n > YC_USAGE_FILES) {   /* the oldest left out */
        for (int i = YC_USAGE_FILES; i < j->n; i++) free(j->list[i].path);
        j->dropped += (unsigned long)(j->n - YC_USAGE_FILES);
        j->n = YC_USAGE_FILES;
    }
    /* the ledger's old keys go (Q3) */
    char *sql = yb_printf("DELETE FROM seen WHERE day < %lld", (long long)((int64_t)yb_now() / 86400 - YC_USAGE_SEEN_DAYS));
    sqlite3_exec(s, sql, NULL, NULL, NULL);
    free(sql);
    yc_udb_close(db);
}

static void schedule_batch(void);

static void scan_after(void *u, bool ran) {
    scan_job *j = u;
    U.busy = false;
    if (ran && !j->err) {
        list_clear();
        free(U.list);
        U.list = j->list;
        U.n = j->n;
        U.cap = j->cap;
        j->list = NULL;
        U.st.files = j->files;
        U.st.done = 0;
        U.st.total = 0;
        for (int i = 0; i < U.n; i++) U.st.total += U.list[i].todo;
        if (j->rebuild) yc_res_invalidate_kind(RK_USAGE), yc_res_invalidate_kind(RK_USAGE_HEAT);
    } else if (j->err) {
        U.st.failures++;
        fprintf(stderr, "usage: %s\n", j->err);
    }
    for (int i = 0; i < j->n && j->list; i++) free(j->list[i].path);
    free(j->list);
    free(j->db);
    free(j->roots);
    free(j->err);
    free(j);
    U.state = U.n ? YC_USAGE_INDEXING : YC_USAGE_IDLE;
    if (!U.n) {
        yc_res_invalidate_kind(RK_USAGE);   /* (a figure asked for meanwhile says "looking": now it says done) */
        U.st.rounds++;
        U.st.last_round = yb_now() - U.round_start;
        if (getenv("YCODE_USAGE_TRACE")) fprintf(stderr, "usage: round %lu: %.0f ms, nothing new\n", U.st.rounds, U.st.last_round * 1000);
    }
    if (U.n && !U.stopping) schedule_batch();
    else if (U.again && !U.stopping) { U.again = false; yc_usage_refresh(false); }
}

/* ---- a batch (pool): the next files' new bytes ---- */

typedef struct { char *p; size_t len, cap; yb_mzone *z; } zbuf;   /* a growing buffer in a zone */

static void zbuf_add(zbuf *b, const char *s, size_t n) {
    if (b->len + n > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        while (c < b->len + n) c *= 2;
        b->p = yb_mzone_realloc(b->z, b->p, c);
        if (!b->p) abort();
        b->cap = c;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
}

static void *zone_malloc(void *ctx, size_t n) { return yb_mzone_alloc(ctx, n); }
static void *zone_realloc(void *ctx, void *p, size_t old, size_t n) { (void)old; return yb_mzone_realloc(ctx, p, n); }
static void zone_free(void *ctx, void *p) { yb_mzone_free(ctx, p); }
static void *za_alloc(void *ctx, size_t n) { return yb_mzone_alloc(ctx, n); }
static void za_free(void *ctx, void *p) { yb_mzone_free(ctx, p); }

typedef struct {
    char *db, *sessions;
    ya_meta *prices;
    /* the batch's memory, from a zone of its own destroyed at its end (memzone.h): the read buffer, the line, the
     * parses, the decompression. Taken from the default allocator, the freed large blocks would stay in its cache */
    yb_mzone *zone;
    yyjson_alc alc;
    ZSTD_DStream *zst;
    char *zout;
    zbuf line;
    work *w;
    int n;
    int64_t *read;               /* each file's bytes read (its todo goes down by it) */
    bool *finished;
    yc_ubatch_stats bs;
    unsigned long skipped, rewritten, refused;
    char *err;
} batch_job;

typedef struct { yc_ubatch *b; int src; } sink;
static void on_rec(void *u, const yc_urec *r) { sink *k = u; yc_ubatch_add(k->b, k->src, r); }

typedef struct {   /* a file's lines, as they come in chunks */
    zbuf *line;   /* the batch's, emptied for each file */
    bool skipping;   /* inside a line past YC_USAGE_LINE_MAX: to its newline */
    yc_uparse *p;
    sink *k;
    unsigned long skipped;
} liner;

static void feed(liner *l, const char *data, size_t n) {
    while (n) {
        const char *nl = memchr(data, '\n', n);
        size_t part = nl ? (size_t)(nl - data) : n;
        if (!l->skipping) {
            if (l->line->len + part > YC_USAGE_LINE_MAX) { l->skipping = true; l->skipped++; l->line->len = 0; }
            else zbuf_add(l->line, data, part);
        }
        if (nl) {
            if (!l->skipping && l->line->len) yc_uparse_line(l->p, l->line->p, l->line->len, on_rec, l->k);
            l->line->len = 0;
            l->skipping = false;
            part++;
        }
        data += part;
        n -= part;
    }
}

static bool cancelled(void) { return yb_cancel_is_set(yb_run_limits_now().cancel); }

/* a plain file from f->off: lines up to budget bytes (always to a newline), the cursor moved past the last whole line */
static int64_t read_plain(batch_job *j, yc_ubatch *b, yc_ufile *f, const work *w, int64_t budget, bool *finished, char *buf) {
    uv_fs_t req;
    int fd = uv_fs_open(NULL, &req, f->path, UV_FS_O_RDONLY, 0, NULL);
    uv_fs_req_cleanup(&req);
    if (fd < 0) { *finished = true; return 0; }
    uv_fs_t st;
    int64_t size = w->size, mtime = w->mtime, dev = 0, ino = 0;
    if (uv_fs_fstat(NULL, &st, fd, NULL) == 0) { size = (int64_t)st.statbuf.st_size; mtime = (int64_t)st.statbuf.st_mtim.tv_sec; dev = (int64_t)st.statbuf.st_dev; ino = (int64_t)st.statbuf.st_ino; }
    uv_fs_req_cleanup(&st);
    /* rewritten (another file now, shorter, its bytes before the cursor not the ones read): from its end, nothing replayed */
    bool rewritten = f->off > 0 && ((f->ino && ino && f->ino != ino) || size < f->off);
    if (!rewritten && f->off > 0 && f->ntail > 0) {
        char t[64];
        uv_buf_t ub = uv_buf_init(t, (unsigned)f->ntail);
        int got = uv_fs_read(NULL, &req, fd, &ub, 1, f->off - f->ntail, NULL);
        uv_fs_req_cleanup(&req);
        rewritten = got != f->ntail || memcmp(t, f->tail, (size_t)f->ntail);
    }
    yc_uparse p;
    if (rewritten || !f->state || !yc_uparse_load(&p, w->src, f->state)) yc_uparse_init(&p, w->src);
    if (rewritten) {
        j->rewritten++;
        yc_uparse_init(&p, w->src);
        f->off = size;
    }
    p.alc = &j->alc;
    j->line.len = 0;
    sink k = { b, w->src };
    liner l = { .line = &j->line, .p = &p, .k = &k };
    int64_t at = f->off, last_nl = f->off, start = f->off;
    while (at < size && !cancelled()) {
        uv_buf_t ub = uv_buf_init(buf, READ_CHUNK);
        int got = uv_fs_read(NULL, &req, fd, &ub, 1, at, NULL);
        uv_fs_req_cleanup(&req);
        if (got <= 0) break;
        /* only up to the last newline in this chunk is given; a line cut by the chunk's end waits in l.line */
        feed(&l, buf, (size_t)got);
        for (int i = got - 1; i >= 0; i--) if (buf[i] == '\n') { last_nl = at + i + 1; break; }
        at += got;
        if (at - start >= budget && last_nl > start) break;
    }
    /* the cursor: past the last whole line; its tail for the next time */
    f->off = last_nl;
    f->size = size;
    f->mtime = mtime;
    f->dev = dev;
    f->ino = ino;
    f->ntail = 0;
    if (f->off > 0) {
        int want = f->off >= 64 ? 64 : (int)f->off;
        uv_buf_t ub = uv_buf_init((char *)f->tail, (unsigned)want);
        int got = uv_fs_read(NULL, &req, fd, &ub, 1, f->off - want, NULL);
        uv_fs_req_cleanup(&req);
        f->ntail = got == want ? want : 0;
    }
    free(f->state);
    f->state = yc_uparse_save(&p);
    uv_fs_close(NULL, &req, fd, NULL);
    uv_fs_req_cleanup(&req);
    j->skipped += l.skipped;
    j->refused += p.refused;
    *finished = f->off >= size;
    return at - start;
}

/* a compressed file, whole, once (written once and never again: Codex's old sessions) */
static int64_t read_zst(batch_job *j, yc_ubatch *b, yc_ufile *f, const work *w, bool *finished, char *buf) {
    *finished = true;
    uv_fs_t req;
    int fd = uv_fs_open(NULL, &req, f->path, UV_FS_O_RDONLY, 0, NULL);
    uv_fs_req_cleanup(&req);
    if (fd < 0) return 0;
    if (!j->zst) {
        j->zst = ZSTD_createDStream_advanced((ZSTD_customMem){ za_alloc, za_free, j->zone });
        j->zout = yb_mzone_alloc(j->zone, ZSTD_DStreamOutSize());
        if (!j->zst || !j->zout) abort();
        ZSTD_DCtx_setParameter(j->zst, ZSTD_d_windowLogMax, ZST_WINDOW_LOG);
    }
    ZSTD_DStream *z = j->zst;
    ZSTD_DCtx_reset(z, ZSTD_reset_session_only);
    char *out = j->zout;
    yc_uparse p;
    yc_uparse_init(&p, w->src);
    p.alc = &j->alc;
    j->line.len = 0;
    sink k = { b, w->src };
    liner l = { .line = &j->line, .p = &p, .k = &k };
    int64_t at = 0;
    bool bad = false;
    while (!cancelled() && !bad) {
        uv_buf_t ub = uv_buf_init(buf, READ_CHUNK);
        int got = uv_fs_read(NULL, &req, fd, &ub, 1, at, NULL);
        uv_fs_req_cleanup(&req);
        if (got <= 0) break;
        at += got;
        ZSTD_inBuffer in = { buf, (size_t)got, 0 };
        while (in.pos < in.size) {
            ZSTD_outBuffer o = { out, ZSTD_DStreamOutSize(), 0 };
            size_t r = ZSTD_decompressStream(z, &o, &in);
            if (ZSTD_isError(r)) { bad = true; break; }
            feed(&l, out, o.pos);
        }
    }
    if (!bad && j->line.len) feed(&l, "\n", 1);   /* the last line had no newline */
    if (bad) j->refused++;
    uv_fs_close(NULL, &req, fd, NULL);
    uv_fs_req_cleanup(&req);
    j->skipped += l.skipped;
    j->refused += p.refused;
    f->off = f->size = w->size;
    f->mtime = w->mtime;
    f->ntail = 0;
    free(f->state);
    f->state = NULL;
    *finished = !cancelled();
    return at;
}

#define OC_ROWS 5000      /* OpenCode's messages read a query */
#define OC_BATCH 40000    /* and a batch: the rest at the next */

/* OpenCode's database: its messages past the watermark (time_updated, then id: rows with the same time are not cut in
 * two), read only (it may be writing). A message updated after it was counted comes again: its key drops it. */
static int64_t read_opencode(batch_job *j, yc_ubatch *b, yc_ufile *f, const work *w, bool *finished) {
    *finished = true;
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(f->path, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK) { sqlite3_close(db); j->refused++; return w->todo; }
    sqlite3_busy_timeout(db, 3000);
    int64_t mark = 0;
    char last[256] = "";
    if (f->state) {   /* {"t": time_updated, "id": the last id at it} */
        yyjson_doc *d = yyjson_read(f->state, strlen(f->state), 0);
        yyjson_val *o = yyjson_doc_get_root(d);
        mark = yyjson_get_sint(yyjson_obj_get(o, "t"));
        const char *id = yyjson_get_str(yyjson_obj_get(o, "id"));
        if (id) yb_snprintf(last, sizeof last, "%s", id);
        yyjson_doc_free(d);
    }
    yc_uparse p;
    yc_uparse_init(&p, YC_USRC_OPENCODE);
    p.alc = &j->alc;
    sink k = { b, YC_USRC_OPENCODE };
    sqlite3_stmt *st = NULL;
    int rows = 0, got = OC_ROWS;
    if (sqlite3_prepare_v2(db, "SELECT id, session_id, time_updated, data FROM message WHERE time_updated > ?1 OR (time_updated = ?1 AND id > ?2)"
                               " ORDER BY time_updated, id LIMIT ?3", -1, &st, NULL) != SQLITE_OK) { sqlite3_close(db); j->refused++; return w->todo; }
    while (got == OC_ROWS && rows < OC_BATCH && !cancelled()) {
        sqlite3_reset(st);
        sqlite3_bind_int64(st, 1, mark);
        sqlite3_bind_text(st, 2, last, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 3, OC_ROWS);
        got = 0;
        while (sqlite3_step(st) == SQLITE_ROW) {
            const char *id = (const char *)sqlite3_column_text(st, 0), *sess = (const char *)sqlite3_column_text(st, 1);
            const char *data = (const char *)sqlite3_column_text(st, 3);
            int n = sqlite3_column_bytes(st, 3);
            if (n > 0 && (size_t)n <= YC_USAGE_LINE_MAX) yc_uparse_opencode(&p, id, sess, data, (size_t)n, on_rec, &k);
            else if (n > 0) j->skipped++;
            mark = sqlite3_column_int64(st, 2);
            yb_snprintf(last, sizeof last, "%s", id ? id : "");
            got++;
        }
        rows += got;
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    j->refused += p.refused;
    *finished = got < OC_ROWS && !cancelled();
    free(f->state);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "t", mark);
    yyjson_mut_obj_add_strcpy(d, o, "id", last);
    f->state = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    f->off = mark;
    if (*finished) { f->size = w->size; f->mtime = w->mtime; }   /* (not finished: the next look lists it again) */
    return *finished ? w->todo : 1;
}

#define AGY_STEPS 100000   /* a conversation's steps whose times are kept; past them their generations take the conversation's */

/* an Antigravity conversation, whole each time it changed (its rows' keys drop what was counted before): the steps' times
 * and usage, then the generations dated by their first step. No such tables (a summaries database): nothing */
static int64_t read_agy(batch_job *j, yc_ubatch *b, yc_ufile *f, const work *w, bool *finished) {
    *finished = true;
    f->size = w->size;
    f->mtime = w->mtime;
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    if (sqlite3_open_v2(f->path, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK) { sqlite3_close(db); j->refused++; return w->todo; }
    sqlite3_busy_timeout(db, 3000);
    const char *base = strrchr(f->path, '/');
    char session[128];
    yb_snprintf(session, sizeof session, "%s", base ? base + 1 : f->path);
    char *dot = strstr(session, ".db");
    if (dot) *dot = 0;
    yc_uparse p;
    yc_uparse_init(&p, YC_USRC_AGY);
    sink k = { b, YC_USRC_AGY };
    int64_t conv = 0;
    if (sqlite3_prepare_v2(db, "SELECT data FROM trajectory_metadata_blob LIMIT 1", -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        conv = yc_uparse_agy_conv_time(sqlite3_column_blob(st, 0), (size_t)sqlite3_column_bytes(st, 0));
    sqlite3_finalize(st);
    st = NULL;
    int64_t *steps = NULL;
    int nsteps = 0;
    if (sqlite3_prepare_v2(db, "SELECT idx, metadata FROM steps ORDER BY idx", -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW && !cancelled()) {
            int64_t idx = sqlite3_column_int64(st, 0);
            int n = sqlite3_column_bytes(st, 1);
            const unsigned char *m = sqlite3_column_blob(st, 1);
            if (n <= 0 || (size_t)n > YC_USAGE_LINE_MAX) continue;
            if (idx >= 0 && idx < AGY_STEPS) {
                if (idx >= nsteps) {
                    int cap = (int)idx + 1 > nsteps * 2 ? (int)idx + 1 : nsteps * 2;
                    steps = yb_mzone_realloc(j->zone, steps, sizeof *steps * (size_t)cap);
                    if (!steps) abort();
                    for (int q = nsteps; q < cap; q++) steps[q] = 0;
                    nsteps = cap;
                }
                steps[idx] = yc_uparse_agy_step_time(m, (size_t)n);
            }
            yc_uparse_agy_step(&p, m, (size_t)n, session, idx, conv, on_rec, &k);
        }
    }
    sqlite3_finalize(st);
    st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT idx, data FROM gen_metadata ORDER BY idx", -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW && !cancelled()) {
            int n = sqlite3_column_bytes(st, 1);
            if (n > 0 && (size_t)n <= YC_USAGE_LINE_MAX)
                yc_uparse_agy(&p, sqlite3_column_blob(st, 1), (size_t)n, session, sqlite3_column_int64(st, 0), steps, nsteps, conv, on_rec, &k);
        }
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    yb_mzone_free(j->zone, steps);
    j->refused += p.refused;
    *finished = !cancelled();
    return w->todo;
}

static void batch_work(void *u) {
    batch_job *j = u;
    yc_udb *db = yc_udb_open(j->db, true, &j->err);
    if (!db) return;
    yc_ubatch *b = yc_ubatch_begin(db, j->prices, j->sessions);
    j->zone = yb_mzone_new();
    j->alc = (yyjson_alc){ zone_malloc, zone_realloc, zone_free, j->zone };
    j->line.z = j->zone;
    char *buf = yb_mzone_alloc(j->zone, READ_CHUNK);
    if (!buf) abort();
    int64_t budget = YC_USAGE_BATCH;
    for (int i = 0; i < j->n && budget > 0 && !cancelled(); i++) {
        const work *w = &j->w[i];
        yc_ufile f;
        if (!yc_udb_file(db, w->path, &f)) f.src = w->src;
        f.src = w->src;
        bool fin = false;
        int64_t got = w->src == YC_USRC_OPENCODE ? read_opencode(j, b, &f, w, &fin) : w->src == YC_USRC_AGY ? read_agy(j, b, &f, w, &fin) : ends_with(w->path, ".zst") ? read_zst(j, b, &f, w, &fin, buf)
                    : read_plain(j, b, &f, w, budget, &fin, buf);
        if (!cancelled()) yc_ubatch_cursor(b, &f);
        j->read[i] = got;
        j->finished[i] = fin && !cancelled();
        budget -= got > 0 ? got : 1;
        yc_ufile_clear(&f);
    }
    yb_mzone_free(j->zone, buf);
    if (j->zst) ZSTD_freeDStream(j->zst);
    yb_mzone_free(j->zone, j->zout);
    yb_mzone_free(j->zone, j->line.p);
    j->zst = NULL;
    j->zout = NULL;
    j->line = (zbuf){ 0 };
    yc_ubatch_stats_get(b, &j->bs);
    if (cancelled()) { yc_ubatch_commit(b, NULL); j->err = yb_strdup("cancelled"); }   /* (nothing of it is kept: its cursors with it) */
    else if (!yc_ubatch_commit(b, &j->err) && !j->err) j->err = yb_strdup("commit");
    yc_udb_close(db);
    yb_mzone_destroy(j->zone);   /* everything the batch read and parsed, back to the system at once */
    j->zone = NULL;
}

static void batch_after(void *u, bool ran) {
    batch_job *j = u;
    U.busy = false;
    yc_meta_unref(j->prices);
    if (ran && !j->err) {
        for (int i = 0; i < j->n; i++) {   /* (the list's first n are this batch's: nothing else changes it meanwhile) */
            work *w = &U.list[U.next + i];
            int64_t r = j->read[i] < w->todo ? j->read[i] : w->todo;
            w->todo -= r;
            U.st.done += r;
            if (j->finished[i]) w->todo = 0;
        }
        while (U.next < U.n && U.list[U.next].todo <= 0) U.next++;
        U.st.batches++;
        U.st.records += j->bs.records;
        U.st.duplicates += j->bs.duplicates;
        U.st.replays += j->bs.replays;
        U.st.skipped_lines += j->skipped;
        U.st.rewritten += j->rewritten;
        U.st.refused += j->refused;
        if (yb_now() - U.last_invalidate >= INVALIDATE_EVERY && U.next < U.n) {   /* (the last one: below, once the state says done) */
            U.last_invalidate = yb_now();
            yc_res_invalidate_kind(RK_USAGE);
            yc_res_invalidate_kind(RK_USAGE_HEAT);
        }
    } else if (j->err && strcmp(j->err, "cancelled")) {
        U.st.failures++;
        fprintf(stderr, "usage: batch: %s\n", j->err);
        U.next = U.n;   /* a broken database: given up this round; the next look starts over */
    }
    for (int i = 0; i < j->n; i++) free(j->w[i].path);
    free(j->w);
    free(j->read);
    free(j->finished);
    free(j->db);
    free(j->sessions);
    free(j->err);
    free(j);
    if (U.next < U.n && !U.stopping) { schedule_batch(); return; }
    list_clear();
    U.state = YC_USAGE_IDLE;
    U.st.done = U.st.total;
    U.last_invalidate = yb_now();   /* the round's figures, with the index said to be done (its extra is taken now) */
    yc_res_invalidate_kind(RK_USAGE);
    yc_res_invalidate_kind(RK_USAGE_HEAT);
    U.st.rounds++;
    U.st.last_round = yb_now() - U.round_start;
    if (getenv("YCODE_USAGE_TRACE")) fprintf(stderr, "usage: round %lu: %.0f ms, %lld bytes, %lu records so far\n", U.st.rounds, U.st.last_round * 1000, (long long)U.st.total, U.st.records);
    yb_mem_trim();   /* the round done: what its tasks freed, given back from this thread too */
    if (U.again && !U.stopping) { U.again = false; yc_usage_refresh(false); }
}

static void schedule_batch(void);
static void on_wait(uv_timer_t *h) { (void)h; U.busy = false; schedule_batch(); }

static void schedule_batch(void) {
    /* the prices first: a request is priced as it goes in, so a batch waits for models.dev's table (the cache loads in a few
     * ms at start; a first run fetches it) up to PRICES_WAIT, then goes without */
    if (U.stopping) { U.busy = false; return; }
    ya_meta *prices = ya_meta_ref();
    if (!prices && yb_now() - U.wait_since < PRICES_WAIT) {
        if (!U.wait_since) U.wait_since = yb_now();
        U.busy = true;
        uv_timer_start(&U.wait, on_wait, 2000, 0);
        return;
    }
    batch_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    int64_t bytes = 0;
    int n = 0;
    while (U.next + n < U.n && (bytes < YC_USAGE_BATCH || !n) && n < 4096) bytes += U.list[U.next + n++].todo;
    j->n = n;
    j->w = calloc((size_t)n, sizeof *j->w);
    j->read = calloc((size_t)n, sizeof *j->read);
    j->finished = calloc((size_t)n, sizeof *j->finished);
    if (!j->w || !j->read || !j->finished) abort();
    for (int i = 0; i < n; i++) { j->w[i] = U.list[U.next + i]; j->w[i].path = yb_strdup(U.list[U.next + i].path); }
    j->db = yb_strdup(U.db);
    j->sessions = sessions_now();
    j->prices = prices;
    U.busy = true;
    U.state = YC_USAGE_INDEXING;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_BACKGROUND, .key = "usage-batch", .serial = "usage-db" }, batch_work, batch_after, j);
}

/* ---- when ---- */

/* ---- ycode's own direct requests (AP9) ---- */

typedef struct { int src; char *db, *sessions, *model, *provider, *session, *project; int64_t in, out, cache_read, cache_write, ts; ya_meta *prices; bool ok; } direct_job;

static void direct_work(void *u) {
    direct_job *j = u;
    char *err = NULL;
    yc_udb *db = yc_udb_open(j->db, true, &err);
    free(err);
    if (!db) return;
    yc_ubatch *b = yc_ubatch_begin(db, j->prices, j->sessions);
    yc_urec r = { 0 };
    r.ts = j->ts;
    r.in = j->in;
    r.out = j->out;
    r.cache_read = j->cache_read;
    r.cache_write5 = j->cache_write;
    r.usd = -1;
    r.model = j->model;
    r.provider = j->provider;
    r.session = j->session;
    r.project = j->project;
    yc_ubatch_add(b, j->src, &r);
    j->ok = yc_ubatch_commit(b, NULL);
    yc_udb_close(db);
}

static void direct_after(void *u, bool ran) {
    direct_job *j = u;
    if (ran && j->ok) yc_res_invalidate_kind(RK_USAGE), yc_res_invalidate_kind(RK_USAGE_HEAT);
    if (j->prices) yc_meta_unref(j->prices);
    free(j->db); free(j->sessions); free(j->model); free(j->provider); free(j->session); free(j->project);
    free(j);
}

void yc_usage_add_direct(const char *profile, const char *provider, const char *model, int64_t in, int64_t out) {
    if (!CORE.data_dir || U.stopping || (in <= 0 && out <= 0) || in > YC_UPARSE_TOKENS_MAX || out > YC_UPARSE_TOKENS_MAX) return;
    direct_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->src = YC_USRC_YCODE;
    j->db = U.db ? yb_strdup(U.db) : yc_usage_db_path(CORE.data_dir);   /* (the index not started, a self test's: its own folder's still) */
    j->session = yb_printf("api:%s", profile ? profile : "");
    j->sessions = yb_printf("%s\t%s\t%s\n", j->session, profile ? profile : "", provider ? provider : "");   /* (its profile, by the session) */
    j->model = yb_strdup(model);
    j->provider = yb_strdup(provider);
    j->in = in;
    j->out = out;
    j->ts = (int64_t)yb_now();
    j->prices = ya_meta_ref();
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_BACKGROUND, .serial = "usage-db" }, direct_work, direct_after, j);
}

void yc_usage_add_errand(const yc_agent *a, const char *model, const char *folder, const yc_spent *s) {
    if (!CORE.data_dir || U.stopping || yc_spent_tokens(s) <= 0 || yc_spent_tokens(s) > YC_UPARSE_TOKENS_MAX) return;
    direct_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->src = a->driver == &YA_DRIVER_CODEX ? YC_USRC_CODEX : YC_USRC_CLAUDE;
    j->db = U.db ? yb_strdup(U.db) : yc_usage_db_path(CORE.data_dir);
    j->session = yb_printf("errand:%s", a->id);   /* (whose account: by the session, as the others') */
    j->sessions = yb_printf("%s\t%s\t%s\n", j->session, a->id, a->provider ? a->provider : "");
    j->model = yb_strdup(model);
    j->provider = yb_strdup(a->provider);
    j->project = yb_strdup(folder);
    j->in = s->in;
    j->out = s->out;
    j->cache_read = s->cache_read;
    j->cache_write = s->cache_write;
    j->ts = (int64_t)yb_now();
    j->prices = ya_meta_ref();
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_BACKGROUND, .serial = "usage-db" }, direct_work, direct_after, j);
}

void yc_usage_refresh(bool rebuild) {
    if (!U.inited || U.stopping) return;
    if (rebuild) U.rebuild = true;
    if (U.busy) { U.again = true; return; }   /* after what runs */
    if (U.state == YC_USAGE_INDEXING && !U.rebuild) return;   /* the round going on picks the rest up at its next look */
    scan_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->db = yb_strdup(U.db);
    j->roots = roots_now();
    j->rebuild = U.rebuild;
    U.rebuild = false;
    U.busy = true;
    U.state = YC_USAGE_SCANNING;
    U.last_scan = U.round_start = yb_now();
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_BACKGROUND, .key = "usage-scan", .serial = "usage-db" }, scan_work, scan_after, j);
}

/* the page opened: a look, unless there was one a moment ago (every file of the logs is looked at: thousands of stats) */
#define ASKED_AGAIN 10.0   /* seconds */
void yc_usage_asked(bool rebuild) {
    if (!rebuild && U.last_scan > 0 && yb_now() - U.last_scan < ASKED_AGAIN) return;
    yc_usage_refresh(rebuild);
}

static void on_timer(uv_timer_t *h) {
    (void)h;
    yc_usage_refresh(false);
}

void yc_usage_start(void) {
    if (U.inited || !CORE.data_dir) return;
    const char *st = getenv("YCODE_SELFTEST"), *home = getenv("YCODE_IMPORT_HOME");
    if (st && *st && !(home && *home)) return;   /* a self test reads the person's session files never: only a home of its own */
    U.inited = true;
    U.db = yc_usage_db_path(CORE.data_dir);
    uv_timer_init(&CORE.loop, &U.timer);
    uv_unref((uv_handle_t *)&U.timer);
    uv_timer_init(&CORE.loop, &U.wait);
    uv_unref((uv_handle_t *)&U.wait);
    const char *d = getenv("YCODE_USAGE_DELAY_MS");   /* tests: sooner */
    uint64_t first = d && *d ? (uint64_t)atoll(d) : FIRST_DELAY_MS;
    const char *r = getenv("YCODE_USAGE_RESCAN_MS");   /* tests and measures: more often */
    uv_timer_start(&U.timer, on_timer, first, r && *r ? (uint64_t)atoll(r) : (uint64_t)(YC_USAGE_RESCAN * 1000));
}

void yc_usage_stop(void) {
    if (!U.inited || U.stopping) return;
    U.stopping = true;
    uv_timer_stop(&U.timer);
    uv_close((uv_handle_t *)&U.timer, NULL);
    uv_timer_stop(&U.wait);
    uv_close((uv_handle_t *)&U.wait, NULL);
    yb_sched_cancel_key("usage-batch");
    yb_sched_cancel_key("usage-scan");
}

/* RK_USAGE's extra: {db, state, done, total, projects: [[folder, name]], profiles: [[id, name]]} */
char *yc_usage_extra(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "db", U.db ? U.db : "");
    yyjson_mut_obj_add_int(d, o, "state", U.state);
    yyjson_mut_obj_add_int(d, o, "done", U.st.done);
    yyjson_mut_obj_add_int(d, o, "total", U.st.total);
    yyjson_mut_val *pr = yyjson_mut_arr(d);
    for (yc_project *p = CORE.projects; p; p = p->next) {
        if (!p->path) continue;
        yyjson_mut_val *e = yyjson_mut_arr(d);
        yyjson_mut_arr_add_strcpy(d, e, p->path);
        yyjson_mut_arr_add_strcpy(d, e, p->name ? p->name : p->path);
        yyjson_mut_arr_append(pr, e);
    }
    yyjson_mut_obj_add_val(d, o, "projects", pr);
    yyjson_mut_val *ag = yyjson_mut_arr(d);
    for (int i = 0; yc_agent_nth(i); i++) {
        const yc_agent *a = yc_agent_nth(i);
        yyjson_mut_val *e = yyjson_mut_arr(d);
        yyjson_mut_arr_add_strcpy(d, e, a->id);
        yyjson_mut_arr_add_strcpy(d, e, a->name ? a->name : a->id);
        yyjson_mut_arr_append(ag, e);
    }
    yyjson_mut_obj_add_val(d, o, "profiles", ag);
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (!s) abort();
    return s;
}

/* ---- the resources (on the pool) ---- */

static char *db_of(const char *extra) {
    yyjson_doc *d = extra ? yyjson_read(extra, strlen(extra), 0) : NULL;
    const char *p = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "db"));
    char *s = p && *p ? yb_strdup(p) : NULL;
    yyjson_doc_free(d);
    return s;
}

YC_RES_COMPUTE(yc_res_usage) {
    (void)root;
    char *db = db_of(extra);
    char *s = db ? yc_usage_query(db, key.path, extra, (int64_t)yb_now(), n, err) : NULL;
    if (!db) *err = yb_strdup("no data folder");
    free(db);
    return s;
}

YC_RES_COMPUTE(yc_res_usage_heat) {
    (void)root;
    char *db = db_of(extra);
    char *s = db ? yc_usage_heat(db, key.path, extra, (int64_t)yb_now(), n, err) : NULL;
    if (!db) *err = yb_strdup("no data folder");
    free(db);
    return s;
}
