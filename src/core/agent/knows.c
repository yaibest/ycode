/* knows.h: what a conversation's session was told of itself, and what is said before a message when it is otherwise now */
#include "core/core_internal.h"
#include "core/bot/skillrule.h"
#include "core/group/group.h"
#include "core/store.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

/* The kinds. Of those told whole the sum is kept, of the others the text: only what changed in it is told */
enum { K_PART, K_RULES, K_LISTED, K_SKILLS, K_MEMORY, K_GROUP, K_N };
static const char *const KEY[K_N] = { "part", "rules", "listed", "skills", "memory", "group" };

typedef struct {
    char *of[K_N];                /* NULL: nothing of the kind, as far as is known */
    bool said;                      /* some of it came with a message: the session does not have it any more when it goes back */
} set;

struct yc_knows {
    set has, before, given;         /* its session, now; before the last message; its process, at its start */
    bool started;                   /* given is so (this process was started by this core, with instructions) */
    bool in;                        /* ... and it has said which session it is in */
    char *instruct;                 /* what goes among its instructions with the next turn, not asked for yet */
    bool unheard;                   /* the last message may not have got there */
};

yc_knows_stats yc_knows_count;

static void clear(set *s) {
    for (int k = 0; k < K_N; k++) free(s->of[k]);
    *s = (set){ 0 };
}

static void copy(set *to, const set *from) {
    set s = { .said = from->said };
    for (int k = 0; k < K_N; k++) s.of[k] = from->of[k] ? yb_strdup(from->of[k]) : NULL;
    clear(to);
    *to = s;
}

static bool same(const char *a, const char *b) { return a && b ? !strcmp(a, b) : a == b; }

/* ---- kept ---- */

static struct yc_knows *of(yc_thread *t) {
    if (t->knows) return t->knows;
    struct yc_knows *w = t->knows = yb_calloc(1, sizeof *w);
    if (t->id <= 0) return w;
    if (t->cut_off) { yc_knows_count.lost++; return w; }   /* (its turn was cut off when the app went: the last message may never have got there) */
    char *json = yc_store_told(t->id);
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    for (int k = 0; k < K_N; k++) {
        const char *s = yyjson_get_str(yyjson_obj_get(o, KEY[k]));
        if (s) w->has.of[k] = yb_strdup(s);
    }
    w->has.said = yyjson_get_bool(yyjson_obj_get(o, "said"));
    yyjson_doc_free(d);
    free(json);
    return w;
}

static void save(yc_thread *t) {
    if (t->id <= 0) return;
    const set *s = &t->knows->has;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    bool any = false;
    for (int k = 0; k < K_N; k++) if (s->of[k]) { yyjson_mut_obj_add_str(d, o, KEY[k], s->of[k]); any = true; }
    if (s->said) yyjson_mut_obj_add_bool(d, o, "said", true);
    char *json = any ? yyjson_mut_write(d, 0, NULL) : NULL;
    yc_store_set_told(t->id, json);   /* (nothing: no row) */
    t->cut_off = false;
    yyjson_mut_doc_free(d);
    free(json);
}

void yc_knows_free(yc_thread *t) {
    struct yc_knows *w = t->knows;
    if (!w) return;
    clear(&w->has); clear(&w->before); clear(&w->given);
    free(w->instruct);
    free(w);
    t->knows = NULL;
}

/* ---- as it is now ---- */

static bool over(const yc_thread *t, const char *driver) { return t->driver && !strcmp(t->driver->id, driver); }

static bool is_bot(const yc_thread *t) {   /* the bot itself in its own folder: not another role at work there, not in a worktree */
    const char *ref = t->worktree ? NULL : yc_bot_role(t->project);
    return ref && t->role && !strcmp(ref, t->role);
}

static char *sum_of(const char *s) {   /* FNV-1a */
    uint64_t h = 14695981039346656037u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211u;
    return yb_printf("%016llx", (unsigned long long)h);
}

/* text: of those that are told whole. A bot's memory and skills that are not read yet: unread, they stay as they were told */
static void as_it_is(yc_thread *t, set *now, char *text[K_N], bool unread[K_N]) {
    const bool bot = is_bot(t);
    const char *part = yc_role_background(t), *listed = over(t, "acp") ? yc_skills_role_list(t) : NULL;   /* (the others load a role's skills themselves) */
    const char *skills = bot ? yc_botskill_view(t) : NULL, *mem = bot ? yc_bot_memory_of(t) : NULL;
    for (int k = 0; k < K_N; k++) { text[k] = NULL; unread[k] = false; }
    if (part) text[K_PART] = yb_strdup(part);
    if (bot) text[K_RULES] = yc_bot_agents_md(yc_bot_name(yc_bot_of_project(t->project)));   /* (its CLI reads the file as a session begins; Claude Code is given it) */
    if (listed) text[K_LISTED] = yb_strdup(listed);
    for (int k = K_PART; k <= K_LISTED; k++) now->of[k] = text[k] ? sum_of(text[k]) : NULL;
    now->of[K_SKILLS] = skills ? yb_strdup(skills) : NULL;
    now->of[K_MEMORY] = mem ? yb_strdup(mem) : NULL;
    now->of[K_GROUP] = yc_group_told(t);
    unread[K_SKILLS] = bot && !skills;
    unread[K_MEMORY] = bot && !mem;
}

/* ---- told ---- */

static bool takes_again(const yc_thread *t) { return over(t, "pi"); }   /* what a later start gives reaches the session it goes on with */

void yc_knows_began(yc_thread *t, bool fresh) {
    struct yc_knows *w = of(t);
    char *text[K_N];
    bool unread[K_N];
    clear(&w->given);
    as_it_is(t, &w->given, text, unread);
    for (int k = 0; k < K_N; k++) free(text[k]);
    w->started = !over(t, "acp");   /* (that one's process is given nothing: its first message has it) */
    w->in = false;
    if (!fresh && t->session && !takes_again(t)) return;
    copy(&w->has, &w->given);
    copy(&w->before, &w->has);
    w->unheard = false;
    yb_replace(&w->instruct, NULL);
    save(t);
}

/* What is told whole. The words for a part that was changed were tried with the old one still in the system prompt: Claude's haiku, at low effort, kept to the new one in 18 of
 * 18 answers after it, and in 12 of 12 where it had answered that very question by the old one before (2026-12-27) */
static char *whole(int kind, bool changed, const char *text, bool bot) {
    switch (kind) {
    case K_PART:
        if (!text) return yb_strdup("[From ycode: the part you were given in this conversation holds no more: the person took it away. This is not a message of the person.]\n\n");
        if (bot) return yb_printf("[ycode: %s:\n\n%s]\n\n", changed ? "your owner changed who you are. This is not a message of theirs. From here on it is this, in place of what you were told before"
                                                                    : "who you are, as it stands now. This is not a message of your owner's", text);
        return yb_printf("[From ycode: %s:\n\n%s]\n\n", changed ? "your part in this conversation was changed. It is not a message of the person. From here on it is this, in place of what you were told before"
                                                                : "your part in this conversation, as it stands now. It is not a message of the person", text);
    case K_RULES:
        return text ? yb_printf("[ycode: the rules of your folder (AGENTS.md)%s:\n\n%s]\n\n", changed ? " are others now. In place of what you had" : ", as they are now", text) : NULL;
    default:
        return text ? yb_printf("[From ycode: skills of yours, as they are now (read a skill's file before you use it):\n%s]\n\n", text)
                    : yb_strdup("[From ycode: the skills you were told of at the start are not there any more.]\n\n");
    }
}

/* The same as instructions are written: nobody says it, it holds. (The words for a changed part: drv/codex.c tell_first says how they did) */
static char *plainly(int kind, bool changed, const char *text, char *said) {   /* said: as it is said in front of a message (taken) */
    char *s = NULL;
    if (kind == K_PART)
        s = !text ? yb_strdup("The instructions you were given for this conversation hold no more: the person took them away.")
                  : yb_printf("%s\n\n%s", changed ? "Your instructions for this conversation were changed. The earlier ones hold no more, whatever was answered by them so far. These hold now:"
                                                 : "Your instructions for this conversation, as they stand now:", text);
    else {   /* "[ycode: the members ... ]" -> "The members ..." */
        const char *from = strstr(said, "code: ") + strlen("code: ");
        size_t n = strlen(from) - strlen("]\n\n");
        while (n && from[n - 1] == '\n') n--;
        s = yb_strndup(from, n);
        if (*s >= 'a' && *s <= 'z') *s = (char)(*s - 'a' + 'A');
    }
    free(said);
    return s;
}

static char *news_of(yc_thread *t, int kind, const char *had, const char *is, const char *text) {   /* in front of a message; NULL nothing to say */
    switch (kind) {
    case K_SKILLS: return is ? yc_bsk_delta(had, is) : NULL;
    case K_MEMORY: return is ? yc_bot_memory_news(had, is) : NULL;
    case K_GROUP: return yc_group_news(t, had != NULL);
    default: return whole(kind, had != NULL, text, is_bot(t));
    }
}

char *yc_knows_news(yc_thread *t) {
    if (!t->session || (!t->drv && takes_again(t))) return NULL;   /* (it comes with its instructions) */
    struct yc_knows *w = of(t);
    copy(&w->before, &w->has);
    w->unheard = false;
    set now = { 0 };
    char *text[K_N];
    bool unread[K_N], other = false;
    as_it_is(t, &now, text, unread);
    yb_buf b = { 0 };
    for (int k = 0; k < K_N; k++) {
        char *had = w->has.of[k], *is = now.of[k];
        if (!unread[k] && !same(had, is)) {
            char *s = news_of(t, k, had, is, text[k]);
            if (s && t->driver->instructs) { s = plainly(k, had != NULL, text[k], s); if (b.len) yb_buf_puts(&b, "\n\n"); }
            if (s) { yb_buf_puts(&b, s); w->has.said = true; yc_knows_count.whole += !had; }
            free(s);
            w->has.of[k] = is;
            now.of[k] = had;   /* (freed below) */
            other = true;
        }
        free(text[k]);
    }
    clear(&now);
    if (other) save(t);
    if (b.len) yc_knows_count.told++;
    char *out = b.len ? yb_buf_take(&b) : NULL;
    yb_buf_free(&b);
    if (!t->driver->instructs) return out;
    free(w->instruct);
    w->instruct = out;
    return NULL;
}

char *yc_knows_instructed(yc_thread *t) {
    char *s = t->knows ? t->knows->instruct : NULL;
    if (s) t->knows->instruct = NULL;
    return s;
}

void yc_knows_unheard(yc_thread *t) {
    if (!t->knows) return;
    copy(&t->knows->has, &t->knows->before);
    t->knows->unheard = true;
    save(t);
}

void yc_knows_lost(yc_thread *t) {
    struct yc_knows *w = of(t);
    clear(&w->has);
    clear(&w->before);
    yc_knows_count.lost++;
    save(t);
}

void yc_knows_compacted(yc_thread *t) {
    struct yc_knows *w = of(t);
    if (!w->started) { yc_knows_lost(t); return; }
    copy(&w->has, &w->given);
    copy(&w->before, &w->has);
    save(t);
}

void yc_knows_session(yc_thread *t, bool other) {
    struct yc_knows *w = of(t);
    if (other && (w->in || !w->started)) yc_knows_compacted(t);
    w->in = true;
}

void yc_knows_back(yc_thread *t) { if (of(t)->has.said) yc_knows_lost(t); }   /* (else all of it is in its instructions, which it keeps) */

static void put(yc_thread *t, int kind, char *is) {   /* it was told in another way (taken) */
    struct yc_knows *w = of(t);
    if (same(w->has.of[kind], is)) { free(is); return; }
    free(w->has.of[kind]);
    w->has.of[kind] = is;
    w->has.said = true;
    save(t);
}

void yc_knows_memory(yc_thread *t, const char *view) { if (is_bot(t) && !of(t)->unheard) put(t, K_MEMORY, yb_strdup(view)); }
void yc_knows_group(yc_thread *t) { put(t, K_GROUP, yc_group_told(t)); }
