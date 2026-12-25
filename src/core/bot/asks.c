/* What a bot asks its owner (docs/design/bot/assistant.md BT7, BT5's "waiting to be agreed to"): a question of its own
 * (ask_owner), and an automation it may not make, change or delete by itself. A row of bot_asks each; the open ones are the
 * loop's list, the rest only the table's (RK_BOT_HOME shows both).
 *
 * A question does not hold its turn: the tool answers at once, the turn ends, and the answer comes later as a message of
 * the owner's into the same conversation (its bot's main one when that is gone), so a restart or a session put to sleep
 * loses nothing. It may be answered from its card in the conversation, "waiting for you", the owner's private chat on a
 * channel, or simply by writing in that conversation; the first counts. Nobody but the owner: a group's question goes to
 * the owner's own chat. Not answered in YC_ASK_DAYS days it expires, and the bot is told. */
#include "core/core_internal.h"
#include "core/bot/toolargs.h"
#include "core/mcp/owncall.h"
#include "core/store.h"
#include "core/res.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YC_ASKS_THREAD 3            /* questions open a conversation; past it refused, the bot told */
#define YC_ASKS_BOT 20              /* ... a bot */
#define YC_ASK_AUTOS_BOT 16         /* automations waiting a bot; past it refused */
#define YC_ASK_DAYS 14
#define YC_ASK_ANSWER_MAX (8u << 10)   /* an answer's bytes; past it cut */
#define ANSWER_HEAD "[ycode: your owner answers what you asked them"   /* the answer's message begins so (yc_asks_owner_spoke tells it by that) */

typedef struct yc_ask {
    int64_t id, bot, thread, created;
    int kind, from;                 /* from: YC_FROM_*, the turn that asked (a channel's: the answer's turn is answered there too) */
    char *question, *detail, *options, *payload;
    struct yc_ask *next;
} yc_ask;

static const char *const AGREE_OR_NOT[] = { "\xe5\x90\x8c\xe6\x84\x8f \xc2\xb7 Agree", "\xe4\xb8\x8d\xe8\xa6\x81 \xc2\xb7 No" };   /* (on a channel: both languages) */
static yc_ask *asks;   /* the open ones, oldest first */

static void ask_free(yc_ask *a) { free(a->question); free(a->detail); free(a->options); free(a->payload); free(a); }

static int count_of(int64_t bot, int64_t thread, int kind) {   /* thread 0: any */
    int n = 0;
    for (yc_ask *a = asks; a; a = a->next) n += a->bot == bot && (!thread || a->thread == thread) && (kind < 0 || a->kind == kind);
    return n;
}
int yc_asks_open(int64_t bot) { return count_of(bot, 0, -1); }

static void changed(int64_t bot) {
    yc_bot_home_changed(bot);
    yc_bot_changed(bot);
}

static yc_ask *add(int64_t id, int64_t bot, int64_t thread, int kind, int64_t created, const char *question, const char *detail, const char *options, const char *payload) {
    yc_ask *a = yb_calloc(1, sizeof *a);
    a->id = id; a->bot = bot; a->thread = thread; a->kind = kind; a->created = created;
    a->question = yb_strdup(question ? question : ""); a->detail = yb_strdup(detail); a->options = yb_strdup(options); a->payload = yb_strdup(payload);
    yyjson_doc *d = payload ? yyjson_read(payload, strlen(payload), 0) : NULL;
    a->from = (int)yyjson_get_sint(yyjson_obj_get(yyjson_doc_get_root(d), "from"));
    yyjson_doc_free(d);
    yc_ask **pp = &asks;
    while (*pp) pp = &(*pp)->next;
    *pp = a;
    return a;
}

static void on_row(void *u, const yc_ask_row *r) { (void)u; add(r->id, r->bot, r->thread, r->kind, r->created, r->question, r->detail, r->options, r->payload); }
void yc_asks_load(void) { yc_store_load_asks(on_row, NULL); }
void yc_asks_free(void) { while (asks) { yc_ask *a = asks; asks = a->next; ask_free(a); } }

void yc_asks_forget_bot(int64_t bot) {   /* (its rows: yc_store_bot_forget) */
    for (yc_ask **pp = &asks; *pp;) { yc_ask *a = *pp; if (a->bot == bot) { *pp = a->next; ask_free(a); } else pp = &a->next; }
}

/* taken out of the list, how it ended kept; the caller frees it */
static void close_ask(yc_ask *a, int state, const char *answer) {
    for (yc_ask **pp = &asks; *pp; pp = &(*pp)->next) if (*pp == a) { *pp = a->next; break; }
    yc_ask_row r = { .id = a->id, .bot = a->bot, .state = state, .answer = answer, .answered = yc_bot_now() };
    yc_store_ask_save(&r);
    changed(a->bot);
}

static yc_ask *ask_get(int64_t id) { for (yc_ask *a = asks; a; a = a->next) if (a->id == id) return a; return NULL; }

/* asked: kept, a card in the conversation, the owner told wherever they are */
static yc_ask *asked(yc_thread *t, int64_t bot, int kind, const char *said, const char *question, const char *detail, const char *options, const char *payload) {
    yc_ask_row r = { .bot = bot, .thread = t->id, .kind = kind, .question = question, .detail = detail, .options = options, .payload = payload, .created = yc_bot_now() };
    int64_t id = yc_store_ask_save(&r);
    yc_ask *a = add(id, bot, t->id, kind, r.created, question, detail, options, payload);
    if (kind != YC_ASK_QUESTION) yc_owncall_waits();
    if (!yc_owncall_card(t, YC_OWNCALL_ASK, id, kind == YC_ASK_QUESTION ? NULL : question)) {   /* (plan 25: on its call's row, else a note of its own) */
        char title[40];
        yb_snprintf(title, sizeof title, "ask:%lld", (long long)id);
        yc_add_note_titled(t, IT_INFO, title, said);
    }
    char *head = yc_t("core-bot-asks", yc_bot_name(bot), NULL);
    yc_bot_note(bot, t->id, head, kind == YC_ASK_QUESTION ? question : said, 1, true);
    free(head);
    changed(bot);
    return a;
}

char *yc_ask_tool(yc_thread *t, yyjson_val *args, bool *error) {
    int64_t bot = yc_bot_of_project(t->project);
    char *err = NULL, *json = yc_ask_args(args, &err);
    *error = true;
    if (!json) return err;
    if (count_of(bot, t->id, YC_ASK_QUESTION) >= YC_ASKS_THREAD || count_of(bot, 0, YC_ASK_QUESTION) >= YC_ASKS_BOT) {
        free(json);
        return yb_printf("Too many of your questions wait for an answer (%d a conversation, %d in all): decide what you can yourself, and end your turn.", YC_ASKS_THREAD, YC_ASKS_BOT);
    }
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    yyjson_val *o = yyjson_doc_get_root(d), *op = yyjson_obj_get(o, "options"), *x;
    const char *q = yyjson_get_str(yyjson_obj_get(o, "question")), *detail = yyjson_get_str(yyjson_obj_get(o, "detail"));
    char *options = op ? yyjson_val_write(op, 0, NULL) : NULL, from[32], *said = yc_t("core-ask-said", q, NULL);
    yb_snprintf(from, sizeof from, "{\"from\":%d}", t->turn_from);
    yc_ask *a = asked(t, bot, YC_ASK_QUESTION, said, q, detail, options, from);
    const char *names[YC_ASK_OPTIONS_MAX];
    int n = 0;
    size_t i, m;
    yyjson_arr_foreach(op, i, m, x) if (n < YC_ASK_OPTIONS_MAX) names[n++] = yyjson_get_str(x);
    char *text = yb_printf("%s%s%s", q, detail ? "\n\n" : "", detail ? detail : "");
    yc_botchan_ask(t, bot, a->id, text, names, n);
    char *out = yb_printf("Asked (question %lld). This turn ends here: do not wait or ask again, finish with a line saying what you wait for. The answer comes to you "
                          "in this conversation as a message; then go on.", (long long)a->id);
    free(text); free(options); free(said); free(json);
    yyjson_doc_free(d);
    *error = false;
    return out;
}

static char *auto_text(const yc_ask *a) {   /* "waiting: create "MR 120" (ask 5)" */
    yyjson_doc *d = yyjson_read(a->payload ? a->payload : "", a->payload ? strlen(a->payload) : 0, 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    const char *op = yyjson_get_str(yyjson_obj_get(o, "op"));
    char *out = yb_printf("%s \"%s\"", op ? op : "?", a->question);
    yyjson_doc_free(d);
    return out;
}

char *yc_asks_text(int64_t bot) {
    yb_buf b = { 0 };
    for (yc_ask *a = asks; a; a = a->next) {
        if (a->bot != bot || a->kind != YC_ASK_AUTO) continue;
        char *s = auto_text(a);
        yb_buf_puts(&b, s);
        yb_buf_puts(&b, "\n");
        free(s);
    }
    char *out = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    return out;
}

char *yc_ask_auto(yc_thread *t, int64_t bot, const char *op, int64_t id, const char *fields, bool check, bool *error) {
    *error = true;
    if (count_of(bot, 0, YC_ASK_AUTO) >= YC_ASK_AUTOS_BOT)
        return yb_printf("%d of your automations wait for your owner to agree already: do not make more until they have looked.", YC_ASK_AUTOS_BOT);
    char *payload = yb_printf("{\"op\":\"%s\",\"id\":%lld%s%s}", op, (long long)id, fields ? ",\"fields\":" : "", fields ? fields : "");
    *error = false;
    for (yc_ask *a = asks; a; a = a->next)
        if (a->bot == bot && a->kind == YC_ASK_AUTO && a->payload && !strcmp(a->payload, payload)) { free(payload); yc_owncall_waits(); return yb_strdup("That waits for your owner to agree already: nothing more to do."); }
    yyjson_doc *d = fields ? yyjson_read(fields, strlen(fields), 0) : NULL;
    const char *name = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "name")), *prompt = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "prompt")),
               *cmd = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "precheck"));
    if (!cmd || !*cmd) cmd = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "watch"));   /* (BR3; never both) */
    if (id) name = yc_auto_name(id);
    bool make = !strcmp(op, "create"), del = !strcmp(op, "delete");
    char *said = yc_t(make ? "core-ask-auto-new" : del ? "core-ask-auto-delete" : "core-ask-auto-change", name ? name : "?", NULL);
    yc_ask *a = asked(t, bot, YC_ASK_AUTO, said, name ? name : "?", NULL, NULL, payload);
    free(said);
    char *text = yb_printf("%s\n%s: %s%s%s%s%s", make ? "Wants to add an automation \xc2\xb7 \xe6\x83\xb3\xe5\xbb\xba\xe4\xb8\x80\xe4\xb8\xaa\xe8\x87\xaa\xe5\x8a\xa8\xe5\x8c\x96"
                                                  : del ? "Wants to delete an automation \xc2\xb7 \xe6\x83\xb3\xe5\x88\xa0\xe6\x8e\x89\xe4\xb8\x80\xe4\xb8\xaa\xe8\x87\xaa\xe5\x8a\xa8\xe5\x8c\x96"
                                                  : "Wants to change an automation \xc2\xb7 \xe6\x83\xb3\xe6\x94\xb9\xe4\xb8\x80\xe4\xb8\xaa\xe8\x87\xaa\xe5\x8a\xa8\xe5\x8c\x96",
                           yc_bot_name(bot), name ? name : "?", prompt ? "\n\n" : "", prompt ? prompt : "", cmd && *cmd ? "\n$ " : "", cmd && *cmd ? cmd : "");
    yc_botchan_ask(t, bot, a->id, text, AGREE_OR_NOT, 2);
    free(text);
    yyjson_doc_free(d);
    free(payload);
    return yb_strdup(check ? "Put to your owner: you do not have full access, so a command of yours (check, watch) runs only once they agree to it. It is not on yet; go on, or end your turn."
                           : "Put to your owner, as this turn is not one they began: it takes effect when they agree. Go on, or end your turn.");
}

/* BT9: who it is, in its own words, where its owner's stand (or in a turn not theirs): one open at a time, the newest */
void yc_ask_purpose(yc_thread *t, int64_t bot, const char *text) {
    for (yc_ask *a = asks, *next; a; a = next) {
        next = a->next;
        if (a->bot != bot || a->kind != YC_ASK_PURPOSE) continue;
        if (!strcmp(a->detail ? a->detail : "", text)) { yc_owncall_waits(); return; }
        close_ask(a, YC_ASKED_GONE, NULL);
        ask_free(a);
    }
    char *said = yc_t("core-ask-purpose", yc_bot_name(bot), NULL);
    yc_ask *a = asked(t, bot, YC_ASK_PURPOSE, said, yc_bot_name(bot), text, NULL, NULL);
    free(said);
    char *all = yb_printf("Wants to change who it is \xc2\xb7 \xe6\x83\xb3\xe6\x94\xb9\xe2\x80\x9c\xe5\xae\x83\xe6\x98\xaf\xe8\xb0\x81\xe2\x80\x9d\n%s\n\n%s", yc_bot_name(bot), text);
    yc_botchan_ask(t, bot, a->id, all, AGREE_OR_NOT, 2);
    free(all);
}

/* ---- answered ---- */
static void tell_asker(const yc_ask *a, const char *text) {   /* into its conversation, else its bot's main one, else a new one */
    yc_thread *t = yc_thread_get(a->thread);
    int64_t project = yc_bot_project(a->bot);
    if (t && (t->project != project || t->parent)) t = NULL;
    int from = t && yc_from_channel(a->from) ? a->from : YC_FROM_OWNER;
    if (!t) t = yc_bot_home_thread(a->bot);
    if (t) yc_bot_send(t, text, from);
    else if (project > 0) {
        t = yc_bot_new_thread_as(project, NULL, text, NULL, YC_FROM_OWNER, false);
        if (t) yc_bot_home_claim(t);
    }
}

static void answer_question(yc_ask *a, int how, int option, const char *text) {
    char *own = NULL;
    if (how == YC_ANSWER_REPLY && option >= 0) {
        yyjson_doc *d = a->options ? yyjson_read(a->options, strlen(a->options), 0) : NULL;
        own = yb_strdup(yyjson_get_str(yyjson_arr_get(yyjson_doc_get_root(d), (size_t)option)));
        yyjson_doc_free(d);
    } else if (how == YC_ANSWER_REPLY && text && *text) own = yb_strndup(text, yb_utf8_cut(text, strlen(text), YC_ASK_ANSWER_MAX));
    if (how == YC_ANSWER_REPLY && !own) return;   /* (nothing said) */
    char *msg = own ? yb_printf(ANSWER_HEAD " (question %lld: \"%s\")]\n\n%s", (long long)a->id, a->question, own)
                    : yb_printf(ANSWER_HEAD " (question %lld: \"%s\"): they put it aside without an answer. Decide yourself if you can do so safely; else leave that part, and say so in one line.]",
                                (long long)a->id, a->question);
    close_ask(a, own ? YC_ASKED_ANSWERED : YC_ASKED_REFUSED, own);
    tell_asker(a, msg);
    ask_free(a);
    free(msg); free(own);
}

static void answer_wanted(yc_ask *a, bool yes) {   /* an automation, who it is: agreed to or not */
    if (!yes) { close_ask(a, YC_ASKED_REFUSED, NULL); ask_free(a); return; }
    if (a->kind == YC_ASK_PURPOSE) { yc_bot_purpose_put(a->bot, a->detail); close_ask(a, YC_ASKED_ANSWERED, NULL); ask_free(a); return; }
    yyjson_doc *d = yyjson_read(a->payload ? a->payload : "", a->payload ? strlen(a->payload) : 0, 0);
    yyjson_val *o = yyjson_doc_get_root(d), *fields = yyjson_obj_get(o, "fields");
    const char *op = yyjson_get_str(yyjson_obj_get(o, "op"));
    int64_t id = yyjson_get_sint(yyjson_obj_get(o, "id")), made = 0;
    yc_thread *t = yc_thread_get(a->thread);
    const char *no = NULL;
    if (op && !strcmp(op, "delete")) {
        if (yc_auto_bot(id) == a->bot) { char *name = yb_strdup(yc_auto_name(id)); yc_auto_delete(id); yc_auto_card(t, id, name, "core-auto-deleted"); free(name); }
    } else if (!(no = id && yc_auto_bot(id) != a->bot ? "core-auto-gone" : yc_auto_put(id, a->bot, fields, true, &made))) {
        yc_auto_card(t, made, yc_auto_name(made), id ? "core-auto-changed" : "core-auto-made");
        if (!id || yyjson_obj_get(fields, "precheck") || yyjson_obj_get(fields, "check_when")) yc_auto_baseline(made);
    }
    if (no) {   /* (its time passed meanwhile, no room: said, and left to be refused; its automation gone: nothing left to agree to) */
        char *why = yc_t(no, NULL, NULL);
        yc_toast(why, 2);
        free(why);
        if (!strcmp(no, "core-auto-gone")) { close_ask(a, YC_ASKED_GONE, NULL); ask_free(a); }
    } else { close_ask(a, YC_ASKED_ANSWERED, NULL); ask_free(a); }
    yyjson_doc_free(d);
}

void yc_ask_answer(int64_t id, int how, int option, const char *text) {
    yc_ask *a = ask_get(id);
    if (!a) { yc_toast(YC_T("core-ask-answered"), 1); return; }   /* (from elsewhere, or expired) */
    if (a->kind == YC_ASK_QUESTION) { if (how == YC_ANSWER_REPLY || how == YC_ANSWER_DISMISS) answer_question(a, how, option, text); }
    else if (how == YC_ANSWER_ACCEPT || how == YC_ANSWER_REFUSE) answer_wanted(a, how == YC_ANSWER_ACCEPT);
}

/* a channel's button: one of its options (an automation's: agreed to, or not); its words, NULL: not open any more */
const char *yc_ask_choose(int64_t id, int option) {
    static char said[4 * YC_ASK_OPTION_MAX + 1];
    yc_ask *a = ask_get(id);
    if (!a || option < 0) return NULL;
    if (a->kind != YC_ASK_QUESTION) {
        if (option > 1) return NULL;
        answer_wanted(a, option == 0);
        return AGREE_OR_NOT[option];
    }
    yyjson_doc *d = a->options ? yyjson_read(a->options, strlen(a->options), 0) : NULL;
    const char *s = yyjson_get_str(yyjson_arr_get(yyjson_doc_get_root(d), (size_t)option));
    yb_snprintf(said, sizeof said, "%s", s ? s : "");
    yyjson_doc_free(d);
    if (!*said) return NULL;
    answer_question(a, YC_ANSWER_REPLY, option, NULL);
    return said;
}

/* its owner replied to the message a question went as (botchan.c): their words are its answer; false: not open, or it wants
 * a yes or a no (the buttons'; the words are then a message as any) */
bool yc_ask_reply(int64_t id, int64_t bot, const char *text) {
    yc_ask *a = ask_get(id);
    if (!a || a->bot != bot || a->kind != YC_ASK_QUESTION || !text || !*text) return false;
    answer_question(a, YC_ANSWER_REPLY, -1, text);
    return true;
}

/* the owner wrote in a conversation with questions open: that is their answer (the bot reads it as it is) */
void yc_asks_owner_spoke(yc_thread *t, const char *text) {
    if (!text || !strncmp(text, ANSWER_HEAD, sizeof ANSWER_HEAD - 1)) return;   /* (one of ours: its question is closed already, the others still wait) */
    for (yc_ask *a = asks, *next; a; a = next) {
        next = a->next;
        if (a->thread != t->id || a->kind != YC_ASK_QUESTION) continue;
        const char *own = !strncmp(text, "[ycode event:", 13) ? strstr(text, "]\n\n") : NULL;   /* (a channel's: its words after the line saying whose) */
        own = own ? own + 3 : text;
        char *said = yb_strndup(own, yb_utf8_cut(own, strlen(own), 400));
        close_ask(a, YC_ASKED_ANSWERED, said);
        ask_free(a);
        free(said);
    }
}

void yc_asks_tick(void) {
    int64_t old = yc_bot_now() - (int64_t)YC_ASK_DAYS * 86400;
    for (yc_ask *a = asks, *next; a; a = next) {
        next = a->next;
        if (a->created > old) continue;
        close_ask(a, YC_ASKED_EXPIRED, NULL);
        if (a->kind == YC_ASK_QUESTION) {
            char *msg = yb_printf("[ycode: your owner did not answer in %d days what you asked them (question %lld: \"%s\"). It is not open any more: decide yourself if you can do so safely, else leave it.]",
                                  YC_ASK_DAYS, (long long)a->id, a->question);
            yc_thread *t = yc_thread_get(a->thread);
            if (t && t->project == yc_bot_project(a->bot)) yc_bot_send(t, msg, YC_FROM_AUTO);
            free(msg);
        }
        ask_free(a);
    }
}
