#include "client/cmds.h"
#include "client/views.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define STR_MAX (512u << 10)   /* a string field's most bytes (the prompt's text) */

static const char *str(yyjson_val *o, const char *k) {
    yyjson_val *v = yyjson_obj_get(o, k);
    return yyjson_is_str(v) && yyjson_get_len(v) <= STR_MAX && strlen(yyjson_get_str(v)) == yyjson_get_len(v) ? yyjson_get_str(v) : NULL;   /* (no NUL inside) */
}

static bool num(yyjson_val *o, const char *k, long long *out) {
    yyjson_val *v = yyjson_obj_get(o, k);
    if (yyjson_is_int(v)) { *out = yyjson_get_sint(v); return true; }
    return false;
}

/* an id the core gave: above 0 */
static bool id(yyjson_val *o, const char *k, int64_t *out) {
    long long v;
    if (!num(o, k, &v) || v <= 0) return false;
    *out = v;
    return true;
}

/* a JSON value written back as text: an array of strings (files) or an object of strings (options); NULL: not there */
static char *strings_json(yyjson_val *v, bool object, const char **why) {
    if (!v || yyjson_is_null(v)) return NULL;
    if (object ? !yyjson_is_obj(v) : !yyjson_is_arr(v)) { *why = "ycc-cmd-field"; return NULL; }
    size_t i, max;
    yyjson_val *x, *k;
    if (object) {
        yyjson_obj_foreach(v, i, max, k, x) if (!yyjson_is_str(x) && !yyjson_is_bool(x) && !yyjson_is_num(x)) { *why = "ycc-cmd-field"; return NULL; }
    } else {
        yyjson_arr_foreach(v, i, max, x) if (!yyjson_is_str(x)) { *why = "ycc-cmd-field"; return NULL; }
    }
    char *s = yyjson_val_write(v, 0, NULL);
    if (!s) abort();
    char *out = yb_strdup(s);
    free(s);
    return out;
}

static yc_msg *msg(int kind) { yc_msg *m = yc_msg_new(kind); if (!m) abort(); return m; }

const char *ycc_cmd_parse(const char *json, size_t n, ycc_op *out) {
    memset(out, 0, sizeof *out);
    if (!json || n > YCC_CMD_MAX) return "ycc-cmd-too-long";
    yyjson_doc *d = yyjson_read(json, n, 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *op = yyjson_is_obj(o) ? str(o, "op") : NULL;
    const char *why = NULL;
    int64_t t = 0, p = 0;
    long long v = 0;
    yc_msg *m = NULL;
    if (!op) why = "ycc-cmd-bad";
    else if (!strcmp(op, "prompt")) {
        const char *text = str(o, "text");
        if (!id(o, "thread", &t) || !text) why = "ycc-cmd-field";
        else {
            m = msg(CMD_PROMPT);
            m->thread = t;
            m->i1 = yyjson_get_bool(yyjson_obj_get(o, "steer")) ? 1 : 0;   /* into the turn running (the drivers that can) */
            m->s1 = yb_strdup(text);
            m->s2 = strings_json(yyjson_obj_get(o, "files"), false, &why);
        }
    } else if (!strcmp(op, "new_thread")) {
        const char *agent = str(o, "agent");
        if (!id(o, "project", &p) || !agent || !*agent) why = "ycc-cmd-field";
        else {
            m = msg(CMD_NEW_THREAD);
            m->project = p;
            m->s1 = yb_strdup(agent);
            m->i1 = yyjson_get_bool(yyjson_obj_get(o, "worktree")) ? 1 : 0;
            m->s2 = yb_strdup(str(o, "text"));
            m->s3 = strings_json(yyjson_obj_get(o, "files"), false, &why);
            m->s4 = strings_json(yyjson_obj_get(o, "options"), true, &why);
        }
    } else if (!strcmp(op, "stop") || !strcmp(op, "force_stop")) {
        if (!id(o, "thread", &t)) why = "ycc-cmd-field";
        else { m = msg(op[0] == 's' ? CMD_CANCEL : CMD_FORCE_STOP); m->thread = t; }
    } else if (!strcmp(op, "permission")) {
        yyjson_val *opt = yyjson_obj_get(o, "option");
        if (!id(o, "thread", &t) || !num(o, "seq", &v) || v <= 0 || v > 0x7fffffff || (opt && !yyjson_is_null(opt) && !str(o, "option"))) why = "ycc-cmd-field";
        else { m = msg(CMD_PERMISSION); m->thread = t; m->seq = (int)v; m->s1 = yb_strdup(str(o, "option")); }
    } else if (!strcmp(op, "translate")) {   /* a reply translated (or its translation stopped) into a language */
        const char *lang = str(o, "lang");
        if (!id(o, "thread", &t) || !num(o, "seq", &v) || v <= 0 || v > 0x7fffffff || !lang || !*lang || strlen(lang) > 32) why = "ycc-cmd-field";
        else {
            m = msg(CMD_TRANSLATE); m->thread = t; m->seq = (int)v; m->s1 = yb_strdup(lang);
            m->i1 = yyjson_get_bool(yyjson_obj_get(o, "stop")) ? YC_TRANSLATE_STOP : YC_TRANSLATE_START;
        }
    } else if (!strcmp(op, "send_retry") || !strcmp(op, "send_original")) {   /* a message whose translation before sending failed */
        if (!id(o, "thread", &t) || !num(o, "seq", &v) || v <= 0 || v > 0x7fffffff) why = "ycc-cmd-field";
        else {
            m = msg(CMD_TRANSLATE); m->thread = t; m->seq = (int)v;
            m->i1 = !strcmp(op, "send_retry") ? YC_TRANSLATE_SEND_RETRY : YC_TRANSLATE_SEND_ORIGINAL;
        }
    } else if (!strcmp(op, "setting_set")) {   /* a setting the core keeps: its value as JSON (null: back to its default) */
        const char *k = str(o, "key");
        yyjson_val *val = yyjson_obj_get(o, "value");
        if (!k || !*k || strlen(k) > 128 || !val) why = "ycc-cmd-field";
        else {
            static int count;
            m = msg(CMD_SETTINGS_SET); m->s1 = yb_strdup(k); m->seq = ++count;
            m->s2 = yyjson_is_null(val) ? NULL : yyjson_val_write(val, 0, NULL);
        }
    } else if (!strcmp(op, "bg_stop")) {   /* a background task stopped by its agent (one marked stoppable) */
        const char *task = str(o, "id");
        if (!id(o, "thread", &t) || !task || !*task || strlen(task) >= YC_BG_ID) why = "ycc-cmd-field";
        else { m = msg(CMD_BG_STOP); m->thread = t; m->s1 = yb_strdup(task); }
    } else if (!strcmp(op, "set_agent")) {
        const char *agent = str(o, "agent");
        if (!id(o, "thread", &t) || !agent || !*agent) why = "ycc-cmd-field";
        else { m = msg(CMD_SET_AGENT); m->thread = t; m->s1 = yb_strdup(agent); m->s2 = yb_strdup(str(o, "model")); }
    } else if (!strcmp(op, "set_config")) {
        const char *cid = str(o, "id"), *val = str(o, "value");
        if (!id(o, "thread", &t) || !cid || !val) why = "ycc-cmd-field";
        else { m = msg(CMD_SET_CONFIG); m->thread = t; m->s1 = yb_strdup(cid); m->s2 = yb_strdup(val); }
    } else if (!strcmp(op, "mark")) {
        const char *what = str(o, "what");
        int w = !what ? -1 : !strcmp(what, "pin") ? YC_MARK_PIN : !strcmp(what, "archive") ? YC_MARK_ARCHIVE : !strcmp(what, "snooze") ? YC_MARK_SNOOZE : !strcmp(what, "unread") ? YC_MARK_UNREAD : -1;
        if (!id(o, "thread", &t) || w < 0 || !num(o, "value", &v) || v < 0 || v > 0x7fffffffll) why = "ycc-cmd-field";
        else { m = msg(CMD_THREAD_MARK); m->thread = t; m->i1 = w; m->seq = (int)v; }
    } else if (!strcmp(op, "seen")) {
        if (!id(o, "thread", &t) || !num(o, "turn", &v) || v < 0 || v > 0x7fffffff) why = "ycc-cmd-field";
        else { m = msg(CMD_THREAD_SEEN); m->thread = t; m->i1 = (int)v; }
    } else if (!strcmp(op, "quota_refresh")) {   /* {agent}: its quota asked now; none: every one (CMD_QUOTA) */
        m = msg(CMD_QUOTA); m->s1 = yb_strdup(str(o, "agent") ? str(o, "agent") : "");
    } else if (!strcmp(op, "worktree")) {   /* its worktree: {thread, do: retry, in_project, recreate, apply, update, merge_abort,
                                               setup_again, setup_skip; all (apply: its uncommitted changes too)} */
        static const char *const dos[] = { "", "retry", "in_project", "recreate", "apply", "update", "merge_abort", "setup_again", "setup_skip" };
        const char *what = str(o, "do");
        int w = 0;
        for (int i = 1; what && i < (int)(sizeof dos / sizeof dos[0]); i++) if (!strcmp(what, dos[i])) w = i;
        if (!id(o, "thread", &t) || !w) why = "ycc-cmd-field";
        else { m = msg(CMD_WORKTREE); m->thread = t; m->i1 = w; m->seq = w == YC_WT_APPLY && yyjson_get_bool(yyjson_obj_get(o, "all")) ? 1 : 0; }
    } else if (!strcmp(op, "delete_thread")) {   /* {thread, worktree: 0 keep it, 1 delete it (when it can be), 2 its branch too} */
        long long wv = 0;
        if (!id(o, "thread", &t)) why = "ycc-cmd-field";
        else {
            if (num(o, "worktree", &wv) && (wv < 0 || wv > 2)) wv = 0;
            m = msg(CMD_DELETE_THREAD); m->thread = t; m->i1 = (int)wv;
        }
    } else if (!strcmp(op, "save_file")) {   /* the simple editor's text whole: {root, path (in the folder), text} */
        const char *path = str(o, "path");
        yyjson_val *tv = yyjson_obj_get(o, "text");
        size_t tn = yyjson_is_str(tv) ? yyjson_get_len(tv) : 0;
        if (!id(o, "root", &t) || !path || !*path || !yyjson_is_str(tv) || tn > YCC_EDIT_BYTES
            || memchr(yyjson_get_str(tv), 0, tn)) why = "ycc-cmd-field";   /* (a message's string: no NUL in it) */
        else {
            m = msg(CMD_SAVE_FILE); m->thread = t; m->s1 = yb_strdup(path);
            m->s2 = yb_strndup(yyjson_get_str(tv), tn); m->i1 = (int)tn;
        }
    } else if (!strcmp(op, "revert")) {   /* back to just after a turn: {thread, turn, keep (the files stay), fresh (a new session)} */
        if (!id(o, "thread", &t) || !num(o, "turn", &v) || v < 0 || v > 0x7fffffff) why = "ycc-cmd-field";
        else {
            m = msg(CMD_REVERT); m->thread = t; m->i1 = (int)v;
            m->seq = (yyjson_get_bool(yyjson_obj_get(o, "keep")) ? 1 : 0) | (yyjson_get_bool(yyjson_obj_get(o, "fresh")) ? 2 : 0);
        }
    } else if (!strcmp(op, "reviewed")) {
        if (!id(o, "thread", &t) || !num(o, "turn", &v) || v < 0 || v > 0x7fffffff) why = "ycc-cmd-field";
        else { m = msg(CMD_REVIEWED); m->thread = t; m->i1 = (int)v; }
    } else if (!strcmp(op, "rename_thread")) {
        const char *title = str(o, "title");
        if (!id(o, "thread", &t) || !title) why = "ycc-cmd-field";
        else { m = msg(CMD_RENAME_THREAD); m->thread = t; m->s1 = yb_strdup(title); }
    } else if (!strcmp(op, "add_project")) {
        const char *path = str(o, "path");
        if (!path || !*path) why = "ycc-cmd-field";
        else { m = msg(CMD_ADD_PROJECT); m->s1 = yb_strdup(path); }
    } else if (!strcmp(op, "queue")) {
        const char *action = str(o, "action");
        int a = !action ? -1 : !strcmp(action, "remove") ? YC_QUEUE_REMOVE : !strcmp(action, "edit") ? YC_QUEUE_EDIT
              : !strcmp(action, "send_now") ? YC_QUEUE_SEND_NOW : !strcmp(action, "resume") ? YC_QUEUE_RESUME : -1;
        long long qid = 0;
        if (!id(o, "thread", &t) || a < 0 || (a != YC_QUEUE_RESUME && (!num(o, "id", &qid) || qid <= 0 || qid > 0x7fffffff)) || (a == YC_QUEUE_EDIT && !str(o, "text"))) why = "ycc-cmd-field";
        else { m = msg(CMD_QUEUE); m->thread = t; m->i1 = a; m->seq = (int)qid; m->s1 = yb_strdup(str(o, "text")); }
    } else if (!strcmp(op, "bot_answer")) {   /* what a bot asked: {id, how: reply (option: which, or text), dismiss, accept, refuse} */
        const char *how = str(o, "how"), *text = str(o, "text");
        int h = !how ? -1 : !strcmp(how, "reply") ? YC_ANSWER_REPLY : !strcmp(how, "dismiss") ? YC_ANSWER_DISMISS : !strcmp(how, "accept") ? YC_ANSWER_ACCEPT
              : !strcmp(how, "refuse") ? YC_ANSWER_REFUSE : -1;
        long long opt = -1;
        bool has = num(o, "option", &opt);
        if (!id(o, "id", &t) || h < 0 || (h == YC_ANSWER_REPLY && has && (opt < 0 || opt > 255)) || (h == YC_ANSWER_REPLY && !has && !(text && *text))) why = "ycc-cmd-field";
        else { m = msg(CMD_BOT_ANSWER); m->ver = (uint64_t)t; m->i1 = h; m->i2 = h == YC_ANSWER_REPLY && has ? (int)opt : -1; m->s1 = has ? NULL : yb_strdup(text); }
    } else if (!strcmp(op, "bot_memory")) {   /* a line for a bot's memory: {bot, id, take} */
        yyjson_val *take = yyjson_obj_get(o, "take");
        if (!id(o, "bot", &p) || !id(o, "id", &t) || t > 0x7fffffff || !yyjson_is_bool(take)) why = "ycc-cmd-field";
        else { m = msg(CMD_BOT_MEMORY); m->ver = (uint64_t)p; m->i1 = yyjson_get_bool(take) ? YC_MEMCMD_ACCEPT : YC_MEMCMD_DROP; m->i2 = (int)t; }
    } else if (!strcmp(op, "bot_skill_refuse")) {   /* a skill a bot wants to keep, not wanted: {bot, name, at (the version shown)} */
        const char *name = str(o, "name");
        long long at = 0;
        if (!id(o, "bot", &p) || !name || !*name || strlen(name) > 64 || !num(o, "at", &at) || at <= 0) why = "ycc-cmd-field";
        else { m = msg(CMD_BOT_SKILL); m->ver = (uint64_t)p; m->i1 = YC_BSKCMD_REFUSE; m->s1 = yb_strdup(name); m->thread = at; }
    } else if (!strcmp(op, "automation_on")) {   /* an automation that stopped itself, on again: {id} */
        if (!id(o, "id", &t)) why = "ycc-cmd-field";
        else { m = msg(CMD_AUTOMATION_SET); m->ver = (uint64_t)t; m->s1 = yb_strdup("{\"enabled\":true}"); }
    } else if (!strcmp(op, "pair")) {
        const char *link = str(o, "link");
        if (!link) why = "ycc-cmd-field";
        else { out->kind = YCC_OP_PAIR; out->a = yb_strdup(link); out->b = yb_strdup(str(o, "name")); out->c = yb_strdup(str(o, "config")); }
    } else if (!strcmp(op, "platform_add")) {
        const char *config = str(o, "config");
        if (!config) why = "ycc-cmd-field";
        else { out->kind = YCC_OP_PLATFORM_ADD; out->a = yb_strdup(config); }
    } else if (!strcmp(op, "env_add_direct")) {
        const char *host = str(o, "host"), *key = str(o, "key");
        if (!host || !*host || strlen(host) > 255 || strpbrk(host, " \t\r\n") || !key || strlen(key) != 64 || !num(o, "port", &v) || v <= 0 || v > 65535) why = "ycc-cmd-field";
        else {
            out->kind = YCC_OP_ENV_ADD;
            out->a = yb_printf("direct:%s:%lld:%s", host, v, key);
            out->b = yb_strdup(str(o, "name"));
        }
    } else if (!strcmp(op, "env_disconnect")) out->kind = YCC_OP_ENV_DISCONNECT;
    else if (!strcmp(op, "env_connect") || !strcmp(op, "env_remove") || !strcmp(op, "platform_forget") || !strcmp(op, "env_rename")) {
        const char *eid = str(o, "id"), *name = str(o, "name");
        bool rename = !strcmp(op, "env_rename");
        if (!eid || !*eid || (rename && (!name || !*name))) why = "ycc-cmd-field";
        else {
            out->kind = rename ? YCC_OP_ENV_RENAME : !strcmp(op, "env_connect") ? YCC_OP_ENV_CONNECT : !strcmp(op, "env_remove") ? YCC_OP_ENV_REMOVE : YCC_OP_PLATFORM_FORGET;
            out->a = yb_strdup(eid);
            out->b = rename ? yb_strdup(name) : NULL;
        }
    } else if (!strcmp(op, "reconnect")) out->kind = YCC_OP_RECONNECT;
    else if (!strcmp(op, "network_changed")) out->kind = YCC_OP_NETWORK;
    else if (!strcmp(op, "foreground")) {
        yyjson_val *on = yyjson_obj_get(o, "on");
        if (!yyjson_is_bool(on)) why = "ycc-cmd-field";
        else { out->kind = YCC_OP_FOREGROUND; out->n = yyjson_get_bool(on); }
    } else if (!strcmp(op, "desk_open")) {
        const char *want = str(o, "want");
        if (!num(o, "seq", &v) || v <= 0 || v > 0x7fffffff || !want || (strcmp(want, "screen") && strcmp(want, "files"))) why = "ycc-cmd-field";
        else { out->kind = YCC_OP_DESK; out->n = v; if (*want == 'f') out->a = yb_strdup(want); }
    } else if (!strcmp(op, "desk_cancel")) out->kind = YCC_OP_DESK_CANCEL;
    else if (!strcmp(op, "toast_done")) {
        if (!num(o, "id", &v)) why = "ycc-cmd-field";
        else { out->kind = YCC_OP_TOAST_DONE; out->n = v; }
    } else why = "ycc-cmd-unknown";
    yyjson_doc_free(d);
    if (why) { if (m) yc_msg_free(m); ycc_op_free(out); return why; }
    if (m) { out->kind = YCC_OP_CORE; out->msg = m; }
    return NULL;
}

void ycc_op_free(ycc_op *op) {
    if (op->msg) yc_msg_free(op->msg);
    free(op->a);
    free(op->c);
    free(op->b);
    memset(op, 0, sizeof *op);
}
