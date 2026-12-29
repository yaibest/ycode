/* The conversation that keeps a list (leads.h; docs/design/lead/lead.md LD6, worklist.md WL2): what its agent is told -- its part, with
 * its session's start or, once it has one, before a message, and in a line before each; the list, before a message, when it is other than it
 * was told last -- and what the person said in it, which is what an item may be asked for with. */
#include "core/lead/leads.h"
#include "core/core_internal.h"
#include "core/agent/errand.h"
#include "core/group/group.h"
#include "core/mcp/treetool.h"
#include <stdlib.h>
#include <string.h>

#define NEWS_MOST (4u << 10)      /* what is other than it was, line by line; past it the whole list */
#define HEARD_MESSAGES 200        /* of the person's, the newest, that an item's words are looked for in ... */
#define HEARD_BYTES (1u << 20)    /* ... and so much of them, with the words the list has already: older ones are not found */
#define HANDED_FIRST (3u << 10)   /* bytes of the first thing they said in one they hand over, at most: what it is about ... */
#define HANDED_LAST (3u << 9)     /* ... and of each of the last: where it stands. The rest is in the conversation */
#define HELD_MESSAGES 5           /* of the person's, the newest, that are looked at for a word to wait ... */
#define HELD_BYTES (8u << 10)     /* ... and so much of each */
#define FEW_CHARS 8               /* fewer ("yes", "do it") hold only for what is being talked of: the last message, and what was said since */

/* ---- its part, the list ---- */

bool yc_lead_keeps(const yc_thread *t) { return yc_lead_kept_by(t) && yc_thread_can_dispatch(t); }

char *yc_lead_brief(const yc_thread *t) { return yc_lead_keeps(t) ? yc_lead_role_text(yc_group_is(t->project), yc_errand_can()) : NULL; }

static const char *project_name(void *u, int64_t id) {
    (void)u;
    const yc_project *p = yc_project_get(id);
    return p ? p->name : NULL;
}

yc_lead_view yc_lead_view_for(const yc_thread *t, const yc_lead *l) {
    return (yc_lead_view){ .keeper = yc_lead_keeps(t) && l->thread == t->id, .project = yc_group_is(l->project) ? project_name : NULL, .words = yc_treetool_said };
}

char *yc_lead_told(yc_thread *t, const yc_lead *l) {
    const yc_lead_view v = yc_lead_view_for(t, l);
    char *s = yc_lead_text(l, &v);
    if (v.keeper) yb_replace(&t->list_seen, s);
    return s;
}

static int became(void *u, int64_t id) { return yc_store_work_state(((const yc_lead *)u)->id, id); }

static void part_told(yc_thread *t, int part) {
    if (t->part_told == part) return;
    t->part_told = part;
    if (t->id > 0) yc_store_set_part_told(t->id, part);
}

/* A project group's other words for one of its conversations ("make the changes yourself") are the opposite of its part, and its session may have begun
 * with either: they go with what is told here */
static char *its_part(yc_thread *t) {
    char *group = yc_group_brief(t), *part = yc_lead_brief(t);
    char *s = yb_printf("%s%s%s", group ? group : "", group ? "\n" : "", part);
    if (group) yc_knows_group(t);
    free(group);
    free(part);
    return s;
}

static char *no_part(yc_thread *t) {
    char *group = yc_group_brief(t);
    char *s = yb_printf("[From ycode: you no longer keep this project's list of work; the person changed that. What you were told about keeping it holds no more: "
                        "what the person asks for here, you do yourself%s%s]\n\n", group ? ", in this way.\n\n" : ".", group ? group : "");
    if (group) yc_knows_group(t);
    free(group);
    return s;
}

char *yc_lead_delta(yc_thread *t) {
    yc_lead *l = yc_lead_keeps(t) ? yc_lead_kept_by(t) : NULL;
    if (!t->session) yc_lead_unseen(t);   /* (one that is not there yet has seen nothing) */
    if (!l) {
        yb_replace(&t->list_seen, NULL);
        if (t->part_told == YC_PART_NONE || t->part_told == YC_PART_OVER) return NULL;
        part_told(t, YC_PART_OVER);
        return no_part(t);
    }
    char *part = t->session && t->part_told != YC_PART_KEEPS ? its_part(t) : NULL;   /* (a session that begins has it with its start: yc_session_instructions, yc_role_preamble) */
    part_told(t, YC_PART_KEEPS);
    char *was = part ? NULL : t->list_seen, *out = NULL;
    if (was) t->list_seen = NULL;
    char *now = yc_lead_told(t, l), *news = was ? yc_lead_news(was, now, became, l) : NULL;
    if (part)
        out = yb_printf("[From ycode: the person has this conversation keep the project's list of work. This is not a message of the person. What follows is your part in "
                        "it: it holds from here on, in place of how you worked here before.\n\n%s\n## The list, as it is now\n\n%s]\n\n", part, now);
    else if (was ? news != NULL : l->nworks || t->session || yc_lead_by_hand(l)) {   /* (its part says how a list goes on as people have it: by itself) */
        const bool lines = news && strlen(news) <= NEWS_MOST;
        out = yb_printf("[From ycode: %s It is not a message of the person.\n%s]\n\n", lines ? "the list of work is other than when you last saw it." : "the list of work, as it is now.", lines ? news : now);
    }
    free(part);
    free(news);
    free(now);
    free(was);
    return out;
}

/* Its part, told once and far above, does not hold with the least of the models: asked for two changes in so many words, Claude's haiku at low effort made them itself in 6 of 6
 * conversations, and kept to the list in all 29 that had this line right before the words (2026-12-27). A longer one, or one that speaks of "now", held less often. Since
 * 2026-12-28 it says that one word changed is an item too (asked for one, haiku kept to the list in 2 of 12 without these words, in 18 of 20 with them) and that a mere mention
 * is none: with the first alone, Codex's luna noted a passing remark as work in 3 of 20, and a list begins what is on it by itself; with both in none of 12.
 * Tried without it again on 2026-12-29, with the shorter part: Opus did as well (51 of 51), haiku made the change itself in 10 of 12, and in none of 12 with it. That more
 * about a finished item goes to that item: haiku did so in 4 of 6 with these words, in 1 of 6 without */
static const char REMINDER[] = "[From ycode: you keep the list of work: what the person asks here to have done goes on it (set_work: more about something done before goes to that item, by change), one word changed in a file too, and what they only ask or mention does not: those who do the items change the files.]\n\n";

const char *yc_lead_reminder(const yc_thread *t) { return t->keeps && yc_lead_keeps(t) ? REMINDER : NULL; }

const char *yc_lead_unreminded(const char *text) { return strncmp(text, REMINDER, sizeof REMINDER - 1) ? text : text + sizeof REMINDER - 1; }

void yc_lead_unseen(yc_thread *t) {
    yb_replace(&t->list_seen, NULL);
    if (t->part_told) part_told(t, YC_PART_LOST);
}

/* the person made it the main conversation, or no longer has it be that; or they took over one that did an item, and it may push now: its agent, which
 * was told its part and given its tools and variables as it began, begins anew on the same session, before its next message (one that goes back to no
 * session: on a new one with the conversation so far, yc_session_lost) */
void yc_lead_restart(yc_thread *t) {
    if (!t->drv || (t->keeps == yc_lead_keeps(t) && t->no_push == yc_lead_no_push(t))) return;
    yc_config_keep(t);
    yc_agent_stop(t);
    t->idle_since = 0;
}

bool yc_lead_no_push(const yc_thread *t) { return t->driven > 0 && yc_lead_work_of(t, NULL); }

/* a parameter of git's own: every address it would push to begins with these words then, is nowhere, and stands in what git says of it. Fetching, pulling
 * and cloning are as before. (A remote with a pushurl of its own is not stopped: git leaves those alone. The brief says it in words) */
char **yc_lead_no_push_env(char **env) {
    static const char name[] = "GIT_CONFIG_PARAMETERS=", no[] = "'url./ask-the-person-before-you-push/.pushInsteadOf='";
    int n = 0, at = -1;
    for (; env[n]; n++) if (!strncmp(env[n], name, sizeof name - 1)) at = n;
    char *with = at >= 0 && env[at][sizeof name - 1] ? yb_printf("%s %s", env[at], no) : yb_printf("%s%s", name, no);   /* (the person has some there: kept) */
    if (at >= 0) free(env[at]);
    else {
        env = yb_realloc(env, (size_t)(n + 2) * sizeof *env);
        env[n + 1] = NULL;
        at = n;
    }
    env[at] = with;
    return env;
}

/* ---- what the person said ---- */

/* a message the person wrote: not a report, not another conversation's */
static bool wrote(const yc_item *it) { return !(it->title && !strcmp(it->title, "report")) && !yc_item_carded(it); }

/* what they said with it, NULL nothing: a message, one put into the running turn, their answer to a question. (Into the turn of one that another
 * conversation sent out: it may be that one's, of those before 2026-12-28 no card was kept) */
static const char *spoken(const yc_thread *t, const yc_item *it, size_t *n) {
    static const char form[] = "{\"" YC_QUESTIONS_KEY "\"";
    *n = it->text.len;
    if (it->kind == IT_USER) return wrote(it) ? it->text.p : NULL;
    if (it->kind == IT_STEER) return it->status != TS_SKIPPED && wrote(it) && t->driven <= 0 && t->origin <= 0 ? it->text.p : NULL;
    if (it->kind != IT_PERMISSION || it->resolved != 1 || !it->output || it->text.len < sizeof form - 1 || strncmp(it->text.p, form, sizeof form - 1)) return NULL;
    *n = strlen(it->output);
    return it->output;
}

/* one of their messages, for an item: at most so many bytes, what is left out marked */
static yc_said kept_of(const yc_thread *t, const yc_item *it, size_t most) {
    const size_t keep = yb_utf8_cut(it->text.p, it->text.len, most);
    char *s = yb_strndup(it->text.p, keep);
    if (keep < it->text.len) { char *cut = yb_printf("%s [\xe2\x80\xa6]", s); free(s); s = cut; }
    return (yc_said){ s, t->id, it->seq };
}

int yc_lead_their_words(const yc_thread *t, yc_said out[YC_LEAD_HANDED_SAIDS]) {
    int at[YC_LEAD_HANDED_SAIDS], n = 0;   /* the first; then the last ones, the newest first */
    size_t len;
#define THEIRS(i) (t->items[i].kind != IT_PERMISSION && spoken(t, &t->items[i], &len) && len)
    for (int i = 0; i < t->nitems && !n; i++) if (THEIRS(i)) at[n++] = i;
    for (int i = t->nitems - 1; n && i > at[0] && n < YC_LEAD_HANDED_SAIDS; i--) if (THEIRS(i)) at[n++] = i;
#undef THEIRS
    for (int i = 0; i < n; i++) out[i] = kept_of(t, &t->items[at[i ? n - i : 0]], i ? HANDED_LAST : HANDED_FIRST);
    return n;
}

char *yc_lead_held(const yc_thread *t, const char *folder) {
    char *said[HELD_MESSAGES];
    int n = 0;
    for (int i = t->nitems - 1; i >= 0 && n < HELD_MESSAGES; i--) {
        const yc_item *it = &t->items[i];
        size_t len;
        if (it->kind == IT_TOOL && it->status != TS_FAILED && it->status != TS_SKIPPED && yc_lead_wrote(it->detail, folder)) break;   /* (whatever they said before that is over) */
        const char *s = it->kind == IT_PERMISSION ? NULL : spoken(t, it, &len);
        if (s && len) said[n++] = yb_strndup(s, yb_utf8_cut(s, len, HELD_BYTES));
    }
    char *held = yc_said_held((const char *const *)said, n);
    while (n) free(said[--n]);
    return held;
}

bool yc_lead_person_spoke(const yc_thread *t) {
    for (int i = t->nitems - 1; i >= 0; i--) {
        const yc_item *it = &t->items[i];
        size_t n;
        const bool theirs = spoken(t, it, &n) != NULL;
        if (it->kind == IT_USER) return theirs && yc_from_owner(t->turn_from);
        if (theirs) return true;
    }
    return false;
}

static void hear(yc_lead_heard *h, const char *s, size_t n, int64_t thread, int seq) {
    if (!s || h->bytes >= HEARD_BYTES) return;
    if (n > HEARD_BYTES - h->bytes) n = HEARD_BYTES - h->bytes;
    h->bytes += n;
    size_t len = 0;
    char *f = yc_said_fold(s, n, &len, NULL);
    if (len) {
        if (h->n == h->cap) { h->cap = h->cap ? 2 * h->cap : 32; h->of = yb_realloc(h->of, (size_t)h->cap * sizeof *h->of); }
        yb_buf_append(&h->all, f, len);
        yb_buf_append(&h->all, "", 1);   /* (between two: no folded words hold one) */
        h->of[h->n++] = (yc_lead_heard_one){ h->all.len, thread, seq };
    }
    free(f);
}

void yc_lead_hear(yc_lead_heard *h, const yc_lead *l, const yc_thread *t) {
    memset(h, 0, sizeof *h);
    bool last = true;
    for (int i = t->nitems - 1, k = 0; i >= 0 && k < HEARD_MESSAGES && h->bytes < HEARD_BYTES; i--) {
        const yc_item *it = &t->items[i];
        size_t n;
        const char *s = spoken(t, it, &n);
        if (s) {
            k++;
            hear(h, s, n, t->id, it->seq);
            char *sent = NULL;   /* one translated before it was sent: its agent knows that */
            if (it->kind != IT_PERMISSION && it->detail && yc_send_state(it->detail, strlen(it->detail), &sent) == YC_SEND_DONE && sent) hear(h, sent, strlen(sent), t->id, it->seq);
            free(sent);
        }
        if (last && it->kind == IT_USER) { h->now = h->all.len; last = false; }
    }
    if (last) h->now = h->all.len;
    for (int i = 0; i < l->nworks; i++)   /* those were looked up, or are the person's own, when they were put there */
        for (int j = 0; j < l->works[i]->nsaid; j++) { const yc_said *s = &l->works[i]->said[j]; hear(h, s->text, strlen(s->text), s->thread, s->seq); }
}

bool yc_lead_heard_words(const yc_lead_heard *h, const char *words, int64_t *thread, int *seq) {
    size_t n = 0;
    int chars = 0;
    char *f = yc_said_fold(words, strlen(words), &n, &chars);
    const char *at = n && h->all.len ? yc_said_find(h->all.p, chars < FEW_CHARS ? h->now : h->all.len, f, n) : NULL;
    free(f);
    if (!at) return false;
    int i = 0;
    while (h->of[i].end <= (size_t)(at - h->all.p)) i++;
    *thread = h->of[i].thread;
    *seq = h->of[i].seq;
    return true;
}

void yc_lead_heard_free(yc_lead_heard *h) {
    yb_buf_free(&h->all);
    free(h->of);
    memset(h, 0, sizeof *h);
}
