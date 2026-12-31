/* What is asked of the lists: by the clients (CMD_LEAD, CMD_WORK: the person themselves) and by set_work, whoever calls it (leads.h;
 * docs/design/lead/worklist.md WL2-WL4, lead.md LD5, LD9). It is read whole first; then done, then written, and only then is anyone
 * told of it: a conversation what is wrong with what it did, or what its item is now; one whose item is dropped is stopped. */
#include "core/lead/leads.h"
#include "core/core_internal.h"
#include "core/agent/roles.h"
#include "core/group/group.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ASKED_MOST (128u << 10)   /* bytes of a command's JSON; more is refused */

static bool runs(const yc_thread *t) { return t->status == TH_RUNNING || t->status == TH_STARTING; }

/* ---- what the arguments name ---- */

int64_t yc_lead_where(const yc_lead *l, yyjson_val *item, char **no) {
    yyjson_val *v = yyjson_obj_get(item, "project");
    const char *name = yyjson_get_str(v);
    const int64_t id = yyjson_is_int(v) ? yyjson_get_sint(v) : 0;
    if (!yc_group_is(l->project)) {
        const yc_project *p = yc_project_get(l->project);
        if ((!name && !id) || id == l->project || (name && p && p->name && !strcmp(name, p->name))) return l->project;
        *no = yb_strdup("project: this list is of one project: leave it out");
        return 0;
    }
    int64_t member[YC_GROUP_MEMBERS];
    const int n = yc_group_members(l->project, member);
    yb_buf names = { 0 };
    for (int i = 0; i < n; i++) {
        const yc_project *p = yc_project_get(member[i]);
        if (member[i] == id || (name && p && p->name && !strcmp(name, p->name))) { yb_buf_free(&names); return member[i]; }
        yb_buf_puts(&names, i ? ", \"" : "\"");
        yb_buf_puts(&names, p && p->name ? p->name : "");
        yb_buf_puts(&names, "\"");
    }
    char *all = names.len ? yb_buf_take(&names) : NULL;
    *no = all ? yb_printf("project: which repository it is done in, one of %s", all) : yb_strdup("project: this group has no projects yet");
    free(all);
    return 0;
}

char *yc_lead_who(const char *name, char **no) {
    const yc_role *r = yc_role_find(name);
    if (!r) r = yc_role_named(name);
    if (r && !yc_role_is_bot(r->id)) return yc_json_with(NULL, "role", r->id);
    const yc_agent *a = r ? NULL : yc_agent_find(name);
    for (int i = 0; !r && !a && (a = yc_agent_nth(i)); i++) if (a->disabled || !a->name || strcasecmp(a->name, name)) a = NULL;   /* (as people call it: case aside) */
    if (a) return yc_json_with(NULL, "agent", a->id);
    *no = r ? yb_strdup("who: a bot does no items: name a role or an agent") : yb_printf("who: there is no role or agent \"%.*s\" (list_roles names them)", (int)yb_utf8_cut(name, strlen(name), 80), name);
    return NULL;
}

/* who does it as the clients say it, an object: only what is known of it, and there. NULL: it is not (*why YC_LEADNO_*) */
static char *who_of(yyjson_val *o, int *why) {
    static const char *const keys[] = { "role", "agent", "model", "thought_level", "mode" };
    char *json = NULL;
    *why = YC_LEADNO_BAD;
    if (!yyjson_is_obj(o)) return NULL;
    const char *role = yyjson_get_str(yyjson_obj_get(o, "role")), *agent = yyjson_get_str(yyjson_obj_get(o, "agent"));
    if (!role == !agent) return NULL;
    *why = YC_LEADNO_WHO;
    if (role ? !yc_role_exists(role) || yc_role_is_bot(role) : !yc_agent_find(agent)) return NULL;
    *why = YC_LEADNO_BAD;
    for (int i = 0; i < 5; i++) {
        const char *v = yyjson_get_str(yyjson_obj_get(o, keys[i]));
        if (!v || !*v) continue;
        if (strlen(v) > 200) { free(json); return NULL; }
        char *more = yc_json_with(json, keys[i], v);
        free(json);
        json = more;
    }
    *why = YC_LEADNO_OK;
    return json;
}

/* ---- one that is finished, and spoken of again ---- */

/* Its conversation can go on only where it worked: that gone, another one does it */
static void can_go_on(yc_work *w) {
    const yc_thread *t = w->thread ? yc_thread_get(w->thread) : NULL;
    if (t && t->wt_state != YC_WT_MISSING && t->wt_state != YC_WT_DELETED) return;
    w->was = t ? t->id : 0;
    w->thread = 0;
}

yc_work *yc_lead_bring_back(yc_lead *l, int64_t id) {
    yc_work *w = NULL;
    if (l->nworks == YC_WORKS_MAX || yc_store_work_state(l->id, id) != YC_WORK_MERGED || !yc_store_works_over(l->id, id, &w, 1)) return NULL;
    w->told = w->nsaid;
    w->counted = w->tokens;
    w->place = l->nworks ? l->works[l->nworks - 1]->place + 1 : 1;
    can_go_on(w);
    return l->works[l->nworks++] = w;
}

/* those a change has the person's words for, and those returned: there, to be read against. (What is not changed after all is put away as it was) */
static void spoken_of(yc_lead *l, yyjson_val *args) {
    for (int k = 0; k < 2; k++) {
        yyjson_val *o;
        size_t i, n;
        yyjson_arr_foreach(yyjson_obj_get(args, k ? "judge" : "change"), i, n, o) {
            const char *s = yyjson_get_str(yyjson_obj_get(o, k ? "verdict" : "said"));
            if (i >= YC_WORK_CHANGES || !s || (k && strcmp(s, "return"))) continue;
            const int64_t id = yc_work_number(yyjson_obj_get(o, "id"));
            yc_work *w = id > 0 ? yc_lead_work(l, id) : NULL;
            if (w && w->state == YC_WORK_DONE) can_go_on(w);
            else if (!w && id > 0) yc_lead_bring_back(l, id);
        }
    }
}

/* ---- set_work ---- */

typedef struct { int64_t thread; char *say; const char *card; bool stop, gone; } deed;   /* once the list is written. gone: deleted (its worktree is only being made) */

/* the one at work on it is told what it is now. (One that does not know yet that it does an item: with that) */
static bool tells(const yc_work *w) { return w->untold && w->state == YC_WORK_DOING && w->thread && !(w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT | YC_WORKF_TELL)); }

/* It waited for the person's word, and has it: what its conversation is told. NULL: that does not know yet that it does an item, and is told all of it next */
static char *begun(yc_work *w) {
    if (w->flags & YC_WORKF_TELL) return NULL;
    char *s = yc_work_begin(w);
    w->untold = 0;
    w->told = w->nsaid;
    return s;
}

/* what came of one of the changes, a line for the agent that asked for it */
static void said_done(yb_buf *did, const yc_change *x, const yc_work *w, int was, bool held, bool stopped) {
    if (!did) return;
    const char *then = "";
    if (x->kind == YC_WC_DECIDED) {
        char *s = x->id ? yb_printf("noted what you decided (#%lld)\n", (long long)x->id) : yb_strdup("noted what you decided\n");
        yb_buf_puts(did, s);
        free(s);
        return;
    }
    switch (x->kind) {
    case YC_WC_ADD:
        then = w->state != YC_WORK_IDEA ? w->flags & YC_WORKF_LATER ? "added, and put off: it begins when the person says so" : "added" : x->said ? "added: the words in said are not in what the person wrote, so it waits for their yes" : "added: nobody asked for it, so it waits for the person's yes";
        break;
    case YC_WC_CHANGE:
        then = was == YC_WORK_IDEA && w->state != YC_WORK_IDEA ? "changed: the person asked for it, so it needs no yes any more"
             : held && (x->has & YC_WH_WHO) && w->state == YC_WORK_QUEUED ? w->flags & YC_WORKF_LATER ? "changed: another conversation takes it over, once the person says that it begins" : "changed: another conversation takes it over"
             : was == YC_WORK_DONE || was == YC_WORK_MERGED ? w->state == YC_WORK_DOING ? "goes on: its conversation is told what they said" : "goes on, with another conversation: the one that did it, or its worktree, is gone"
             : x->has == YC_WH_SAME ? "is as it was: that needs no change of it"
             : x->has & YC_WH_LATER ? w->flags & YC_WORKF_LATER ? "put off: it begins when the person says so" : "changed: it is put off no more"
             : tells(w) ? "changed: the one who does it is told" : "changed";
        break;
    case YC_WC_JUDGE:
        then = !x->pass && (was == YC_WORK_DONE || was == YC_WORK_MERGED) ? w->state == YC_WORK_DOING ? "returned, though it was finished: its conversation goes on with it" : "returned, though it was finished: the conversation that did it, or its worktree, is gone, so another one mends it"
             : x->pass ? w->state == YC_WORK_MERGED ? "passed: nothing of it is to be merged, it is finished" : w->flags & YC_WORKF_LAND ? "passed, and is being merged" : "passed" : w->state == YC_WORK_DOING ? "returned: its conversation goes on with it" : w->state == YC_WORK_QUEUED ? "returned once more: another conversation takes it over, in the same worktree" : "returned";
        break;
    case YC_WC_START: then = held && w->state == YC_WORK_DOING ? "begins: its conversation is told so" : held ? "starts again, with another conversation" : "set to start"; break;
    case YC_WC_MERGE: then = w->state == YC_WORK_MERGED ? "is finished: nothing of it was to be merged" : x->has == YC_WH_SAME ? w->then ? "is being merged already: you are woken to do the rest once it is in, so end your turn" : "is being merged already" : w->then ? "is being merged: you are woken to do the rest once it is in, so end your turn" : "is being merged, once your turn is over. You are NOT told when it is in. If the person asked for something after it as well (to push it), call set_work once more now, with both merge and then: then says what that is, and wakes you for it"; break;
    case YC_WC_DROP: then = stopped ? "dropped, and its conversation is stopped" : "dropped"; break;
    default: return;
    }
    char *s = yb_printf("#%lld %s\n", (long long)w->id, then);
    yb_buf_puts(did, s);
    free(s);
}

/* ... and counted. held: it did not go on by itself */
static void count(yc_lead_did *did, const yc_change *x, const yc_work *w, bool held) {
    static const int of[] = { [YC_WC_ADD] = YC_DID_ADD, [YC_WC_CHANGE] = YC_DID_CHANGE, [YC_WC_JUDGE] = YC_DID_RETURN, [YC_WC_START] = YC_DID_START, [YC_WC_DROP] = YC_DID_DROP, [YC_WC_DECIDED] = YC_DID_DECIDE, [YC_WC_MERGE] = YC_DID_MERGE };
    if (x->has == YC_WH_SAME) return;
    int k = of[x->kind];
    if (x->kind == YC_WC_JUDGE && x->pass) k = YC_DID_PASS;
    else if (held && (x->kind == YC_WC_START || (x->kind == YC_WC_CHANGE && (x->has & YC_WH_WHO)))) k = YC_DID_AGAIN;
    if (k == YC_DID_ADD) did->added[did->of[k].n] = w->id;
    if (!did->of[k].n++) {
        const char *name = w ? w->title : x->what;
        did->of[k].item = x->id;
        yb_snprintf(did->of[k].name, sizeof did->of[k].name, "%s", name ? name : "");
    }
}

/* what was changed of how the list goes on (mode: what it was), recorded. (With another mode it is not stopped any more: that says it) */
static void log_run(yc_lead *l, int mode, int whose) {
    if (l->mode != mode) { yc_lead_log(l, NULL, YC_WL_MODE, whose, l->mode, NULL); l->now->pause = yc_lead_paused(l); }
    yc_lead_log_pause(l, whose);
}

static void said_run(yb_buf *did, const yc_lead *l, int run, bool other) {
    if (!did || !run) return;
    yb_buf_puts(did, run == YC_RUN_AUTO ? "items start by themselves from now on\n" : run == YC_RUN_HAND ? "from now on an item waits until the person starts it\n"
                     : run == YC_RUN_GO ? other ? "the list goes on\n" : "the list was not stopped\n"
                     : yc_lead_paused(l) ? "the list is stopped: nothing new starts, what is being done is finished\n" : "nothing of this list starts by itself: there is nothing to stop\n");
}

bool yc_lead_change(yc_lead *l, yyjson_val *args, const yc_change_ask *ask, int whose, yc_lead_did *did, yb_buf *no, yb_buf *lines) {
    yc_changes c;
    memset(did, 0, sizeof *did);
    spoken_of(l, args);
    if (!yc_changes_read(args, ask, &c, no)) {
        yc_changes_free(&c);
        yc_lead_sweep(l);   /* (those that were brought back: as they were) */
        for (int i = 0; i < l->nworks; i++) if (l->works[i]->flags & YC_WORKF_LOOSE) { l->now->find = true; yc_lead_due(l); break; }   /* (it may be committed by now: the next call finds it so) */
        return false;
    }
    struct { int state; int64_t thread; bool halted, taken, making; } was[YC_WORK_CHANGES];
    for (int i = 0; i < c.n; i++) {
        const yc_work *w = c.c[i].id > 0 ? yc_lead_work(l, c.c[i].id) : NULL;
        was[i].state = w ? w->state : -1;
        was[i].thread = w ? w->thread : 0;
        was[i].halted = w && (w->flags & YC_WORKF_HALT);
        was[i].taken = w && (w->flags & YC_WORKF_TAKEN);
        was[i].making = w && w->making;
    }
    const int mode = l->mode, paused = yc_lead_paused(l);
    yc_changes_do(l, &c, yc_works_last(), (int64_t)time(NULL));
    did->run = l->mode != mode || yc_lead_paused(l) != paused ? c.run : 0;
    said_run(lines, l, c.run, did->run != 0);
    log_run(l, mode, whose);
    deed todo[2 * YC_WORK_CHANGES];
    yc_thread *keeper = l->thread ? yc_thread_get(l->thread) : NULL;
    int n = 0;
    for (int i = 0; i < c.n; i++) {
        const yc_change *x = &c.c[i];
        yc_work *w = yc_lead_work(l, x->id);
        if (x->kind == YC_WC_DECIDED) {   /* (it may be of an item that is over, or of none) */
            char *json = yc_json_with(NULL, "what", x->what ? x->what : "");
            const char *const more[2][2] = { { "why", x->why }, { "undo", x->undo } };
            for (int k = 0; k < 2; k++) if (more[k][1]) { char *s = yc_json_with(json, more[k][0], more[k][1]); free(json); json = s; }
            yc_lead_log(l, &(yc_work){ .id = x->id }, YC_WL_DECIDED, whose, 0, json);
            free(json);
            said_done(lines, x, NULL, 0, false, false);
            count(did, x, NULL, false);
            continue;
        }
        if (!w) continue;
        const bool held = was[i].state == YC_WORK_STUCK || was[i].halted || ((was[i].state == YC_WORK_BACK || was[i].state == YC_WORK_DONE) && !was[i].thread);
        const bool stops = x->kind == YC_WC_DROP && was[i].state == YC_WORK_DOING && was[i].thread && !was[i].taken;
        said_done(lines, x, w, was[i].state, held, stops && !was[i].making);   /* (before they are told: then nothing is untold) */
        count(did, x, w, held);
        switch (x->kind) {
        case YC_WC_ADD:
            yc_lead_log(l, w, YC_WL_ADDED, whose, w->source, NULL);
            if (w->flags & YC_WORKF_LATER) yc_lead_log(l, w, YC_WL_LATER, whose, 0, NULL);
            break;
        case YC_WC_CHANGE:
            if (x->has == YC_WH_SAME) break;
            if (was[i].state == YC_WORK_DONE || was[i].state == YC_WORK_MERGED) { yc_lead_log(l, w, YC_WL_MORE, whose, 0, x->said); break; }
            if (!(x->has & YC_WH_LATER) || (x->has & ~(unsigned)YC_WH_LATER)) yc_lead_log(l, w, YC_WL_CHANGED, whose, 0, NULL);
            if (x->has & YC_WH_LATER) yc_lead_log(l, w, w->flags & YC_WORKF_LATER ? YC_WL_LATER : YC_WL_READY, whose, 0, NULL);
            if (was[i].state == YC_WORK_IDEA && w->state != YC_WORK_IDEA) yc_lead_log(l, w, YC_WL_YES, whose, 0, NULL);
            if (held && (x->has & YC_WH_WHO) && w->state == YC_WORK_QUEUED && !(w->flags & YC_WORKF_LATER)) yc_lead_log(l, w, YC_WL_AGAIN, whose, 0, NULL);
            break;
        case YC_WC_JUDGE:
            if (keeper) yc_queue_unreport(keeper, w->id);   /* (its account came while the main conversation was at work, and it was looked at without) */
            yc_lead_log(l, w, x->pass ? YC_WL_PASSED : YC_WL_RETURNED, whose, 0, x->why);
            if (x->pass && w->state == YC_WORK_MERGED) yc_lead_log(l, w, YC_WL_MERGED, YC_BY_APP, 0, NULL);   /* (nothing of it is to be merged) */
            if (!x->pass && w->state == YC_WORK_QUEUED && !w->again) yb_replace(&w->report, x->why);   /* (the one who takes it over is told) */
            if (x->pass || w->state != YC_WORK_DOING) break;
            todo[n++] = (deed){ .thread = w->thread, .say = yc_work_word(w, x->why, ask->person), .card = ask->person ? NULL : YC_CARD_MORE };
            w->untold = 0;
            w->again = 0;
            w->told = w->nsaid;
            break;
        case YC_WC_START:
            if (w->state == YC_WORK_QUEUED) yc_lead_log(l, w, held ? YC_WL_AGAIN : YC_WL_GO, whose, 0, NULL);
            else if (held && w->state == YC_WORK_DOING) {
                yc_lead_log(l, w, YC_WL_GO, whose, 0, NULL);
                todo[n++] = (deed){ .thread = w->thread, .say = begun(w), .card = YC_CARD_MORE };
            }
            break;
        case YC_WC_DROP:
            if (keeper) yc_queue_unreport(keeper, w->id);
            yc_lead_log(l, w, YC_WL_DROPPED, whose, 0, x->why);
            if (stops) todo[n++] = (deed){ .thread = was[i].thread, .stop = !was[i].making, .gone = was[i].making };
            break;
        case YC_WC_MERGE:
            if (w->state == YC_WORK_MERGED && was[i].state == YC_WORK_DONE) yc_lead_log(l, w, YC_WL_MERGED, YC_BY_APP, 0, NULL);   /* (nothing of it was to be) */
            break;
        default: break;
        }
    }
    for (int i = 0; i < c.n; i++) {   /* those at work on it: what it is now. (Back, or stopped by the person: with what they are told next) */
        yc_work *w = yc_lead_work(l, c.c[i].id);
        if (!w || !tells(w) || n == 2 * YC_WORK_CHANGES) continue;
        todo[n++] = (deed){ .thread = w->thread, .say = yc_work_word(w, NULL, ask->person), .card = YC_CARD_MORE };
        w->untold = 0;
        w->again = 0;
        w->told = w->nsaid;
    }
    yc_changes_free(&c);
    yc_lead_save(l);
    for (int i = 0; i < n; i++) {
        yc_thread *t = yc_thread_get(todo[i].thread);
        if (t && todo[i].say) yc_work_say(t, todo[i].say, todo[i].card);
        if (t && todo[i].stop && (runs(t) || t->cap_wait)) yc_driven_stop(t);
        else if (t && todo[i].stop && t->nqueue) yc_queue_hold(t);   /* (it was about to begin) */
        if (t && todo[i].gone) yc_thread_delete(t);
        free(todo[i].say);
    }
    yc_lead_due(l);
    return true;
}

/* ---- the clients ---- */

void yc_lead_answer(int seq, int64_t project, int64_t item, int why, const char *files, int n) {
    yc_msg *r = yc_msg_new(EV_LEAD_DONE);
    r->seq = seq;
    r->project = project;
    r->ver = (uint64_t)item;
    r->i1 = why;
    r->i2 = n;
    r->s1 = yb_strdup(files);
    yc_emit(r);
}

static void answer(const yc_msg *m, int64_t item, int why) { yc_lead_answer(m->seq, m->project, item, why, NULL, 0); }

/* the main conversation from now on; what is being done goes on, and reports to it */
static int keep(int64_t project, int64_t thread) {
    yc_thread *t = thread ? yc_thread_get(thread) : NULL;
    if (thread && !t) return YC_LEADNO_GONE;
    if (t && (t->project != project || t->parent || t->errand || yc_bot_of_project(project) || yc_lead_work_of(t, NULL) || !yc_thread_can_dispatch(t))) return YC_LEADNO_KEEPER;
    yc_lead *l = t ? yc_lead_made(project) : yc_lead_of(project);
    if (!l) return t ? YC_LEADNO_GONE : YC_LEADNO_OK;   /* (none and no list: as it is) */
    if (l->thread == thread) return YC_LEADNO_OK;
    yc_thread *was = l->thread ? yc_thread_get(l->thread) : NULL;
    l->thread = thread;
    l->nstuck = 0;
    l->changed = true;
    yc_lead_ask_anew(l);
    yc_lead_log(l, NULL, YC_WL_KEEPER, YC_BY_PERSON, thread, NULL);
    yc_lead_log_pause(l, YC_BY_PERSON);
    for (int i = 0; i < l->nworks; i++) {
        yc_thread *x = l->works[i]->thread ? yc_thread_get(l->works[i]->thread) : NULL;
        if (!x || (l->works[i]->flags & YC_WORKF_TAKEN) || x->driven == thread) continue;
        x->driven = thread;
        yc_store_set_driven(x->id, thread);
        yc_emit_thread(x);
    }
    yc_lead_save(l);
    yc_lead_due(l);
    if (was) yc_emit_summary(was);
    if (t) yc_emit_summary(t);
    return YC_LEADNO_OK;
}

void yc_lead_keep(const yc_thread *t) { keep(t->project, t->id); }   /* (one that cannot is a conversation as any: EV_LEAD says who keeps it) */

static int set(int64_t project, const char *json) {
    yyjson_doc *d = json && strlen(json) <= ASKED_MOST ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d), *together = yyjson_obj_get(o, "together"), *lands = yyjson_obj_get(o, "lands"), *who = yyjson_obj_get(o, "who");
    int why = yyjson_is_obj(o) && (!together || (yyjson_is_int(together) && yyjson_get_sint(together) >= 1 && yyjson_get_sint(together) <= YC_LEAD_TOGETHER)) && (!lands || yyjson_is_bool(lands)) ? YC_LEADNO_OK : YC_LEADNO_BAD;
    char *by = why == YC_LEADNO_OK && who && !yyjson_is_null(who) ? who_of(who, &why) : NULL;
    yc_lead *l = why == YC_LEADNO_OK ? yc_lead_made(project) : NULL;
    if (why == YC_LEADNO_OK && !l) why = YC_LEADNO_GONE;
    if (l) {
        if (together) {   /* as many are done at once then: the places of all projects' agents too, where those are fewer (the settings' to lower again) */
            l->together = (int)yyjson_get_sint(together);
            const int most = yc_agents_most();
            char n[16];
            yb_snprintf(n, sizeof n, "%d", l->together);
            if (most > 0 && most < l->together) yc_settings_set("agents.startedAtOnce", n, 0);
        }
        if (lands) l->lands = yyjson_is_true(lands);
        if (who) { free(l->who); l->who = by; by = NULL; }
        l->changed = true;
        yc_lead_save(l);
        yc_lead_due(l);
    }
    free(by);
    yyjson_doc_free(d);
    return why;
}

/* how it goes on from now on: by itself or by hand, stopped or not */
static int run(int64_t project, int what, int how) {
    if (what == YC_LEADCMD_MODE && how != YC_LEAD_HAND && how != YC_LEAD_AUTO) return YC_LEADNO_BAD;
    yc_lead *l = yc_lead_made(project);
    if (!l) return YC_LEADNO_GONE;
    const int mode = l->mode;
    if (what == YC_LEADCMD_MODE) yc_lead_go_by(l, how);
    else yc_lead_pause(l, how != 0);
    log_run(l, mode, YC_BY_PERSON);
    yc_lead_save(l);
    yc_lead_due(l);
    return YC_LEADNO_OK;
}

void yc_lead_cmd(const yc_msg *m) {
    switch (m->i1) {
    case YC_LEADCMD_KEEPER: answer(m, 0, keep(m->project, m->thread)); break;
    case YC_LEADCMD_SET: answer(m, 0, set(m->project, m->s1)); break;
    case YC_LEADCMD_MODE: case YC_LEADCMD_PAUSE: answer(m, 0, run(m->project, m->i1, m->i2)); break;
    default: answer(m, 0, YC_LEADNO_BAD); break;
    }
}

/* The person changes the list: the same words as set_work's, theirs, so nothing is looked for in what they said */
typedef struct { yc_lead *l; int nobody; } asked;   /* nobody: YC_LEADNO_WHO, that agent or role is not there */
static int over(void *u, int64_t id) { return yc_store_work_state(((const asked *)u)->l->id, id); }
static bool said(void *u, const char *words, int64_t *thread, int *seq) { (void)u; (void)words; *thread = 0; *seq = 0; return true; }
static int64_t where(void *u, yyjson_val *item, char **no) { return yc_lead_where(((const asked *)u)->l, item, no); }
static char *who(void *u, const char *name, char **no) {   /* its id; or an object, with a model and the like */
    asked *a = u;
    char *json = NULL;
    if (*name == '{') {
        yyjson_doc *d = yyjson_read(name, strlen(name), 0);
        json = who_of(yyjson_doc_get_root(d), &a->nobody);
        yyjson_doc_free(d);
        if (!json) *no = yb_strdup("who");
    } else if (!(json = yc_lead_who(name, no))) a->nobody = YC_LEADNO_WHO;
    return json;
}

static int change(const yc_msg *m, int64_t *added) {
    yyjson_doc *d = m->s1 && strlen(m->s1) <= ASKED_MOST ? yyjson_read(m->s1, strlen(m->s1), 0) : NULL;
    yc_lead *l = d ? yc_lead_made(m->project) : NULL;
    int why = !d ? YC_LEADNO_BAD : !l ? YC_LEADNO_GONE : YC_LEADNO_OK;
    if (l) {
        asked a = { l, YC_LEADNO_OK };
        const yc_change_ask ask = { .lead = l, .person_spoke = true, .person = true, .u = &a, .over = over, .said = said, .where = where, .who = who };
        yb_buf no = { 0 };
        yc_lead_did did;
        const bool full = l->nworks + (int)yyjson_arr_size(yyjson_obj_get(yyjson_doc_get_root(d), "add")) > YC_WORKS_MAX;
        if (!yc_lead_change(l, yyjson_doc_get_root(d), &ask, YC_BY_PERSON, &did, &no, NULL)) why = a.nobody ? a.nobody : full ? YC_LEADNO_FULL : YC_LEADNO_BAD;
        *added = did.of[YC_DID_ADD].item;
        yb_buf_free(&no);   /* (in an agent's words: the window says it in its own) */
    }
    yyjson_doc_free(d);
    return why;
}

/* to the one who does it, as if written to it there; nobody does it any more: its item's, and another one takes it over */
static int say(yc_lead *l, yc_work *w, const char *text) {
    if (!text || !*text) return YC_LEADNO_BAD;
    if (w->state == YC_WORK_MERGED) {   /* it goes on with that */
        if (!yc_work_on(l, w, YC_WE_MORE)) return YC_LEADNO_NOW;
        yc_lead_log(l, w, YC_WL_MORE, YC_BY_PERSON, 0, text);
        if (!w->thread) {
            if (strlen(text) <= YC_WORK_SAID_MAX && w->nsaid < YC_WORK_SAIDS) w->said[w->nsaid++] = (yc_said){ yb_strdup(text), 0, 0 };
            return YC_LEADNO_OK;
        }
    }
    yc_thread *t = w->thread ? yc_thread_get(w->thread) : NULL;
    if (t && !w->making && !((w->flags & YC_WORKF_TELL) && w->was)) {   /* (one that has not been told what it is about yet: as one being made) */
        char *s = yc_work_word(w, text, true);
        w->untold = 0;
        w->again = 0;
        w->told = w->nsaid;
        yc_work_say(t, s, NULL);
        free(s);
        return YC_LEADNO_OK;
    }
    if (strlen(text) > YC_WORK_SAID_MAX || w->nsaid == YC_WORK_SAIDS) return YC_LEADNO_BAD;
    if (!yc_work_on(l, w, YC_WE_AGAIN)) return YC_LEADNO_NOW;
    w->said[w->nsaid++] = (yc_said){ yb_strdup(text), 0, 0 };
    yc_lead_log(l, w, YC_WL_AGAIN, YC_BY_PERSON, 0, NULL);
    return YC_LEADNO_OK;
}

/* its repository's setup may be run, this one, word for word: for all that wait for it, in every list */
static int agree(int64_t project, const char *command, const char *shown) {
    if (!command || !shown || strcmp(command, shown)) return YC_LEADNO_NOW;   /* (it is another one by now: they are to see that one) */
    char *cmd = yb_strdup(command);   /* (an item's own: it goes below) */
    yc_store_consent(project, YC_CONSENT_SETUP, cmd);
    for (yc_lead *l = yc_leads_all(); l; l = l->next)
        for (int i = 0; i < l->nworks; i++) {
            yc_work *w = l->works[i];
            if (w->project != project || !w->command || strcmp(w->command, cmd)) continue;
            yb_replace(&w->command, NULL);
            yc_lead_log(l, w, YC_WL_AGREED, YC_BY_PERSON, 0, cmd);
            yc_lead_due(l);
        }
    free(cmd);
    return YC_LEADNO_OK;
}

void yc_work_cmd(const yc_msg *m) {
    static const struct { int event, log; } plain[] = {
        [YC_WORKCMD_YES] = { YC_WE_YES, YC_WL_YES }, [YC_WORKCMD_LATER] = { YC_WE_LATER, YC_WL_LATER }, [YC_WORKCMD_READY] = { YC_WE_READY, YC_WL_READY },
        [YC_WORKCMD_LOOKED] = { YC_WE_LOOKED, YC_WL_LOOKED }, [YC_WORKCMD_MERGED] = { YC_WE_MERGED, YC_WL_MERGED } };
    int64_t id = (int64_t)m->ver;
    if (m->i1 == YC_WORKCMD_HAND) { yc_lead_hand_cmd(m); return; }   /* (answered once its folder has been looked at) */
    if (m->i1 == YC_WORKCMD_SET) {
        id = 0;
        const int why = change(m, &id);
        answer(m, id, why);
        return;
    }
    yc_lead *l = yc_lead_of(m->project);
    yc_work *w = l ? yc_lead_work(l, id) : NULL;
    if (l && !w && m->i1 == YC_WORKCMD_SAY && m->s1 && *m->s1) w = yc_lead_bring_back(l, id);
    int why = YC_LEADNO_BAD;
    if (!w) why = YC_LEADNO_GONE;
    else if (m->i1 == YC_WORKCMD_SAY) why = say(l, w, m->s1);
    else if (m->i1 == YC_WORKCMD_LAND) {
        why = yc_work_on(l, w, YC_WE_LAND) ? YC_LEADNO_OK : (w->flags & YC_WORKF_LAND) && w->state == YC_WORK_DONE ? YC_LEADNO_OK : YC_LEADNO_NOW;   /* (being merged already: that is what was asked for) */
        if (why == YC_LEADNO_OK && m->i2 == 1) w->force = true;
        if (why == YC_LEADNO_OK && yc_work_over(w->state)) { w->ended = (int64_t)time(NULL); yc_lead_log(l, w, YC_WL_MERGED, YC_BY_APP, 0, NULL); yc_lead_then(l, w); }   /* (nothing of it was to be) */
    }
    else if (m->i1 == YC_WORKCMD_AGREE) why = agree(w->project, w->command, m->s1);
    else if (m->i1 > 0 && m->i1 < (int)(sizeof plain / sizeof plain[0]) && plain[m->i1].event) {
        const bool begins = m->i1 == YC_WORKCMD_READY && (w->flags & YC_WORKF_WAITS);
        why = yc_work_on(l, w, plain[m->i1].event) ? YC_LEADNO_OK : YC_LEADNO_NOW;
        if (why == YC_LEADNO_OK) {
            yc_lead_log(l, w, begins ? YC_WL_GO : plain[m->i1].log, YC_BY_PERSON, 0, NULL);
            yc_thread *t = begins ? yc_thread_get(w->thread) : NULL;
            char *say = t ? begun(w) : NULL;
            if (say) yc_work_say(t, say, YC_CARD_MORE);
            free(say);
            if (yc_work_over(w->state)) {
                w->ended = (int64_t)time(NULL);
                if (plain[m->i1].log != YC_WL_MERGED) yc_lead_log(l, w, YC_WL_MERGED, YC_BY_APP, 0, NULL);   /* (looked at, and nothing of it is to be merged) */
                if (w->state == YC_WORK_MERGED) yc_lead_then(l, w);
            }
        }
    }
    if (why == YC_LEADNO_OK) { yc_lead_save(l); yc_lead_due(l); }
    answer(m, id, why);
}

char *yc_lead_stays(const yc_thread *t, const yc_thread *by) {
    const yc_work *w = yc_lead_work_of(t, NULL);
    const char *why = w ? yc_work_stays(w) : NULL;
    return why && !yc_lead_person_spoke(by) ? yb_printf("Thread %lld does #%lld, and %s.", (long long)t->id, (long long)w->id, why) : NULL;
}

void yc_lead_goes(const yc_thread *t) {
    yc_lead *l = NULL;
    yc_work *w = yc_lead_work_of(t, &l);
    if (!w || !yc_work_stays(w) || (!yc_work_on(l, w, YC_WE_READY) && !yc_work_on(l, w, YC_WE_TURN))) return;
    yc_lead_log(l, w, YC_WL_GO, YC_BY_LEAD, 0, NULL);
    yc_lead_save(l);
    yc_lead_due(l);
}

/* ---- a conversation the person takes over ---- */

bool yc_lead_taken(yc_thread *t) {
    yc_lead *l = NULL;
    yc_work *w = yc_lead_work_of(t, &l);
    if (!w) return false;
    if (!yc_work_on(l, w, YC_WE_TAKE)) return true;
    w->job = 0;
    yc_lead_log(l, w, YC_WL_TAKEN, YC_BY_PERSON, 0, NULL);
    yc_lead_save(l);
    yc_lead_due(l);
    return true;
}

bool yc_lead_given(yc_thread *t) {
    yc_lead *l = NULL;
    yc_work *w = yc_lead_work_of(t, &l);
    if (!w) return false;
    if (!yc_work_on(l, w, w->state == YC_WORK_DOING ? YC_WE_GIVE_BUSY : YC_WE_GIVE)) return true;   /* (they worked on it: looked at as after any turn of its) */
    if (!runs(t) && t->last_end == YC_END_STOPPED) t->last_end = YC_END_DONE;   /* (they stopped it, then gave it back: that is not to wait for them) */
    yc_lead_log(l, w, YC_WL_GIVEN, YC_BY_PERSON, 0, NULL);
    yc_lead_save(l);
    yc_lead_due(l);
    return true;
}
