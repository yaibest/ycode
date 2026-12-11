/* Skills installed and removed (batch 8 step 4, docs/design/roles/skills.md J31). Each step writes the person's home
 * (or the project), so each is confirmed with its path shown:
 *   CMD_SKILL STAGE   s1 a git URL or a folder, i2 1 the project's (ver its root) else the shared ~/.agents/skills:
 *                     cloned (git clone --depth 1, the NET lane, 120 s) or copied (SKILL_COPY_FILES / _BYTES at most)
 *                     into "<dest>/.ycode-tmp-<n>"; its SKILL.md read, its files listed (scripts marked): EV_SKILL_STAGED
 *   CMD_SKILL INSTALL s1 the staged folder: renamed to <dest>/<name> (one there: refused); the shared folder's also
 *                     linked from each Claude profile's skills folder (a folder there that is not a link: a conflict,
 *                     left; a link elsewhere: left, said, unless i2 1: the person chose to replace it, asked at the
 *                     confirmation, whose staged list has a "#link \t at \t target" line each); recorded in skills.json
 *   CMD_SKILL DISCARD s1 the staged folder: removed
 *   CMD_SKILL REMOVE  s1 a name ycode installed: its links (those it made) and its folder to the trash
 *   CMD_SKILL UPDATE  s1 a name ycode installed from git: fetched (--depth 1, the NET lane); newer: its diff (at most
 *                     SKILL_DIFF_MAX) and the files it changes (scripts marked) as EV_SKILL_STAGED with i2 1, to confirm
 *   CMD_SKILL UPDATE_APPLY s1 the name: its folder moved to what was fetched (local changes: refused, said)
 * At start the shared folder's .ycode-tmp-* left from before go. */
#include "core/core_internal.h"
#include "core/agent/skills.h"
#include "core/res.h"
#include "core/sched.h"
#include "base/util.h"
#include "os/copy.h"
#include "os/env.h"
#include "os/proc.h"
#include "os/trash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <uv.h>
#include <yyjson.h>

#define SKILL_COPY_FILES 2000         /* a folder copied: at most these files, these bytes; past them refused */
#define SKILL_COPY_BYTES (64u << 20)
#define SKILL_LIST_MAX 300            /* files listed for the confirmation; past it "more" */
#define SKILL_CLONE_SECONDS 120.0
#define SKILL_DIFF_MAX (64u << 10)    /* an update's diff shown at most; past it cut (said) */

static const char *home_dir(void) { return yc_home_dir(); }

/* ---- skills.json: what ycode installed {name: {path, source, links: [..]}} ---- */
static char *record_path(void) { return yc_printf("%s/skills.json", CORE.data_dir); }

static yyjson_mut_doc *record_read(void) {
    char *p = record_path();
    size_t n = 0;
    char *text = yc_read_file(p, 1 << 20, &n);
    free(p);
    yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
    free(text);
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_is_obj(yyjson_doc_get_root(d)) ? yyjson_val_mut_copy(md, yyjson_doc_get_root(d)) : yyjson_mut_obj(md);
    yyjson_mut_doc_set_root(md, o);
    yyjson_doc_free(d);
    return md;
}

static bool record_write(yyjson_mut_doc *md) {   /* (a worker's: a temporary file, renamed) */
    char *p = record_path(), *tmp = yc_printf("%s.tmp", p);
    size_t n = 0;
    char *s = yyjson_mut_write(md, YYJSON_WRITE_PRETTY, &n);
    FILE *f = s ? fopen(tmp, "wb") : NULL;
    bool ok = f && fwrite(s, 1, n, f) == n;
    if (f) ok = fclose(f) == 0 && ok;
    ok = ok && yc_rename(tmp, p);
    if (!ok) remove(tmp);
    free(s); free(tmp); free(p);
    return ok;
}

/* ---- staging ---- */
typedef struct {
    char *source, *dest, *tmp, *err, *name, *md, *files;
    char **claude_dirs;   /* the Claude profiles' skills folders (INSTALL, the shared folder only) */
    int nclaude;
    bool project;
    bool same;            /* UPDATE: nothing newer upstream */
    bool replace_links;   /* INSTALL: a same-named link elsewhere in a Claude folder replaced (the person said so) */
} skill_job;

/* the Claude profiles' skills folders, each once (the loop's: the agent catalog) */
static void claude_skill_dirs(skill_job *j, const char *home) {
    j->claude_dirs = calloc(16, sizeof *j->claude_dirs);
    if (!j->claude_dirs) abort();
    for (int i = 0; j->nclaude < 16; i++) {
        const yc_agent *a = yc_agent_nth(i);
        if (!a) break;
        if (a->disabled || a->driver != &YC_DRIVER_CLAUDE || (!a->home && !home)) continue;
        char *dir = a->home ? yc_printf("%s/skills", a->home) : yc_printf("%s/.claude/skills", home);
        bool dup = false;
        for (int k = 0; k < j->nclaude && !dup; k++) dup = !strcmp(j->claude_dirs[k], dir);
        if (dup) free(dir); else j->claude_dirs[j->nclaude++] = dir;
    }
}

static void job_free(skill_job *j) {
    free(j->source); free(j->dest); free(j->tmp); free(j->err); free(j->name); free(j->md); free(j->files);
    for (int i = 0; i < j->nclaude; i++) free(j->claude_dirs[i]);
    free(j->claude_dirs);
    free(j);
}

static bool is_url(const char *s) { return !strncmp(s, "https://", 8) || !strncmp(s, "http://", 7) || !strncmp(s, "git@", 4) || !strncmp(s, "ssh://", 6) || !strncmp(s, "file://", 7); }   /* (file://: a repository here) */

static bool copy_tree(const char *from, const char *to, int *files, uint64_t *bytes, int depth) {
    if (depth > 16) return false;
    yc_mkdirs(to);
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, from, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return false; }
    uv_dirent_t e;
    bool ok = true;
    while (ok && uv_fs_scandir_next(&req, &e) != UV_EOF) {
        if (!strcmp(e.name, ".git")) continue;
        char *a = yc_printf("%s/%s", from, e.name), *b = yc_printf("%s/%s", to, e.name);
        uv_fs_t st;
        if (uv_fs_lstat(NULL, &st, a, NULL) == 0) {
            if ((st.statbuf.st_mode & 0170000) == 0040000) ok = copy_tree(a, b, files, bytes, depth + 1);
            else if ((st.statbuf.st_mode & 0170000) == 0100000) {   /* (links in a skill are not followed) */
                *files += 1;
                *bytes += st.statbuf.st_size;
                bool cloned = false;
                ok = *files <= SKILL_COPY_FILES && *bytes <= SKILL_COPY_BYTES && yc_copy_file(a, b, &cloned) == 0;
            }
        }
        uv_fs_req_cleanup(&st);
        free(a); free(b);
    }
    uv_fs_req_cleanup(&req);
    return ok;
}

static void list_files(const char *dir, const char *rel, yc_buf *b, int *n, int depth) {   /* "path \t 1 (a script)" lines */
    uv_fs_t req;
    if (depth > 8 || uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t e;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF && *n < SKILL_LIST_MAX) {
        if (!strcmp(e.name, ".git")) continue;
        char *p = yc_printf("%s/%s", dir, e.name), *r = rel ? yc_printf("%s/%s", rel, e.name) : yc_strdup(e.name);
        uv_fs_t st;
        if (uv_fs_lstat(NULL, &st, p, NULL) == 0) {
            if ((st.statbuf.st_mode & 0170000) == 0040000) list_files(p, r, b, n, depth + 1);
            else {
                const char *dot = strrchr(e.name, '.');
                static const char *const SCRIPTS[] = { ".sh", ".bash", ".zsh", ".py", ".js", ".mjs", ".ts", ".rb", ".pl", ".ps1", ".bat", ".cmd", ".exe", NULL };
                bool script = (st.statbuf.st_mode & 0111) != 0;
                for (int k = 0; dot && SCRIPTS[k] && !script; k++) script = !strcasecmp(dot, SCRIPTS[k]);
                char *line = yc_printf("%s\t%d\n", r, script);
                yc_buf_puts(b, line);
                free(line);
                (*n)++;
            }
        }
        uv_fs_req_cleanup(&st);
        free(p); free(r);
    }
    uv_fs_req_cleanup(&req);
}

static void stage_work(void *u) {
    skill_job *j = u;
    yc_mkdirs(j->dest);
    j->tmp = yc_printf("%s/.ycode-tmp-%llx", j->dest, (unsigned long long)((uint64_t)(yc_now() * 1000.0)));
    if (is_url(j->source)) {
        char *argv[] = { "git", "clone", "--depth", "1", "--quiet", j->source, j->tmp, NULL };
        char *env[] = { "GIT_TERMINAL_PROMPT=0", NULL };
        char *out = NULL;
        yc_run_limits was = yc_run_limit(SKILL_CLONE_SECONDS, NULL);
        int rc = yc_run(NULL, argv, env, &out, 8192);
        yc_run_limit_restore(was);
        if (rc != 0) { j->err = out && *out ? out : yc_strdup(YC_T("core-skill-clone-failed")); if (j->err != out) free(out); return; }
        free(out);
    } else {
        int files = 0;
        uint64_t bytes = 0;
        if (!copy_tree(j->source, j->tmp, &files, &bytes, 0)) { j->err = yc_strdup(YC_T("core-skill-copy-failed")); return; }
    }
    char *mdp = yc_printf("%s/SKILL.md", j->tmp);
    size_t n = 0;
    j->md = yc_read_file(mdp, YC_SKILLMD_READ, &n);
    free(mdp);
    if (!j->md) { j->err = yc_strdup(YC_T("core-skill-no-md")); return; }
    yc_skill_meta m;
    yc_skillmd_parse(j->md, n, &m);
    const char *base = strrchr(j->source, '/');
    char guess[96];
    yc_snprintf(guess, sizeof guess, "%s", base ? base + 1 : j->source);
    size_t gl = strlen(guess);
    if (gl > 4 && !strcmp(guess + gl - 4, ".git")) guess[gl - 4] = 0;
    const char *name = m.name[0] ? m.name : guess;
    for (const char *c = name; *c; c++) if (*c == '/' || *c == '\\' || (*c == '.' && c == name)) { j->err = yc_strdup(YC_T("core-skill-bad-name")); return; }
    j->name = yc_strdup(name);
    yc_buf b = { 0 };
    for (int i = 0; i < j->nclaude; i++) {   /* a link of that name in a Claude folder, pointing elsewhere: asked about */
        char *at = yc_printf("%s/%s", j->claude_dirs[i], j->name), *mine = yc_printf("%s/%s", j->dest, j->name);
        uv_fs_t lr;
        /* (yc_path_same: a junction reads back as C:\... on Windows, mine is written with /) */
        if (uv_fs_readlink(NULL, &lr, at, NULL) == 0 && lr.ptr && !yc_path_same((const char *)lr.ptr, mine)) {
            char *line = yc_printf("#link\t%s\t%s\n", at, (const char *)lr.ptr);
            yc_buf_puts(&b, line);
            free(line);
        }
        uv_fs_req_cleanup(&lr);
        free(at);
        free(mine);
    }
    int k = 0;
    list_files(j->tmp, NULL, &b, &k, 0);
    j->files = b.len ? yc_buf_take(&b) : yc_strdup("");
    yc_buf_free(&b);
}

static void rmtree(const char *path, int depth) {   /* a staged folder (ours, under .ycode-tmp-) */
    uv_fs_t req;
    if (depth > 20 || uv_fs_scandir(NULL, &req, path, 0, NULL) < 0) { uv_fs_req_cleanup(&req); remove(path); return; }
    uv_dirent_t e;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
        char *p = yc_printf("%s/%s", path, e.name);
        uv_fs_t st;
        bool dir = uv_fs_lstat(NULL, &st, p, NULL) == 0 && (st.statbuf.st_mode & 0170000) == 0040000;
        uv_fs_req_cleanup(&st);
        if (dir) rmtree(p, depth + 1); else remove(p);
        free(p);
    }
    uv_fs_req_cleanup(&req);
    uv_fs_t r;
    uv_fs_rmdir(NULL, &r, path, NULL);
    uv_fs_req_cleanup(&r);
}

static void stage_after(void *u, bool ran) {
    skill_job *j = u;
    if (!ran || j->err) {
        if (j->tmp) rmtree(j->tmp, 0);   /* (small: what was cloned or copied before it failed) */
        yc_toast(j->err ? j->err : YC_T("core-skill-clone-failed"), 2);
        job_free(j);
        return;
    }
    yc_msg *m = yc_msg_new(EV_SKILL_STAGED);
    m->s1 = yc_strdup(j->tmp);
    m->s2 = yc_strdup(j->name);
    m->s3 = yc_strdup(j->md);
    m->s4 = yc_printf("%s/%s", j->dest, j->name);   /* where it goes */
    m->blob = j->files;
    m->nblob = strlen(j->files);
    j->files = NULL;
    m->i1 = j->project;
    yc_emit(m);   /* (to whoever asked: the task carries its requester) */
    job_free(j);
}

/* ---- install, remove ---- */
static void unlink_link(const char *at);

static void install_work(void *u) {
    skill_job *j = u;
    char *slash = strrchr(j->tmp, '/');
    if (!slash || strncmp(slash + 1, ".ycode-tmp-", 11)) { j->err = yc_strdup(YC_T("core-skill-bad-name")); return; }
    char *dest_dir = yc_strndup(j->tmp, (size_t)(slash - j->tmp));
    char *final = yc_printf("%s/%s", dest_dir, j->name);
    free(dest_dir);
    if (yc_file_exists(final)) { j->err = yc_t("core-skill-exists", final, NULL); free(final); return; }
    if (!yc_rename(j->tmp, final)) { j->err = yc_strdup(YC_T("core-skill-copy-failed")); free(final); return; }
    yyjson_mut_doc *md = record_read();
    yyjson_mut_val *root = yyjson_mut_doc_get_root(md), *rec = yyjson_mut_obj(md), *links = yyjson_mut_arr(md);
    yyjson_mut_obj_add_strcpy(md, rec, "path", final);
    yyjson_mut_obj_add_strcpy(md, rec, "source", j->source ? j->source : "");
    yc_buf said = { 0 };
    for (int i = 0; i < j->nclaude; i++) {   /* Claude reads only its own folder: a link there, a profile at a time */
        yc_mkdirs(j->claude_dirs[i]);
        char *at = yc_printf("%s/%s", j->claude_dirs[i], j->name);
        uv_fs_t lr;
        bool exists = uv_fs_lstat(NULL, &lr, at, NULL) == 0;
        bool is_link = exists && (lr.statbuf.st_mode & 0170000) == 0120000;
        uv_fs_req_cleanup(&lr);
        if (is_link && j->replace_links) { unlink_link(at); exists = is_link = false; }   /* the person chose to */
        if (!exists) {
            uv_fs_t sl;
            if (uv_fs_symlink(NULL, &sl, final, at, UV_FS_SYMLINK_JUNCTION | UV_FS_SYMLINK_DIR, NULL) == 0) yyjson_mut_arr_add_strcpy(md, links, at);
            uv_fs_req_cleanup(&sl);
        } else {   /* a folder that is not a link (a conflict), or a link elsewhere: left as it is, said */
            char *line = yc_t(is_link ? "core-skill-link-elsewhere" : "core-skill-conflict", at, NULL);
            yc_buf_puts(&said, line);
            yc_buf_puts(&said, "\n");
            free(line);
        }
        free(at);
    }
    yyjson_mut_obj_add_val(md, rec, "links", links);
    yyjson_mut_obj_remove_key(root, j->name);
    yyjson_mut_obj_add(root, yyjson_mut_strcpy(md, j->name), rec);
    if (!record_write(md) && !said.len) yc_buf_puts(&said, YC_T("core-skill-record-failed"));
    yyjson_mut_doc_free(md);
    if (said.len) j->err = yc_buf_take(&said);   /* (installed: these are notes) */
    yc_buf_free(&said);
    free(final);
}

static void unlink_link(const char *at) {   /* a link to a folder: Windows' remove() refuses one, libuv's unlink does not */
    uv_fs_t r;
    if (uv_fs_unlink(NULL, &r, at, NULL) < 0) { uv_fs_req_cleanup(&r); uv_fs_rmdir(NULL, &r, at, NULL); }
    uv_fs_req_cleanup(&r);
}

static void remove_work(void *u) {
    skill_job *j = u;
    yyjson_mut_doc *md = record_read();
    yyjson_mut_val *root = yyjson_mut_doc_get_root(md), *rec = yyjson_mut_obj_get(root, j->name);
    if (!rec) { j->err = yc_strdup(YC_T("core-skill-not-ours")); yyjson_mut_doc_free(md); return; }
    yyjson_mut_val *lk;
    size_t i, n;
    yyjson_mut_arr_foreach(yyjson_mut_obj_get(rec, "links"), i, n, lk) {   /* only the links it made, still links */
        const char *at = yyjson_mut_get_str(lk);
        uv_fs_t lr;
        if (at && uv_fs_lstat(NULL, &lr, at, NULL) == 0 && (lr.statbuf.st_mode & 0170000) == 0120000) unlink_link(at);
        uv_fs_req_cleanup(&lr);
    }
    const char *path = yyjson_mut_get_str(yyjson_mut_obj_get(rec, "path"));
    char err[256] = "";
    if (path && yc_file_exists(path) && yc_trash(path, err, sizeof err) != 0) j->err = yc_strdup(err[0] ? err : YC_T("core-skill-copy-failed"));
    yyjson_mut_obj_remove_key(root, j->name);
    record_write(md);
    yyjson_mut_doc_free(md);
}

static void done_after(void *u, bool ran) {
    skill_job *j = u;
    if (!ran) yc_toast(YC_T("core-skill-copy-failed"), 2);
    else if (j->err) yc_toast(j->err, 2);
    yc_res_invalidate_kind(RK_SKILLS);   /* (every folder's list: the window may be on a worktree's) */
    yc_skills_catalog_refresh();          /* J32, J33 */
    job_free(j);
}

/* ---- updates (J31: git pull, its diff confirmed first) ---- */
static char *installed_path(const char *name) {   /* where ycode put it (skills.json), NULL not ours */
    yyjson_mut_doc *md = record_read();
    const char *p = yyjson_mut_get_str(yyjson_mut_obj_get(yyjson_mut_obj_get(yyjson_mut_doc_get_root(md), name), "path"));
    char *r = p ? yc_strdup(p) : NULL;
    yyjson_mut_doc_free(md);
    return r;
}

static int git_in(const char *dir, char **argv, char **out, size_t cap) {
    char *env[] = { "GIT_TERMINAL_PROMPT=0", NULL };
    yc_run_limits was = yc_run_limit(SKILL_CLONE_SECONDS, NULL);
    int rc = yc_run(dir, argv, env, out, cap);
    yc_run_limit_restore(was);
    return rc;
}

static void update_check_work(void *u) {
    skill_job *j = u;
    j->tmp = installed_path(j->name);
    if (!j->tmp) { j->err = yc_strdup(YC_T("core-skill-not-ours")); return; }
    char *gd[] = { "git", "rev-parse", "--git-dir", NULL }, *o = NULL;
    if (git_in(j->tmp, gd, &o, 4096) != 0) { free(o); j->err = yc_strdup(YC_T("core-skill-not-git")); return; }
    free(o);
    char *fetch[] = { "git", "fetch", "--depth", "1", "--quiet", "origin", NULL };
    o = NULL;
    if (git_in(j->tmp, fetch, &o, 8192) != 0) { j->err = o && *o ? o : yc_strdup(YC_T("core-skill-clone-failed")); if (j->err != o) free(o); return; }
    free(o);
    char *heads[] = { "git", "rev-parse", "HEAD", "FETCH_HEAD", NULL };
    o = NULL;
    git_in(j->tmp, heads, &o, 4096);
    const char *nl = o ? strchr(o, '\n') : NULL;
    j->same = o && nl && !strncmp(o, nl + 1, (size_t)(nl - o));
    free(o);
    if (j->same) return;
    char *diff[] = { "git", "diff", "--no-color", "HEAD", "FETCH_HEAD", NULL };
    o = NULL;
    git_in(j->tmp, diff, &o, SKILL_DIFF_MAX + 1);
    if (o && strlen(o) > SKILL_DIFF_MAX) { o[SKILL_DIFF_MAX] = 0; char *c = yc_printf("%s\n%s", o, YC_T("core-skill-diff-cut")); free(o); o = c; }
    j->md = o ? o : yc_strdup("");
    char *names[] = { "git", "diff", "--name-only", "HEAD", "FETCH_HEAD", NULL };
    o = NULL;
    git_in(j->tmp, names, &o, 1u << 20);
    yc_buf b = { 0 };
    int k = 0;
    for (const char *p = o; p && *p && k < SKILL_LIST_MAX; k++) {   /* "path \t 1" a script (by its kind: its mode not known before it lands) */
        size_t n = strcspn(p, "\n");
        const char *dot = NULL;
        for (size_t i = 0; i < n; i++) if (p[i] == '.') dot = p + i; else if (p[i] == '/') dot = NULL;
        static const char *const SCRIPTS[] = { ".sh", ".bash", ".zsh", ".py", ".js", ".mjs", ".ts", ".rb", ".pl", ".ps1", ".bat", ".cmd", ".exe", NULL };
        bool script = false;
        for (int q = 0; dot && SCRIPTS[q] && !script; q++) script = (size_t)(p + n - dot) == strlen(SCRIPTS[q]) && !strncasecmp(dot, SCRIPTS[q], strlen(SCRIPTS[q]));
        char *line = yc_printf("%.*s\t%d\n", (int)n, p, script);
        yc_buf_puts(&b, line);
        free(line);
        p += n;
        if (*p) p++;
    }
    free(o);
    j->files = b.len ? yc_buf_take(&b) : yc_strdup("");
    yc_buf_free(&b);
}

static void update_check_after(void *u, bool ran) {
    skill_job *j = u;
    if (!ran || j->err) yc_toast(j->err ? j->err : YC_T("core-skill-clone-failed"), 2);
    else if (j->same) yc_toast(YC_T("core-skill-up-to-date"), 0);
    else {
        yc_msg *m = yc_msg_new(EV_SKILL_STAGED);
        m->s1 = yc_strdup(j->name);
        m->s2 = yc_strdup(j->name);
        m->s3 = j->md;
        j->md = NULL;
        m->s4 = yc_strdup(j->tmp);
        m->blob = j->files;
        m->nblob = strlen(j->files);
        j->files = NULL;
        m->i2 = 1;   /* an update: its diff in s3 */
        yc_emit(m);
    }
    job_free(j);
}

static void update_apply_work(void *u) {
    skill_job *j = u;
    j->tmp = installed_path(j->name);
    if (!j->tmp) { j->err = yc_strdup(YC_T("core-skill-not-ours")); return; }
    char *st[] = { "git", "status", "--porcelain", NULL }, *o = NULL;
    git_in(j->tmp, st, &o, 4096);
    bool dirty = o && *o;
    free(o);
    if (dirty) { j->err = yc_strdup(YC_T("core-skill-local-changes")); return; }   /* (its files edited by hand: not thrown away) */
    char *reset[] = { "git", "reset", "--hard", "--quiet", "FETCH_HEAD", NULL };
    o = NULL;
    if (git_in(j->tmp, reset, &o, 8192) != 0) j->err = o && *o ? o : yc_strdup(YC_T("core-skill-clone-failed"));
    if (j->err != o) free(o);
}

static void discard_work(void *u) { skill_job *j = u; if (j->tmp && strstr(j->tmp, "/.ycode-tmp-")) rmtree(j->tmp, 0); }

void yc_skill_command(int op, const char *s1, const char *role, int i2, int64_t root) {
    skill_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    const char *home = home_dir();
    if (op == YC_SKILL_STAGE && s1 && *s1) {
        const char *folder = i2 ? yc_root_path(root) : NULL;
        j->project = i2 != 0;
        bool role_ok = role && *role && strlen(role) < 40 && !strchr(role, '/') && !strstr(role, "..") && yc_role_exists(role);
        j->dest = role_ok && CORE.data_dir ? yc_printf("%s/roles/%s/skills", CORE.data_dir, role)   /* J33: that role's only */
                : folder ? yc_printf("%s/.agents/skills", folder) : home ? yc_printf("%s/.agents/skills", home) : NULL;
        j->source = yc_strdup(s1);
        if (!j->dest) { job_free(j); return; }
        if (!role_ok && !folder) claude_skill_dirs(j, home);   /* the shared folder: Claude's links looked at (asked about) */
        yc_sched(&(yc_task_opts){ .lane = is_url(s1) ? YC_LANE_NET : YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .seconds = SKILL_CLONE_SECONDS + 10 }, stage_work, stage_after, j);
        return;
    }
    if (op == YC_SKILL_INSTALL && s1 && strstr(s1, "/.ycode-tmp-")) {
        j->tmp = yc_strdup(s1);
        j->name = NULL;
        char *mdp = yc_printf("%s/SKILL.md", s1);   /* (its name again, as staged) */
        size_t n = 0;
        char *text = yc_read_file(mdp, YC_SKILLMD_READ, &n);
        free(mdp);
        yc_skill_meta m;
        if (text) yc_skillmd_parse(text, n, &m);
        free(text);
        const char *dflt = strrchr(s1, '/') + 1;
        j->name = yc_strdup(text && m.name[0] ? m.name : dflt);
        bool shared = home && !strncmp(s1, home, strlen(home)) && strstr(s1, "/.agents/skills/.ycode-tmp-");
        if (shared) claude_skill_dirs(j, home);   /* each Claude profile's skills folder: linked to it */
        j->replace_links = i2 == 1;
        yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = "skills.json" }, install_work, done_after, j);
        return;
    }
    if (op == YC_SKILL_DISCARD && s1) {
        j->tmp = yc_strdup(s1);
        yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP }, discard_work, done_after, j);
        return;
    }
    if ((op == YC_SKILL_UPDATE || op == YC_SKILL_UPDATE_APPLY) && s1 && *s1 && !strchr(s1, '/')) {
        j->name = yc_strdup(s1);
        if (op == YC_SKILL_UPDATE) yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .prio = YC_PRIO_VISIBLE, .seconds = SKILL_CLONE_SECONDS * 4 }, update_check_work, update_check_after, j);
        else yc_sched(&(yc_task_opts){ .lane = YC_LANE_NET, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .seconds = SKILL_CLONE_SECONDS }, update_apply_work, done_after, j);
        return;
    }
    if (op == YC_SKILL_REMOVE && s1 && *s1) {
        j->name = yc_strdup(s1);
        yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = "skills.json" }, remove_work, done_after, j);
        return;
    }
    job_free(j);
}

/* at start: what an install left half done (.ycode-tmp-* in the shared folder) */
static void sweep_work(void *u) {
    char *dir = u;
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF)
            if (!strncmp(e.name, ".ycode-tmp-", 11)) { char *p = yc_printf("%s/%s", dir, e.name); rmtree(p, 0); free(p); }
    }
    uv_fs_req_cleanup(&req);
}
static void sweep_after(void *u, bool ran) { (void)ran; free(u); }

void yc_skills_sweep(void) {
    const char *home = home_dir();
    if (!home) return;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND }, sweep_work, sweep_after, yc_printf("%s/.agents/skills", home));
}
