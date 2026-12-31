/* RK_SKILLS (batch 8 step 4, J30): the skills on disk and who sees them. The folders and their readers come from the
 * loop (yc_skills_dirs: the agent catalog is the loop's), the scan runs on the IO lane: each folder's sub-folders with
 * a SKILL.md (its first 8 KB parsed), each one a link or not (and where to). A skill seen in several folders is one
 * row, its readers joined. At most YC_SKILLS_MAX rows ("more" counts the rest). JSON:
 *   {"skills": [{"name", "description", "path", "dirs": [..], "agents": [..], "link", "target", "no_model", "reported",
 *   "source"}], "more": N}
 * What a running agent reported itself (J30: Codex's skills/list, Claude's commands that are not built in) is merged in:
 * a row it names gets "reported" (who); one only it knows is a row of its own when its driver says it is a skill
 * (Codex's always; Claude's from a plugin or claude.ai, not "(user)" / "(project)": those are folders scanned here, or
 * a command), its "source" said. Kept in memory per agent (REPORTED_AGENTS, REPORTED_BYTES each). */
#include "core/core_internal.h"
#include "core/agent/skills.h"
#include "core/res.h"
#include "core/parts.h"
#include "base/util.h"
#include "os/env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include <yyjson.h>

#define DIRS_MAX 32
#define REPORTED_AGENTS 16      /* agents whose last report is kept; past it the oldest goes */
#define REPORTED_BYTES 65536    /* one agent's report; past it its last lines are left out */
#define REPORTED_LINES 256      /* lines of reports read into the table (with the folders' lines: their order) */

static struct { char agent[64]; char *lines; uint64_t at; } REP[REPORTED_AGENTS];
static uint64_t rep_tick;

/* a field of a report line: no tab, newline or \x1f; at most cap bytes, not in the middle of a character */
static void rep_field(yb_buf *b, const char *s, size_t cap) {
    size_t n = s ? strlen(s) : 0;
    if (n > cap) { n = cap; while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--; }
    for (size_t i = 0; i < n; i++) { char c = s[i]; yb_buf_append(b, c == '\t' || c == '\n' || c == '\r' || c == '\x1f' ? " " : &s[i], 1); }
}

void yc_skill_report_add(yb_buf *b, const char *name, const char *desc, const char *path, const char *source, bool own_row) {
    if (!name || !*name || b->len > REPORTED_BYTES) return;
    rep_field(b, name, 95); yb_buf_puts(b, "\x1f");
    rep_field(b, desc, 300); yb_buf_puts(b, "\x1f");
    rep_field(b, path, 1000); yb_buf_puts(b, "\x1f");
    rep_field(b, source, 60); yb_buf_puts(b, "\x1f");
    yb_buf_puts(b, own_row ? "1\n" : "0\n");
}

void yc_skills_reported(const char *agent, char *lines) {
    if (!agent || !*agent || strlen(agent) >= sizeof REP[0].agent) { free(lines); return; }
    int at = -1, oldest = 0;
    for (int i = 0; i < REPORTED_AGENTS; i++) {
        if (!strcmp(REP[i].agent, agent)) { at = i; break; }
        if (REP[i].at < REP[oldest].at) oldest = i;
    }
    if (at < 0) at = oldest;
    if (REP[at].lines && lines && !strcmp(REP[at].lines, lines) && !strcmp(REP[at].agent, agent)) { free(lines); REP[at].at = ++rep_tick; return; }   /* the same again */
    free(REP[at].lines);
    yb_snprintf(REP[at].agent, sizeof REP[at].agent, "%s", agent);
    REP[at].lines = lines;
    REP[at].at = ++rep_tick;
    yc_res_invalidate_kind(RK_SKILLS);
}
#define SKILLS_WATCH_MS 300   /* a change's events gathered this long, then the list read again */

/* the step-4 watch: while RK_SKILLS has a subscriber (res.c's WATCH_SKILLS, counted), each skill folder that exists is
 * watched (uv_fs_event: a skill added or removed is its folder changing); the folders as they were at the first */
static uv_fs_event_t *watchers[DIRS_MAX];   /* each its own block, freed when closed (a new watch never reuses one closing) */
static int nwatchers, watch_refs;
static uv_timer_t settle;
static bool settle_on;

static void settled(uv_timer_t *t) { (void)t; yc_res_invalidate_kind(RK_SKILLS); }
static void changed(uv_fs_event_t *h, const char *name, int events, int status) {
    (void)h; (void)name; (void)events; (void)status;
    if (!settle_on) { uv_timer_init(&CORE.loop, &settle); uv_unref((uv_handle_t *)&settle); settle_on = true; }
    uv_timer_start(&settle, settled, SKILLS_WATCH_MS, 0);
}

static void watcher_closed(uv_handle_t *h) { free(h); }

void yc_skills_watch(bool on) {
    if (on ? watch_refs++ > 0 : --watch_refs > 0) return;
    if (watch_refs < 0) watch_refs = 0;
    if (!on) {
        for (int i = 0; i < nwatchers; i++) uv_close((uv_handle_t *)watchers[i], watcher_closed);
        nwatchers = 0;
        return;
    }
    char *dirs = yc_skills_dirs(NULL);
    for (const char *p = dirs; p && *p && nwatchers < DIRS_MAX;) {
        size_t n = strcspn(p, "\t\n");
        char *dir = yb_strndup(p, n);
        if (yb_fs_exists(dir)) {
            uv_fs_event_t *w = malloc(sizeof *w);
            if (!w) abort();
            uv_fs_event_init(&CORE.loop, w);
            if (uv_fs_event_start(w, changed, dir, 0) == 0) { uv_unref((uv_handle_t *)w); watchers[nwatchers++] = w; }
            else uv_close((uv_handle_t *)w, watcher_closed);
        }
        free(dir);
        p = strchr(p, '\n');
        if (p) p++;
    }
    free(dirs);
}

/* "folder \t reader \t kind" lines (kind: shared, agent, project), on the loop */
char *yc_skills_dirs(const char *root) {
    yb_buf b = { 0 };
    const char *home = yb_home_dir();
    char *line;
    if (home) {   /* the shared folder: Codex, OpenCode read it themselves (J30) */
        line = yb_printf("%s/.agents/skills\tcodex-cli,opencode\tshared\n", home);
        yb_buf_puts(&b, line); free(line);
        line = yb_printf("%s/.config/opencode/skills\topencode\tagent\n", home);
        yb_buf_puts(&b, line); free(line);
    }
    for (int i = 0; ; i++) {   /* each Claude or Codex profile's own folder */
        const yc_agent *a = yc_agent_nth(i);
        if (!a) break;
        if (a->disabled || (a->driver != &YA_DRIVER_CLAUDE && a->driver != &YA_DRIVER_CODEX)) continue;
        bool claude = a->driver == &YA_DRIVER_CLAUDE;
        char *dir = a->home ? yb_strdup(a->home) : home ? yb_printf("%s/%s", home, claude ? ".claude" : ".codex") : NULL;
        if (!dir) continue;
        line = yb_printf("%s/skills\t%s\tagent\n", dir, a->id);
        yb_buf_puts(&b, line); free(line);
        free(dir);
    }
    if (root && *root) {
        line = yb_printf("%s/.agents/skills\tcodex-cli,opencode\tproject\n%s/.claude/skills\tclaude-code\tproject\n", root, root);
        yb_buf_puts(&b, line); free(line);
    }
    int nrep_lines = 0;
    for (int i = 0; i < REPORTED_AGENTS; i++) {   /* what running agents reported (the loop's), a line each */
        for (const char *p = REP[i].lines; p && *p && nrep_lines < REPORTED_LINES; nrep_lines++) {
            const char *e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            line = yb_printf("#rep\t%s\t%.*s\n", REP[i].agent, (int)n, p);
            yb_buf_puts(&b, line); free(line);
            p = e ? e + 1 : p + n;
        }
    }
    char *offs = yc_skills_off_joined();   /* J32: the names turned off (the loop's) */
    if (*offs) { line = yb_printf("#off\t%s\t-\n", offs); yb_buf_puts(&b, line); free(line); }
    free(offs);
    if (CORE.data_dir) {   /* ycode's record of what it installed: read by the worker (no file on the loop) */
        line = yb_printf("#record\t%s/skills.json\t-\n", CORE.data_dir);
        yb_buf_puts(&b, line); free(line);
    }
    char *s = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    return s;
}

typedef struct { char name[96], desc[600], path[1024], target[1024]; char dirs[512], agents[256], reported[256], source[64]; bool link, no_model, ours; } row;

static void join(char *list, size_t cap, const char *add) {   /* "a,b" + "b,c" -> "a,b,c" */
    char copy[256];
    yb_snprintf(copy, sizeof copy, "%s", add);
    for (char *rest = copy, *tok; (tok = yc_next_part(&rest, ',')); ) {
        bool have = false;
        size_t tl = strlen(tok);
        for (const char *p = list; (p = strstr(p, tok)); p += tl) if ((p == list || p[-1] == ',') && (p[tl] == ',' || !p[tl])) { have = true; break; }
        if (!have) { size_t n = strlen(list); yb_snprintf(list + n, cap - n, "%s%s", n ? "," : "", tok); }
    }
}

char *yc_res_skills(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)err;
    row *rows = calloc(YC_SKILLS_MAX, sizeof *rows);
    if (!rows) abort();
    int nrows = 0, more = 0, ndirs = 0, ninstalled = 0;
    char installed_names[64][96];
    char offs[6000] = "";   /* J32: "\x1fa\x1fb\x1f" */
    for (const char *ln = extra; ln && *ln && ndirs < DIRS_MAX + REPORTED_LINES + 4; ndirs++) {
        const char *end = strchr(ln, '\n');
        size_t len = end ? (size_t)(end - ln) : strlen(ln);
        char lineb[6000];   /* (the #off line: names joined) */
        yb_snprintf(lineb, sizeof lineb, "%.*s", (int)len, ln);
        ln = end ? end + 1 : ln + len;
        char *t1 = strchr(lineb, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t1 || !t2) continue;
        *t1 = *t2 = 0;
        const char *dir = lineb, *readers = t1 + 1, *kind = t2 + 1;
        if (!strcmp(dir, "#off")) { yb_snprintf(offs, sizeof offs, "\x1f%s\x1f", readers); continue; }
        if (!strcmp(dir, "#rep")) {   /* an agent's own report: name, description, path, source, its own row or not */
            char *f[5] = { t2 + 1, NULL, NULL, NULL, NULL };   /* (the line buffer: cut in place) */
            for (int k = 1; k < 5; k++) { f[k] = f[k - 1] ? strchr(f[k - 1], '\x1f') : NULL; if (f[k]) *f[k]++ = 0; }
            if (!f[4] || !*f[0]) continue;
            int at = -1;
            for (int i = 0; i < nrows && at < 0; i++) if (!strcmp(rows[i].name, f[0])) at = i;
            if (at < 0 && f[4][0] == '1') {
                if (nrows == YC_SKILLS_MAX) { more++; continue; }
                at = nrows++;
                yb_snprintf(rows[at].name, sizeof rows[at].name, "%s", f[0]);
                yb_snprintf(rows[at].desc, sizeof rows[at].desc, "%s", f[1]);
                yb_snprintf(rows[at].path, sizeof rows[at].path, "%s", f[2]);
                yb_snprintf(rows[at].source, sizeof rows[at].source, "%s", f[3]);
            }
            if (at < 0) continue;   /* (a command of the user's or the project's: not a skill here) */
            join(rows[at].reported, sizeof rows[at].reported, readers);
            join(rows[at].agents, sizeof rows[at].agents, readers);
            continue;
        }
        if (!strcmp(dir, "#record")) {   /* the names in skills.json: their rows can be removed */
            size_t rn = 0;
            char *rec = yb_fs_read(readers, 1 << 20, &rn);
            yyjson_doc *rd = rec ? yyjson_read(rec, rn, 0) : NULL;
            yyjson_val *k, *v;
            size_t ri, rmax;
            if (yyjson_is_obj(yyjson_doc_get_root(rd))) yyjson_obj_foreach(yyjson_doc_get_root(rd), ri, rmax, k, v) if (ninstalled < 64) yb_snprintf(installed_names[ninstalled++], 96, "%s", yyjson_get_str(k));
            yyjson_doc_free(rd);
            free(rec);
            continue;
        }
        uv_fs_t req;
        if (uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); continue; }
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
            if (e.name[0] == '.') continue;   /* (.system, ycode's own temporary ones) */
            char *path = yb_printf("%s/%s", dir, e.name), *md = yb_printf("%s/SKILL.md", path);
            size_t ml = 0;
            char *text = yb_fs_read(md, YC_SKILLMD_READ, &ml);
            if (text) {
                yc_skill_meta m;
                yc_skillmd_parse(text, ml, &m);
                const char *name = m.name[0] ? m.name : e.name;
                int at = -1;
                for (int i = 0; i < nrows && at < 0; i++) if (!strcmp(rows[i].name, name)) at = i;
                if (at < 0 && nrows == YC_SKILLS_MAX) more++;
                else {
                    if (at < 0) {
                        at = nrows++;
                        yb_snprintf(rows[at].name, sizeof rows[at].name, "%s", name);
                        yb_snprintf(rows[at].desc, sizeof rows[at].desc, "%s", m.description);
                        yb_snprintf(rows[at].path, sizeof rows[at].path, "%s", path);
                        rows[at].no_model = m.no_model;
                    }
                    uv_fs_t lr;   /* a link (Claude's into the shared folder): where to */
                    if (uv_fs_readlink(NULL, &lr, path, NULL) == 0 && lr.ptr) {
                        rows[at].link = true;
                        yb_snprintf(rows[at].target, sizeof rows[at].target, "%s", (const char *)lr.ptr);
                    }
                    uv_fs_req_cleanup(&lr);
                    char dk[1100];
                    yb_snprintf(dk, sizeof dk, "%s", kind);
                    join(rows[at].dirs, sizeof rows[at].dirs, dk);
                    join(rows[at].agents, sizeof rows[at].agents, readers);
                }
                free(text);
            }
            free(md);
            free(path);
        }
        uv_fs_req_cleanup(&req);
    }
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_val(d, o, "skills", arr);
    for (int i = 0; i < nrows; i++) {
        yyjson_mut_val *x = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_strcpy(d, x, "name", rows[i].name);
        yyjson_mut_obj_add_strcpy(d, x, "description", rows[i].desc);
        yyjson_mut_obj_add_strcpy(d, x, "path", rows[i].path);
        yyjson_mut_obj_add_strcpy(d, x, "dirs", rows[i].dirs);
        yyjson_mut_obj_add_strcpy(d, x, "agents", rows[i].agents);
        yyjson_mut_obj_add_bool(d, x, "link", rows[i].link);
        if (rows[i].link) yyjson_mut_obj_add_strcpy(d, x, "target", rows[i].target);
        if (rows[i].no_model) yyjson_mut_obj_add_bool(d, x, "no_model", true);
        if (rows[i].reported[0]) yyjson_mut_obj_add_strcpy(d, x, "reported", rows[i].reported);
        if (rows[i].source[0]) yyjson_mut_obj_add_strcpy(d, x, "source", rows[i].source);
        for (int k = 0; k < ninstalled; k++) if (!strcmp(installed_names[k], rows[i].name)) yyjson_mut_obj_add_bool(d, x, "ours", true);
        char key[100];
        yb_snprintf(key, sizeof key, "\x1f%s\x1f", rows[i].name);
        if (offs[0] && strstr(offs, key)) yyjson_mut_obj_add_bool(d, x, "off", true);
    }
    yyjson_mut_obj_add_int(d, o, "more", more);
    char *s = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    free(rows);
    return s ? s : yb_strdup("{}");
}
