/* The background tasks agents start, kept and run (tasks.h). One is asked about, or begins at once; from then on it is in the
 * database until it is over. Each run of its command (the one, or a look) is: its file opened on the pool, a shell of its own
 * writing into that (shrun.h), the end of the file read on the pool. What ends it only says so (k->ending); it is over when its
 * process is gone and what it said is read (settle), so there is one place where that is told. */
#include "core/agent/tasks.h"
#include "core/git/wttrees.h"
#include "core/lanes.h"
#include "core/lead/leads.h"
#include "core/shrun.h"
#include "core/store.h"
#include "os/env.h"
#include "os/sched.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TOKEN "task:"
#define DEAF 2.0                     /* s: a call that has not asked for so long has gone: a message tells then */
#define READ_FROM (64u << 10)        /* bytes of the file's end looked at for the YC_TASK_TAIL given: colours and lines drawn over go first */

enum { IDLE, OPENS, RUNS, READS };   /* yc_task.step */

static yc_task *all;                 /* the newest first */
static bool going, quits;            /* going: the environment is there */

static int64_t now_ms(void) { uv_timeval64_t t; uv_gettimeofday(&t); return t.tv_sec * 1000 + t.tv_usec / 1000; }
static yc_task *get(int64_t id) { for (yc_task *k = all; k; k = k->link) if (k->id == id) return k; return NULL; }
static char *file_of(int64_t id, bool look) { return yb_printf("%s/tasks/%lld.%s", CORE.data_dir, (long long)id, look ? "look" : "log"); }

static void settle(yc_task *k);
static void tell_it(yc_task *k);

static void drop(yc_task *k) {
    for (yc_task **p = &all; *p; p = &(*p)->link) if (*p == k) { *p = k->link; break; }
    if (k->run) yc_shrun_end(k->run);
    free(k->title); free(k->cmd); free(k->dir); free(k->reason); free(k->out);
    free(k);
}

static void changed(const yc_task *k) { yc_thread *t = yc_thread_get(k->thread); if (t) yc_emit_summary(t); }

/* ---- its file ---- */

typedef struct { int64_t id, keep_from; bool look; char *dir, *path; int fd; char *err; } opening;

/* the outputs of tasks over long ago go: older than YC_TASKS_DAYS, or before the YC_TASKS_KEPT newest numbers */
static void old_logs(const char *dir, int64_t keep_from) {
    uv_fs_t q;
    uv_dirent_t e;
    const int64_t old = (int64_t)time(NULL) - YC_TASKS_DAYS * 86400;
    for (int n = uv_fs_scandir(NULL, &q, dir, 0, NULL); n > 0 && uv_fs_scandir_next(&q, &e) != UV_EOF;) {
        char *end;
        const long long id = strtoll(e.name, &end, 10);
        if (id <= 0 || (strcmp(end, ".log") && strcmp(end, ".look"))) continue;
        char *path = yb_printf("%s/%s", dir, e.name);
        uv_fs_t s;
        if (id < keep_from || (uv_fs_stat(NULL, &s, path, NULL) == 0 && s.statbuf.st_mtim.tv_sec < old)) yb_fs_remove(path, NULL);
        if (id >= keep_from) uv_fs_req_cleanup(&s);
        free(path);
    }
    uv_fs_req_cleanup(&q);
}

static void open_work(void *u) {
    opening *o = u;
    uv_fs_t q;
    int e = 0;
    if (!yb_fs_mkdirs(o->dir, YB_FS_PRIVATE, &e)) { o->fd = -1; o->err = yb_printf("%s: %s", o->dir, uv_strerror(e)); return; }
    if (o->keep_from >= 0) old_logs(o->dir, o->keep_from);
    o->fd = uv_fs_open(NULL, &q, o->path, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_TRUNC, 0600, NULL);
    if (o->fd < 0) o->err = yb_printf("%s: %s", o->path, uv_strerror(o->fd));
    uv_fs_req_cleanup(&q);
}

static void ran(void *u, int64_t status);
static void read_out(yc_task *k);

static char **env_of(const yc_thread *t) {   /* its agent's own, but for the keys of its profile; NULL: the login shell's as it is */
    if (!t || !yc_lead_no_push(t)) return NULL;
    char **from = yb_env_list(), **env;
    int n = 0;
    while (from[n]) n++;
    env = yb_calloc((size_t)n + 1, sizeof *env);
    for (int i = 0; i < n; i++) env[i] = yb_strdup(from[i]);
    return yc_lead_no_push_env(env);
}

static void failed_to_start(yc_task *k, char *why) {
    free(k->reason);
    k->reason = why;
    k->why = YC_TASK_WHY_START;
    if (!k->ending) k->ending = YC_BG_END_FAILED;
}

static void open_after(void *u, bool did) {
    opening *o = u;
    yc_task *k = get(o->id);
    if (k) {
        k->step = IDLE;
        if (!did || o->fd < 0) failed_to_start(k, o->err ? o->err : yb_strdup("stopped"));
        else if (!k->ending && !quits) {
            char *err = NULL, **env = env_of(yc_thread_get(k->thread));
            k->at = yb_now();
            k->run = yc_shrun_start(&(yc_shrun_opts){ .cmd = k->cmd, .dir = k->dir, .env = env, .fd = o->fd, .ended = ran, .u = k }, &err);
            for (int i = 0; env && env[i]; i++) free(env[i]);
            free(env);
            if (k->run) k->step = RUNS;
            else failed_to_start(k, err);
        }
        o->err = NULL;
    }
    if (did && o->fd >= 0) { uv_fs_t q; uv_fs_close(NULL, &q, o->fd, NULL); uv_fs_req_cleanup(&q); }   /* (the shell has it now) */
    if (k && k->step == IDLE && !quits) settle(k);
    free(o->err); free(o->dir); free(o->path);
    free(o);
}

static void begin_run(yc_task *k) {
    opening *o = yb_calloc(1, sizeof *o);
    o->id = k->id;
    o->look = k->every > 0;
    o->dir = yb_printf("%s/tasks", CORE.data_dir);
    o->path = file_of(k->id, o->look);
    o->fd = -1;
    o->keep_from = k->looks ? -1 : k->id - YC_TASKS_KEPT;
    for (const yc_task *x = all; x && o->keep_from >= 0; x = x->link) if (x->state != YC_TASK_OVER && x->id < o->keep_from) o->keep_from = x->id;   /* (one that still goes on, from long ago) */
    k->step = OPENS;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, open_work, open_after, o);
}

static void ran(void *u, int64_t status) {   /* its shell is gone */
    yc_task *k = u;
    k->run = NULL;
    k->status = (int)status;
    k->slow = false;
    if (k->every) k->looks++;
    read_out(k);
}

/* ---- what it said ---- */

typedef struct { int64_t id; bool look; char *from, *to; char *out; int64_t size; } reading;

static void read_work(void *u) {
    reading *r = u;
    uv_fs_t q;
    if (r->look && !yb_fs_rename(r->from, r->to, NULL)) { free(r->to); r->to = yb_strdup(r->from); }   /* (the last look's stays there to be read while the next one writes its own) */
    const int fd = uv_fs_open(NULL, &q, r->to, UV_FS_O_RDWR, 0, NULL);
    uv_fs_req_cleanup(&q);
    if (fd < 0) return;
    if (uv_fs_fstat(NULL, &q, fd, NULL) == 0) r->size = (int64_t)q.statbuf.st_size;
    uv_fs_req_cleanup(&q);
    if (r->size > (int64_t)YC_TASK_LOG) { if (uv_fs_ftruncate(NULL, &q, fd, YC_TASK_LOG, NULL) == 0) r->size = YC_TASK_LOG; uv_fs_req_cleanup(&q); }
    const int64_t at = r->size > (int64_t)READ_FROM ? r->size - (int64_t)READ_FROM : 0;
    char *buf = yb_malloc(READ_FROM);
    size_t got = 0;
    while (got < READ_FROM) {
        uv_buf_t b = uv_buf_init(buf + got, (unsigned)(READ_FROM - got));
        const int n = (int)uv_fs_read(NULL, &q, fd, &b, 1, at + (int64_t)got, NULL);
        uv_fs_req_cleanup(&q);
        if (n <= 0) break;
        got += (size_t)n;
    }
    uv_fs_close(NULL, &q, fd, NULL);
    uv_fs_req_cleanup(&q);
    size_t skip = 0;
    if (at) { const char *nl = memchr(buf, '\n', got); if (nl) skip = (size_t)(nl - buf) + 1; }   /* (from a whole line on) */
    char *text = yc_task_plain(buf + skip, got - skip);
    free(buf);
    const size_t n = strlen(text);
    size_t from = n > YC_TASK_TAIL ? n - YC_TASK_TAIL : 0;
    if (from) { const char *nl = strchr(text + from, '\n'); from = nl && nl[1] ? (size_t)(nl - text) + 1 : yb_utf8_ceil(text, n, from); }
    r->out = yb_strdup(text + from);
    free(text);
}

static void read_after(void *u, bool did) {
    reading *r = u;
    yc_task *k = get(r->id);
    if (k && k->step == READS) {
        k->step = IDLE;
        if (did && r->out) { free(k->out); k->out = r->out; r->out = NULL; k->size = r->size; }
        if (!quits) settle(k);
    }
    free(r->from); free(r->to); free(r->out);
    free(r);
}

static void read_out(yc_task *k) {
    reading *r = yb_calloc(1, sizeof *r);
    r->id = k->id;
    r->look = k->every > 0;
    r->from = r->look ? file_of(k->id, true) : NULL;
    r->to = file_of(k->id, false);
    k->step = READS;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, read_work, read_after, r);
}

/* how much those that run have written: past YC_TASK_LOG they are ended. One look at all of them at a time */
typedef struct { int n; struct { int64_t id; char *path; bool over; } of[YC_TASKS_ALL]; } sizing;
static bool sizes_out;

static void size_work(void *u) {
    sizing *z = u;
    for (int i = 0; i < z->n; i++) {
        uv_fs_t q;
        z->of[i].over = uv_fs_stat(NULL, &q, z->of[i].path, NULL) == 0 && q.statbuf.st_size > YC_TASK_LOG;
        uv_fs_req_cleanup(&q);
    }
}

static void end_with(yc_task *k, int how);
static void size_after(void *u, bool did) {
    sizing *z = u;
    sizes_out = false;
    for (int i = 0; i < z->n; i++) {
        yc_task *k = did && z->of[i].over ? get(z->of[i].id) : NULL;
        if (k && k->step == RUNS && !quits) { k->why = YC_TASK_WHY_LOG; end_with(k, YC_BG_END_KILLED); }
        free(z->of[i].path);
    }
    free(z);
}

static void look_at_sizes(void) {
    if (sizes_out) return;
    sizing *z = NULL;
    for (yc_task *k = all; k; k = k->link) {
        if (k->step != RUNS || (z && z->n == YC_TASKS_ALL)) continue;
        if (!z) z = yb_calloc(1, sizeof *z);
        z->of[z->n].id = k->id;
        z->of[z->n++].path = file_of(k->id, k->every > 0);
    }
    if (!z) return;
    sizes_out = true;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP }, size_work, size_after, z);
}

/* ---- where it goes from here ---- */

static void over(yc_task *k, int how) {
    k->state = YC_TASK_OVER;
    k->how = how;
    k->ended = now_ms();
    k->ending = 0;
    yc_store_task_gone(k->id);
    changed(k);
    if (!k->told && !k->heard) tell_it(k);
}

static void settle(yc_task *k) {   /* its process is gone, what it said is here */
    if (k->state != YC_TASK_ON) return;
    if (k->ending) { over(k, k->ending); return; }
    if (!k->every) { over(k, k->status == 0 ? YC_BG_END_DONE : YC_BG_END_FAILED); return; }
    if (!k->slow && k->status == 0) { over(k, YC_BG_END_DONE); return; }
    if (!k->slow && (k->status == 126 || k->status == 127)) { k->why = YC_TASK_WHY_ABSENT; over(k, YC_BG_END_FAILED); return; }   /* (no such command: it never will) */
    k->next = yb_now() + k->every;
}

static void end_with(yc_task *k, int how) {   /* over, once its process is */
    if (k->state != YC_TASK_ON || k->ending) return;
    k->ending = how;
    if (k->step == RUNS) {
        yc_shrun_end(k->run);
        k->run = NULL;
        if (k->every) k->slow = true;
        read_out(k);
    } else if (k->step == IDLE) settle(k);
}

static void tell_it(yc_task *k) {
    yc_thread *t = yc_thread_get(k->thread);
    k->told = true;
    if (!t || quits) return;
    size_t at, len;
    char *log = file_of(k->id, false), *text = yc_task_ended(k, log, true, &at, &len);
    /* a turn runs: into it, as Claude Code does with its own. A message after the turn is a turn more, for what its agent long knows from what the task made */
    const int end = k->how == YC_BG_END_DONE ? YC_END_DONE : k->how == YC_BG_END_STOPPED || k->how == YC_BG_END_LEFT ? YC_END_STOPPED : YC_END_ERROR;
    const yc_card card = { .kind = YC_CARD_ENDED, .end = end, .late = k->how == YC_BG_END_TIMEOUT, .files = -1, .task = k->id, .name = k->title, .command = k->cmd, .since = k->since,
                           .secs = k->how == YC_BG_END_LEFT ? 0 : (int)((k->ended - k->began + 500) / 1000), .body_at = at, .body_len = len };
    if (!yc_report_into(t, text, &card)) {
        if ((k->during = t->status == TH_RUNNING || t->status == TH_STARTING)) { free(text); text = yc_task_ended(k, log, true, &at, &len); }   /* (its last words only: the card's place stays) */
        yc_queue_report(t, text, &card);
    }
    free(log);
    free(text);
}

/* ---- may it ---- */

static void go(yc_task *k) {
    const yc_thread *t = yc_thread_get(k->thread);
    const int64_t mins = k->until;   /* (until it begins: how many) */
    k->state = YC_TASK_ON;
    k->since = t && t->nitems ? t->items[t->nitems - 1].seq : 0;
    k->began = now_ms();
    k->until = k->began + mins * 60000;
    yc_store_task_begin(k);
    changed(k);
    begin_run(k);
}

static void never(yc_task *k, const char *why) {
    free(k->reason);
    k->reason = yb_strdup(why);
    over(k, YC_BG_END_LEFT);
}

static bool ask(yc_thread *t, yc_task *k, int mins) {   /* the request, as one to call the tool: every window knows how to show that */
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "title", k->title);
    if (k->every) yyjson_mut_obj_add_int(d, o, "every_seconds", k->every);
    yyjson_mut_obj_add_int(d, o, "minutes", mins);
    yyjson_mut_obj_add_str(d, o, "command", k->cmd);
    char *json = yyjson_mut_write(d, 0, NULL), token[32];
    yyjson_mut_doc_free(d);
    if (!json) return false;
    yb_snprintf(token, sizeof token, TOKEN "%lld", (long long)k->id);
    yc_item *it = yc_ev_permission(t, "ycode: start_task", json,
        "[{\"optionId\":\"always\",\"name\":\"\\u0001core-task-always\",\"kind\":\"allow_always\"},{\"optionId\":\"allow\",\"name\":\"\\u0001core-allow-once\",\"kind\":\"allow_once\"},"
        "{\"optionId\":\"deny\",\"name\":\"\\u0001core-reject\",\"kind\":\"reject_once\"}]", token);
    k->ask = it ? it->seq : 0;
    free(json);
    return it != NULL;
}

bool yc_task_token(const char *token) { return token && !strncmp(token, TOKEN, sizeof TOKEN - 1); }

void yc_task_answer(yc_thread *t, const char *token, const char *option) {
    yc_task *k = get(strtoll(token + sizeof TOKEN - 1, NULL, 10));
    if (!k || k->state != YC_TASK_ASKED || k->thread != t->id) return;
    if (option && (!strcmp(option, "allow") || !strcmp(option, "always"))) {
        if (!strcmp(option, "always")) yc_store_consent(t->project, YC_CONSENT_TASK, k->cmd);
        go(k);
    } else if (!option) never(k, "The person stopped you before they answered whether it may.");
    else if (yc_answer_reason) never(k, yc_answer_reason);
    else never(k, "The person refused it. Do not try the same another way: say what you need, or ask what they would rather have.");
}

/* ---- asked for ---- */

static int64_t nearest(int64_t v, int64_t least, int64_t most) { return v < least ? least : v > most ? most : v; }

yc_task *yc_task_start(yc_thread *t, const char *title, const char *cmd, int every, int minutes, char **no) {
    int each = 0;
    yb_buf mine = { 0 };
    *no = NULL;
    for (const yc_task *k = all; k; k = k->link)
        if (k->thread == t->id && k->state != YC_TASK_OVER) { char *l = yc_task_line(k, now_ms()); yb_buf_puts(&mine, l); free(l); each++; }
    char *list = yb_buf_take(&mine);
    if (t->id <= 0) *no = yb_strdup("This conversation cannot have background tasks.");
    else if (each >= YC_TASKS_EACH) *no = yb_printf("%d tasks of this conversation are not over yet, as many as it may have. Stop one you no longer need (check_task), or wait for one:\n%s", each, list ? list : "");
    else if (yc_tasks_going() >= YC_TASKS_ALL || !yc_shrun_room()) *no = yb_strdup("Too many background tasks go on in YCode now, all conversations together. Run it yourself, or try again later.");
    free(list);
    if (*no) return NULL;
    yc_task *k = yb_calloc(1, sizeof *k);
    k->thread = t->id;
    k->title = yb_strndup(title, yb_utf8_cut(title, strlen(title), YC_TASK_TITLE));
    k->cmd = yb_strdup(cmd);
    const yc_tree *at = yc_tree_get(t->at_tree);   /* the worktree its agent is in now, else its own folder */
    k->dir = yb_strdup(at ? at->path : yc_thread_cwd(t));
    k->at_once = yc_takes_reports(t);
    k->every = every > 0 ? (int)nearest(every, YC_TASK_EVERY_MIN, YC_TASK_EVERY_MAX) : 0;
    const int mins = minutes > 0 ? (int)nearest(minutes, 1, YC_TASK_MINUTES_MAX) : YC_TASK_MINUTES;
    k->until = mins;
    k->state = YC_TASK_ASKED;
    k->heard = yb_now();
    k->began = now_ms();
    k->id = yc_store_task_add(k);
    if (!k->id) { drop(k); *no = yb_strdup("The task could not be kept: YCode's database cannot be written."); return NULL; }
    k->link = all;
    all = k;
    char *mode = yc_thread_mode(t);
    const bool any = yc_mode_full(mode) || t->driver == &YA_DRIVER_PI;   /* (pi asks about nothing, and has no modes to say so) */
    if (yc_mode_rank(mode) == 0) never(k, "This conversation only reads (its mode), so nothing is run for it.");
    else if (any || yc_store_consented_now(t->project, YC_CONSENT_TASK, cmd)) go(k);
    else if (!ask(t, k, mins)) never(k, "The person could not be asked whether it may.");
    free(mode);
    return k;
}

yc_task *yc_task_of(const yc_thread *t, int64_t id) { yc_task *k = get(id); return k && k->thread == t->id ? k : NULL; }

int yc_tasks_each(const yc_thread *t, yc_task **out, int max) {
    int n = 0;
    for (yc_task *k = all; k && n < max; k = k->link) if (k->thread == t->id) out[n++] = k;
    return n;
}

void yc_task_heard(yc_task *k, bool waits) {
    k->heard = waits ? yb_now() : 0;
    if (waits || k->state != YC_TASK_OVER) return;
    yc_thread *t = k->told ? yc_thread_get(k->thread) : NULL;
    if (t) yc_queue_untask(t, k->id);   /* (it ended before this call, and its message waits for the turn's end) */
    k->told = true;
}

static void withdraw(yc_task *k) {   /* the person need not say any more */
    yc_thread *t = yc_thread_get(k->thread);
    yc_item *it = t ? yc_item_get(t, k->ask) : NULL;
    if (!it || it->kind != IT_PERMISSION || it->resolved || !yc_task_token(it->token)) return;
    it->resolved = 2;
    yb_replace(&it->output, "Withdrawn");
    free(it->token);
    it->token = NULL;
    yc_item_emit(t, it);
    yc_item_save(t, it);
    yc_permission_settled(t);
}

void yc_task_stop(yc_task *k, bool by_agent) {
    if (k->state == YC_TASK_OVER) return;
    if (by_agent) k->told = true;
    if (k->state == YC_TASK_ASKED) { withdraw(k); never(k, "It was stopped before it began."); }
    else end_with(k, by_agent ? YC_BG_END_AGENT : YC_BG_END_STOPPED);
}

/* ---- as the rest of the core sees them ---- */

bool yc_tasks_on(const yc_thread *t) {
    for (const yc_task *k = all; k; k = k->link) if (k->thread == t->id && (k->state != YC_TASK_OVER || !k->told)) return true;   /* (over and not told yet: it is about to be woken) */
    return false;
}

int yc_tasks_going(void) { int n = 0; for (const yc_task *k = all; k; k = k->link) n += k->state != YC_TASK_OVER; return n; }

void yc_tasks_turn_ended(yc_thread *t) {
    for (yc_task *k = all, *next; k; k = next) {
        next = k->link;
        if (k->thread == t->id && k->state == YC_TASK_ASKED) { k->told = true; never(k, "The turn ended before the person said whether it may."); }
    }
}

void yc_tasks_thread_gone(int64_t thread) {
    for (yc_task *k = all, *next; k; k = next) {
        next = k->link;
        if (k->thread != thread) continue;
        yc_store_task_gone(k->id);
        drop(k);
    }
}

void yc_tasks_dir_gone(const char *dir) {
    const size_t n = dir ? strlen(dir) : 0;
    for (yc_task *k = all; n && k; k = k->link)
        if (k->state == YC_TASK_ON && !strncmp(k->dir, dir, n) && (!k->dir[n] || k->dir[n] == '/')) { k->why = YC_TASK_WHY_DIR; end_with(k, YC_BG_END_STOPPED); }
}

static bool numbered(const char *id, int64_t *k) {
    if (!id || strncmp(id, YC_TASK_ID, sizeof YC_TASK_ID - 1)) return false;
    *k = strtoll(id + sizeof YC_TASK_ID - 1, NULL, 10);
    return true;
}

static void flat(yb_buf *b, const char *s) { for (; *s; s++) yb_buf_append(b, *s == '\t' || *s == '\n' || *s == '\r' ? " " : s, 1); }

void yc_tasks_lines(const yc_thread *t, yb_buf *b) {   /* (msg.h EV_SUMMARY) */
    const int64_t old = now_ms() - YC_BG_LINGER_MS;
    for (const yc_task *k = all; k; k = k->link) {
        if (k->thread != t->id || k->state != YC_TASK_ON) continue;
        char *log = file_of(k->id, false), *head = yb_printf(YC_TASK_ID "%lld\t%s\t", (long long)k->id, k->every ? "look" : "shell"),
             *tail = yb_printf("\ts\t%s\t%lld\t%lld\n", log, (long long)(k->until - k->began), (long long)k->began);
        yb_buf_puts(b, head); flat(b, k->title); yb_buf_puts(b, tail);
        free(log); free(head); free(tail);
    }
    for (const yc_task *k = all; k; k = k->link) {
        if (k->thread != t->id || k->state != YC_TASK_OVER || k->how == YC_BG_END_LEFT || k->ended < old) continue;
        char *head = yb_printf("!" YC_TASK_ID "%lld\t%s\t", (long long)k->id, k->every ? "look" : "shell"),
             *tail = yb_printf("\t%d\t%lld\t%lld\t%lld\n", k->how, (long long)k->began, (long long)k->ended, (long long)(k->until - k->began));
        yb_buf_puts(b, head); flat(b, k->title); yb_buf_puts(b, tail);
        free(head); free(tail);
    }
}

static const yc_task *shown(int64_t thread, const char *id) {
    int64_t n;
    const yc_task *k = numbered(id, &n) ? get(n) : NULL;
    return k && k->thread == thread ? k : NULL;
}
char *yc_task_log(int64_t thread, const char *id) { const yc_task *k = shown(thread, id); return k ? file_of(k->id, false) : NULL; }
const char *yc_task_command(int64_t thread, const char *id) { const yc_task *k = shown(thread, id); return k ? k->cmd : NULL; }

bool yc_task_stop_id(const yc_thread *t, const char *id) {
    int64_t n;
    if (!numbered(id, &n)) return false;
    yc_task *k = yc_task_of(t, n);
    if (k) yc_task_stop(k, false);
    return true;
}

/* ---- the time, the start, the end ---- */

void yc_tasks_tick(void) {
    static int seconds;
    if (!all || quits) return;
    const double now = yb_now();
    const int64_t ms = now_ms();
    for (yc_task *k = all; k; k = k->link) {
        if (k->heard && now - k->heard > DEAF) { k->heard = 0; if (k->state == YC_TASK_OVER && !k->told) tell_it(k); }   /* (its call has gone) */
        if (k->state != YC_TASK_ON || !going || k->ending) continue;
        if (k->step == RUNS && k->every && now - k->at > YC_TASK_LOOK) {   /* a look that hangs */
            yc_shrun_end(k->run);
            k->run = NULL;
            k->slow = true;
            k->looks++;
            read_out(k);
        } else if (ms >= k->until && !(k->every && k->step == RUNS)) end_with(k, YC_BG_END_TIMEOUT);   /* (a look that is out: what it finds first) */
        else if (k->step == IDLE && now >= k->next) begin_run(k);
    }
    int kept = 0;
    for (yc_task *k = all, *next; k; k = next) {   /* the oldest that are over go (here alone: nobody holds one across a tick) */
        next = k->link;
        if (k->state == YC_TASK_OVER && k->told && ++kept > YC_TASKS_KEPT) drop(k);
    }
    if (++seconds % 2 == 0) look_at_sizes();
}

static void load_row(void *u, const yc_task *r) {
    (void)u;
    if (!r->began || !yc_thread_get(r->thread)) return;   /* (never begun; its conversation is gone) */
    yc_task *k = yb_calloc(1, sizeof *k);
    *k = *r;
    k->title = yb_strdup(r->title); k->cmd = yb_strdup(r->cmd); k->dir = yb_strdup(r->dir);
    k->state = YC_TASK_ON;
    k->link = all;
    all = k;
}

void yc_tasks_load(void) { yc_store_load_tasks(load_row, NULL); }

void yc_tasks_go(void) {
    going = true;
    for (yc_task *k = all, *next; k; k = next) {
        next = k->link;
        if (k->state != YC_TASK_ON || k->step != IDLE) continue;
        if (k->every) { if (k->until < now_ms()) k->until = now_ms() + YC_TASK_LOOK * 1000; k->next = 0; }   /* (its time passed meanwhile: one more look) */
        else { k->ending = YC_BG_END_GONE; read_out(k); }
    }
}

void yc_tasks_quit(void) {   /* their rows stay: what is told of them, the next start does */
    quits = true;
    for (yc_task *k = all; k; k = k->link) if (k->run) { yc_shrun_end(k->run); k->run = NULL; }
}
