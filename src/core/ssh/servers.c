/* The servers this machine knows (ssh.h; servers.md SV2, SV3, SV12): <data>/servers.json, 0600, read once when the core
 * starts and written whole beside and renamed on the IO lane. No password, no passphrase and no key's content is in it;
 * those a person typed are in memory here until the core ends.
 *
 * A server is added by hand (user, host, port, key), or stands for a Host of the person's ssh configuration: then only
 * that name is kept, and ssh resolves it each time, so a change in the configuration holds at once. */
#include "core/ssh/ssh.h"
#include "core/lanes.h"
#include "core/res.h"
#include "os/fs.h"
#include "os/proc.h"
#include <stdlib.h>
#include <string.h>

#define FILE_MAX (16u << 20)   /* (512 servers with every field full are less) */

static yc_srv *srvs[YC_SRV_MAX];
static int nsrvs;
static bool broken;   /* the file is there and cannot be read: left alone, nothing written over it */
static struct { char *path, *phrase; } phrases[YC_SRV_PHRASES];
static int nphrases;

void yc_secret_set(char **dst, const char *s) {
    char *n = yb_strdup(s);
    if (*dst) {
        volatile char *p = *dst;   /* (not left out by the compiler as a dead store) */
        while (*p) *p++ = 0;
        free(*dst);
    }
    *dst = n;
}

const char *yc_srv_phrase(const char *path) {
    for (int i = 0; i < nphrases; i++) if (!strcmp(phrases[i].path, path)) return phrases[i].phrase;
    return NULL;
}
void yc_srv_phrase_set(const char *path, const char *phrase) {
    for (int i = 0; i < nphrases; i++) if (!strcmp(phrases[i].path, path)) {
        yc_secret_set(&phrases[i].phrase, phrase);
        if (!phrase) { free(phrases[i].path); phrases[i] = phrases[--nphrases]; phrases[nphrases].path = phrases[nphrases].phrase = NULL; }
        return;
    }
    if (!phrase) return;
    if (nphrases == YC_SRV_PHRASES) {
        yc_secret_set(&phrases[0].phrase, NULL);
        free(phrases[0].path);
        memmove(phrases, phrases + 1, sizeof phrases[0] * (YC_SRV_PHRASES - 1));
        nphrases--;
    }
    phrases[nphrases].path = yb_strdup(path);
    phrases[nphrases].phrase = NULL;
    yc_secret_set(&phrases[nphrases++].phrase, phrase);
}

/* ---- one server ---- */

static yc_srv *srv_new(const char *id) {
    yc_srv *s = yb_calloc(1, sizeof *s);
    yb_snprintf(s->id, sizeof s->id, "%s", id);
    char **f[] = { &s->name, &s->alias, &s->user, &s->host, &s->key, &s->jump, &s->group, &s->note };
    for (size_t i = 0; i < sizeof f / sizeof *f; i++) *f[i] = yb_strdup("");
    s->sudo_ask = s->write_ask = true;
    return s;
}
static void srv_free(yc_srv *s) {
    char *f[] = { s->name, s->alias, s->user, s->host, s->key, s->jump, s->group, s->note };
    for (size_t i = 0; i < sizeof f / sizeof *f; i++) free(f[i]);
    for (int i = 0; i < s->nrules; i++) free(s->rules[i]);
    free(s->rules);
    free(s->projects);
    free(s->off);
    yc_secret_set(&s->password, NULL);
    free(s);
}

yc_srv *yc_srv_get(const char *id) {
    for (int i = 0; id && i < nsrvs; i++) if (!strcmp(srvs[i]->id, id)) return srvs[i];
    return NULL;
}
int yc_srv_count(void) { return nsrvs; }
yc_srv *yc_srv_at(int i) { return srvs[i]; }

static bool id_ok(const char *id) {
    size_t n = id ? strlen(id) : 0;
    if (n < 6 || n > 23) return false;
    for (; *id; id++) if (!((*id >= '0' && *id <= '9') || (*id >= 'a' && *id <= 'z'))) return false;
    return true;
}

static void put(char **dst, const char *v, size_t max) {
    size_t n = strlen(v);
    free(*dst);
    *dst = yb_strndup(v, n > max ? yb_utf8_cut(v, n, max) : n);
}
static int among(yyjson_val *v, int n, int dflt) { int64_t x = yyjson_is_int(v) ? yyjson_get_sint(v) : -1; return x >= 0 && x < n ? (int)x : dflt; }

static bool yc_srv_off_put(yc_srv *s, int64_t thread) {
    for (int i = 0; i < s->noff; i++) if (s->off[i] == thread) return true;
    if (thread <= 0 || s->noff >= YC_SRV_OFF) return false;
    if (s->noff % 16 == 0) s->off = yb_realloc(s->off, (size_t)(s->noff + 16) * sizeof *s->off);
    s->off[s->noff++] = thread;
    return true;
}

/* the fields that are in o; NULL, or why it is not taken (a message id): s is then as it was, or half of it (a new one: dropped) */
static const char *srv_read(yc_srv *s, yyjson_val *o) {
    const char *v;
    yyjson_val *x;
    if ((v = ya_jstr(o, "alias"))) { if (*v && !yc_sshconf_name_ok(v)) return YB_T("core-srv-bad-host"); put(&s->alias, v, YC_SSH_HOST - 1); }
    if ((v = ya_jstr(o, "user"))) { if (*v && !yc_ssh_user_ok(v)) return YB_T("core-srv-bad-user"); put(&s->user, v, YC_SSH_USER - 1); }
    if ((v = ya_jstr(o, "host"))) { if (*v && !yc_ssh_host_ok(v)) return YB_T("core-srv-bad-host"); put(&s->host, v, YC_SSH_HOST - 1); }
    if ((x = yyjson_obj_get(o, "port"))) { int64_t p = yyjson_is_int(x) ? yyjson_get_sint(x) : -1; if (p < 0 || p > 65535) return YB_T("core-srv-bad-port"); s->port = (int)p; }
    if ((v = ya_jstr(o, "key"))) { if (strlen(v) >= YC_SSH_PATH || strpbrk(v, "\n\r\"")) return YB_T("core-srv-bad-key"); put(&s->key, v, YC_SSH_PATH - 1); }
    if ((v = ya_jstr(o, "jump"))) {
        const yc_srv *j = *v ? yc_srv_get(v) : NULL;
        if (*v && (!j || !strcmp(j->id, s->id))) return YB_T("core-srv-jump-gone");
        if (j && j->jump[0]) return YB_T("core-srv-jump-twice");   /* (a chain is the configuration's: ProxyJump there) */
        for (int i = 0; j && i < nsrvs; i++) if (!strcmp(srvs[i]->jump, s->id)) return YB_T("core-srv-jump-twice");
        put(&s->jump, v, 23);
    }
    if ((v = ya_jstr(o, "name"))) put(&s->name, v, YC_SRV_FIELD);
    if ((v = ya_jstr(o, "group"))) put(&s->group, v, YC_SRV_FIELD);
    if ((v = ya_jstr(o, "note"))) put(&s->note, v, YC_SRV_NOTE);
    if ((x = yyjson_obj_get(o, "auth"))) s->auth = among(x, YC_SRV_AUTHS, s->auth);
    if ((x = yyjson_obj_get(o, "tag"))) s->tag = among(x, YC_SRV_TAGS, s->tag);
    if ((x = yyjson_obj_get(o, "level"))) s->level = among(x, YC_SRV_LEVELS, s->level);
    if ((x = yyjson_obj_get(o, "own_ssh"))) s->own_ssh = among(x, YC_SRV_OWNS, s->own_ssh);
    if (yyjson_is_bool(x = yyjson_obj_get(o, "sudo_ask"))) s->sudo_ask = yyjson_get_bool(x);
    if (yyjson_is_bool(x = yyjson_obj_get(o, "write_ask"))) s->write_ask = yyjson_get_bool(x);
    if (yyjson_is_arr(x = yyjson_obj_get(o, "projects"))) {
        size_t i, max;
        yyjson_val *p;
        free(s->projects);
        s->projects = yb_calloc(YC_SRV_PROJECTS, sizeof *s->projects);
        s->nprojects = 0;
        yyjson_arr_foreach(x, i, max, p) if (yyjson_is_int(p) && yyjson_get_sint(p) > 0 && s->nprojects < YC_SRV_PROJECTS) s->projects[s->nprojects++] = yyjson_get_sint(p);
    }
    if (yyjson_is_arr(x = yyjson_obj_get(o, "off"))) {
        size_t i, max;
        yyjson_val *p;
        s->noff = 0;
        yyjson_arr_foreach(x, i, max, p) if (yyjson_is_int(p)) yc_srv_off_put(s, yyjson_get_sint(p));
    }
    if (yyjson_is_arr(x = yyjson_obj_get(o, "rules"))) {
        size_t i, max;
        yyjson_val *p;
        for (int k = 0; k < s->nrules; k++) free(s->rules[k]);
        free(s->rules);
        s->rules = yb_calloc(YC_SRV_RULES, sizeof *s->rules);
        s->nrules = 0;
        yyjson_arr_foreach(x, i, max, p) if (yyjson_is_str(p) && yyjson_get_len(p) && yyjson_get_len(p) <= YC_SSH_CMD_MAX && s->nrules < YC_SRV_RULES) s->rules[s->nrules++] = yb_strdup(yyjson_get_str(p));
    }
    if (s->tag == YC_SRV_TAG_PRODUCTION) {   /* SV7: neither everything, nor always, on production */
        if (s->level == YC_SRV_LEVEL_ALL) s->level = YC_SRV_LEVEL_ASK;
        for (int k = 0; k < s->nrules; k++) free(s->rules[k]);
        s->nrules = 0;
    }
    if (!s->alias[0] && !s->host[0]) return YB_T("core-srv-bad-host");
    if (!s->name[0]) put(&s->name, s->alias[0] ? s->alias : s->host, YC_SRV_FIELD);
    return NULL;
}

static void srv_write(yyjson_mut_doc *d, yyjson_mut_val *o, const yc_srv *s) {
    yyjson_mut_obj_add_str(d, o, "id", s->id);
    yyjson_mut_obj_add_str(d, o, "name", s->name);
    yyjson_mut_obj_add_str(d, o, "alias", s->alias);
    yyjson_mut_obj_add_str(d, o, "user", s->user);
    yyjson_mut_obj_add_str(d, o, "host", s->host);
    yyjson_mut_obj_add_int(d, o, "port", s->port);
    yyjson_mut_obj_add_int(d, o, "auth", s->auth);
    yyjson_mut_obj_add_str(d, o, "key", s->key);
    yyjson_mut_obj_add_str(d, o, "jump", s->jump);
    yyjson_mut_obj_add_str(d, o, "group", s->group);
    yyjson_mut_obj_add_int(d, o, "tag", s->tag);
    yyjson_mut_obj_add_int(d, o, "level", s->level);
    yyjson_mut_obj_add_bool(d, o, "sudo_ask", s->sudo_ask);
    yyjson_mut_obj_add_bool(d, o, "write_ask", s->write_ask);
    yyjson_mut_obj_add_int(d, o, "own_ssh", s->own_ssh);
    yyjson_mut_obj_add_str(d, o, "note", s->note);
    yyjson_mut_val *r = yyjson_mut_obj_add_arr(d, o, "rules"), *p = yyjson_mut_obj_add_arr(d, o, "projects"), *f = yyjson_mut_obj_add_arr(d, o, "off");
    for (int i = 0; i < s->noff; i++) yyjson_mut_arr_add_int(d, f, s->off[i]);
    for (int i = 0; i < s->nrules; i++) yyjson_mut_arr_add_str(d, r, s->rules[i]);
    for (int i = 0; i < s->nprojects; i++) yyjson_mut_arr_add_int(d, p, s->projects[i]);
    yyjson_mut_obj_add_int(d, o, "last_at", s->last_at);
}

static char *written(yyjson_mut_doc *d, bool pretty) {
    char *j = yyjson_mut_write(d, pretty ? YYJSON_WRITE_PRETTY : 0, NULL);
    yyjson_mut_doc_free(d);
    char *out = yb_strdup(j ? j : "{}");
    free(j);
    return out;
}

/* ---- the file ---- */

static char *file_path(void) { return yb_printf("%s/servers.json", CORE.data_dir); }

void yc_srv_load(void) {
    char *path = file_path();
    size_t n = 0;
    uv_fs_t req;
    bool there = uv_fs_stat(NULL, &req, path, NULL) == 0;
    uv_fs_req_cleanup(&req);
    char *text = there ? yb_fs_read(path, FILE_MAX, &n) : NULL;
    yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
    yyjson_val *a = yyjson_obj_get(yyjson_doc_get_root(d), "servers"), *o;
    broken = there && !yyjson_is_arr(a);
    if (broken) fprintf(stderr, "ycode core: %s cannot be read: left as it is\n", path);
    size_t i, max;
    for (int pass = 0; pass < 2; pass++)   /* those others go through first: a jump is checked against what is there */
        yyjson_arr_foreach(a, i, max, o) {
            const char *id = ya_jstr(o, "id"), *jump = ya_jstr(o, "jump");
            if (!id_ok(id) || yc_srv_get(id) || nsrvs >= YC_SRV_MAX || (jump && *jump) != (pass == 1)) continue;
            yc_srv *s = srv_new(id);
            s->last_at = yyjson_get_sint(yyjson_obj_get(o, "last_at"));
            const char *why = srv_read(s, o);
            if (why && pass == 1 && s->host[0]) { put(&s->jump, "", 0); why = NULL; }
            if (why) srv_free(s); else srvs[nsrvs++] = s;
        }
    yyjson_doc_free(d);
    free(text);
    free(path);
    if (nsrvs) yc_sshfile_open();
    if (nsrvs) yc_srvlog_open();   /* (what was going when the last core went is marked so) */
}

void yc_srv_free(void) {
    for (int i = 0; i < nsrvs; i++) srv_free(srvs[i]);
    nsrvs = 0;
    yc_srvlog_close();
    while (nphrases) yc_srv_phrase_set(phrases[0].path, NULL);
}

static void save_work(void *u) {
    char *path = file_path();
    if (!yb_fs_write_atomic(path, u, strlen(u), YB_FS_FILE_PRIVATE, NULL)) fprintf(stderr, "ycode core: %s not written\n", path);
    free(path);
}
static void save_after(void *u, bool ran) { (void)ran; free(u); }

void yc_srv_save(void) {
    if (broken) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *a;
    yyjson_mut_doc_set_root(d, o);
    a = yyjson_mut_obj_add_arr(d, o, "servers");
    for (int i = 0; i < nsrvs; i++) srv_write(d, yyjson_mut_arr_add_obj(d, a), srvs[i]);
    yb_task_opts t = { .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .key = "servers.json", .serial = "servers.json" };
    yb_sched(&t, save_work, save_after, written(d, true));
}

/* ---- what is shown ---- */

void yc_srv_login(const yc_srv *s, char *out, size_t cap) {
    bool g = s->g_known;
    const char *user = g ? s->g.user : s->user, *host = g ? s->g.host : s->alias[0] ? s->alias : s->host;
    int port = g ? s->g.port : s->port;
    bool v6 = strchr(host, ':') != NULL;
    char p[16] = "";
    if (port && port != 22) yb_snprintf(p, sizeof p, ":%d", port);
    yb_snprintf(out, cap, "%s%s%s%s%s%s", user, *user ? "@" : "", v6 && *p ? "[" : "", host, v6 && *p ? "]" : "", p);
}

void yc_srv_changed(const yc_srv *s) {
    if (s) yc_res_invalidate((yc_rkey){ RK_SERVER, 0, 0, s->id });
    yc_res_invalidate((yc_rkey){ RK_SERVERS, 0, 0, NULL });
    yc_res_invalidate((yc_rkey){ RK_HOME_SERVERS, 0, 0, NULL });
    yc_envs_servers_changed();
}

void yc_srv_reached(yc_srv *s, const yc_ssh_g *g) {
    (void)g;
    int64_t now = (int64_t)yb_now();
    bool again = now - s->last_at > 60;   /* (written once a minute at most: an agent's commands come one after another) */
    s->last_at = now;
    if (again) yc_srv_save();
    yc_srv_changed(s);
}

bool yc_srv_rule_add(yc_srv *s, const char *rule) {
    if (s->tag == YC_SRV_TAG_PRODUCTION) return false;
    for (int i = 0; i < s->nrules; i++) if (!strcmp(s->rules[i], rule)) return true;
    if (!s->rules) s->rules = yb_calloc(YC_SRV_RULES, sizeof *s->rules);
    if (s->nrules == YC_SRV_RULES) { free(s->rules[0]); memmove(s->rules, s->rules + 1, sizeof *s->rules * (YC_SRV_RULES - 1)); s->nrules--; }
    s->rules[s->nrules++] = yb_strdup(rule);
    yc_srv_save();
    yc_srv_changed(s);
    return true;
}

bool yc_srv_off_add(yc_srv *s, int64_t thread) {
    if (!yc_srv_off_put(s, thread)) return false;
    yc_srv_save();
    yc_srv_changed(s);
    return true;
}

void yc_srv_thread_gone(int64_t thread) {
    bool any = false;
    for (int k = 0; k < nsrvs; k++) {
        yc_srv *s = srvs[k];
        for (int i = 0; i < s->noff; i++) if (s->off[i] == thread) { s->off[i] = s->off[--s->noff]; any = true; yc_srv_changed(s); break; }
    }
    if (any) yc_srv_save();
    yc_sshjob_thread_gone(thread);
}

static int by_name(const void *a, const void *b) {
    const yc_srv *x = *(yc_srv *const *)a, *y = *(yc_srv *const *)b;
    if (!x->group[0] != !y->group[0]) return !x->group[0] ? 1 : -1;   /* those in no group last */
    int c = strcasecmp(x->group, y->group);
    if (!c) c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->id, y->id);
}

char *yc_res_servers_now(yc_rkey key, size_t *n, char **err) {
    (void)key; (void)err;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *top = yyjson_mut_obj(d), *a;
    yyjson_mut_doc_set_root(d, top);
    char machine[128];
    yc_computer_name(machine, sizeof machine, false);
    yyjson_mut_obj_add_strcpy(d, top, "machine", machine);
    yyjson_mut_obj_add_bool(d, top, "broken", broken);
    a = yyjson_mut_obj_add_arr(d, top, "servers");
    yc_srv *v[YC_SRV_MAX];
    memcpy(v, srvs, sizeof(yc_srv *) * (size_t)nsrvs);
    yb_qsort(v, (size_t)nsrvs, sizeof *v, by_name);
    for (int i = 0; i < nsrvs; i++) {
        const yc_srv *s = v[i], *j = s->jump[0] ? yc_srv_get(s->jump) : NULL;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, a);
        char login[YC_SSH_USER + YC_SSH_HOST + 16];
        yc_srv_login(s, login, sizeof login);
        yyjson_mut_obj_add_str(d, o, "id", s->id);
        yyjson_mut_obj_add_str(d, o, "name", s->name);
        yyjson_mut_obj_add_str(d, o, "alias", s->alias);
        yyjson_mut_obj_add_strcpy(d, o, "login", login);
        yyjson_mut_obj_add_int(d, o, "auth", s->auth);
        yyjson_mut_obj_add_str(d, o, "key", s->alias[0] && s->g_known ? s->g.key : s->key);
        yyjson_mut_obj_add_str(d, o, "jump", j ? j->name : s->alias[0] && s->g_known ? s->g.jump : "");
        yyjson_mut_obj_add_str(d, o, "group", s->group);
        yyjson_mut_obj_add_int(d, o, "tag", s->tag);
        yyjson_mut_obj_add_int(d, o, "level", s->level);
        yyjson_mut_obj_add_int(d, o, "projects", s->nprojects);
        yyjson_mut_obj_add_int(d, o, "last_at", s->last_at);
        yyjson_mut_obj_add_bool(d, o, "password", s->password != NULL);
        yyjson_mut_obj_add_int(d, o, "test", s->test.state);
    }
    char *out = written(d, false);
    *n = strlen(out);
    return out;
}

char *yc_res_server_now(yc_rkey key, size_t *n, char **err) {
    const yc_srv *s = yc_srv_get(key.path);
    if (!s) { *err = yb_strdup(YB_T("core-srv-gone")); return NULL; }
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *t;
    yyjson_mut_doc_set_root(d, o);
    srv_write(d, o, s);
    char login[YC_SSH_USER + YC_SSH_HOST + 16];
    yc_srv_login(s, login, sizeof login);
    yyjson_mut_obj_add_strcpy(d, o, "login", login);
    if (s->g_known) {
        yyjson_mut_obj_add_str(d, o, "user_now", s->g.user);
        yyjson_mut_obj_add_str(d, o, "host_now", s->g.host);
        yyjson_mut_obj_add_int(d, o, "port_now", s->g.port);
        yyjson_mut_obj_add_str(d, o, "key_now", s->g.key);
        yyjson_mut_obj_add_str(d, o, "jump_now", s->g.jump);
        yyjson_mut_obj_add_str(d, o, "proxy_now", s->alias[0] ? s->g.proxy : "");
        yyjson_mut_obj_add_str(d, o, "known_now", s->g.known);
    }
    const yc_srv *j = s->jump[0] ? yc_srv_get(s->jump) : NULL;
    yyjson_mut_obj_add_str(d, o, "jump_name", j ? j->name : "");
    yyjson_mut_obj_add_str(d, o, "keyprint", s->keyprint);
    yyjson_mut_obj_add_bool(d, o, "password", s->password != NULL);
    t = yyjson_mut_obj_add_obj(d, o, "test");
    yyjson_mut_obj_add_int(d, t, "state", s->test.state);
    yyjson_mut_obj_add_int(d, t, "why", s->test.why);
    yyjson_mut_obj_add_str(d, t, "line", s->test.line);
    yyjson_mut_obj_add_str(d, t, "print", s->test.print);
    yyjson_mut_obj_add_str(d, t, "os", s->test.os);
    yyjson_mut_obj_add_str(d, t, "who", s->test.who);
    yyjson_mut_obj_add_int(d, t, "sudo", s->test.sudo);
    yyjson_mut_obj_add_int(d, t, "at", s->test.at);
    yyjson_mut_obj_add_int(d, t, "ms", s->test.ms);
    char *out = written(d, false);
    *n = strlen(out);
    return out;
}

/* the names there now, a line each: the pool marks those it finds in the configuration */
char *yc_srv_aliases(void) {
    yb_buf b = { 0 };
    for (int i = 0; i < nsrvs; i++) if (srvs[i]->alias[0]) { yb_buf_puts(&b, srvs[i]->alias); yb_buf_puts(&b, "\n"); }
    char *s = yb_buf_take(&b);
    return s ? s : yb_strdup("");
}

static bool has_line(const char *lines, const char *w) {
    size_t n = strlen(w);
    for (const char *p = lines; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) if (!strncmp(p, w, n) && p[n] == '\n') return true;
    return false;
}

YC_RES_COMPUTE(yc_res_sshconf) {
    (void)root; (void)key; (void)err;
    yc_sshconf c = { 0 };
    char *path = yc_sshconf_path();
    yc_sshconf_walk(&c, path);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *a;
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "path", path ? path : "");
    yyjson_mut_obj_add_bool(d, o, "found", c.found);
    yyjson_mut_obj_add_int(d, o, "more", c.more);
    yyjson_mut_obj_add_bool(d, o, "match_exec", c.match_exec);
    yyjson_mut_obj_add_bool(d, o, "cut", c.cut);
    a = yyjson_mut_obj_add_arr(d, o, "names");
    for (int i = 0; i < c.n; i++) {
        yyjson_mut_val *x = yyjson_mut_arr_add_obj(d, a);
        yyjson_mut_obj_add_str(d, x, "name", c.names[i]);
        yyjson_mut_obj_add_bool(d, x, "have", has_line(extra, c.names[i]));
    }
    char *out = written(d, false);
    yc_sshconf_free(&c);
    free(path);
    *n = strlen(out);
    return out;
}

YC_RES_COMPUTE(yc_res_sshaddr) {
    (void)root; (void)extra;
    if (!yc_sshconf_name_ok(key.path)) { *err = yb_strdup(YB_T("core-srv-bad-host")); return NULL; }
    const char *cfg = getenv("YCODE_SSH_CONFIG");
    char *a[8], *txt = NULL;
    int k = 0;
    a[k++] = (char *)yc_ssh_program();
    a[k++] = "-G";
    if (cfg && *cfg) { a[k++] = "-F"; a[k++] = (char *)cfg; }
    a[k++] = "--";
    a[k++] = (char *)key.path;
    a[k] = NULL;
    yb_run_limits lim = yb_run_limits_now(), before = yb_run_limit(5.0, lim.cancel);
    int rc = yb_run_merged(NULL, a, &txt, 256u << 10);
    yb_run_limit_restore(before);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yc_ssh_g g;
    if (rc == 0 && txt && yc_ssh_g_read(txt, strlen(txt), &g)) {
        char *login = g.port && g.port != 22 ? yb_printf("%s@%s:%d", g.user, g.host, g.port) : yb_printf("%s@%s", g.user, g.host);
        yyjson_mut_obj_add_strcpy(d, o, "login", login);
        free(login);
        yyjson_mut_obj_add_strcpy(d, o, "key", g.key);
        yyjson_mut_obj_add_int(d, o, "keys", g.keys);
        yyjson_mut_obj_add_strcpy(d, o, "jump", g.jump);
        yyjson_mut_obj_add_strcpy(d, o, "proxy", g.proxy);
    } else {
        char line[300];
        yc_ssh_why(txt, txt ? strlen(txt) : 0, line, sizeof line, NULL, 0);
        yyjson_mut_obj_add_strcpy(d, o, "error", line[0] ? line : "ssh -G");
    }
    free(txt);
    char *out = written(d, false);
    *n = strlen(out);
    return out;
}

/* ---- "test the connection" (SV12): who, which system, whether sudo asks; nothing changed there ---- */

static const char TEST[] =
    "uname -sr; id -un; if command -v sudo >/dev/null 2>&1; then if sudo -n true 2>/dev/null; then echo sudo=3; else echo sudo=2; fi; else echo sudo=1; fi";

typedef struct { char id[24]; int64_t log; char out[2048]; size_t n; } test_job;

static void test_out(void *u, const char *b, size_t n) {
    test_job *t = u;
    if (n > sizeof t->out - 1 - t->n) n = sizeof t->out - 1 - t->n;
    memcpy(t->out + t->n, b, n);
    t->n += n;
}

static void test_done(void *u, const yc_sshend *e) {
    test_job *t = u;
    yc_srv *s = yc_srv_get(t->id);
    t->out[yb_utf8_trim(t->out, t->n)] = 0;
    int status = e->why == YC_SSH_OK ? YC_SRVLOG_DONE : e->why == YC_SSH_CANCELLED ? YC_SRVLOG_STOPPED : YC_SRVLOG_FAILED;
    yc_srvlog_end(t->log, status, e->exit, e->ms, (int64_t)t->n, t->out, t->n, NULL, 0, e->line);
    if (s) {
        s->test.run = NULL;
        s->test.state = e->why == YC_SSH_OK ? YC_SRV_TEST_OK : e->why == YC_SSH_CANCELLED ? YC_SRV_TEST_NONE : YC_SRV_TEST_FAILED;
        s->test.why = e->why;
        s->test.at = (int64_t)yb_now();
        s->test.ms = (int)e->ms;
        yb_snprintf(s->test.line, sizeof s->test.line, "%s", e->line);
        yb_snprintf(s->test.print, sizeof s->test.print, "%s", e->print);
        if (e->why == YC_SSH_OK) {
            char *a = t->out, *b = strchr(a, '\n'), *c = b ? strchr(b + 1, '\n') : NULL;
            s->test.sudo = 0;
            if (c) {
                yb_clean_line(s->test.os, sizeof s->test.os, a, (size_t)(b - a), sizeof s->test.os - 1);
                yb_clean_line(s->test.who, sizeof s->test.who, b + 1, (size_t)(c - b - 1), sizeof s->test.who - 1);
                if (!strncmp(c + 1, "sudo=", 5) && c[6] >= '1' && c[6] <= '3') s->test.sudo = c[6] - '0';
            }
        }
        yc_srv_changed(s);
    }
    free(t);
}

static void test_start(yc_srv *s) {
    if (s->test.run) return;
    test_job *t = yb_calloc(1, sizeof *t);
    yb_snprintf(t->id, sizeof t->id, "%s", s->id);
    yc_srvlog_row row = { .srv = s, .kind = YC_SRVLOG_TEST, .by = YC_SRVLOG_BY_PERSON, .text = TEST };
    t->log = yc_srvlog_begin(&row, YC_SRVLOG_RUNNING);
    const char *why = NULL;
    yc_sshrun_opts o = { .server = s->id, .command = TEST, .ncommand = sizeof TEST - 1, .seconds = 40, .out = test_out, .done = test_done, .u = t };
    s->test.line[0] = s->test.print[0] = 0;
    s->test.run = yc_sshrun_start(&o, &why);
    s->test.state = s->test.run ? YC_SRV_TEST_CONNECTING : YC_SRV_TEST_FAILED;
    if (!s->test.run) {
        s->test.why = YC_SSH_FAILED;
        yb_snprintf(s->test.line, sizeof s->test.line, "%s", why);
        yc_srvlog_end(t->log, YC_SRVLOG_FAILED, 0, 0, 0, NULL, 0, NULL, 0, why);
        free(t);
    }
    yc_srv_changed(s);
}

/* ---- CMD_SRV ---- */

static bool same_address(const yc_srv *a, const yc_srv *b) {
    return !strcmp(a->alias, b->alias) && !strcmp(a->user, b->user) && !strcmp(a->host, b->host) && a->port == b->port && a->auth == b->auth && !strcmp(a->key, b->key) && !strcmp(a->jump, b->jump);
}

static bool room(void) {
    if (broken) { yc_toast(YB_T("core-srv-broken"), 2); return false; }
    if (nsrvs >= YC_SRV_MAX) { yc_toast(YB_T("core-srv-full"), 2); return false; }
    return true;
}

static void set(const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *id = ya_jstr(o, "id"), *why = NULL;
    yc_srv *old = id_ok(id) ? yc_srv_get(id) : NULL;
    if (!id_ok(id)) { yyjson_doc_free(d); return; }
    if (broken) { yc_toast(YB_T("core-srv-broken"), 2); yyjson_doc_free(d); return; }
    if (!old && !room()) { yyjson_doc_free(d); return; }
    /* on a copy: a refused change leaves the server as it was */
    yyjson_mut_doc *c = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *co = yyjson_mut_obj(c);
    yyjson_mut_doc_set_root(c, co);
    yc_srv *s = srv_new(id);
    if (old) {
        srv_write(c, co, old);
        char *was = written(c, false);
        yyjson_doc *wd = yyjson_read(was, strlen(was), 0);
        why = srv_read(s, yyjson_doc_get_root(wd));
        yyjson_doc_free(wd);
        free(was);
    } else yyjson_mut_doc_free(c);
    if (!why) why = srv_read(s, o);
    yyjson_doc_free(d);
    if (why) { yc_toast(why, 2); srv_free(s); return; }
    if (!old) { srvs[nsrvs++] = s; yc_srv_save(); yc_srv_changed(s); return; }
    s->last_at = old->last_at;
    s->test = old->test;
    if (same_address(s, old)) {   /* (another address: what was known of the one before goes) */
        s->g = old->g;
        s->g_known = old->g_known;
        memcpy(s->keyprint, old->keyprint, sizeof s->keyprint);
        yc_secret_set(&s->password, old->password);
    } else {
        yc_sshrun_stop_server(old->id);
        yc_sshjob_server_changed(old->id);
        s->test.state = YC_SRV_TEST_NONE;
        s->last_at = 0;
    }
    for (int i = 0; i < nsrvs; i++) if (srvs[i] == old) srvs[i] = s;
    srv_free(old);
    yc_srv_save();
    yc_srv_changed(s);
}

static void del(const char *id) {
    yc_srv *s = yc_srv_get(id);
    if (!s || broken) return;
    for (int i = 0; i < nsrvs; i++) if (!strcmp(srvs[i]->jump, s->id)) { yc_toast(YB_T("core-srv-jump-used"), 2); return; }
    yc_sshrun_stop_server(id);
    yc_sshjob_server_changed(id);
    for (int i = 0; i < nsrvs; i++) if (srvs[i] == s) { memmove(srvs + i, srvs + i + 1, sizeof *srvs * (size_t)(nsrvs - i - 1)); nsrvs--; break; }
    yc_srv_changed(s);
    srv_free(s);
    yc_srv_save();
    yc_res_invalidate_kind(RK_SSHCONF);
}

static void import(const char *json, const char *group) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    size_t i, max;
    yyjson_val *x;
    int added = 0;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, max, x) {
        const char *name = yyjson_get_str(x);
        bool have = false;
        if (!yc_sshconf_name_ok(name)) continue;
        for (int k = 0; k < nsrvs; k++) have |= !strcmp(srvs[k]->alias, name);
        if (have) continue;
        if (!room()) break;
        unsigned char r[8];
        char id[24];
        if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) break;
        yb_snprintf(id, sizeof id, "s%02x%02x%02x%02x%02x%02x%02x%02x", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
        yc_srv *s = srv_new(id);
        put(&s->alias, name, YC_SSH_HOST - 1);
        put(&s->name, name, YC_SRV_FIELD);
        if (group) put(&s->group, group, YC_SRV_FIELD);
        srvs[nsrvs++] = s;
        added++;
    }
    yyjson_doc_free(d);
    if (!added) return;
    yc_srv_save();
    yc_srv_changed(NULL);
    yc_res_invalidate_kind(RK_SSHCONF);
}

void yc_srv_command(int op, const char *s1, const char *s2) {
    yc_srv *s = op == YC_SRV_TEST || op == YC_SRV_STOP || op == YC_SRV_FORGET ? yc_srv_get(s1) : NULL;
    if (op == YC_SRV_SET) set(s1);
    else if (op == YC_SRV_DELETE) del(s1);
    else if (op == YC_SRV_IMPORT) import(s1, s2);
    else if (!s) return;
    else if (op == YC_SRV_TEST) test_start(s);
    else if (op == YC_SRV_STOP) { if (s->test.run) yc_sshrun_stop(s->test.run); }
    else if (op == YC_SRV_FORGET) { yc_secret_set(&s->password, NULL); yc_sshjob_sudo_forget(s->id); yc_srv_changed(s); }
}

/* a project removed: no server is for its agents any more */
void yc_srv_project_gone(int64_t project) {
    bool any = false;
    for (int i = 0; i < nsrvs; i++)
        for (int k = 0; k < srvs[i]->nprojects; k++)
            if (srvs[i]->projects[k] == project) {
                srvs[i]->projects[k] = srvs[i]->projects[--srvs[i]->nprojects];
                k--;
                any = true;
                yc_srv_changed(srvs[i]);
            }
    if (any) yc_srv_save();
}

void yc_srv_shutdown(void) {
    yc_sshfile_shutdown();
    yc_sshjob_shutdown();
    yc_sshrun_shutdown();
    yc_sshask_shutdown();
}
