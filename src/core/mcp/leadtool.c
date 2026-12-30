/* leadtool.h */
#include "core/mcp/leadtool.h"
#include "core/group/group.h"
#include "core/lead/leads.h"
#include "core/mcp/owncall.h"
#include <stdlib.h>
#include <string.h>

#define OVER_SHOWN 20          /* worklist with done: the last ones */

/* The words were tried on real agents before they were built (docs/design/lead/lead.md, what was tried) */
#define STR(name, what) "\"" name "\":{\"type\":\"string\",\"description\":\"" what "\"}"
#define ITEM(said_more) \
    STR("title", "One line: the result, not the way to it.") "," \
    STR("said", "The person's own words that ask for it, copied exactly from their message, in their language: a sentence or a part of one. ycode looks them up; words you " \
        "changed are not found. Leave it out for what the person did not ask for." said_more) "," \
    STR("done", "What can be seen when it is finished, in one or two lines.") "," \
    STR("brief", "For the one who does it, who has not heard this conversation: where to look first, what was settled.") "," \
    "\"after\":{\"type\":\"array\",\"items\":{\"type\":[\"integer\",\"string\"]},\"description\":\"What must be finished first because this builds on it: numbers of items, or the ref of one " \
        "added in this call.\"}," \
    "\"touches\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"The folders or files it will change, from the repository's top, if you know them.\"}," \
    STR("who", "Who does it: a role or an agent. Leave it out for the list's own choice.") "," \
    "\"look\":{\"type\":\"boolean\",\"description\":\"true when only the person can say that it is right: how something looks, a text written for them.\"}," \
    "\"later\":{\"type\":\"boolean\",\"description\":\"true when the person wants it noted and not begun yet: it waits until they say so.\"}"
#define ADD_A \
    "\"add\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{" ITEM("") "," \
    STR("ref", "A short name for it in this call, for another one's after.")
#define PROJECT "," STR("project", "The member of the project group it is done in, by its name.")
#define ADD_B "},\"required\":[\"title\",\"done\"]}}"
#define ADD_B_GROUP "},\"required\":[\"title\",\"done\",\"project\"]}}"

/* Claude Code has the tools of a server looked up before they are first used, unless one says this of itself (2.1.355). The main conversation needs its own at every turn */
#define ALWAYS ",\"_meta\":{\"anthropic/alwaysLoad\":true}"

static const char LIST[] =
    ",{\"name\":\"worklist\",\"description\":\"This project's list of work: what is not finished, in order, each with what it waits for. id: that one whole. done: true for the 20 finished "
    "last.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"integer\",\"description\":\"An item's number.\"},\"done\":{\"type\":\"boolean\"}}}";

static const char SET[] =
    ",{\"name\":\"set_work\",\"description\":\"Change this project's list of work: several changes in one call, all of them made or none (then every mistake is named). The answer has the list as "
    "it is then. ycode gives each item, when its turn comes, a conversation and a worktree of its own, and writes to you when it is back.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{" ADD_A;
static const char SET_REST[] =
    ",\"change\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"integer\"}," ITEM(" In change: words to add to those that are there.") ","
    "\"place\":{\"type\":\"integer\",\"description\":\"Its place in the order, 1 is next.\"}},\"required\":[\"id\"]}},"
    "\"judge\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"integer\"},\"verdict\":{\"type\":\"string\",\"enum\":[\"pass\",\"return\"]},"
    STR("wrong", "With return: everything that is wrong, at once.") "," STR("watch", "With pass: small things to keep in mind.") "},\"required\":[\"id\",\"verdict\"]},"
    "\"description\":\"What you say to items that are back. One that is held up may be returned too: with how to go on; and one that passed or is merged, when it turns out not to hold (CI failed on it).\"},"
    "\"start\":{\"type\":\"array\",\"items\":{\"type\":[\"integer\",\"string\"]},\"description\":\"Items to do before all others, by number, or by the ref of one added in this call. Where the person "
    "starts the items (the list's first line): those they say to start. One that is held up starts again, with another conversation in the same worktree.\"},"
    "\"drop\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"integer\"},\"why\":{\"type\":\"string\"}},\"required\":[\"id\",\"why\"]},\"description\":\"Not to be done "
    "after all. What the person asked for only when they say so.\"},"
    "\"merge\":{\"type\":\"array\",\"items\":{\"type\":[\"integer\",\"string\"]},\"description\":\"Items that go into the main branch, by number, when the person says so: ones that passed, or pass in this call. "
    "ycode does it; the list says when it is in.\"},"
    STR("then", "With merge: what the person wants done once that is in, pushing it say. You are woken to do it then: end your turn.") ","
    "\"decided\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"integer\",\"description\":\"The item it is about, if one.\"}," STR("what", "What you decided.") ","
    STR("why", "Why.") "," STR("undo", "How it is changed back.") "},\"required\":[\"what\",\"why\",\"undo\"]},\"description\":\"What you decided for the person; they see each one.\"},"
    "\"run\":{\"type\":\"string\",\"enum\":[\"stop\",\"go\",\"auto\",\"hand\"],\"description\":\"How the list goes on from here, when the person says so. stop: nothing new starts for now (without their word too, "
    "when going on would do harm). go: it goes on. auto: items start by themselves. hand: the person starts each.\"}}}" ALWAYS "}";

static const char ADD_ONLY[] =
    ",{\"name\":\"set_work\",\"description\":\"Add to this project's list of work, which another conversation keeps: something the person wants on it, or something you saw that should be done and is not "
    "part of your task (once, when you are sure of it). It is done by another conversation, not by you. What the person did not ask for waits for their yes.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{" ADD_A;

/* How far an item is: Claude Code reports no plan of its own (2.1.355), so whoever does an item says it here, whatever agent it is */
static const char STEPS[] =
    ",{\"name\":\"set_steps\",\"description\":\"Your steps, and the one you are at: the person sees how far you are. Call it with your steps before you begin, and with at alone each time you go on to the next. "
    "When the steps turn out otherwise, give them all again.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"steps\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"All of them, in order, each a few words in the person's language: three to eight.\"},"
    "\"at\":{\"type\":\"integer\",\"description\":\"The number of the step you are at, 1 is the first; one more than there are when all are done.\"}},\"required\":[\"at\"]}" ALWAYS "}";

typedef enum { NOTHING, DOES, ADDS, KEEPS } part;

/* what t may do with its project's list. (A project group's members' own conversations: not the group's) */
static part part_of(const yc_thread *t, yc_lead **l) {
    *l = t ? yc_lead_of(t->project) : NULL;
    if (!*l) return NOTHING;
    if (yc_lead_keeps(t)) return KEEPS;
    if (yc_lead_work_of(t, NULL)) return DOES;
    /* one that was sent out has its task (as one that does an item has): what else they see goes into their account */
    if (t->driven > 0 || t->parent || t->errand || t->bot_low || yc_bot_of_project(t->project)) return NOTHING;
    return ADDS;
}

static bool is_steps(const char *name) { return !strcmp(name, "set_steps"); }
bool yc_leadtool_is(const char *name) { return !strcmp(name, "worklist") || !strcmp(name, "set_work") || is_steps(name); }

char *yc_leadtool_list(const yc_thread *t) {
    yc_lead *l;
    const part p = part_of(t, &l);
    if (p == NOTHING) return yb_strdup("");
    if (p == DOES) return yb_strdup(STEPS);
    const bool group = yc_group_is(l->project);
    return yb_printf("%s%s%s%s%s%s", LIST, p == KEEPS ? ALWAYS "}" : "}", p == KEEPS ? SET : ADD_ONLY, group ? PROJECT : "", group ? ADD_B_GROUP : ADD_B, p == KEEPS ? SET_REST : "}}}");
}

bool yc_leadtool_unasked(const yc_thread *t, const char *name) {
    yc_lead *l;
    const part p = yc_leadtool_is(name) ? part_of(t, &l) : NOTHING;
    if (p != (is_steps(name) ? DOES : KEEPS)) return false;
    char words[80];
    yb_snprintf(words, sizeof words, "mcp__ycode__%s ycode: %s", name, name);
    return !yc_still_ask(words);
}

static int64_t number(yyjson_val *v) {   /* 12, "12", "#12"; 0 none, -1 something else */
    if (!v || yyjson_is_null(v)) return 0;
    if (yyjson_is_int(v)) return yyjson_get_sint(v) > 0 ? yyjson_get_sint(v) : -1;
    const char *s = yyjson_get_str(v);
    char *end = NULL;
    const long long n = s ? strtoll(s + (*s == '#'), &end, 10) : 0;
    return n > 0 && end && !*end ? n : -1;
}

/* ---- set_steps ---- */

typedef struct { yyjson_mut_doc *d; yyjson_mut_val *plan; int64_t at; int n; char now[YC_WORK_STEP + 1]; } said_steps;   /* now: the words of the one at `at`, "" none is */

static void step(said_steps *p, const char *text, size_t len) {
    const size_t k = yb_utf8_cut(text, len, YC_WORK_STEP);
    if (!k) return;
    yyjson_mut_val *o = yyjson_mut_arr_add_obj(p->d, p->plan);
    p->n++;
    yyjson_mut_obj_add_strncpy(p->d, o, "content", text, k);
    yyjson_mut_obj_add_str(p->d, o, "status", p->n < p->at ? "completed" : p->n == p->at ? "in_progress" : "pending");
    if (p->n == p->at) yb_snprintf(p->now, sizeof p->now, "%.*s", (int)k, text);
}

/* as a driver reports a plan: it is on the conversation's own row, and from there the item's (yc_lead_planned) */
static char *set_steps(yc_thread *t, yyjson_val *args, bool *error) {
    yyjson_val *steps = yyjson_obj_get(args, "steps"), *x;
    const yc_work *w = yc_lead_work_of(t, NULL);
    const int64_t at = number(yyjson_obj_get(args, "at"));
    *error = true;
    if (steps && !yyjson_is_arr(steps)) return yb_strdup("steps is a list of short texts.");
    if (yyjson_arr_size(steps) > YC_WORK_STEPS) return yb_printf("%d steps at most: fewer, larger ones.", YC_WORK_STEPS);
    if (!steps && !w->steps) return yb_strdup("There are no steps yet: give them, with at.");
    said_steps p = { .d = yyjson_mut_doc_new(NULL), .at = at > 0 ? at : 1 };
    size_t i, max;
    p.plan = yyjson_mut_arr(p.d);
    yyjson_mut_doc_set_root(p.d, p.plan);
    yyjson_arr_foreach(steps, i, max, x) {
        const char *text = yyjson_get_str(x);
        if (text) text += strspn(text, " \t\r\n");
        if (text) step(&p, text, strcspn(text, "\r\n"));
    }
    for (const char *s = steps ? NULL : w->steps; s && *s;) {   /* the ones it gave before: a mark, then the words */
        const size_t k = strcspn(s, "\n");
        if (k) step(&p, s + 1, k - 1);
        s += k + (s[k] != 0);
    }
    char *json = p.n ? yyjson_mut_write(p.d, 0, NULL) : NULL, *text;
    yyjson_mut_doc_free(p.d);
    if (!json) return yb_strdup("There is no step in it: a few words for each.");
    *error = false;
    yc_owncall_work(NULL, 0, 0, 0, p.now, NULL);
    if (p.at > p.n) text = yb_printf("All %d steps done.", p.n);
    else if (p.at < p.n) text = yb_printf("Step %d of %d. When you begin the next one, call it with at %d.", (int)p.at, p.n, (int)p.at + 1);
    else text = yb_printf("Step %d of %d, the last. When it is done, call it with at %d.", p.n, p.n, p.n + 1);
    yc_ev_plan(t, json);   /* (w->steps is another from here on) */
    free(json);
    return text;
}

/* ---- worklist ---- */

static char *worklist(yc_thread *t, yc_lead *l, yyjson_val *args, bool *error) {
    const int64_t id = number(yyjson_obj_get(args, "id"));
    const yc_lead_view v = yc_lead_view_for(t, l);
    if (id) {
        const yc_work *w = yc_lead_work(l, id);
        if (w) { yc_owncall_work(NULL, 0, 0, id, w->title, NULL); return yc_work_text(l, w, &v); }
        yc_work *over = NULL;
        if (id > 0 && yc_store_works_over(l->id, id, &over, 1)) {
            yc_owncall_work(NULL, 0, 0, id, over->title, NULL);
            char *s = yc_work_text(l, over, &v);
            yc_work_free(over);
            return s;
        }
        *error = true;
        return id < 0 ? yb_strdup("id is an item's number.") : yb_printf("There is no #%lld in this list.", (long long)id);
    }
    if (!yyjson_is_true(yyjson_obj_get(args, "done"))) return yc_lead_told(t, l);
    yc_work *over[OVER_SHOWN];
    const int n = yc_store_works_over(l->id, 0, over, OVER_SHOWN);
    char *s = yc_lead_over_text(over, n, &v);
    for (int i = 0; i < n; i++) yc_work_free(over[i]);
    return s;
}

/* ---- set_work ---- */

typedef struct {
    yc_thread *t;
    yc_lead *l;
    yc_lead_heard heard;       /* what the person said, once it is asked for */
    bool listened;
    char named[YC_WORK_CHANGES][80];   /* the roles and agents it gives work to */
    int nnamed;
} asker;

static int over(void *u, int64_t id) { return yc_store_work_state(((asker *)u)->l->id, id); }
static int64_t where(void *u, yyjson_val *item, char **no) { return yc_lead_where(((asker *)u)->l, item, no); }

static bool said(void *u, const char *words, int64_t *thread, int *seq) {
    asker *a = u;
    if (!a->listened) yc_lead_hear(&a->heard, a->l, a->t);
    a->listened = true;
    return yc_lead_heard_words(&a->heard, words, thread, seq);
}

static char *who(void *u, const char *name, char **no) {
    asker *a = u;
    char *json = yc_lead_who(name, no);
    if (!json) return NULL;
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    const char *role = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "role")), *agent = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "agent")), *id = role ? role : agent ? agent : "";
    if (yc_role_may_call(a->t, id, yc_thread_named(a->t, id))) {   /* (the person set it so: roles.c) */
        *no = yb_printf("who: \"%.*s\" is given work only when the person names it, or cannot do any now: leave who out, or name another", (int)yb_utf8_cut(name, strlen(name), 80), name);
        free(json);
        json = NULL;
    } else if (a->nnamed < YC_WORK_CHANGES) yb_snprintf(a->named[a->nnamed++], sizeof a->named[0], "%s", id);
    yyjson_doc_free(d);
    return json;
}

/* Of two things asked for in one message, Codex added one and said that the other is noted too: 4 times of 22, and 2 of 5 in ycode itself. Told this, it left one
 * out 2 times of 43, and said so (gpt-6-luna, low, 2026-12-27) */
#define MORE "\nOnly what is in this list is kept. Something else the person asked for that is not in it: add it now.\n"

#define ADDED_NAME 60          /* bytes of a title on the call's row: there for when the item is gone. (Twenty of them, all of quotes: 3 KB of the 4 a row may have, owncall.c) */

/* what it came to, on its row in the conversation; and, when the list woke this turn, on the message that did */
static void told(yc_thread *t, const yc_lead *l, const yc_lead_did *did) {
    static const char *const names[YC_DIDS] = { "add", "return", "pass", "merge", "again", "start", "change", "drop", "decide" };
    static const char *const runs[] = { [YC_RUN_STOP] = "stop", [YC_RUN_GO] = "go", [YC_RUN_HAND] = "hand", [YC_RUN_AUTO] = "auto" };
    int most = -1, all = did->run != 0;
    for (int k = 0; k < YC_DIDS; k++) { all += did->of[k].n; if (did->of[k].n && most < 0) most = k; }
    if (!all) return;
    yyjson_mut_doc *d = did->of[YC_DID_ADD].n ? yyjson_mut_doc_new(NULL) : NULL;
    char *items = NULL;
    if (d) {
        yyjson_mut_val *arr = yyjson_mut_arr(d);
        yyjson_mut_doc_set_root(d, arr);
        for (int i = 0; i < did->of[YC_DID_ADD].n; i++) {
            const yc_work *w = yc_lead_work(l, did->added[i]);
            yyjson_mut_val *one = yyjson_mut_arr_add_arr(d, arr);
            yyjson_mut_arr_add_sint(d, one, did->added[i]);
            yyjson_mut_arr_add_strncpy(d, one, w ? w->title : "", w ? yb_utf8_cut(w->title, strlen(w->title), ADDED_NAME) : 0);
        }
        items = yyjson_mut_write(d, 0, NULL);
        yyjson_mut_doc_free(d);
    }
    if (most < 0) yc_owncall_work(runs[did->run], 1, 0, 0, NULL, NULL);
    else yc_owncall_work(names[most], did->of[most].n, all - did->of[most].n, did->of[most].item, did->of[most].name, items);
    free(items);
    yc_lead_woke_did(t, did->of[YC_DID_PASS].n, did->of[YC_DID_RETURN].n + did->of[YC_DID_AGAIN].n, did->of[YC_DID_DROP].n);
}

static char *set_work(yc_thread *t, yc_lead *l, part p, yyjson_val *args, bool *error) {
    asker *a = yb_calloc(1, sizeof *a);
    a->t = t;
    a->l = l;
    const yc_change_ask ask = { .lead = l, .only_add = p != KEEPS, .person_spoke = yc_lead_person_spoke(t), .u = a, .over = over, .said = said, .where = where, .who = who };
    yb_buf no = { 0 }, lines = { 0 }, out = { 0 };
    yc_lead_did did;
    if (yc_lead_change(l, args, &ask, p == KEEPS ? YC_BY_LEAD : YC_BY_AGENT, &did, &no, &lines)) {
        for (int i = 0; i < a->nnamed; i++) yc_thread_named_started(t, a->named[i]);   /* J12: one the person named in their message has work now */
        told(t, l, &did);
        char *list = yc_lead_told(t, l);
        yb_buf_append(&out, lines.p ? lines.p : "", lines.len);
        yb_buf_puts(&out, "\n");
        yb_buf_puts(&out, list);
        free(list);
        if (did.of[YC_DID_ADD].n && p == KEEPS) yb_buf_puts(&out, MORE);
    } else {
        *error = true;
        yb_buf_puts(&out, "Nothing was changed:\n");
        for (size_t at = 0; at < no.len;) {
            const char *line = no.p + at, *end = memchr(line, '\n', no.len - at);
            const size_t n = end ? (size_t)(end - line) : no.len - at;
            yb_buf_puts(&out, "- ");
            yb_buf_append(&out, line, n);
            yb_buf_puts(&out, "\n");
            at += n + 1;
        }
    }
    yc_lead_heard_free(&a->heard);
    free(a);
    yb_buf_free(&no);
    yb_buf_free(&lines);
    return yb_buf_take(&out);
}

char *yc_leadtool_call(yc_thread *t, const char *name, yyjson_val *args, bool *error) {
    yc_lead *l;
    const part p = part_of(t, &l);
    *error = false;
    if (p == DOES && is_steps(name)) return set_steps(t, args, error);
    if (p > DOES && !is_steps(name)) return !strcmp(name, "worklist") ? worklist(t, l, args, error) : set_work(t, l, p, args, error);
    *error = true;
    if (is_steps(name)) return yb_strdup("set_steps is for a conversation that does an item of a project's list of work.");
    return yb_strdup(!t || !yc_lead_of(t->project) ? "This project has no list of work: the person begins one by making a conversation its main one."
                     : "This project's list of work is not for this conversation: do your own task, and put what else you see that should be done into your answer.");
}
