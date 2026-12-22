/* May an agent do this on that server (ssh.h; servers.md SV7)? In this order: does its conversation see the server; does
 * the conversation only read; what the server's level says, with what is always asked (sudo) before it; a command allowed
 * for good before; else the person is asked, by a request of the core's own in the conversation (IT_PERMISSION, its token
 * "srv:<job>"). The agent has no part in it: its permission mode is not looked at but for "only reads", and nothing that
 * answers for a person (core.c yc_permission_auto) answers one. What runs is the job the request was made for. */
#include "core/ssh/ssh.h"
#include "core/ssh/ownssh.h"
#include "core/ssh/readonly.h"
#include <stdlib.h>
#include <string.h>

#define TOKEN "srv:"
#define UP_MAX 8   /* conversations up from one, by who started it */

bool yc_srvperm_token(const char *token) { return token && !strncmp(token, TOKEN, sizeof TOKEN - 1); }

static bool sees_here(const yc_thread *t, const yc_srv *s) {
    if (s->level == YC_SRV_LEVEL_OFF) return false;
    for (int i = 0; i < s->noff; i++) if (s->off[i] == t->id) return false;
    for (int i = 0; i < s->nprojects; i++) if (s->projects[i] == t->project) return true;
    return false;
}

/* one started by another sees no more than that one does */
bool yc_srvperm_sees(const yc_thread *t, const yc_srv *s) {
    for (int up = 0; t && up < UP_MAX; up++) {
        if (!sees_here(t, s)) return false;
        if (t->parent <= 0 && t->origin <= 0) return true;
        const yc_thread *o = yc_thread_get(t->parent > 0 ? t->parent : t->origin);
        if (!o) return true;   /* (deleted since) */
        t = o;
    }
    return false;
}

char *yc_srv_rule_text(const char *command, const char *cwd) {
    if (strchr(command, '\x1f') || (cwd && strchr(cwd, '\x1f'))) return NULL;
    return cwd && *cwd ? yb_printf("%s\x1f%s", command, cwd) : yb_strdup(command);
}

static bool ruled(const yc_srv *s, const yc_sshjob *j) {
    char *r = yc_srv_rule_text(j->text, j->cwd);
    bool yes = false;
    for (int i = 0; r && !yes && i < s->nrules; i++) yes = !strcmp(s->rules[i], r);
    free(r);
    return yes;
}

/* the command as the card shows it: what would not be seen, or would show other characters in another order, written out
 * ("\\x1b", "<U+202E>"), so nothing hides from who allows it */
static char *shown(const char *b, size_t n) {
    char *t = yc_ssh_text(b, n);
    yb_buf o = { 0 };
    char x[16];
    for (const unsigned char *p = (const unsigned char *)t; *p;) {
        if ((*p < 32 && *p != '\n' && *p != '\t') || *p == 127) { yb_snprintf(x, sizeof x, "\\x%02x", *p++); yb_buf_puts(&o, x); continue; }
        if (p[0] == 0xC2 && p[1] >= 0x80 && p[1] < 0xA0) { yb_snprintf(x, sizeof x, "<U+%04X>", p[1]); yb_buf_puts(&o, x); p += 2; continue; }
        if ((p[0] == 0xE2 && p[1] && p[2]) || (p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF)) {
            unsigned c = (unsigned)(p[0] & 15) << 12 | (unsigned)(p[1] & 63) << 6 | (p[2] & 63u);
            if ((c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF) { yb_snprintf(x, sizeof x, "<U+%04X>", c); yb_buf_puts(&o, x); p += 3; continue; }
        }
        yb_buf_append(&o, (const char *)p++, 1);
    }
    free(t);
    char *s = yb_buf_take(&o);
    return s ? s : yb_strdup("");
}

static char *title_of(const char *name, const char *command, bool sudo, bool input) {
    size_t len = strlen(command);
    while (len && (command[len - 1] == '\n' || command[len - 1] == '\r' || command[len - 1] == ' ')) len--;
    size_t line = strcspn(command, "\r\n"), n = yb_utf8_cut(command, len, 240);
    if (n > line) n = line;
    return yb_printf("%s %s %s%.*s%s", name, input ? "<" : "$", sudo ? "sudo " : "", (int)n, command, n < len ? " \xe2\x80\xa6" : "");
}

/* the request: what the card shows is this JSON (proto/msg.h YC_SRV_ASK_KEY), the command whole in it */
static bool ask(yc_thread *t, yc_sshjob *j, const yc_srv *s) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *top = yyjson_mut_obj(d), *o;
    yyjson_mut_doc_set_root(d, top);
    o = yyjson_mut_obj_add_obj(d, top, YC_SRV_ASK_KEY);
    char login[YC_SSH_USER + YC_SSH_HOST + 16];
    yc_srv_login(s, login, sizeof login);
    char *text = shown(j->text, j->ntext);
    yyjson_mut_obj_add_str(d, o, "server", s->name);
    yyjson_mut_obj_add_str(d, o, "login", login);
    yyjson_mut_obj_add_int(d, o, "tag", s->tag);
    yyjson_mut_obj_add_int(d, o, "kind", j->kind);
    yyjson_mut_obj_add_str(d, o, "command", text);
    if (j->cwd) yyjson_mut_obj_add_str(d, o, "cwd", j->cwd);
    if (j->why) yyjson_mut_obj_add_str(d, o, "why", j->why);
    yyjson_mut_obj_add_bool(d, o, "sudo", j->sudo);
    if (j->kind == YC_SRVLOG_INPUT) {
        const yc_sshjob *to = yc_sshjob_get(j->target);
        if (to) { char *x = shown(to->text, to->ntext); yyjson_mut_obj_add_strcpy(d, o, "into", x); free(x); }
        yyjson_mut_obj_add_bool(d, o, "eof", j->eof);
    }
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (!json || strlen(json) > YC_ASK_QUESTIONS) { free(json); free(text); return false; }
    char *rule = j->kind == YC_SRVLOG_EXEC && !j->sudo && s->tag != YC_SRV_TAG_PRODUCTION && !memchr(j->text, 0, j->ntext) ? yc_srv_rule_text(j->text, j->cwd) : NULL;
    char *options = yb_printf("[{\"optionId\":\"allow\",\"name\":\"%s\",\"kind\":\"allow_once\"},%s%s%s"
                              "{\"optionId\":\"deny\",\"name\":\"%s\",\"kind\":\"reject_once\"},{\"optionId\":\"off\",\"name\":\"%s\",\"kind\":\"reject_always\"}]",
                              "\\u0001core-allow-once", rule ? "{\"optionId\":\"always\",\"name\":\"" : "", rule ? "\\u0001core-srv-allow-always" : "",
                              rule ? "\",\"kind\":\"allow_always\"}," : "", "\\u0001core-reject", "\\u0001core-srv-off-here");
    free(rule);
    char token[32], *title = title_of(s->name, text, j->sudo, j->kind == YC_SRVLOG_INPUT);
    yb_snprintf(token, sizeof token, TOKEN "%d", j->id);
    j->state = YC_JOB_ASKED;
    yc_item *it = yc_ev_permission(t, title, json, options, token);
    j->item = it ? it->seq : 0;
    free(title);
    free(options);
    free(json);
    free(text);
    return true;
}

void yc_srvperm_begin(yc_thread *t, yc_sshjob *j) {
    const yc_srv *s = yc_srv_get(j->server);
    bool exec = j->kind == YC_SRVLOG_EXEC, reads = exec && yc_ssh_readonly(j->text, j->ntext, j->cwd);
    if (!s || !yc_srvperm_sees(t, s)) { yc_sshjob_refuse(j, YC_SRVLOG_REFUSED, YC_SRVLOG_BY_LEVEL, "There is no such server for this conversation.", NULL); return; }
    if (yc_thread_mode_rank(t) == 0 && !reads) {
        yc_sshjob_refuse(j, YC_SRVLOG_REFUSED, YC_SRVLOG_BY_LEVEL, "This conversation only reads (its mode): on servers only simple commands that read are run (df -h, systemctl status x, tail -n 100 file: one command, no pipes, no sudo). Not run.",
                         YB_T("core-srv-plan-mode"));
        return;
    }
    bool must = j->sudo && s->sudo_ask;
    if (!must && s->level == YC_SRV_LEVEL_ALL && s->tag != YC_SRV_TAG_PRODUCTION) { yc_sshjob_go(j, YC_SRVLOG_BY_LEVEL); return; }
    if (!must && s->level == YC_SRV_LEVEL_READ && reads) { yc_sshjob_go(j, YC_SRVLOG_BY_READONLY); return; }
    if (exec && !j->sudo && s->tag != YC_SRV_TAG_PRODUCTION && ruled(s, j)) { yc_sshjob_go(j, YC_SRVLOG_BY_RULE); return; }
    if (!ask(t, j, s)) yc_sshjob_refuse(j, YC_SRVLOG_REFUSED, YC_SRVLOG_BY_NOBODY, "It is too long to be shown whole to the person who allows it: put it into a script on the server in parts, or make it shorter.", NULL);
}

void yc_srvperm_withdraw(yc_thread *t, yc_sshjob *j) {
    yc_item *it = yc_item_get(t, j->item);
    if (!it || it->kind != IT_PERMISSION || it->resolved || !yc_srvperm_token(it->token)) return;
    it->resolved = 2;
    yb_replace(&it->output, "Withdrawn");
    free(it->token);
    it->token = NULL;
    yc_item_emit(t, it);
    yc_item_save(t, it);
    yc_permission_settled(t);
}

void yc_srvperm_answer(yc_thread *t, const char *token, const char *option) {
    yc_sshjob *j = yc_sshjob_get(atoi(token + sizeof TOKEN - 1));
    if (!j || j->state != YC_JOB_ASKED || j->thread != t->id) return;
    yc_srv *s = yc_srv_get(j->server);
    bool allow = option && (!strcmp(option, "allow") || !strcmp(option, "always"));
    if (allow && (!s || !yc_srvperm_sees(t, s))) {   /* turned off while it waited */
        yc_sshjob_refuse(j, YC_SRVLOG_REFUSED, YC_SRVLOG_BY_LEVEL, "The server is not for this conversation any more.", YB_T("core-srv-changed"));
        return;
    }
    if (allow) {
        if (!strcmp(option, "always") && j->kind == YC_SRVLOG_EXEC && !j->sudo && s->tag != YC_SRV_TAG_PRODUCTION) { char *r = yc_srv_rule_text(j->text, j->cwd); if (r) yc_srv_rule_add(s, r); free(r); }
        yc_sshjob_go(j, YC_SRVLOG_BY_PERSON);
        return;
    }
    bool off = option && !strcmp(option, "off");
    if (off && s) yc_srv_off_add(s, t->id);
    if (!option) yc_sshjob_refuse(j, YC_SRVLOG_STOPPED, YC_SRVLOG_BY_PERSON, "The person stopped it before it ran.", NULL);
    else if (yc_answer_reason) yc_sshjob_refuse(j, YC_SRVLOG_REFUSED, YC_SRVLOG_BY_NOBODY, yc_answer_reason, YB_T("core-srv-unanswered"));
    else yc_sshjob_refuse(j, YC_SRVLOG_REFUSED, YC_SRVLOG_BY_PERSON, off ? "The person refused this, and this conversation may not use that server any more." : "The person refused this. Do not try the same another way: say what you need, or ask what they would rather have.", NULL);
}

/* ---- in the conversation ---- */

char *yc_srvtool_title(const char *title, const char *input) {
    const char *at = title ? strstr(title, "ssh_") : NULL;
    if (!at || !strstr(title, YB_APP.id) || !input || input[0] != '{') return NULL;
    char name[16];
    size_t n = strspn(at, "abcdefghijklmnopqrstuvwxyz_");
    if (n >= sizeof name) return NULL;
    memcpy(name, at, n);
    name[n] = 0;
    if (!yc_srvtool_is(name)) return NULL;
    yyjson_doc *d = yyjson_read(input, strlen(input), 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    if (ya_jstr(o, "server") && yyjson_is_obj(yyjson_obj_get(o, "arguments"))) o = yyjson_obj_get(o, "arguments");
    const char *host = ya_jstr(o, "host"), *cmd = ya_jstr(o, "command"), *text = ya_jstr(o, "text");
    char *out = NULL;
    const yc_sshjob *j = !host ? yc_sshjob_get((int)yyjson_get_sint(yyjson_obj_get(o, "job"))) : NULL;
    if (host && cmd) out = title_of(host, cmd, yyjson_get_bool(yyjson_obj_get(o, "sudo")), false);
    else if (j && text && !strcmp(name, "ssh_input")) out = title_of(j->name, text, false, true);
    yyjson_doc_free(d);
    return out;
}

char *yc_srvtool_output(const char *output) {
    if (!output || output[0] != '{') return NULL;
    yyjson_doc *d = yyjson_read(output, strlen(output), 0);
    const char *x = ya_jstr(yyjson_arr_get_first(yyjson_obj_get(yyjson_doc_get_root(d), "content")), "text");
    char *t = yb_strdup(x);
    yyjson_doc_free(d);
    return t;
}

/* ---- an agent's own ssh (SV11) ---- */

static bool own_found(void *u, const char *host) {
    yc_srv **got = u;
    for (int i = 0; i < yc_srv_count() && !*got; i++) {
        yc_srv *s = yc_srv_at(i);
        if ((s->alias[0] && !strcmp(s->alias, host)) || (s->host[0] && !strcasecmp(s->host, host)) || (s->g_known && !strcasecmp(s->g.host, host))) *got = s;
    }
    return *got != NULL;
}
yc_srv *yc_srvperm_own(const char *command) {
    yc_srv *s = NULL;
    if (command && yc_srv_count()) yc_ownssh_hosts(command, strlen(command), own_found, &s);
    return s;
}

/* the command in a request's title or its input: "Bash: ssh web-1", "$ ssh web-1", {"command": "..."} (after the agent's reason) */
static yc_srv *own_in(const char *title, const char *detail) {
    const char *json = detail ? (detail[0] == '{' ? detail : strstr(detail, "\n\n{")) : NULL;
    yc_srv *s = NULL;
    if (json) {
        yyjson_doc *d = yyjson_read(json[0] == '{' ? json : json + 2, strlen(json[0] == '{' ? json : json + 2), 0);
        yyjson_val *c = yyjson_obj_get(yyjson_doc_get_root(d), "command"), *last = yyjson_is_arr(c) ? yyjson_arr_get_last(c) : NULL;   /* (["bash", "-lc", "..."]) */
        s = yc_srvperm_own(yyjson_get_str(last ? last : c));
        yyjson_doc_free(d);
    }
    if (!s && title) {
        size_t w = strcspn(title, ": \n");
        s = yc_srvperm_own(title[0] == '$' ? title + 1 : title[w] == ':' ? title + w + 1 : title);
    }
    return s;
}

/* said once a turn for a server: the conversations and servers said last */
static struct { int64_t thread; int turn; char server[24]; } told[16];
static int ntold;
static void own_note(yc_thread *t, const yc_srv *s, const char *id) {
    for (int i = 0; i < 16; i++) if (told[i].thread == t->id && told[i].turn == t->turn && !strcmp(told[i].server, s->id)) return;
    int at = ntold++ % 16;
    told[at].thread = t->id;
    told[at].turn = t->turn;
    yb_snprintf(told[at].server, sizeof told[at].server, "%s", s->id);
    char *note = yc_t(id, s->name, NULL);
    yc_add_note(t, IT_INFO, note);
    free(note);
}

bool yc_srv_own_asked(yc_thread *t, yc_item *it) {
    if (!yc_srv_count()) return false;
    yb_buf b = { 0 };
    yb_buf_append(&b, it->text.p ? it->text.p : "", it->text.len);
    char *detail = yb_buf_take(&b);
    yc_srv *s = own_in(it->title, detail);
    free(detail);
    if (!s) return false;
    if (s->own_ssh != YC_SRV_OWN_REFUSE) { own_note(t, s, "core-srv-own-tell"); return false; }
    char *why = yb_printf("On %s, use ycode's ssh_exec tool, not ssh, scp or rsync of your own: the person has set it so in YCode. Refused.%s", s->name,
                          yc_srvperm_sees(t, s) ? "" : " (This conversation has no access to that server; ask the person.)");
    yc_permission_refuse(t, it->seq, why);
    free(why);
    own_note(t, s, "core-srv-own-refused");
    return true;
}

void yc_srv_own_ran(yc_thread *t, const char *title, const char *input) {
    yc_srv *s = yc_srv_count() ? own_in(title, input) : NULL;
    if (s) own_note(t, s, "core-srv-own-ran");
}
