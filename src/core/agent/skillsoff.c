/* Skills turned off and a role's own (batch 8 step 4, docs/design/roles/skills.md J32, J33). ycode keeps the names
 * turned off in <data dir>/skills-off.json ({"off": [names]}: read at start, written on the IO lane) and, from a scan
 * on the IO lane (at start, after an install or a removal), the catalog: each skill's name and folder in the folders
 * the agents read, and the roles that have <data dir>/roles/<id>/skills (for Claude a plugin folder is made there:
 * .claude-plugin/plugin.json and skills, a link to ../skills). A session gets, without any CLI file written:
 *   Claude: --settings {"skillOverrides": {name: "off"}}, and --plugin-dir for its role's own skills;
 *   Codex:  thread/start's config.skills.config [{path, enabled: false}], and skills/extraRoots/set for its role's.
 * Checked with Claude Code 2.1.319 and codex 0.172.0 (2026-12-01). Off: the names turned off, and under a role with
 * a whitelist every other skill in the catalog (its own skills are always on). */
#include "core/core_internal.h"
#include "core/agent/skills.h"
#include "core/res.h"
#include "core/sched.h"
#include "base/util.h"
#include "os/env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <uv.h>
#include <yyjson.h>

#define SKILLS_OFF_MAX 256            /* names turned off; past it a new one is refused (said) */
#define CATALOG_MAX 1024       /* (name, folder) pairs kept; past it the rest are not turned off for a role */
#define ROLE_DIRS_MAX 64       /* roles with skills of their own */
#define DIRS_CAP 32            /* folders scanned (yc_skills_dirs' lines) */

typedef struct { char name[96]; char *dir; } entry;

static char *off[SKILLS_OFF_MAX];
static int noff;
static entry *cat;
static int ncat;
static char role_dirs[ROLE_DIRS_MAX][40];
static char *role_list[ROLE_DIRS_MAX];   /* ACP (J33): "- name: description (read <SKILL.md>)" lines, ROLE_LIST_MAX each */
static int nrole_dirs;
#define ROLE_LIST_MAX 32
static bool scanning, again;

bool yc_skill_is_off(const char *name) {
    for (int i = 0; name && i < noff; i++) if (!strcmp(off[i], name)) return true;
    return false;
}

void yc_skills_off_load(void) {
    char *path = yc_printf("%s/skills-off.json", CORE.data_dir);
    size_t n = 0;
    char *json = yc_read_file(path, 1 << 18, &n);   /* (at start, before the loop runs) */
    free(path);
    yyjson_doc *d = json ? yyjson_read(json, n, 0) : NULL;
    yyjson_val *v;
    size_t i, max;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "off"), i, max, v)
        if (yyjson_is_str(v) && yyjson_get_len(v) && yyjson_get_len(v) < 96 && noff < SKILLS_OFF_MAX && !yc_skill_is_off(yyjson_get_str(v))) off[noff++] = yc_strdup(yyjson_get_str(v));
    yyjson_doc_free(d);
    free(json);
}

/* the names turned off, joined by \x1f (RK_SKILLS's extra) */
char *yc_skills_off_joined(void) {
    yc_buf b = { 0 };
    for (int i = 0; i < noff; i++) { if (i) yc_buf_puts(&b, "\x1f"); yc_buf_puts(&b, off[i]); }
    char *s = b.len ? yc_buf_take(&b) : yc_strdup("");
    yc_buf_free(&b);
    return s;
}

/* ---- the file ---- */
typedef struct { char *path, *text; size_t n; bool ok; } save_job;

static void save_work(void *u) {
    save_job *j = u;
    char *tmp = yc_printf("%s.tmp", j->path);
    FILE *f = fopen(tmp, "wb");
    j->ok = f && fwrite(j->text, 1, j->n, f) == j->n;
    if (f) j->ok = fclose(f) == 0 && j->ok;
    if (!j->ok || !yc_rename(tmp, j->path)) { j->ok = false; remove(tmp); }
    free(tmp);
}

static void save_after(void *u, bool ran) {
    save_job *j = u;
    if (!ran || !j->ok) yc_toast(YC_T("core-skill-record-failed"), 2);
    free(j->path); free(j->text); free(j);
}

static void save(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *a = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    for (int i = 0; i < noff; i++) yyjson_mut_arr_add_strcpy(d, a, off[i]);
    yyjson_mut_obj_add_val(d, o, "off", a);
    save_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->text = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, &j->n);
    yyjson_mut_doc_free(d);
    j->path = yc_printf("%s/skills-off.json", CORE.data_dir);
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = "skills-off.json" }, save_work, save_after, j);
}

/* CMD_SKILL YC_SKILL_ENABLE: s1 a skill's name, on or off (for every session from now on) */
void yc_skill_enable(const char *name, bool on) {
    if (!name || !*name || strlen(name) >= 96) return;
    if (on) {
        for (int i = 0; i < noff; i++)
            if (!strcmp(off[i], name)) { free(off[i]); off[i] = off[--noff]; off[noff] = NULL; break; }
    } else if (!yc_skill_is_off(name)) {
        if (noff == SKILLS_OFF_MAX) { yc_toast(YC_T("core-skill-off-full"), 2); return; }
        off[noff++] = yc_strdup(name);
    } else return;
    save();
    yc_res_invalidate_kind(RK_SKILLS);
}

/* ---- the catalog (a scan on the IO lane) ---- */
typedef struct {
    char **dirs; int ndirs;          /* the folders to scan (the loop's: the agents' homes) */
    char *roles_dir;                 /* <data dir>/roles */
    entry *got; int ngot;
    char roles[ROLE_DIRS_MAX][40]; int nroles;
    char *lists[ROLE_DIRS_MAX];
} scan_job;

static char *list_of(const char *skills_dir) {   /* a role's skills, for an agent that reads them itself (ACP) */
    yc_buf b = { 0 };
    uv_fs_t req;
    int k = 0;
    if (uv_fs_scandir(NULL, &req, skills_dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF && k < ROLE_LIST_MAX) {
            if (e.name[0] == '.') continue;
            char *md = yc_printf("%s/%s/SKILL.md", skills_dir, e.name);
            size_t ml = 0;
            char *text = yc_read_file(md, YC_SKILLMD_READ, &ml);
            if (text) {
                yc_skill_meta m;
                yc_skillmd_parse(text, ml, &m);
                char *line = yc_printf("- %s: %s (read %s)\n", m.name[0] ? m.name : e.name, m.description, md);
                yc_buf_puts(&b, line);
                free(line);
                free(text);
                k++;
            }
            free(md);
        }
    }
    uv_fs_req_cleanup(&req);
    char *s = b.len ? yc_buf_take(&b) : NULL;
    yc_buf_free(&b);
    return s;
}

static void scan_dir(scan_job *j, const char *dir) {
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t e;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF && j->ngot < CATALOG_MAX) {
        if (e.name[0] == '.') continue;
        char *path = yc_printf("%s/%s", dir, e.name), *md = yc_printf("%s/SKILL.md", path);
        size_t ml = 0;
        char *text = yc_read_file(md, YC_SKILLMD_READ, &ml);
        if (text) {
            yc_skill_meta m;
            yc_skillmd_parse(text, ml, &m);
            yc_snprintf(j->got[j->ngot].name, sizeof j->got[0].name, "%s", m.name[0] ? m.name : e.name);
            j->got[j->ngot++].dir = path;
            path = NULL;
            free(text);
        }
        free(md);
        free(path);
    }
    uv_fs_req_cleanup(&req);
}

static void make_plugin(const char *role_dir) {   /* Claude's plugin folder over the role's skills (J33) */
    char *meta = yc_printf("%s/plugin/.claude-plugin", role_dir), *pj = yc_printf("%s/plugin.json", meta), *ln = yc_printf("%s/plugin/skills", role_dir);
    yc_mkdirs(meta);
    if (!yc_file_exists(pj)) {
        FILE *f = fopen(pj, "wb");
        if (f) { fputs("{\"name\": \"ycode-role\", \"version\": \"1.0.0\", \"description\": \"The skills of a ycode role\"}\n", f); fclose(f); }
    }
    uv_fs_t lr;
    bool there = uv_fs_lstat(NULL, &lr, ln, NULL) == 0;
    uv_fs_req_cleanup(&lr);
    if (!there) {
        char *target = yc_printf("%s/skills", role_dir);
        uv_fs_t sl;
        uv_fs_symlink(NULL, &sl, target, ln, UV_FS_SYMLINK_JUNCTION | UV_FS_SYMLINK_DIR, NULL);
        uv_fs_req_cleanup(&sl);
        free(target);
    }
    free(meta); free(pj); free(ln);
}

static void scan_work(void *u) {
    scan_job *j = u;
    j->got = calloc(CATALOG_MAX, sizeof *j->got);
    if (!j->got) abort();
    for (int i = 0; i < j->ndirs; i++) scan_dir(j, j->dirs[i]);
    uv_fs_t req;
    if (j->roles_dir && uv_fs_scandir(NULL, &req, j->roles_dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF && j->nroles < ROLE_DIRS_MAX) {
            if (e.name[0] == '.' || strlen(e.name) >= sizeof j->roles[0]) continue;
            char *rd = yc_printf("%s/%s", j->roles_dir, e.name), *sd = yc_printf("%s/skills", rd);
            uv_fs_t sr;
            bool has = uv_fs_scandir(NULL, &sr, sd, 0, NULL) > 0;
            uv_fs_req_cleanup(&sr);
            if (has) { make_plugin(rd); j->lists[j->nroles] = list_of(sd); yc_snprintf(j->roles[j->nroles++], sizeof j->roles[0], "%s", e.name); }
            free(rd); free(sd);
        }
    }
    uv_fs_req_cleanup(&req);
}

static void scan_after(void *u, bool ran) {
    scan_job *j = u;
    if (ran) {   /* the catalog as scanned now */
        for (int i = 0; i < ncat; i++) free(cat[i].dir);
        free(cat);
        cat = j->got; ncat = j->ngot; j->got = NULL;
        memcpy(role_dirs, j->roles, sizeof role_dirs);
        for (int i = 0; i < nrole_dirs; i++) { free(role_list[i]); role_list[i] = NULL; }
        nrole_dirs = j->nroles;
        for (int i = 0; i < nrole_dirs; i++) { role_list[i] = j->lists[i]; j->lists[i] = NULL; }
    }
    for (int i = 0; i < j->nroles; i++) free(j->lists[i]);
    if (j->got) { for (int i = 0; i < j->ngot; i++) free(j->got[i].dir); free(j->got); }
    for (int i = 0; i < j->ndirs; i++) free(j->dirs[i]);
    free(j->dirs); free(j->roles_dir); free(j);
    scanning = false;
    if (again) { again = false; yc_skills_catalog_refresh(); }
}

void yc_skills_catalog_refresh(void) {
    if (scanning) { again = true; return; }   /* (one at a time; a change meanwhile: once more after) */
    scan_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    char *lines = yc_skills_dirs(NULL);   /* the folders the agents read (the shared one, each profile's) */
    j->dirs = calloc(DIRS_CAP, sizeof *j->dirs);
    if (!j->dirs) abort();
    for (const char *p = lines; *p && j->ndirs < DIRS_CAP;) {
        size_t n = strcspn(p, "\n");
        const char *tab = memchr(p, '\t', n);
        if (tab && *p != '#') j->dirs[j->ndirs++] = yc_strndup(p, (size_t)(tab - p));
        p += n;
        if (*p) p++;
    }
    free(lines);
    j->roles_dir = CORE.data_dir ? yc_printf("%s/roles", CORE.data_dir) : NULL;
    scanning = true;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND }, scan_work, scan_after, j);
}

/* ---- to a session ---- */
static bool is_off_for(const yc_thread *t, const char *name) {
    return yc_skill_is_off(name) || (yc_role_skills_listed(t) && !yc_role_skill_allowed(t, name));
}

static const char *role_with_dir(const yc_thread *t) {
    const char *id = yc_role_id_of(t);
    for (int i = 0; id && i < nrole_dirs; i++) if (!strcmp(role_dirs[i], id)) return id;
    return NULL;
}

/* Claude: --settings' JSON (skillOverrides), NULL nothing off */
char *yc_skills_claude_settings(const yc_thread *t) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *ov = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    int k = 0;
    for (int i = 0; i < noff; i++, k++) yyjson_mut_obj_add_str(d, ov, off[i], "off");
    if (yc_role_skills_listed(t))
        for (int i = 0; i < ncat; i++)
            if (!yc_role_skill_allowed(t, cat[i].name) && !yc_skill_is_off(cat[i].name) && !yyjson_mut_obj_get(ov, cat[i].name)) { yyjson_mut_obj_add_strcpy(d, ov, cat[i].name, "off"); k++; }
    yyjson_mut_obj_add_val(d, o, "skillOverrides", ov);
    char *s = k ? yyjson_mut_write(d, 0, NULL) : NULL;
    yyjson_mut_doc_free(d);
    return s;
}

/* Claude: --plugin-dir for the role's own skills, NULL none */
char *yc_skills_claude_plugin(const yc_thread *t) {
    const char *id = role_with_dir(t);
    return id && CORE.data_dir ? yc_printf("%s/roles/%s/plugin", CORE.data_dir, id) : NULL;
}

/* Codex: config.skills.config, those off by their SKILL.md (cfg: the thread's config object); a role's own folder:
 * *extra_root (NULL none), for skills/extraRoots/set */
bool yc_skills_codex(const yc_thread *t, void *doc, void *cfg, char **extra_root) {
    yyjson_mut_doc *d = doc;
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    int k = 0;
    for (int i = 0; i < ncat && k < CATALOG_MAX; i++) {
        if (!is_off_for(t, cat[i].name)) continue;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        char *p = yc_printf("%s/SKILL.md", cat[i].dir);
        yyjson_mut_obj_add_strcpy(d, o, "path", p);
        free(p);
        yyjson_mut_obj_add_bool(d, o, "enabled", false);
        k++;
    }
    if (k) {
        yyjson_mut_val *sk = yyjson_mut_obj(d);
        yyjson_mut_obj_add_val(d, sk, "config", arr);
        yyjson_mut_obj_add_val(d, (yyjson_mut_val *)cfg, "skills", sk);
    }
    const char *id = role_with_dir(t);
    *extra_root = id && CORE.data_dir ? yc_printf("%s/roles/%s/skills", CORE.data_dir, id) : NULL;
    return k > 0;
}

int yc_skills_catalog_size(void) { return ncat; }   /* (self test, metrics) */

/* ACP (J33): the role's own skills, for its first message (NULL none): it reads them with its own tools */
const char *yc_skills_role_list(const yc_thread *t) {
    const char *id = yc_role_id_of(t);
    for (int i = 0; id && i < nrole_dirs; i++) if (!strcmp(role_dirs[i], id)) return role_list[i];
    return NULL;
}
