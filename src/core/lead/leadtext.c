/* What agents are told of the list of work (lead.h): the main conversation's part in it, the list and one of its items, the
 * task an item's conversation starts with, and what comes back from it (docs/design/lead/lead.md LD6, worklist.md WL6, WL8).
 * In English, as every word of ycode's to an agent. The wording was tried on real agents before it was built (LD6's trial:
 * without "where the code is" both looked in the project's folder and took what was done for not done). Pure. */
#include "core/lead/lead.h"
#include "core/core_internal.h"   /* yc_fence_len */
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LINE_TITLE 60          /* a title in the list when it is too long whole */
#define BACK_WORDS 1024        /* the person's words, and what done is, in what comes back: the whole is in worklist */
#define BACK_FILES 1536        /* the files' lines there */
#define BACK_LEFT 1024         /* ... and those of what is not committed, and why */

static void put(yb_buf *b, char *s) { yb_buf_puts(b, s); free(s); }   /* (taken) */

/* s on one line, at most max bytes, cut at a character */
static void line(yb_buf *b, const char *s, size_t max) {
    size_t n = s ? strlen(s) : 0, k = yb_utf8_cut(s ? s : "", n, max);
    for (size_t i = 0; i < k; i++) yb_buf_append(b, (unsigned char)s[i] < 0x20 ? " " : s + i, 1);
    if (k < n) yb_buf_puts(b, "\xe2\x80\xa6");
}

/* s with `each` before each of its lines, at most max bytes */
static void quote(yb_buf *b, const char *s, const char *each, size_t max) {
    size_t n = strlen(s), k = yb_utf8_cut(s, n, max);
    for (size_t at = 0; at < k;) {
        size_t e = at + strcspn(s + at, "\n");
        if (e > k) e = k;
        yb_buf_puts(b, each);
        yb_buf_append(b, s + at, e - at);
        if (e == k && k < n) yb_buf_puts(b, " [\xe2\x80\xa6]");
        yb_buf_puts(b, "\n");
        at = e + 1;
    }
}

static void words(yb_buf *b, const yc_work *w, size_t max) {   /* the person's, all of them */
    for (int i = 0; i < w->nsaid; i++) {
        if (i) yb_buf_puts(b, ">\n");
        quote(b, w->said[i].text, "> ", max);
    }
}

/* The last word on one handed over. With "tell me first how you would do it, do not start yet" among their words there Claude and Codex both held to that, and
 * the item ended with a plan (2026-12-27). They are asked about it as they hand it over (yc_said_held); and where that was not noticed, it still holds: its
 * conversation sees that and waits */
#define GO_AHEAD "They have said since that it is to be done now: where they said before to wait, or to show a plan first, that is over."
#define AWAITS "Waiting for the person:"
/* Told as two cases (gpt-6-luna and haiku, low, 2026-12-28; the numbers are in docs/design/lead/lead.md). To the one they said it to: with "go on until it is done. Where they had said to
 * wait, ..." it went on, its plan being shown, luna 5 times of 6 and haiku 2; as this one time of 10 and none of 5. The plan stands above in that conversation: told to repeat it, luna
 * waited no more than 8 times of 15 */
#define TO_WAIT(it) "- They wanted to see how it would be done, to choose, or to say when, before anything is changed, and have not answered since: the files stay as they are until they do. " \
                    "Handing " it " over is not their answer. End your turn with an answer that begins with \"" AWAITS "\" and "
#define GO_ON "Go on with what the person asked for here until it is done: what you have done already counts. " GO_AHEAD " If all of it is done, say so in your account.\n\n"
#define GO_ON_OR_WAIT "What comes next depends on what they said here:\n\n" TO_WAIT("this") "says what they are to decide.\n" \
                      "- Anything else: go on with what they asked for here until it is done; what you have done already counts. Where all of it is done, say so in your account.\n\n"
/* To another one: a sentence for both had luna wait where nobody had said so, 5 times of 10: a question of the one before was open. As this 5 times of 30, and 19 of 20 where they had; what
 * they are to choose from is in that answer (it was not, 4 times of 5). SO_FAR stands behind the conversation before, which comes last and ends with words such as "I will look at it first":
 * without it luna often left it at such words too, and did nothing. With it, it waited 20 times of 20 where it had to and did the work 13 of 20 where not (14 of 30 without); told to go
 * ahead, 19 of 20 (5 of 10). "Now do it, in this turn" there: waited no more than 12 of 15 */
#define SO_FAR "\nThat is how far it had come. What comes next is said at the top of this message"
#define DO_OR_WAIT "What comes next depends on what they said there:\n\n" \
                   "- They asked for it, and said nothing of waiting: do it in this turn. A question of yours that they left open does not hold it up: read the code, and decide.\n" \
                   TO_WAIT("it") "has the plan or the choices in full: it is all they read.\n\n"
/* Codex, as it is without being told more, may not write in .git: what it is then to do, in its own word for it. "Ask for the command to be run outside it"
 * had it ask in words, at the end of its turn, and nothing was committed: 4 times of 5; so 0 of 14 (gpt-6-luna, low, 2026-12-27) */
#define SANDBOX "Where a sandbox keeps git from writing, rerun the command escalated"

/* one handed over in the middle of it: whose it was, before the words in it */
static void began(yb_buf *b, const yc_work *w) {
    put(b, yb_printf("The person began it in a conversation of their own (thread %lld: read_thread has all of it) and handed that over.%s Of what they said there, the first and the last:\n", (long long)w->said[0].thread, w->flags & YC_WORKF_GOAHEAD ? " " GO_AHEAD : ""));
}

/* ---- the main conversation's part ---- */

/* Twelve sentences between the two of them (outcomes.md OC2), since 2026-12-29: what the program sees to is not told, nor what a good model does by itself. The part
 * was four times as long, a sentence for each thing the least of the models had once left out; what it said of splitting had cut a day's work into 17 items, and
 * nothing in it said that whoever judges need not run the tests: two thirds of its time went there. That the program merges since 2026-12-30 took 60 words out, and put 40 in at the end */
char *yc_lead_role_text(bool group, bool can_look) {
    (void)can_look;   /* (its tool says what it is for) */
    yb_buf b = { 0 };
    yb_buf_puts(&b,
        "# You lead this project for the person\n\n"
        "Work is done as outcomes: the items of the list (set_work). Each has one conversation that owns it, in a git worktree of its own; ycode starts it when its turn "
        "comes, and writes to you when it is back.\n\n"
        "- An outcome is a result worth a conversation of its own: hours of work, that the person accepts or turns down as a whole. What they list is what they saw, not the items: find the "
        "few results behind it, and put each thing under the one it serves, small ones of one kind together. The steps are its owner's to find.\n"
        "- Tell the owner what is wanted, how one can tell that it is reached (done), what is out of scope, and what the person has settled. Not how to do it.\n"
        "- What the person says later about an outcome goes to its owner, finished and merged or not: change that item, with their words in said. Add a new one only for a new "
        "result.\n"
        "- Hold what comes back against the person's words: look at the change, and at what was really run. When something they asked for is missing, wrong or not shown to work, return it and "
        "say all of it at once; what would not bother them goes in watch, and it passes. You write no code, not one word of it, and run no tests: that is the owner's, and nobody leads while you do.\n"
        "- Decide what can be undone, and note it (decided). Ask the person before what cannot be undone, and when their words allow two results that differ much.\n"
        "- Speak to the person of outcomes, in their language, as you write titles: what is reached, what is stuck, what they are to decide. They see the list beside this "
        "conversation.\n");
    if (group) yb_buf_puts(&b, "\nAn item is done in one member of the group (project). A result that needs two members is an item in each, the one that provides first.\n");
    yb_buf_puts(&b, "\nWhat passed goes into the main branch when the person says so: name it in set_work's merge, and in then what they want done once it is in (push it). ycode merges it, not you; its owner settles what comes up. "
        "Pushing and releasing are asked for on their own, and you do them yourself: an owner cannot push. Where something checks what was pushed (CI), start_task watches it for you, with every_seconds: start it right after the push, and end your turn. "
        "What it finds wrong goes back to the owner of the outcome it is about, merged or not: judge it with return and the part of the log that says it. Mended and merged, tell the person; pushing it is asked for again.\n");
    /* last, where it is minded most: without it luna did the work itself 3 times of 10, with it 0 of 12 (2026-12-30; Claude does not either way) */
    yb_buf_puts(&b, "\nWhat the person wants done, also when they say to do it now, you put on the list (set_work): there it starts, with its owner. You change no file of the project yourself.\n");
    return yb_buf_take(&b);
}

/* ---- the list, an item ---- */

static const char *reader_or(const yc_lead_view *v, const char *you, const char *other) { return v->keeper ? you : other; }

static void where(yb_buf *b, const yc_work *w) {   /* its code, before it is merged */
    if (w->tree && !(w->flags & YC_WORKF_EMPTY)) put(b, yb_printf("; its code is in %s%s%s", w->tree, w->branch ? ", branch " : "", w->branch ? w->branch : ""));
}

static void waits(yb_buf *b, const yc_lead *l, const yc_work *w, const yc_lead_view *v) {
    const yc_wait q = yc_work_waits(l, w);
    switch (q.why) {
    case YC_WAIT_TAKEN: yb_buf_puts(b, "the person took its conversation over"); break;
    case YC_WAIT_PERMIT: yb_buf_puts(b, "its conversation waits for the person to allow something"); break;
    case YC_WAIT_STOPPED: yb_buf_puts(b, "the person stopped it"); break;
    case YC_WAIT_HELD:
        yb_buf_puts(b, "the person had told its conversation to wait with it: begins when they say so");
        if (w->report && *w->report) { yb_buf_puts(b, "; it waits for: "); line(b, w->report, 200); }
        break;
    case YC_WAIT_YES: yb_buf_puts(b, "nobody asked for it yet: waits for the person's yes"); break;
    case YC_WAIT_LATER: yb_buf_puts(b, "put off by the person"); break;
    case YC_WAIT_GONE:
        put(b, yb_printf("what it was to build on, #%lld%s%s%s, is not done after all: %s", (long long)q.item, w->gone_title ? " (" : "", w->gone_title ? w->gone_title : "",
                         w->gone_title ? ")" : "", reader_or(v, "give it an after anew (or none), or drop it", "to be decided")));
        break;
    case YC_WAIT_AFTER:
        yb_buf_puts(b, "starts after ");
        for (int i = 0; i < w->nafter; i++) {
            const yc_work *a = yc_lead_work(l, w->after[i]);
            put(b, yb_printf("%s#%lld%s", i ? ", " : "", (long long)w->after[i], a && a->state == YC_WORK_DONE ? a->flags & YC_WORKF_LAND ? " (passed, being merged)" : " (passed, to be merged)" : ""));
        }
        break;
    case YC_WAIT_COMMAND: yb_buf_puts(b, "waits for the person to agree to its repository's setup command"); break;
    case YC_WAIT_START: yb_buf_puts(b, "waits for the person to start it"); break;
    case YC_WAIT_PAUSE: yb_buf_puts(b, "waits: the list is stopped"); break;
    case YC_WAIT_PILE: yb_buf_puts(b, "starts when those that are back have been judged"); break;
    case YC_WAIT_ROOM: yb_buf_puts(b, "starts when one being done is finished"); break;
    case YC_WAIT_CROWD: yb_buf_puts(b, "waits for a place: as many agents are at work in ycode, all projects together, as its settings allow at once"); break;
    case YC_WAIT_CLASH: put(b, yb_printf("starts after #%lld, which may change the same files", (long long)q.item)); break;
    case YC_WAIT_NOW: yb_buf_puts(b, "starts now"); break;
    case YC_WAIT_TREE: yb_buf_puts(b, "its worktree is being made"); break;
    case YC_WAIT_LIMIT: yb_buf_puts(b, "its agent's account is at its limit: it goes on by itself"); break;
    case YC_WAIT_NET: yb_buf_puts(b, "its connection was lost: it goes on by itself"); break;
    case YC_WAIT_WORK: yb_buf_puts(b, "being done"); break;
    case YC_WAIT_JUDGE:
        yb_buf_puts(b, w->flags & YC_WORKF_LOOSE ? "back, nothing of it committed" : "back");
        yb_buf_puts(b, reader_or(v, w->flags & YC_WORKF_SILENT ? ": to be judged" : ": waits for your verdict", ", to be judged"));
        break;
    case YC_WAIT_STUCK: {
        char *why = v->words && w->report ? v->words(w->report) : NULL;
        yb_buf_puts(b, "held up: ");
        line(b, why ? why : w->report && *w->report ? w->report : "it did not say why", 200);
        free(why);
        break;
    }
    case YC_WAIT_LOOK: yb_buf_puts(b, "passed; the person is to look at it"); where(b, w); break;
    case YC_WAIT_MERGE: yb_buf_puts(b, "passed; merged when the person says so"); where(b, w); break;
    case YC_WAIT_LAND: yb_buf_puts(b, "passed; ycode is merging it"); break;
    case YC_WAIT_BUSY: yb_buf_puts(b, "passed; ycode merges it when no conversation is at work in the project's folder"); break;
    case YC_WAIT_CATCH: yb_buf_puts(b, "passed; the main branch had moved, and its owner looks at what came in before ycode merges it"); break;
    case YC_WAIT_LANDS: put(b, yb_printf(w->state == YC_WORK_DONE ? "passed; ycode merges it after #%lld" : "starts when #%lld is merged", (long long)q.item)); break;
    case YC_WAIT_UNMERGED: {
        char *why = v->words && w->unmerged ? v->words(w->unmerged) : NULL;
        yb_buf_puts(b, "passed, and could not be merged; before the person: ");
        line(b, why ? why : w->unmerged ? w->unmerged : "git did not say why", 300);
        free(why);
        where(b, w);
        break;
    }
    default: yb_buf_puts(b, w->state == YC_WORK_MERGED ? "merged" : w->state == YC_WORK_DROPPED ? "dropped" : "finished"); break;
    }
    const bool thread = w->thread && q.why != YC_WAIT_TREE, silent = v->keeper && (w->flags & YC_WORKF_SILENT);
    if (!thread && !silent) return;
    yb_buf_puts(b, " (");
    if (thread) put(b, yb_printf("thread %lld", (long long)w->thread));
    if (silent) put(b, yb_printf("%sput before the person, as you said nothing of it: %s still counts", thread ? "; " : "", q.why == YC_WAIT_JUDGE ? "your verdict" : "what you decide"));
    yb_buf_puts(b, ")");
}

static void item_line(yb_buf *b, const yc_lead *l, const yc_work *w, const yc_lead_view *v, size_t title) {
    const char *project = v->project ? v->project(v->u, w->project) : NULL;
    put(b, yb_printf("#%lld ", (long long)w->id));
    line(b, w->title, title);
    if (project) { yb_buf_puts(b, " ["); line(b, project, 80); yb_buf_puts(b, "]"); }
    yb_buf_puts(b, " | ");
    waits(b, l, w, v);
    yb_buf_puts(b, "\n");
}

/* how it goes on: the first line, by itself. What it says holds for all of them; news compares it (yc_lead_news) */
static void goes(yb_buf *b, const yc_lead *l) {
    if (yc_lead_mode(l) == YC_LEAD_HAND) yb_buf_puts(b, "The person starts the items: each waits until they say so.\n");
    else if (yc_lead_paused(l) == YC_LEAD_PAUSED) yb_buf_puts(b, "The list is stopped: nothing new starts until the person says that it goes on. What is being done is finished.\n");
    else if (yc_lead_paused(l)) put(b, yb_printf("The list stopped by itself, as %d items in a row were held up: nothing new starts until one of them is back, or the person says that it goes on.\n", YC_LEAD_ROW));
    else if (l->together > 1) put(b, yb_printf("Items start by themselves, in this order, up to %d at once.\n", l->together));
    else yb_buf_puts(b, "Items start by themselves, in this order, one at a time.\n");
}

char *yc_lead_text(const yc_lead *l, const yc_lead_view *v) {
    yb_buf b = { 0 };
    if (!l->nworks) {
        goes(&b, l);
        yb_buf_puts(&b, "The list is empty: nothing is left to do.\n");
        return yb_buf_take(&b);
    }
    for (int pass = 0; pass < 2; pass++) {   /* titles whole; too long: cut */
        b.len = 0;
        goes(&b, l);
        put(&b, yb_printf("The list, in order (%d unfinished):\n", l->nworks));
        for (int i = 0; i < l->nworks; i++) item_line(&b, l, l->works[i], v, pass ? LINE_TITLE : YC_WORK_TITLE);
        if (b.len <= YC_LEAD_TEXT) return yb_buf_take(&b);
    }
    size_t end = YC_LEAD_TEXT - 80;   /* (room for the last line) */
    while (end && b.p[end - 1] != '\n') end--;
    int left = 0;
    for (size_t i = end; i < b.len; i++) left += b.p[i] == '\n';
    b.len = end;
    put(&b, yb_printf("(and %d more: worklist with id for one of them)\n", left));
    return yb_buf_take(&b);
}

static void who_text(yb_buf *b, const char *json) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0);
    yyjson_val *o = yyjson_doc_get_root(d);
    static const char *const keys[] = { "role", "agent", "model", "thought_level", "mode" };
    for (size_t i = 0, n = 0; i < sizeof keys / sizeof keys[0]; i++) {
        const char *v = yyjson_get_str(yyjson_obj_get(o, keys[i]));
        if (!v) continue;
        put(b, yb_printf("%s%s%s", n++ ? ", " : "", i < 2 ? "" : i == 2 ? "model " : i == 3 ? "effort " : "mode ", v));
    }
    yyjson_doc_free(d);
}

static void field(yb_buf *b, const char *name, const char *text, size_t max) {   /* at most max bytes of it */
    if (!text || !*text) return;
    const bool one = !strchr(text, '\n');
    put(b, yb_printf("%s:%s", name, one ? " " : "\n"));
    if (one) { line(b, text, max); yb_buf_puts(b, "\n"); }
    else quote(b, text, "  ", max);
}

#define WHOLE_BRIEF 4096       /* one of the list, asked for: what the one who asks wrote themselves, and its files, are what is cut */
#define WHOLE_FILES 3072

char *yc_work_text(const yc_lead *l, const yc_work *w, const yc_lead_view *v) {
    yb_buf b = { 0 };
    item_line(&b, l, w, v, YC_WORK_TITLE);
    if (w->nsaid) {
        if (w->source == YC_WORK_HANDED) began(&b, w);
        else yb_buf_puts(&b, "In the person's words:\n");
        words(&b, w, YC_WORK_SAID_MAX / (size_t)w->nsaid);
    } else yb_buf_puts(&b, w->source == YC_WORK_AGREED ? "An agent's idea, the person said yes to it.\n" : w->source == YC_WORK_HANDED ? "The person handed over the conversation that does it.\n" : "An agent's idea.\n");
    field(&b, "Done when", w->done, YC_WORK_DONE_MAX);
    field(&b, "Brief", w->brief, WHOLE_BRIEF);
    field(&b, "Touches", w->touches, WHOLE_FILES);
    if (w->who) { yb_buf_puts(&b, "Done by: "); who_text(&b, w->who); yb_buf_puts(&b, "\n"); }
    if (w->flags & YC_WORKF_LOOK) yb_buf_puts(&b, w->flags & YC_WORKF_SEEN ? "The person looked at it.\n" : "The person is to look at it themselves.\n");
    if (w->tree) put(&b, yb_printf("Worktree: %s%s%s\n", w->tree, w->branch ? ", branch " : "", w->branch ? w->branch : ""));
    if (w->backs) put(&b, yb_printf("Returned %d time%s.\n", w->backs, w->backs == 1 ? "" : "s"));
    if (w->fails) put(&b, yb_printf("Held up %d time%s.\n", w->fails, w->fails == 1 ? "" : "s"));
    field(&b, "Files changed", w->files, WHOLE_FILES);
    if (w->state != YC_WORK_STUCK) field(&b, "Its own account", w->report, YC_WORK_REPORT);   /* (stuck: its line has it) */
    field(&b, "To keep in mind", w->watch, YC_WORK_DONE_MAX);
    return yb_buf_take(&b);
}

char *yc_lead_over_text(yc_work *const *w, int n, const yc_lead_view *v) {
    if (!n) return yb_strdup("Nothing is finished yet.\n");
    yb_buf b = { 0 };
    yb_buf_puts(&b, "Finished, the last first:\n");
    for (int i = 0; i < n; i++) {
        const char *project = v->project ? v->project(v->u, w[i]->project) : NULL;
        char when[32] = "";
        struct tm at;
        yb_localtime(w[i]->ended, &at);
        if (w[i]->ended > 0 && !strftime(when, sizeof when, " %Y-%m-%d %H:%M", &at)) when[0] = 0;
        put(&b, yb_printf("#%lld ", (long long)w[i]->id));
        line(&b, w[i]->title, YC_WORK_TITLE);
        if (project) { yb_buf_puts(&b, " ["); line(&b, project, 80); yb_buf_puts(&b, "]"); }
        put(&b, yb_printf(" | %s%s", w[i]->state == YC_WORK_DROPPED ? "dropped" : "merged", when));
        if (w[i]->thread) put(&b, yb_printf(" (thread %lld)", (long long)w[i]->thread));
        yb_buf_puts(&b, "\n");
    }
    return yb_buf_take(&b);
}

/* ---- what of it is other than it was ---- */

typedef struct { int64_t id; const char *at; size_t len; } row;

static int rows_of(const char *text, row r[YC_WORKS_MAX]) {   /* its items' lines, "#12 ..." */
    int n = 0;
    for (const char *p = text; *p && n < YC_WORKS_MAX;) {
        const size_t len = strcspn(p, "\n");
        int64_t id = 0;
        int k = 1;
        for (; *p == '#' && p[k] >= '0' && p[k] <= '9' && k < 19; k++) id = id * 10 + (p[k] - '0');
        if (id && p[k] == ' ') r[n++] = (row){ id, p, len };
        p += len + (p[len] == '\n');
    }
    return n;
}

static int row_at(const row *r, int n, int64_t id) {
    for (int i = 0; i < n; i++) if (r[i].id == id) return i;
    return -1;
}

static size_t first_line(const char *text) { return *text == '#' ? 0 : strcspn(text, "\n"); }   /* how the list goes on (goes) */

char *yc_lead_news(const char *was, const char *now, int (*state)(void *u, int64_t id), void *u) {
    row a[YC_WORKS_MAX], b[YC_WORKS_MAX];
    int64_t order[YC_WORKS_MAX * 2];   /* what it would be if none was moved: those that were there, then the new */
    const int na = rows_of(was, a), nb = rows_of(now, b);
    int n = 0;
    yb_buf out = { 0 };
    const size_t how = first_line(now);
    if (how && (how != first_line(was) || memcmp(was, now, how))) { yb_buf_append(&out, now, how); yb_buf_puts(&out, "\n"); }
    for (int i = 0; i < na; i++) {
        if (row_at(b, nb, a[i].id) >= 0) { order[n++] = a[i].id; continue; }
        const int s = state(u, a[i].id);
        if (s != YC_WORK_MERGED && s != YC_WORK_DROPPED) continue;
        size_t title = 0;   /* (up to what it waited for) */
        while (title < a[i].len && strncmp(a[i].at + title, " | ", 3)) title++;
        yb_buf_append(&out, a[i].at, title);
        yb_buf_puts(&out, s == YC_WORK_MERGED ? " | merged\n" : " | dropped\n");
    }
    for (int i = 0; i < nb; i++) {
        const int k = row_at(a, na, b[i].id);
        if (k < 0) order[n++] = b[i].id;
        if (k >= 0 && a[k].len == b[i].len && !memcmp(a[k].at, b[i].at, b[i].len)) continue;
        yb_buf_append(&out, b[i].at, b[i].len);
        yb_buf_puts(&out, "\n");
    }
    bool moved = false;
    for (int i = 0; i < nb && i < n && !moved; i++) moved = order[i] != b[i].id;   /* (each of now's is in it, once) */
    if (moved) {
        yb_buf_puts(&out, "The order is now: ");
        for (int i = 0; i < nb; i++) put(&out, yb_printf("%s#%lld", i ? ", " : "", (long long)b[i].id));
        yb_buf_puts(&out, "\n");
    }
    return out.len ? yb_buf_take(&out) : NULL;
}

/* ---- to and from the conversation that does one ---- */

#define BEFORE_FILES 12        /* files named of one it builds on */
#define BEFORE_WATCH 400       /* bytes of what is to be kept in mind of it */

char *yc_work_before(const yc_work *w) {
    yb_buf b = { 0 };
    put(&b, yb_printf("- #%lld ", (long long)w->id));
    line(&b, w->title, YC_WORK_TITLE);
    if (w->thread) put(&b, yb_printf(" (thread %lld)", (long long)w->thread));
    yb_buf_puts(&b, "\n");
    int n = 0;
    for (const char *p = w->files; p && *p; n++) {   /* ("path +12 -3" a line: the paths) */
        size_t e = strcspn(p, "\n"), path = e;
        for (int k = 0; k < 2; k++) { size_t sp = path; while (sp && p[sp - 1] != ' ') sp--; if (sp > 1) path = sp - 1; }
        if (n < BEFORE_FILES) { yb_buf_puts(&b, n ? ", " : "  it changed "); yb_buf_append(&b, p, path); }
        p += e + (p[e] == '\n');
    }
    if (n > BEFORE_FILES) put(&b, yb_printf(" and %d more", n - BEFORE_FILES));
    if (n) yb_buf_puts(&b, "\n");
    if (w->watch) { yb_buf_puts(&b, "  to keep in mind: "); line(&b, w->watch, BEFORE_WATCH); yb_buf_puts(&b, "\n"); }
    return yb_buf_take(&b);
}

/* what of it is other than its conversation was told */
static void anew(yb_buf *b, const yc_work *w) {
    if (w->untold & YC_WH_TITLE) { yb_buf_puts(b, "It is now: "); line(b, w->title, YC_WORK_TITLE); yb_buf_puts(b, "\n\n"); }
    if ((w->untold & YC_WH_SAID) && w->told < w->nsaid) {
        yb_buf_puts(b, "The person said besides:\n\n");
        for (int i = w->told; i < w->nsaid; i++) { if (i > w->told) yb_buf_puts(b, ">\n"); quote(b, w->said[i].text, "> ", YC_WORK_SAID_MAX); }
        yb_buf_puts(b, "\n");
    }
    if ((w->untold & YC_WH_DONE) && w->done) { yb_buf_puts(b, "It is done when:\n\n"); quote(b, w->done, "", YC_WORK_DONE_MAX); yb_buf_puts(b, "\n"); }
    if ((w->untold & YC_WH_BRIEF) && w->brief) { yb_buf_puts(b, "To begin from:\n\n"); quote(b, w->brief, "", YC_WORK_BRIEF_MAX); yb_buf_puts(b, "\n"); }
}

/* after it was merged: what others did since is not in its worktree */
#define BRING_MAIN "Before anything else merge the main branch into this worktree's branch, with git, and update its submodules if there are any: that has what you did, and what others did since. " SANDBOX "."

char *yc_work_word(const yc_work *w, const char *wrong, bool person) {
    yb_buf b = { 0 };
    if (person && wrong) {   /* their own words, as if written to it */
        yb_buf_puts(&b, wrong);
        if (w->again == 2) yb_buf_puts(&b, "\n\n[From ycode: the item is in the main branch since. " BRING_MAIN "]");
        if (!w->untold) return yb_buf_take(&b);
        put(&b, yb_printf("\n\n[From ycode: what is asked of item #%lld has changed as well.]\n\n", (long long)w->id));
        anew(&b, w);
        return yb_buf_take(&b);
    }
    if (!wrong && w->again) {   /* it was finished */
        put(&b, yb_printf("[From ycode: the person has more to say about item #%lld, which you finished%s. This is not a message of theirs; their words are below.]\n\n", (long long)w->id, w->again == 2 ? ", and which is in the main branch since" : ""));
        anew(&b, w);
        if (w->again == 2) yb_buf_puts(&b, BRING_MAIN " ");
        yb_buf_puts(&b, w->tree ? "Do it, and end your turn as before: an account, then \"Commit message:\" and the message." : "Do it, and end your turn with an account as before.");
        return yb_buf_take(&b);
    }
    if (!wrong) put(&b, yb_printf("[From ycode: what is asked of item #%lld has changed, by %s.]\n\n", (long long)w->id, person ? "the person" : "the main conversation"));
    else {
        put(&b, yb_printf("[From ycode: the main conversation on item #%lld, which you %s. This is not a message of the person.]\n\n", (long long)w->id,
                         w->again == 2 ? "finished, and which is in the main branch since: it does not hold after all" : w->again ? "finished: it does not hold after all" : "do"));
        yb_buf_puts(&b, wrong);
        yb_buf_puts(&b, "\n\n");
        if (w->again == 2) yb_buf_puts(&b, BRING_MAIN "\n\n");
    }
    anew(&b, w);
    yb_buf_puts(&b, wrong ? w->tree ? "See to all of it, and end your turn as before: an account, then \"Commit message:\" and the message." : "See to all of it, and end your turn with an account as before." : "Bring what you have done in line with it.");
    return yb_buf_take(&b);
}

/* its files, a line each, as many as there is room for; all: how many in all, where w->files has not all of them */
static void changed(yb_buf *b, const yc_work *w, int all) {
    int n = 0;
    const size_t from = b->len;
    for (const char *p = w->files; p && *p; n++) {
        const size_t e = strcspn(p, "\n");
        if (n == YC_LEAD_FILES || b->len - from + e + 3 > BACK_FILES) {
            int more = 0;
            for (const char *q = p; *q; q += strcspn(q, "\n"), q += *q == '\n') more++;
            put(b, yb_printf("  (and %d more)\n", all > n + more ? all - n : more));
            return;
        }
        yb_buf_puts(b, "  ");
        yb_buf_append(b, p, e);
        yb_buf_puts(b, "\n");
        p += e + (p[e] == '\n');
    }
}

char *yc_work_begin(const yc_work *w) {
    yb_buf b = { 0 };
    put(&b, yb_printf("[From ycode: the person says that item #%lld begins now. This is not a message of theirs.]\n\n", (long long)w->id));
    if (w->untold) { yb_buf_puts(&b, "What is asked of it has changed as well:\n\n"); anew(&b, w); }
    yb_buf_puts(&b, "What they said before of waiting, or of a plan first, is over: do it, and end your turn as you were told to.");
    return yb_buf_take(&b);
}

/* what stands after `head` ("Words:") where an account begins with it; NULL it does not */
static const char *begins(const char *said, const char *head) {
    if (!said) return NULL;
    said += strspn(said, " \t\r\n#*_>`");
    const size_t n = strlen(head) - 1;   /* (but its colon) */
    if (strncasecmp(said, head, n)) return NULL;
    said += n;
    said += strspn(said, " *_`");
    if (*said == ':') said++;
    else if (!strncmp(said, "\xef\xbc\x9a", 3)) said += 3;
    else return NULL;
    return said + strspn(said, " \t\r\n*_");
}

#define UNREADY "Not ready:"
const char *yc_work_unready(const char *said) { return begins(said, UNREADY); }

const char *yc_work_awaits(const char *said) {
    if (!(said = begins(said, AWAITS))) return NULL;
    static const char *const nothing[] = { "no", "none", "nothing", "nobody", "n/a", "无", "没有", "不需要", "不用" }, *const ends[] = { "。", "，", "；", "！", "—", "–" };
    for (size_t i = 0; i < sizeof nothing / sizeof *nothing; i++) {   /* that word and no more: filled in like a form, by one that did it all */
        const size_t n = strlen(nothing[i]);
        if (strncasecmp(said, nothing[i], n)) continue;
        const char *next = said + n + strspn(said + n, " ");
        if (!*next || strchr(next > said + n ? "-(" : ".,;:!*_\r\n", *next)) return NULL;
        for (size_t k = 0; k < sizeof ends / sizeof *ends; k++) if (!strncmp(next, ends[k], strlen(ends[k]))) return NULL;
    }
    return said;
}

/* of those not committed, the reasons, a line each; what does not fit is counted */
static void reasons(yb_buf *b, const char *left, int n) {
    size_t used = 0;
    int k = 0;
    for (const char *p = left; p && *p; k++) {
        const size_t e = strcspn(p, "\n");
        if (used + e > BACK_LEFT) break;
        yb_buf_puts(b, "  ");
        yb_buf_append(b, p, e);
        yb_buf_puts(b, "\n");
        used += e;
        p += e + (p[e] == '\n');
    }
    if (n > k) put(b, yb_printf("  (and %d more)\n", n - k));
}

/* gpt-6-luna, low, told so after a turn that ended with nothing committed: committed it 7 times of 7 (2026-12-27) */
char *yc_work_urge(const yc_work *w, const char *left, const char *why) {
    yb_buf b = { 0 };
    put(&b, yb_printf("[From ycode: nothing of item #%lld is committed. This is not a message of the person.]\n\n", (long long)w->id));
    if (w->tree) put(&b, yb_printf("Changed in %s%s%s, and not committed:\n", w->tree, w->branch ? ", branch " : "", w->branch ? w->branch : ""));
    changed(&b, w, 0);
    if (why) { yb_buf_puts(&b, "\nycode could not commit it: "); line(&b, why, 400); yb_buf_puts(&b, "\n"); }
    else if (left) { yb_buf_puts(&b, "\nycode does not commit this by itself:\n"); reasons(&b, left, 0); }
    yb_buf_puts(&b, "\nWhat is not committed cannot be merged: commit what belongs to the item there now. " SANDBOX ": that is what asks the person, words at the end of a turn do "
                    "not. Leave what does not belong to it, and name it in your account. What you wrote before is passed on with it: add only what is new.");
    return yb_buf_take(&b);
}

static void paths_in(yb_buf *b, const char *paths, int n) {   /* those there is room for; of n */
    int k = 0;
    for (const char *p = paths; p && *p; k++) {
        const size_t e = strcspn(p, "\n");
        yb_buf_puts(b, "  ");
        yb_buf_append(b, p, e);
        yb_buf_puts(b, "\n");
        p += e + (p[e] == '\n');
    }
    if (n > k) put(b, yb_printf("  (and %d more)\n", n - k));
}

char *yc_work_moved(const yc_work *w, const yc_moved *m) {
    yb_buf b = { 0 };
    put(&b, yb_printf("[From ycode: item #%lld passed and is to be merged. This is not a message of the person.]\n\n", (long long)w->id));
    if (m->log) {
        put(&b, yb_printf("The main branch has moved since you began, so ycode merged it into this worktree's branch%s. What came in, %d %s:\n", m->nconflicts ? ", as far as that goes" : "", m->commits, m->commits == 1 ? "commit" : "commits"));
        paths_in(&b, m->log, m->commits);
    } else yb_buf_puts(&b, "This worktree's branch is otherwise than when you finished: something was committed to it since.\n");
    if (m->nboth) { yb_buf_puts(&b, "\nFiles that both of you changed:\n"); paths_in(&b, m->both, m->nboth); }
    if (m->nconflicts) {
        yb_buf_puts(&b, "\nIn conflict:\n");
        paths_in(&b, m->conflicts, m->nconflicts);
        yb_buf_puts(&b, "Settle these in the files, so that both hold (a submodule: merge and commit inside it). As they are when your turn ends, ycode commits them and finishes the merge: do not commit, and do not abort it.\n");
    }
    yb_buf_puts(&b, "\nDoes what you made still hold? Look at what came in where it meets yours, and decide what has to be run again. Mend what does not hold, leaving the files uncommitted as before.\n\n"
                    "End your turn with a line or two on what you looked at and ran; then it is merged, and nobody looks at it before. If it must not be merged as it is, begin with \"" UNREADY "\" and why.");
    return yb_buf_take(&b);
}

char *yc_work_account(const char *first, const char *then) {
    static const char between[] = "\n\n---\n\n";
    const size_t a = first ? strlen(first) : 0, b = then ? strlen(then) : 0;
    if (!a || !b) return a || b ? yb_strdup(a ? first : then) : NULL;
    const size_t second = yb_utf8_cut(then, b, YC_WORK_REPORT / 4), room = YC_WORK_REPORT - second - (sizeof between - 1);
    return yb_printf("%.*s%s%.*s", (int)yb_utf8_cut(first, a, room), first, between, (int)second, then);
}

/* the first words to the conversation that takes one over from the person's own */
static void from_theirs(yb_buf *b, const yc_work *w, const yc_order *o) {
    if (o->was) put(b, yb_printf("The person began it in another conversation (thread %lld: read_thread) and handed it over, to be finished here.", (long long)o->was));
    else yb_buf_puts(b, "The person began it in another conversation, which is deleted; it is to be finished here.");
    if (w->flags & YC_WORKF_GOAHEAD) yb_buf_puts(b, " " GO_AHEAD);
    if (o->here) yb_buf_puts(b, " Its commits and changes are in this folder: look at them first.");
    else if (o->gone) put(b, yb_printf(" The folder it worked in is gone%s%s.", *o->gone ? "; what it committed may still be on the branch " : "", o->gone));
    else if (o->git && o->was) yb_buf_puts(b, " That one worked in the project's own folder; you are in a worktree of its own, which has what is committed there and nothing else.");
    if (o->told) yb_buf_puts(b, " What was said and done in it is at the end of this message: go on from there.");
    yb_buf_puts(b, "\n\n");
    if (!(w->flags & YC_WORKF_GOAHEAD)) yb_buf_puts(b, DO_OR_WAIT);
    if (!o->left) return;
    yb_buf_puts(b, "Not committed in the project's folder, and so not here (that conversation's doing, or another's):\n\n");
    int n = 1;
    for (const char *p = o->left; (p = strchr(p, '\n')); p++) n++;
    quote(b, o->left, "- ", BACK_FILES * 4);
    if (o->nleft > n) put(b, yb_printf("- (and %d more)\n", o->nleft - n));
    yb_buf_puts(b, "\nRead them there when what you do needs them, and leave them as they are.\n\n");
}

/* what the person said of it elsewhere, to the conversation they said the rest in */
static void said_besides(yb_buf *b, const yc_work *w) {
    int n = 0;
    for (int i = 0; i < w->nsaid; i++) {
        if (w->said[i].thread == w->thread) continue;
        yb_buf_puts(b, n++ ? ">\n" : "The person said besides:\n\n");
        quote(b, w->said[i].text, "> ", YC_WORK_SAID_MAX);
    }
    if (n) yb_buf_puts(b, "\n");
}

/* What the person reads of an item in the list is its conversation's last message. The order is in English, but for their words, and so was the account of Claude's haiku then: 11
 * times of 12 with "in the language of the person's words", 10 to 12 with that put in five other ways and places, the language named or not. Named in the system prompt as well
 * it was in Chinese 11 times of 12 (10 there alone, put as here; 2 and 8 in two other ways; none with Claude Code's own setting for it). Low effort, 2026-12-28; Codex's luna
 * needed none of this. The numbers are in docs/design/lead/lead.md */
static const char *tongue(const yc_work *w) {
    const char *seen = NULL;
    for (int i = 0; i < w->nsaid && !seen; i++) seen = yc_lang_seen(w->said[i].text, strlen(w->said[i].text));
    return seen || !w->title ? seen : yc_lang_seen(w->title, strlen(w->title));
}

char *yc_work_reads(const yc_work *w) {
    const char *in = tongue(w);
    return in ? yb_printf("The person you work for reads %s. The last message of each of your turns is what they read: write it in %s, whatever language the messages you get, the "
                          "code and the commit message are in.", in, in) : NULL;
}

char *yc_work_order(const yc_work *w, const yc_order *o) {
    yb_buf b = { 0 };
    put(&b, yb_printf(o->same ? "[From ycode: the person handed this conversation over to the main conversation: it is item #%lld of this project's list of work from now on. This is not a message of the person.]\n\n# "
                              : "[From ycode: item #%lld of this project's list of work. This conversation is for it alone.]\n\n# ", (long long)w->id));
    line(&b, w->title, YC_WORK_TITLE);
    yb_buf_puts(&b, "\n\n");
    if (o->same) {
        yb_buf_puts(&b, w->flags & YC_WORKF_GOAHEAD ? GO_ON : GO_ON_OR_WAIT);
        said_besides(&b, w);
    } else {
        if (o->theirs) from_theirs(&b, w, o);
        if (w->nsaid) { yb_buf_puts(&b, o->theirs ? "What the person said, of that conversation the first and the last:\n\n" : "What the person said:\n\n"); words(&b, w, YC_WORK_SAID_MAX); yb_buf_puts(&b, "\n"); }
        if (w->nsaid && !o->theirs && w->source == YC_WORK_HANDED) yb_buf_puts(&b, w->flags & YC_WORKF_GOAHEAD ? GO_AHEAD "\n\n" : DO_OR_WAIT);   /* (the one that was told so has not finished it) */
    }
    if (w->done || !(o->same || o->theirs)) {   /* (nobody said it of a conversation handed over: its words are what there is) */
        yb_buf_puts(&b, "It is done when:\n\n");
        quote(&b, w->done ? w->done : w->title, "", YC_WORK_DONE_MAX);
    }
    if (w->brief) { yb_buf_puts(&b, "\n## Where to begin\n\n"); yb_buf_puts(&b, w->brief); yb_buf_puts(&b, "\n"); }
    if (o->was && !o->theirs) {
        put(&b, yb_printf("\nAnother conversation (thread %lld: read_thread) worked on it before you: ", (long long)o->was));
        if (o->here) yb_buf_puts(&b, "its commits and changes are in this folder. Look at them first.\n");
        else put(&b, yb_printf("its folder is gone%s%s%s. Look there first.\n", w->branch ? ", what it committed may still be on the branch " : "", w->branch ? w->branch : "", w->branch ? "" : ", what it said is there"));
        if (o->why) { yb_buf_puts(&b, "It was held up: "); line(&b, o->why, 400); yb_buf_puts(&b, "\n"); }
    }
    if (o->wrong) {
        yb_buf_puts(&b, "\nIt was returned to that one too often, so look at it with your own eyes: its way may be what is wrong. What was still wrong:\n\n");
        quote(&b, o->wrong, "  ", YC_WORK_BRIEF_MAX);
    }
    if (o->before) { yb_buf_puts(&b, "\nIt builds on, already merged:\n"); yb_buf_puts(&b, o->before); }
    if (o->intro) { yb_buf_puts(&b, "\nWhat this project is (written from its repository, it may be out of date):\n"); quote(&b, o->intro, "  ", 2048); }
    yb_buf_puts(&b, "\n## How\n\n");
    yb_buf_puts(&b, "- This outcome is yours, from finding out to ready to merge, and so is what comes up about it later.\n"
                    "- How to do it is yours to decide. Begin with what you are least sure of.\n"
                    "- Say your steps before you begin, and each time you go on to the next (ycode's set_steps; without it, your own plan): the person sees there how far it is.\n"
                    "- Finished means that you have shown it to work: run what shows it, after your last change, and say what you did not try. Nobody runs it again for you.\n"
                    "- Stay inside the outcome. What else you see that should be changed goes into your account, not into the code.\n");
    if (o->project) {
        yb_buf_puts(&b, "- You are in \"");
        line(&b, o->project, 200);
        yb_buf_puts(&b, "\", one of the repositories of a product. The others are for others to change: what is needed there goes into your account.\n");
    }
    yb_buf_puts(&b, "- What can be changed back later, decide yourself and say so in your account. ");
    yb_buf_puts(&b, o->driver ? "What cannot (data deleted, something published, a shared database changed), ask with tell_driver, wait true, before you do it.\n"
                              : "What cannot (data deleted, something published, a shared database changed), end your turn with the question before you do it.\n");
    if (o->git && o->same && w->tree) put(&b, yb_printf("- Its code is in %s%s%s. ", w->tree, w->branch ? ", branch " : "", w->branch ? w->branch : ""));
    else yb_buf_puts(&b, o->git ? "- " : "- You work in the project's own folder, with no copy to go back to: change only what the item needs.\n");
    if (o->git) yb_buf_puts(&b, "Leave your changes in the files and do not commit them: when your turn ends, ycode commits them to this worktree's branch, with the message you give it. It runs "
                                "none of the repository's git hooks: what those check, check yourself. Merging and pushing are the person's to say.\n");
    yb_buf_puts(&b, "\nEnd your turn when it is done, with an account for the one who judges it: what you did, what you did not do or did not try, what you decided for the "
                    "person and how that is changed back, what else you saw. ");
    const char *in = tongue(w);
    if (in) put(&b, yb_printf("Write it in %s, as the person does: they read it in the list.\n", in));
    else yb_buf_puts(&b, "In the language of the person's words.\n");
    if (o->git) yb_buf_puts(&b, "\nWhenever you end a turn and have changed files, the message to commit them with stands at the very end, after a line \"Commit message:\". Write it as this repository's own are written (git log).\n");
    if (o->theirs && o->told) {
        yb_buf_puts(&b, "\n## What was said and done in the conversation before\n\n");
        yb_buf_puts(&b, o->told);
        yb_buf_puts(&b, w->flags & YC_WORKF_GOAHEAD ? SO_FAR ".\n" : SO_FAR ": one of the two, by what they said here.\n");
    }
    return yb_buf_take(&b);
}

char *yc_work_back(const yc_work *w, const yc_back *k, size_t *at, size_t *len) {
    yb_buf b = { 0 };
    const bool stuck = w->state == YC_WORK_STUCK;
    put(&b, yb_printf("[From ycode: item #%lld of the list is %s. This is not a message of the person.]\n#%lld ", (long long)w->id, stuck ? "held up" : "back", (long long)w->id));
    line(&b, w->title, YC_WORK_TITLE);
    if (k->project) { yb_buf_puts(&b, " ["); line(&b, k->project, 80); yb_buf_puts(&b, "]"); }
    if (w->thread) put(&b, yb_printf(" (thread %lld)", (long long)w->thread));
    yb_buf_puts(&b, "\n");
    if (k->facts) { yb_buf_puts(&b, k->facts); yb_buf_puts(&b, "\n"); }
    if (k->moved) yb_buf_puts(&b, "It had passed and was to be merged. The main branch had moved: ycode brought it in, and this is what its owner says. Once it passes again, it is merged.\n");
    if (w->nsaid) {
        if (w->source == YC_WORK_HANDED) began(&b, w);
        else yb_buf_puts(&b, "The person's words:\n");
        words(&b, w, BACK_WORDS / (size_t)w->nsaid);
    }
    if (w->done) { yb_buf_puts(&b, "Done when: "); line(&b, w->done, BACK_WORDS); yb_buf_puts(&b, "\n"); }
    if (w->tree) put(&b, yb_printf("Its code: %s%s%s\n", w->tree, w->branch ? ", branch " : "", w->branch ? w->branch : ""));
    if (k->ahead > 0 || k->dirty > 0) {
        if (k->ahead >= 0) put(&b, yb_printf("Commits: %d. ", k->ahead));
        put(&b, yb_printf("Files changed and not committed: %d.\n", k->dirty > 0 ? k->dirty : 0));
    } else if (k->ahead == 0) yb_buf_puts(&b, "Nothing was changed in its files.\n");
    changed(&b, w, k->files);
    if (k->cannot) { yb_buf_puts(&b, "ycode could not commit it: "); line(&b, k->cannot, 400); yb_buf_puts(&b, "\n"); }
    else if (k->left) { yb_buf_puts(&b, "Not committed, and so not part of what would be merged:\n"); reasons(&b, k->left, k->nleft); }
    if (k->before > 0) put(&b, yb_printf("Not counted: %d not committed either, and just so before it was begun (its setup's, most likely).\n", k->before));
    if (k->hooks) yb_buf_puts(&b, "Committed by ycode, with none of the repository's git hooks run: what those check may not have been checked.\n");
    if (k->ran && !stuck) yb_buf_puts(&b, k->ran);
    if (k->said) { yb_buf_puts(&b, "The person said to it directly:\n"); quote(&b, k->said, "> ", BACK_WORDS); }
    const char *tail = !stuck && (w->flags & YC_WORKF_LOOSE) ? "\n\nNothing of it is committed, though it was told to: nothing could be merged, so it cannot pass. Its account may say why. Return it with "
                                                                "set_work, with how to go on: to be committed, or, where those files are not its work, to be put back. When it cannot commit, ask the person."
                     : !stuck ? "\n\nJudge it with set_work: pass, or return with everything that is wrong."
                     : w->thread ? "\n\nIt goes on only when you do something with set_work: judge it with return and what to do (its conversation goes on), start it again "
                                   "(another one takes it over, in the same worktree; change with who says which), or drop it. When none of these helps, ask the person."
                                 : "\n\nIt goes on only when you do something with set_work: start it again (change with who gives it to someone else), or drop it. When neither "
                                   "helps, ask the person.";
    const char *report = stuck && k->why ? k->why : w->report;
    if (report) {
        const size_t all = strlen(report), room = b.len + strlen(tail) + 200 + YC_LEAD_ACCOUNT < YC_LEAD_BACK ? YC_LEAD_BACK - b.len - strlen(tail) - 200 : YC_LEAD_ACCOUNT;
        const size_t n = yb_utf8_cut(report, all, room);
        yb_buf_puts(&b, stuck ? "Why:\n\n" : "Its own account (the worker's words, not the person's):\n\n");
        *at = b.len;
        *len = n;
        yb_buf_append(&b, report, n);
        if (n < all) put(&b, yb_printf(" [\xe2\x80\xa6]\n(cut here: worklist with id %lld has it whole)", (long long)w->id));
    } else {
        *at = b.len;
        *len = 0;
        yb_buf_puts(&b, "It ended without a word.");
    }
    if (k->change && !stuck && !(w->flags & YC_WORKF_LOOSE)) { yb_buf_puts(&b, "\n\n"); yb_buf_puts(&b, k->change); }
    yb_buf_puts(&b, tail);
    return yb_buf_take(&b);
}

char *yc_lead_in_main(const yc_work *w, const char *root) {
    yb_buf b = { 0 };
    put(&b, yb_printf("[From ycode: item #%lld is in the main branch now. This is not a message of the person.]\n\n#%lld ", (long long)w->id, (long long)w->id));
    line(&b, w->title, YC_WORK_TITLE);
    if (root) put(&b, yb_printf(", in %s", root));
    yb_buf_puts(&b, "\n\nWhat the person wants done now that it is in, as you noted it when you had it merged:\n");
    quote(&b, w->then, "> ", YC_WORK_DONE_MAX);
    yb_buf_puts(&b, "\nDo it now. A push is not the end of it: find out whether something checks what was pushed (CI: see the README, .github), and have start_task look at how that went, again and again (every_seconds) until there is a result. Then end your turn.");
    return yb_buf_take(&b);
}

char *yc_lead_nudge(const yc_lead *l, yc_work *const *w, int n, const yc_lead_view *v, size_t *at, size_t *len) {
    yb_buf b = { 0 };
    bool back = false, loose = false, stuck = false;
    if (n == 1) yb_buf_puts(&b, "[From ycode: this item of the list still waits for you. This is not a message of the person.]\n\n");
    else put(&b, yb_printf("[From ycode: these %d items of the list still wait for you. This is not a message of the person.]\n\n", n));
    *at = b.len;
    bool room = true;
    for (int i = 0; i < n; i++) {
        back |= w[i]->state == YC_WORK_BACK;
        loose |= w[i]->state == YC_WORK_BACK && (w[i]->flags & YC_WORKF_LOOSE);
        stuck |= w[i]->state == YC_WORK_STUCK;
        const size_t was = b.len;
        if (room) item_line(&b, l, w[i], v, YC_WORK_TITLE);
        if (!room || b.len - *at <= YC_LEAD_BACK) continue;
        room = false;
        b.len = was;
        put(&b, yb_printf("(and %d more: worklist)\n", n - i));
    }
    *len = b.len - *at;
    put(&b, yb_printf("\nNothing happens to %s until you decide with set_work.", n == 1 ? "it" : "them"));
    if (back) yb_buf_puts(&b, " Judge what is back now: pass, or return with everything that is wrong.");
    if (loose) yb_buf_puts(&b, " One with nothing committed cannot pass: return it.");
    if (stuck) yb_buf_puts(&b, " What is held up goes on when you judge it with return and what to do, or start it again; or drop it.");
    yb_buf_puts(&b, " What ycode told you when it stopped is above; worklist with its id has all of an item. Where you asked the person and they have not answered yet, leave it as it is: "
                    "it is put before them next.");
    return yb_buf_take(&b);
}

/* ---- what git says, as an item keeps it ---- */

char *yc_lead_clean(const char *s, size_t n, size_t max) {
    yb_buf b = { 0 };
    for (size_t at = 0; s && at < n && s[at];) {
        size_t len = 1;
        bool good = (unsigned char)s[at] < 0x80;
        for (; !good && len < 4 && at + len < n;) good = yb_utf8_valid(s + at, ++len);
        if (!good) len = 1;
        if (b.len + len > max) break;
        yb_buf_append(&b, good ? s + at : "?", len);
        at += len;
    }
    return b.len ? yb_buf_take(&b) : NULL;
}

char *yc_lead_path(const char *path, size_t len) {   /* on one line, whatever is in it; NULL nothing */
    char *name = yc_lead_clean(path, len, 4096);
    for (char *p = name; p && *p; p++) if ((unsigned char)*p < 0x20 || *p == 0x7f) *p = ' ';
    return name;
}

/* one more: named while there is room */
static void file(yb_buf *b, const char *path, size_t len, int added, int removed, int *n) {
    if (!len || (*n)++ >= YC_WORK_FILES) return;
    char *name = yc_lead_path(path, len), counts[40];
    if (!name) return;
    yb_snprintf(counts, sizeof counts, " +%d -%d", added, removed);
    if (b->len + strlen(name) + strlen(counts) + 1 <= YC_WORK_FILES_MAX) {
        if (b->len) yb_buf_puts(b, "\n");
        yb_buf_puts(b, name);
        yb_buf_puts(b, counts);
    }
    free(name);
}

static int lines_of(const char *p, const char *end) {   /* a number, "-" (a file of bytes, not lines) none; no more than an int */
    long n = 0;
    while (p < end && *p >= '0' && *p <= '9' && n < 100000000) n = n * 10 + (*p++ - '0');
    return (int)n;
}

char *yc_work_files(const char *stat, size_t nstat, const char *others, size_t nothers, int (*lines)(void *u, const char *path), void *u, int *n) {
    yb_buf b = { 0 };
    *n = 0;
    for (size_t at = 0; stat && at < nstat;) {   /* "12\t3\tpath", a NUL */
        const char *row = stat + at, *end = memchr(row, 0, nstat - at);
        if (!end) break;   /* (cut short: no whole path) */
        const char *second = memchr(row, '\t', (size_t)(end - row)), *path = second ? memchr(second + 1, '\t', (size_t)(end - second - 1)) : NULL;
        if (path) file(&b, path + 1, (size_t)(end - path - 1), lines_of(row, second), lines_of(second + 1, path), n);
        at = (size_t)(end - stat) + 1;
    }
    for (size_t at = 0; others && at < nothers;) {   /* a path, a NUL */
        const char *row = others + at, *end = memchr(row, 0, nothers - at);
        if (!end) break;
        const bool named = *n < YC_WORK_FILES && end > row;
        file(&b, row, (size_t)(end - row), named && lines ? lines(u, row) : 0, 0, n);
        at = (size_t)(end - others) + 1;
    }
    return b.len ? yb_buf_take(&b) : NULL;
}

/* ---- its change, for the one who judges it ---- */

#define CHANGE_NAMED 10        /* files too long to be there: named; the rest counted */
#define CHANGE_WORDS 1024      /* kept for those names and what is said around */
#define DIFF_OF "diff --git "

static bool begins_part(const char *p, const char *end) { return (size_t)(end - p) >= sizeof DIFF_OF - 1 && !memcmp(p, DIFF_OF, sizeof DIFF_OF - 1); }

static const char *part_end(const char *p, const char *end) {   /* where the next file's begins. (A line of a file has a sign or a space before it) */
    while ((p = memchr(p, '\n', (size_t)(end - p)))) if (begins_part(++p, end)) return p;
    return end;
}

static void part_name(yb_buf *b, const char *p, const char *end) {   /* "diff --git a/X b/X", in quotes where git had to: X */
    if (!begins_part(p, end)) return;
    p += sizeof DIFF_OF - 1;
    const char *nl = memchr(p, '\n', (size_t)(end - p));
    const size_t all = (size_t)((nl ? nl : end) - p);
    const char *half = p + all / 2 + 1;   /* (both are as long, a space between them) */
    if (all < 5 || !(all & 1)) return;
    size_t len = all / 2;
    if (*half == '"' && len > 4) { half++; len -= 2; }
    char *name = yc_lead_path(half + 2, len - 2);
    if (name && b->len + strlen(name) + 2 < CHANGE_WORDS - 300) { if (b->len) yb_buf_puts(b, ", "); yb_buf_puts(b, name); }   /* (no room for it: counted) */
    free(name);
}

static void as_text(yb_buf *b, const char *s, size_t n) {   /* a byte that is no text as '?': as long as it was */
    for (size_t at = 0; at < n;) {
        size_t len = 1;
        bool good = s[at] && (unsigned char)s[at] < 0x80;
        for (; !good && len < 4 && at + len < n && s[at];) good = yb_utf8_valid(s + at, ++len);
        if (!good) len = 1;
        yb_buf_append(b, good ? s + at : "?", len);
        at += len;
    }
}

/* Why it is there: told to look for itself, in seven ways, the cheapest model caught 8 of 26 that were wrong while their account said all is done (it did not
 * look, or saw its tests pass); asked to say in its verdict what it saw, it made that up. With the change before it: 12 of 12; with a file named that it is to
 * read, and the command: 6 of 6 (gpt-6-luna, low, 2026-12-27) */
char *yc_work_change(const char *diff, size_t n, bool cut, const char *base, const char *tip) {
    if (!diff || !n) return NULL;
    yb_buf in = { 0 }, names = { 0 }, b = { 0 };
    int left = 0, named = 0;
    for (const char *p = diff, *end = diff + n, *next; p < end; p = next) {
        next = part_end(p, end);
        if (!(cut && next == end) && in.len + (size_t)(next - p) <= YC_LEAD_DIFF - CHANGE_WORDS) { as_text(&in, p, (size_t)(next - p)); continue; }
        const size_t was = names.len;
        if (left++ < CHANGE_NAMED) part_name(&names, p, next);
        named += names.len > was;
    }
    if (in.len) {
        char fence[64];
        const int run = yc_fence_len(in.p, in.len, '`', 3), k = run < 60 ? run : 60;
        memset(fence, '`', (size_t)k);
        fence[k] = 0;
        put(&b, yb_printf("Its change:\n\n%sdiff\n", fence));
        yb_buf_append(&b, in.p, in.len);
        if (in.p[in.len - 1] != '\n') yb_buf_puts(&b, "\n");
        yb_buf_puts(&b, fence);
    }
    if (left) {
        yb_buf_puts(&b, in.len ? "\n\nToo long for here: " : "Its change is too long for here: read it");
        if (in.len) {
            if (named) yb_buf_append(&b, names.p, names.len);
            if (cut) yb_buf_puts(&b, named ? " and more" : "the rest of it");
            else if (left > named) put(&b, yb_printf(named ? " and %d more" : "%d files", left - named));
            yb_buf_puts(&b, cut || left > 1 ? ". Read them" : ". Read it");
        }
        put(&b, yb_printf(" in its worktree before you judge it (git diff %.10s %.10s).", base ? base : "", tip ? tip : ""));
    }
    yb_buf_free(&in);
    yb_buf_free(&names);
    return yb_buf_take(&b);
}
