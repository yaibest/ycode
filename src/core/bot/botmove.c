/* A bot moved to another computer (docs/design/bot/reach.md BR6). The window has both cores: it asks the one the bot lives on for it
 * (CMD_BOT_PACK OUT), gives what came to the other (IN), and pauses the first once the second has made it; neither core knows of the
 * other. Out: its record on the loop, its files read on the pool under the bot's key (after what its memory and skills still
 * write). In: read on the pool, made as a new bot is (bot.c), its files among the first commit's; then its automations, all off, and
 * its skills, through botskill.c's look as its owner's own doing. Nothing of it is trusted for being a core's: paths, sizes and counts
 * by botpack.c, each automation by yc_auto_put, the record by roles.h's reader. */
#include "core/core_internal.h"
#include "core/agent/roles.h"
#include "core/agent/skills.h"
#include "core/bot/botpack.h"
#include "core/lanes.h"
#include "core/res.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include <yyjson.h>

static void answer(int what, int64_t bot, int seq, char *s1, char *s2, int n, int left, char *blob, size_t nblob) {   /* the strings and the blob taken over */
    yc_msg *m = yc_msg_new(EV_BOT_PACK);
    m->i1 = what;
    m->ver = (uint64_t)bot;
    m->seq = seq;
    m->s1 = s1;
    m->s2 = s2;
    m->i2 = n;
    m->i3 = left;
    m->blob = blob;
    m->nblob = nblob;
    yc_emit(m);
}

void yc_botmove_failed(int seq, const char *why) { answer(YC_BOTPACK_FAILED, 0, seq, yb_strdup(why), NULL, 0, 0, NULL, 0); }

/* ---- out ---- */
typedef struct { int64_t bot; int seq; char *folder; yc_botpack p; char *out; size_t n; int why, left; bool unread; } out_job;

static void notes_of(const char *dir, const char *rel, yc_botpack *p, size_t *bytes, int *left, int depth) {   /* memory/, dot files and links left where they are */
    uv_fs_t req;
    uv_dirent_t e;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0)
        while (*bytes <= YC_PACK_MAX && p->nnotes <= YC_PACK_FILES && uv_fs_scandir_next(&req, &e) != UV_EOF) {
            if (e.name[0] == '.') continue;
            char *path = yb_printf("%s/%s", dir, e.name), *r = rel ? yb_printf("%s/%s", rel, e.name) : yb_strdup(e.name);
            yb_fs_kind k = yb_fs_kind_of(path, false);
            size_t n = 0;
            int err = 0;
            char *text = k == YB_FS_FILE && yc_pack_path_ok(r) ? yb_fs_read_err(path, YC_PACK_MAX, &n, &err) : NULL;
            if (text) { yc_pack_add(&p->notes, &p->nnotes, r, text, n, false); *bytes += n; }
            else if (k == YB_FS_DIR && depth < YC_PACK_DEPTH) notes_of(path, r, p, bytes, left, depth + 1);
            else if (err == UV_EFBIG) *bytes = (size_t)YC_PACK_MAX + 1;
            else ++*left;
            free(text); free(path); free(r);
        }
    uv_fs_req_cleanup(&req);
}

static void out_work(void *u) {
    out_job *j = u;
    char *path = yb_printf("%s/MEMORY.md", j->folder), *notes = yb_printf("%s/memory", j->folder);
    int err = 0;
    j->p.memory = yb_fs_read_err(path, YC_PACK_MEMORY, &j->p.nmemory, &err);
    j->unread = !j->p.memory && err != UV_ENOENT && err != UV_EFBIG;   /* (moved without its memory: not that) */
    size_t bytes = err == UV_EFBIG ? (size_t)YC_PACK_MAX + 1 : j->p.nmemory;
    if (!j->unread) notes_of(notes, NULL, &j->p, &bytes, &j->left, 0);
    j->why = YC_PACKW_BIG;
    if (!j->unread && bytes <= YC_PACK_MAX) {
        j->left += yc_botskill_pack(j->bot, &j->p);
        j->out = yc_botpack_write(&j->p, &j->n, &j->why);
    }
    free(path); free(notes);
}

static void out_after(void *u, bool ran) {
    out_job *j = u;
    if (ran && j->out) { answer(YC_BOTPACK_OUT, j->bot, j->seq, NULL, NULL, 0, j->left, j->out, j->n); j->out = NULL; }
    else yc_botmove_failed(j->seq, ran && !j->unread && j->why == YC_PACKW_BIG ? YC_T("core-bot-move-big") : YC_T("core-bot-move-unread"));
    yc_botpack_free(&j->p);
    free(j->folder); free(j->out);
    free(j);
}

/* ---- in ---- */
typedef struct { char *blob; size_t n; int seq, why; yc_botpack *p; char *agents, *agent; } in_job;

/* the agent it is to run on here: its own when that is installed, the one its own is an account of, the first that is; its own again when none is (malloc'd, NULL: it names none) */
static char *agent_here(const char *agents, const yc_botpack *p) {
    yyjson_doc *def = p->def ? yyjson_read(p->def, strlen(p->def), 0) : NULL;
    const char *own = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(def), "agent")), *best = NULL;
    size_t n = 0, i, cnt;
    char *list = yc_res_agents(NULL, (yc_rkey){ .kind = RK_AGENTS }, agents, &n, NULL);
    yyjson_doc *d = list ? yyjson_read(list, n, 0) : NULL;
    yyjson_val *a;
    int rank = 9;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, cnt, a) {
        const char *id = yyjson_get_str(yyjson_obj_get(a, "id"));
        if (!id || !yyjson_get_bool(yyjson_obj_get(a, "available")) || yyjson_obj_get(a, "api")) continue;
        int r = own && !strcmp(id, own) ? 0 : p->base && !strcmp(id, p->base) ? 1 : 2;
        if (r < rank) { rank = r; best = id; }
    }
    char *out = yb_strdup(best ? best : own);
    yyjson_doc_free(def); yyjson_doc_free(d);
    free(list);
    return out;
}

static void in_work(void *u) {
    in_job *j = u;
    yc_botpack *p = malloc(sizeof *p);
    if (!p) abort();
    if (yc_botpack_read(j->blob, j->n, p, &j->why)) { j->p = p; j->agent = agent_here(j->agents, p); }
    else free(p);
}

static void in_after(void *u, bool ran) {
    in_job *j = u;
    if (ran && j->p) {
        if (!yc_bots_on()) yc_settings_set("bots.enabled", "true", 0);
        yc_bot_unpack(j->p, j->agent, j->seq);
    } else yc_botmove_failed(j->seq, j->why == YC_PACKW_BIG ? YC_T("core-bot-move-big") : YC_T("core-bot-move-not"));
    free(j->agents); free(j->agent); free(j->blob);
    free(j);
}

void yc_botmove_command(int op, int64_t bot, const char *blob, size_t n, int seq) {
    if (op == YC_BOTPACK_IN) {
        if (!blob || n > YC_PACK_MAX) { yc_botmove_failed(seq, blob ? YC_T("core-bot-move-big") : YC_T("core-bot-move-not")); return; }
        in_job *j = calloc(1, sizeof *j);
        if (!j || !(j->blob = malloc(n + 1))) abort();
        memcpy(j->blob, blob, n);
        j->n = n;
        j->seq = seq;
        j->agents = yc_agents_snapshot();
        yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, in_work, in_after, j);
        return;
    }
    if (op != YC_BOTPACK_OUT) return;
    int64_t project = yc_bot_project(bot);
    for (const yc_thread *t = CORE.threads; t; t = t->next)   /* (what it writes now would be in neither, or half) */
        if (project > 0 && t->project == project && (t->status == TH_RUNNING || t->status == TH_STARTING)) { yc_botmove_failed(seq, YC_T("core-bot-move-busy")); return; }
    out_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    if (!yc_bot_pack(bot, &j->p)) { free(j); yc_botmove_failed(seq, YC_T("core-bot-gone")); return; }
    j->bot = bot;
    j->seq = seq;
    j->folder = yc_bot_folder(bot);
    char *key = yb_printf("bot:%lld", (long long)bot);
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = key }, out_work, out_after, j);
    free(key);
}

static bool put_all(const char *dir, const yc_pack_file *f, int n) {
    bool ok = true;
    for (int i = 0; ok && i < n; i++) {
        char *path = yb_printf("%s/%s", dir, f[i].rel);
        *strrchr(path, '/') = 0;
        ok = yb_fs_mkdirs(path, YB_FS_SHARED, NULL);
        path[strlen(path)] = '/';
        ok = ok && yb_fs_write_atomic(path, f[i].data, f[i].n, f[i].run ? 0755 : YB_FS_FILE_SHARED, NULL);
        free(path);
    }
    return ok;
}

/* its own skills into its folder (taken live after, yc_botskill_taken); those its owner installed where they are loaded from */
bool yc_botmove_put(int64_t bot, const char *folder, const yc_botpack *p) {
    char *notes = yb_printf("%s/memory", folder), *mem = yb_printf("%s/MEMORY.md", folder);
    bool ok = yb_fs_write_atomic(mem, p->memory ? p->memory : "", p->nmemory, YB_FS_FILE_SHARED, NULL) && put_all(notes, p->notes, p->nnotes);
    free(notes); free(mem);
    for (int i = 0; ok && i < p->nskills; i++) {
        const yc_pack_skill *s = &p->skills[i];
        char *dir = s->own ? yb_printf("%s/skills/%s", folder, s->name)
                           : yb_printf("%s/roles/bot_%lld/%s/%s", CORE.data_dir, (long long)bot, s->off ? "skills-off" : "skills", s->name);
        ok = put_all(dir, s->f, s->nf);
        free(dir);
    }
    return ok;
}

void yc_botmove_made(int64_t bot, const yc_botpack *p, int seq) {
    int left = 0, n = yc_autos_take(bot, p->autos, &left);
    yc_botskill_taken(bot);
    for (int i = 0; i < p->nskills; i++) if (p->skills[i].own && p->skills[i].off) yc_botskill_command(bot, YC_BSKCMD_OFF, p->skills[i].name, 0);
    yc_skills_catalog_refresh();
    char *ref = yb_printf("bot:%lld", (long long)bot);
    const yc_role *def = yc_bot_def(ref);
    yyjson_doc *d = yyjson_read(p->def, strlen(p->def), 0);
    const char *was = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "agent"));
    const yc_agent *a = def && def->agent && (!was || strcmp(was, def->agent)) ? yc_agent_find(def->agent) : NULL;
    answer(YC_BOTPACK_IN, bot, seq, yb_strdup(yc_bot_name(bot)), a ? yb_strdup(a->name ? a->name : a->id) : NULL, n, left, NULL, 0);
    yyjson_doc_free(d);
    free(ref);
}
