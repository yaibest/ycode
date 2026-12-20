/* Search across a folder, for the sidebar's search view and go to definition (RK_SEARCH): the files
 * git lists (tracked and untracked, .gitignore respected), read one by one on the thread pool and
 * matched line by line. Text over SEARCH_FILE_MAX and binary files (a NUL in the first 8000 bytes)
 * are skipped. Hits go out in batches as they are found (res.h's streamed kinds); letting go of the
 * key cancels the task, and the search stops at the next file.
 *
 * A hit is a line: path \t line \t col \t len \t at \t text (line from 1; the text without its
 * leading blanks, tabs as spaces, cut at SEARCH_TEXT_MAX, col counted in it; at: the match's byte in
 * the whole line). The last batch ends with "\tdone". */
#include "text/searchmatch.h"
#include "core/core_internal.h"
#include "core/res.h"
#include "core/lanes.h"
#include "core/git/gitops.h"
#include "os/proc.h"
#include "text/regex.h"
#include "syntax/definition.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef S_ISREG   /* (MSVC) */
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#endif
#include <uv.h>

#define SEARCH_FILE_MAX (4u << 20)
#define SEARCH_HITS_MAX 5000                /* hits of a search; past it, it stops (the view says "5000+") */
#define SEARCH_TEXT_MAX 240
#define SEARCH_BATCH 32768                  /* bytes of hits per batch */
#define LIST_MAX (16u << 20)

/* the folder's files, one a line: git's list (tracked and untracked), with the ignored ones too
 * for YB_SEARCH_IGNORED */
/* NULL and *err: git failed (A4: said so, not "no hits"); NULL alone: not a repository */
static char *list_files(const char *root, int flags, char **err) {
    char *list = NULL;
    char *ls[] = { "git", "ls-files", "--cached", "--others", "--exclude-standard", NULL };
    if (flags & YB_SEARCH_IGNORED) ls[4] = NULL;   /* --others without the exclusions: ignored files too */
    *err = NULL;
    int rc = yb_run(root, ls, NULL, &list, LIST_MAX);
    if (rc != 0 || !list) {
        free(list);
        *err = rc ? yc_git_failure(root, rc) : yb_strdup(YC_T("core-git-too-much"));
        return NULL;
    }
    return list;
}

/* "include \t exclude" into two strings, NULL for an empty one */
static void split_filters(const char *filters, char **include, char **exclude) {
    *include = *exclude = NULL;
    if (!filters || !*filters) return;
    const char *tab = strchr(filters, '\t');
    size_t n = tab ? (size_t)(tab - filters) : strlen(filters);
    if (n) { *include = malloc(n + 1); memcpy(*include, filters, n); (*include)[n] = 0; }
    if (tab && tab[1]) *exclude = yb_strdup(tab + 1);
}

/* navigation hits of one file, held until checked (Winc's Filter::definitions and Filter::usages) */
typedef struct { int line; size_t col, len; char *text; size_t n; } held_hit;

typedef struct {
    yc_res_stream *s;
    bool stopped;            /* cancelled: nothing more goes out */
    const char *path;
    yb_buf out;
    int total;
    held_hit *held;          /* navigation: this file's hits, checked before they go out */
    int nheld, capheld;
    const yb_syn_set *syn;   /* Y5: the core's language set, held for the search */
} collect;

static void flush(collect *c, bool last) {
    if (last) yb_buf_puts(&c->out, "\tdone\n");
    size_t n = c->out.len;
    char *blob = n ? yb_buf_take(&c->out) : yb_strdup("");
    if (!c->stopped && !yc_res_stream_put(c->s, blob, n, last)) c->stopped = true;
    else if (c->stopped) free(blob);
}

static bool emit_hit(collect *c, int line, const char *text, size_t n, size_t col, size_t len);

static bool hold_hit(void *user, int line, const char *text, size_t n, size_t col, size_t len) {
    collect *c = user;
    if (c->nheld == c->capheld) { c->capheld = c->capheld ? c->capheld * 2 : 32; c->held = realloc(c->held, sizeof *c->held * (size_t)c->capheld); }
    char *t = malloc(n + 1);
    memcpy(t, text, n);
    t[n] = 0;
    c->held[c->nheld++] = (held_hit){ line, col, len, t, n };
    return c->nheld < SEARCH_HITS_MAX;
}

/* a file's navigation hits, kept when the rules say so: definitions that are not in comments or
 * strings and pass the line's checks; usages that are uses (yb_usages) */
static void release_held(collect *c, const char *buf, size_t n, const char *mode, const char *name, const yb_language *origin) {
    const yb_language *lang = yb_syn_set_detect(c->syn, c->path, NULL);
    bool *keep = calloc((size_t)(c->nheld ? c->nheld : 1), sizeof *keep);
    if (mode[0] == 'd') {
        yb_def_finder *f = yb_def_finder_new(name, false, yb_usage_ignores_case(name, origin));
        yb_definition *d;
        int k = f ? yb_def_in_text(f, buf, n, lang, &d) : 0;
        for (int i = 0; i < c->nheld; i++)
            for (int q = 0; q < k && !keep[i]; q++)
                if (d[q].line == c->held[i].line) {   /* the name itself, not the whole declaration the pattern matched */
                    keep[i] = true;
                    c->held[i].col = (size_t)d[q].col;
                    c->held[i].len = strlen(name);
                }
        if (k) free(d);
        yb_def_finder_free(f);
    } else {
        yb_usage_filter *u = yb_usage_filter_new(name, origin);
        if (u) {
            int *ls = malloc(sizeof(int) * (size_t)(c->nheld ? c->nheld : 1)), *cs = malloc(sizeof(int) * (size_t)(c->nheld ? c->nheld : 1));
            for (int i = 0; i < c->nheld; i++) { ls[i] = c->held[i].line; cs[i] = (int)c->held[i].col; }
            yb_usages(u, lang, buf, n, ls, cs, c->nheld, keep);
            free(ls);
            free(cs);
            yb_usage_filter_free(u);
        }
    }
    for (int i = 0; i < c->nheld; i++) {
        held_hit *h = &c->held[i];
        if (keep[i]) emit_hit(c, h->line, h->text, h->n, h->col, h->len);
        free(h->text);
    }
    c->nheld = 0;
    free(keep);
}

static bool on_hit(void *user, int line, const char *text, size_t n, size_t col, size_t len) { return emit_hit(user, line, text, n, col, len); }

static bool emit_hit(collect *c, int line, const char *text, size_t n, size_t col, size_t len) {
    size_t at = col, lead = 0;
    while (lead < n && (text[lead] == ' ' || text[lead] == '\t')) lead++;
    text += lead;
    n -= lead;
    col = col >= lead ? col - lead : 0;
    if (n > SEARCH_TEXT_MAX) {   /* keep the match in view: start a little before it */
        size_t from = col > 40 ? col - 40 : 0;
        while (from > 0 && ((unsigned char)text[from] & 0xC0) == 0x80) from--;
        text += from;
        n -= from;
        col -= from;
        if (n > SEARCH_TEXT_MAX) {
            n = SEARCH_TEXT_MAX;
            while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
        }
        if (col + len > n) len = col < n ? n - col : 0;
    }
    char head[64];
    yb_snprintf(head, sizeof head, "\t%d\t%zu\t%zu\t%zu\t", line + 1, col, len, at);
    yb_buf_puts(&c->out, c->path);
    yb_buf_puts(&c->out, head);
    for (size_t i = 0; i < n; i++) yb_buf_append(&c->out, text[i] == '\t' ? " " : text + i, 1);
    yb_buf_append(&c->out, "\n", 1);
    c->total++;
    if (c->out.len >= SEARCH_BATCH) flush(c, false);
    return c->total < SEARCH_HITS_MAX && !c->stopped;
}

void yc_res_search(const char *root, yc_rkey key, yc_res_stream *s) {
    collect c = { .s = s, .syn = yc_core_syn_hold() };
    int flags = key.n;
    char *include, *exclude, *nav, *query;
    if (!yb_search_spec_split(key.path, &include, &exclude, &nav, &query)) { flush(&c, true); yb_buf_free(&c.out); yc_core_syn_drop(c.syn); return; }
    yb_search_pat *pat = yb_search_pat_new(query, flags & ~YB_SEARCH_NAV);
    /* navigation: its mode, the name and the origin's language, from "mode \t name \t language" */
    char nav_mode[2] = "", nav_name[128] = "";
    const yb_language *nav_origin = NULL;
    if (nav) {
        char lang_id[64] = "";
        if (sscanf(nav, "%1[du]\t%127[^\t]\t%63s", nav_mode, nav_name, lang_id) == 3) nav_origin = yb_syn_set_find(c.syn, lang_id);
        if (!nav_origin) nav_mode[0] = 0;
    }
    char *list_err = NULL;
    char *list = pat && !yc_res_stream_stopped(s) ? list_files(root, flags, &list_err) : NULL;
    if (list_err) {   /* A4: git failed: the search says so ("\terror\t<reason>"), not that nothing matched */
        const char *why = list_err[0] == YC_ERR_TRANSIENT[0] ? list_err + 1 : list_err;
        yb_buf_puts(&c.out, "\terror\t");
        for (const char *q = why; *q; q++) yb_buf_append(&c.out, *q == '\n' ? " " : q, 1);
        yb_buf_puts(&c.out, "\n");
        free(list_err);
    }
    char *buf = NULL;
    for (char *path = list; path && *path && c.total < SEARCH_HITS_MAX && !c.stopped;) {
        char *nl = strchr(path, '\n');
        if (nl) *nl = 0;
        if (yc_res_stream_stopped(s)) { c.stopped = true; break; }
        char *full = yb_printf("%s/%s", root, path);
        struct stat st;
        if (*path && yb_search_path_ok(path, include, exclude) && stat(full, &st) == 0 && S_ISREG(st.st_mode) && (size_t)st.st_size <= SEARCH_FILE_MAX) {
            FILE *f = fopen(full, "rb");
            if (f) {
                buf = realloc(buf, (size_t)st.st_size + 1);
                if (!buf) abort();
                size_t n = fread(buf, 1, (size_t)st.st_size, f);
                fclose(f);
                if (!memchr(buf, 0, n < 8000 ? n : 8000)) {
                    c.path = path;
                    if (nav_mode[0]) {
                        yb_search_buffer(pat, buf, n, hold_hit, &c);
                        if (c.nheld) release_held(&c, buf, n, nav_mode, nav_name, nav_origin);
                    } else yb_search_buffer(pat, buf, n, on_hit, &c);
                }
            }
        }
        free(full);
        if (!nl) break;
        path = nl + 1;
    }
    free(buf);
    free(list);
    yb_search_pat_free(pat);
    flush(&c, true);
    yb_buf_free(&c.out);
    for (int i = 0; i < c.nheld; i++) free(c.held[i].text);
    free(c.held);
    free(include);
    free(exclude);
    free(nav);
    free(query);
    yc_core_syn_drop(c.syn);
}

/* ---- replacing in every file (CMD_SEARCH_REPLACE) ----
 * The same files and matches as a search; each file that changes is written whole to a file
 * beside it and renamed over it (its mode kept), so an editor watching it sees one change. */
typedef struct {
    int64_t thread;
    int flags, count, files;
    char *root, *query, *repl, *err;
    char *include, *exclude;
} replace_job;

static void replace_work(void *u) {
    replace_job *j = u;
    yb_search_pat *pat = yb_search_pat_new(j->query, j->flags & ~YB_SEARCH_NAV);
    char *list = NULL;
    char *list_err = NULL;
    if (pat) list = list_files(j->root, j->flags, &list_err);
    if (list_err) {   /* said as it is (the passing marker is the resources' only) */
        if (list_err[0] == YC_ERR_TRANSIENT[0]) memmove(list_err, list_err + 1, strlen(list_err));
        j->err = list_err;
    }
    char *buf = NULL;
    for (char *path = list; path && *path;) {
        char *nl = strchr(path, '\n');
        if (nl) *nl = 0;
        char *full = yb_printf("%s/%s", j->root, path);
        struct stat st;
        if (*path && yb_search_path_ok(path, j->include, j->exclude) && stat(full, &st) == 0 && S_ISREG(st.st_mode) && (size_t)st.st_size <= SEARCH_FILE_MAX) {
            FILE *f = fopen(full, "rb");
            size_t n = 0;
            if (f) {
                buf = realloc(buf, (size_t)st.st_size + 1);
                n = fread(buf, 1, (size_t)st.st_size, f);
                fclose(f);
            }
            int count = 0;
            size_t out_n = 0;
            char *out = f && !memchr(buf, 0, n < 8000 ? n : 8000) ? yb_search_replace_buffer(pat, buf, n, j->repl, &out_n, &count) : NULL;
            if (out) {
                if (yb_fs_write_atomic(full, out, out_n, YB_FS_FILE_SHARED, NULL)) { j->count += count; j->files++; }   /* A6 */
                else if (!j->err) j->err = yc_t("core-write-failed", path, NULL);
                free(out);
            }
        }
        free(full);
        if (!nl) break;
        path = nl + 1;
    }
    free(buf);
    free(list);
    yb_search_pat_free(pat);
}

static void replace_done(void *u, bool ran) {
    (void)ran;   /* kept: it always runs */
    replace_job *j = u;
    yc_msg *m = yc_msg_new(EV_REPLACED);
    m->thread = j->thread;
    m->i1 = j->count;
    m->i2 = j->files;
    m->s1 = j->err;
    yc_emit(m);
    free(j->root);
    free(j->query);
    free(j->repl);
    free(j->include);
    free(j->exclude);
    free(j);
}

void yc_search_replace(int64_t root, const char *query, const char *repl, const char *filters, int flags) {
    const char *folder = yc_root_path(root);
    if (!folder || !query || !*query || !repl) return;
    replace_job *j = calloc(1, sizeof *j);
    j->thread = root;   /* EV_REPLACED goes back to the root */
    j->flags = flags;
    j->root = yb_strdup(folder);
    j->query = yb_strdup(query);
    j->repl = yb_strdup(repl);
    split_filters(filters, &j->include, &j->exclude);
    /* it writes files: kept, after other changes in the folder */
    char *serial = yb_printf("fs:%s", j->root);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_BULK, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = serial }, replace_work, replace_done, j);
    free(serial);
}
