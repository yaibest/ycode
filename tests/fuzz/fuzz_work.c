/* The list of work (core/lead/, plan 30): any bytes as set_work's arguments, on a list that has an item in every state (the
 * first byte: which of the four; what is set beside); as the person's words and the message they are looked for in, and as what they
 * said of waiting with it, or its agent; as a
 * column of an item's row, and of a list's; as what git says of its files, and of those not committed. A call is refused with a reason or done whole, and
 * after it every item says whom it waits for; what agents are told is text in its bounds; what the clients get is JSON. */
#include "core/lead/lead.h"
#include <stdlib.h>
#include <string.h>

static int over(void *u, int64_t id) { (void)u; return id == 90 ? YC_WORK_MERGED : id == 91 ? YC_WORK_DROPPED : -1; }
static bool said(void *u, const char *words, int64_t *thread, int *seq) {
    size_t n;
    int chars;
    char *f = yc_said_fold(words, strlen(words), &n, &chars);
    const bool yes = yc_said_in(f, n, u, strlen(u));
    free(f);
    *thread = 7;
    *seq = 1;
    return yes;
}
static int64_t where(void *u, yyjson_val *item, char **no) {
    (void)u;
    const char *p = yyjson_get_str(yyjson_obj_get(item, "project"));
    if (!p) return 1;
    if (*p == 'w') return 2;
    *no = yb_strdup("project: there is no such member");
    return 0;
}
static char *who(void *u, const char *name, char **no) {
    (void)u;
    if (*name == 'c') return yb_strdup("{\"agent\":\"c\"}");
    *no = yb_strdup("who: there is no such role or agent");
    return NULL;
}
static const char *name(void *u, int64_t id) { (void)u; return id == 2 ? "web" : "api"; }

static void text(char *s, size_t most) {   /* what an agent reads (taken) */
    if (!s || !yb_utf8_valid(s, strlen(s)) || strlen(s) > most) abort();
    free(s);
}

static void shown(const yc_work *w) {   /* to the clients */
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yc_work_show(d, o, w, false);
    yc_work_show(d, yyjson_mut_obj_add_obj(d, o, "whole"), w, true);
    char *json = yyjson_mut_write(d, 0, NULL);
    if (!json) abort();
    free(json);
    yyjson_mut_doc_free(d);
}

static void call(uint8_t how, const char *json, size_t n) {
    yc_lead *l = yb_calloc(1, sizeof *l);
    l->id = l->project = 1;
    l->thread = how & 4 ? 7 : 0;
    l->mode = how & 8 ? YC_LEAD_AUTO : YC_LEAD_HAND;
    l->together = 1 + (how >> 4) % 3;
    for (int i = 0; i < 2 * YC_WORK_MERGED; i++) {   /* #1 .. #14: twice each state; the second ones wait for others, were held up, taken, stopped */
        yc_work *w = yc_lead_add(l, i + 1);
        w->project = 1 + i % 2;
        w->state = i % YC_WORK_MERGED;
        w->source = (i + (how >> 5)) % 4;
        w->title = yb_strdup("t");
        if (w->state >= YC_WORK_DOING) w->thread = 100 + i;
        const bool untold = w->source == YC_WORK_HANDED && (w->state == YC_WORK_QUEUED || w->state == YC_WORK_DOING);   /* handed over, and nobody knows of it yet */
        if (untold && (w->state == YC_WORK_QUEUED || (how & 8))) w->was = 50 + i;
        if (untold) w->flags = YC_WORKF_TELL;
        if (w->state == YC_WORK_BACK && (how & 16)) w->flags |= YC_WORKF_LOOSE;
        if ((w->state == YC_WORK_BACK || w->state == YC_WORK_STUCK) && (how & 40)) w->flags |= how & 8 ? YC_WORKF_NUDGED : YC_WORKF_SILENT;   /* the main conversation said nothing of it */
        if (i < YC_WORK_MERGED) continue;
        if (w->state <= YC_WORK_QUEUED) w->after[w->nafter++] = 2;
        w->flags |= w->state == YC_WORK_DOING ? YC_WORKF_HALT : w->state == YC_WORK_BACK ? YC_WORKF_TAKEN : 0;
        if (untold && (how & 80)) w->flags |= w->state == YC_WORK_QUEUED ? YC_WORKF_LATER : how & 16 ? YC_WORKF_WAITS | YC_WORKF_LATER : YC_WORKF_WAITS;   /* the person had told it to wait */
        w->fails = YC_WORK_FAILS;
        w->backs = YC_WORK_BACKS;
    }
    const yc_change_ask ask = { .lead = l, .only_add = how & 64, .person_spoke = how & 128, .person = how & 32, .u = "Make the list faster, please.", .over = over, .said = said, .where = where, .who = who };
    yyjson_doc *d = yyjson_read(json, n, 0);
    yb_buf no = { 0 };
    yc_changes c;
    int64_t last = 100;
    const bool ok = yc_changes_read(yyjson_doc_get_root(d), &ask, &c, &no);
    if (ok != !no.len || (no.len && !yb_utf8_valid(no.p, no.len))) abort();
    if (ok) {
        yc_changes_do(l, &c, &last, 5);
        for (int i = 0; i < c.n; i++) {   /* (what was taken is done) */
            const yc_work *w = c.c[i].kind == YC_WC_MERGE ? yc_lead_work(l, c.c[i].id) : NULL;
            if (w && w->state != YC_WORK_MERGED && !(w->state == YC_WORK_DONE && (w->flags & YC_WORKF_LAND))) abort();
        }
        for (int i = 0; i < c.n; i++) if (c.c[i].id && !yc_lead_work(l, c.c[i].id) && c.c[i].id != 90 && c.c[i].id != 91) abort();   /* (a decision may be about one that is over) */
        for (int id = YC_WORK_MERGED + 1; id <= 2 * YC_WORK_MERGED && !(how & 160); id++)   /* (nobody but the person has one of those begin) */
            if ((how & 80) && (id + (how >> 5) - 1) % 4 == YC_WORK_HANDED && (id - 1 - YC_WORK_MERGED == YC_WORK_QUEUED || id - 1 - YC_WORK_MERGED == YC_WORK_DOING) && !yc_work_stays(yc_lead_work(l, id))) abort();
    }
    yc_changes_free(&c);
    yc_lead_sweep(l);
    const yc_lead_view v = { .keeper = how & 64, .project = how & 4 ? name : NULL };
    text(yc_lead_text(l, &v), YC_LEAD_TEXT);
    yc_work *left[YC_WORKS_MAX];
    int nleft = 0;
    for (int i = 0; i < l->nworks; i++) {
        yc_work *w = l->works[i];
        const yc_wait q = yc_work_waits(l, w);
        if (q.whom == YC_FOR_LEAD) { if (w->flags & YC_WORKF_SILENT) abort(); left[nleft++] = w; }
        if (q.whom == YC_FOR_NOBODY || q.why == YC_WAIT_NOTHING || q.why >= YC_WAITS || (i && w->place <= l->works[i - 1]->place)) abort();
        for (int k = 0; k < w->nafter; k++) if (!yc_lead_work(l, w->after[k])) abort();
        if (w->state == YC_WORK_DONE && (w->flags & YC_WORKF_LOOSE)) abort();   /* (nothing of it is committed) */
        text(yc_work_text(l, w, &v), 256u << 10);
        size_t at, len;
        text(yc_work_back(w, &(yc_back){ .said = w->brief, .left = how & 16 ? w->brief : NULL, .cannot = how & 128 ? w->brief : NULL, .nleft = 3, .before = how & 4, .hooks = how & 8, .moved = how & 32 }, &at, &len), YC_LEAD_BACK + YC_LEAD_ACCOUNT);
        const bool tell = w->flags & YC_WORKF_TELL;
        text(yc_work_order(w, &(yc_order){ .git = how & 4, .driver = how & 8, .was = w->was, .here = how & 16, .why = w->report, .same = tell && !w->was, .theirs = tell && w->was,
                                           .told = w->brief, .left = how & 64 ? w->brief : NULL, .nleft = 3, .gone = how & 128 ? "" : NULL }), 128u << 10);
        text(yc_work_word(w, how & 8 ? "wrong" : NULL, how & 16), 128u << 10);
        text(yc_work_before(w), 4096);
        text(yc_work_begin(w), 128u << 10);
        char *reads = yc_work_reads(w);
        if (reads) text(reads, 512);
        shown(w);
    }
    size_t at, len;
    if (nleft) text(yc_lead_nudge(l, left, nleft, &v, &at, &len), YC_LEAD_BACK + 1024);
    for (int i = 0; i < nleft; i++) {   /* it says nothing still: the person's, whatever is asked of it (one that waits for the others to be judged: as they are) */
        if (!yc_work_on(l, left[i], YC_WE_SILENT)) continue;
        if (yc_work_waits(l, left[i]).whom != YC_FOR_PERSON || yc_work_on(l, left[i], YC_WE_NUDGE)) abort();
    }
    yb_buf_free(&no);
    yyjson_doc_free(d);
    yc_lead_free(l);
}

static int lines(void *u, const char *path) { (void)u; return (int)strlen(path); }

static void of_git(const char *in, size_t n) {   /* its first byte: how much of the rest is the first list */
    const size_t all = n - 1, first = all * (uint8_t)in[0] / 255;
    int files;
    char *s = yc_work_files(in + 1, first, in + 1 + first, all - first, lines, NULL, &files);
    int named = 0;
    for (const char *p = s; p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) named++;
    if (files < named || named > YC_WORK_FILES || (files && !s)) abort();
    if (s) text(s, YC_WORK_FILES_MAX);
    const size_t wrote = (all - first) / 2;
    yc_unsaved u;   /* the first list not committed; the rest in two: what its agent wrote, what changed meanwhile */
    yc_work_unsaved(in + 1, first, in + 1 + first, wrote, in + 1 + first + wrote, all - first - wrote, &u);
    for (int k = 0; k < 2; k++) {
        char *these = k ? u.maybe : u.its;
        const int n_of = k ? u.nmaybe : u.nits;
        named = 0;
        for (const char *p = these; p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) named++;
        if (named > n_of || named > YC_LEAD_UNSAVED) abort();
        if (these) text(these, YC_LEAD_TEXT);
    }
    /* which of a worktree's files are committed: the bytes as git's status, and as rows of its own with them for the names */
    yb_buf rows = { 0 };
    for (int k = 0; k < 2; k++) {
        yc_picked p;
        if (k) for (size_t at = 0; at < all; at += 7) {
            static const char *const kinds[] = { "? ", "1 .M N... 1 1 1 0 0 ", "1 .M S.M. 1 1 1 0 0 ", "2 R. N... 1 1 1 0 0 R1 ", "u UU N... 1 1 1 1 0 0 0 ", "1 .M S... 1 " };
            yb_buf_puts(&rows, kinds[(uint8_t)in[1 + at] % 6]);
            yb_buf_append(&rows, in + 1 + at, all - at < 7 ? all - at : 7);
            yb_buf_append(&rows, "", 1);
        }
        yc_work_pick(k ? rows.p : in + 1, k ? rows.len : first, in + 1 + first, all - first, in[0] & 2, NULL, NULL, &p);
        int took = 0;
        for (const char *at = p.take; at && at < p.take + p.ntaken; at += strlen(at) + 1) { if (!*at) abort(); took++; }
        if (took != p.ntake || (p.ntaken && p.take[p.ntaken - 1]) || !p.left != !p.nleft) { if (took != p.ntake || p.left) abort(); }
        if (p.left) text(p.left, YC_LEAD_TEXT);
        free(p.take);
    }
    /* what merging reads: paths of two lists, submodules at another commit (the bytes, and rows of its own), a conflict's marks */
    int nboth = 0;
    char *both = yc_lead_in_both(in + 1, first, in + 1 + first, all - first, 5, &nboth);
    if (!both != !nboth || nboth < 0) abort();
    rows.len = 0;
    for (size_t at = 0; at < all; at += 9) {
        static const char *const kinds[] = { ":160000 160000 0123456789012345678901234567890123456789 abcdef6789012345678901234567890123456789 M", ":000000 160000 0000000000000000000000000000000000000000 abcdef6789012345678901234567890123456789 A",
                                             ":160000 000000 0123456789012345678901234567890123456789 0000000000000000000000000000000000000000 D", ":100644 100644 0 1 M", ":160000 160000 01" };
        yb_buf_puts(&rows, kinds[(uint8_t)in[1 + at] % 5]);
        yb_buf_append(&rows, "", 1);
        yb_buf_append(&rows, in + 1 + at, all - at < 9 ? all - at : 9);
        yb_buf_append(&rows, "", 1);
    }
    for (int k = 0; k < 2; k++) {
        const char *raw = k ? rows.p : in + 1;
        const size_t nraw = k ? rows.len : all;
        yc_sub_at subs[4];
        const int nsubs = yc_lead_subs(raw, nraw, subs, 4);
        if (nsubs < 0 || nsubs > 4) abort();
        for (int i = 0; i < nsubs; i++) {
            if (subs[i].path < raw || subs[i].path + strlen(subs[i].path) >= raw + nraw || !*subs[i].path) abort();
            if (strchr(subs[i].was, ' ') || strchr(subs[i].is, ' ')) abort();
        }
        char *name, *url;   /* (.gitmodules: a name becomes a folder's) */
        yc_lead_sub_named(raw, nraw, nsubs ? subs[0].path : "x", &name, &url);
        char *in = name ? yb_printf("/%s/", name) : NULL;
        if (in && (strstr(in, "//") || strstr(in, "/../") || strstr(in, "/./"))) abort();
        free(in);
        if (url && !name) abort();
        free(name); free(url);
    }
    yc_lead_marks(in, n);
    for (int k = 0; k < 2; k++) {
        char *log = yc_lead_clean(in + 1, first, YC_LEAD_TEXT), *title = yc_lead_clean(in + 1 + first, all - first, YC_WORK_TITLE);
        yc_work one = { .id = 3, .title = title ? title : "t", .state = YC_WORK_DOING };
        text(yc_work_moved(&one, &(yc_moved){ .commits = 1 + in[0], .nboth = nboth, .nconflicts = k ? nboth : 0, .log = in[0] & 4 ? log : NULL, .both = both, .conflicts = k ? both : NULL }), 128u << 10);
        const char *why = log ? yc_work_unready(log) : NULL;
        if (why && (why < log || why > log + strlen(log))) abort();
        free(log);
        free(title);
    }
    free(both);
    char *own = yb_strndup(in + 1, all);
    size_t nown = all;
    yc_work_own(own, &nown, in[0] & 2, in + 1 + first, all - first);
    if (nown > all || (nown && own[nown - 1])) abort();
    free(own);
    yb_buf_free(&rows);
    s = yc_lead_clean(in, n, 100);
    if (s) text(s, 100);
    /* a diff: the bytes as they are, and as the part of a file between two of it */
    s = yc_work_change(in, n, in[0] & 1, "0123456789abcdef", NULL);
    if (!s != !n) abort();
    if (s) text(s, YC_LEAD_DIFF);
    yb_buf diff = { 0 };
    for (int k = 0; k < 3; k++) {
        yb_buf_puts(&diff, k == 1 ? "diff --git \"a/" : "diff --git a/b.c b/b.c\n+x\n ```\n");
        if (k == 1) yb_buf_append(&diff, in, n);
        yb_buf_puts(&diff, "\n");
    }
    s = yc_work_change(diff.p, diff.len, in[0] & 1, NULL, "0123456789abcdef");
    if (!s || strncmp(s, "Its change:\n\n````", 17)) abort();
    text(s, YC_LEAD_DIFF);
    yb_buf_free(&diff);
    char *before = yc_lead_clean(in + 1, first, 2 * YC_WORK_REPORT), *after = yc_lead_clean(in + 1 + first, all - first, 2 * YC_WORK_REPORT);
    s = yc_work_account(before, after);
    if (!s != (!before && !after)) abort();
    if (s) text(s, before && after ? YC_WORK_REPORT : 2 * YC_WORK_REPORT);
    /* the message at the end of what it wrote: the bytes as they are, and with the words before them that say so */
    for (int k = 0; k < 3; k++) {
        char *said = !k ? yb_strdup(before) : yb_printf("%s\n%s%s", before ? before : "", k == 1 ? "Commit message:\n" : "**Commit message:** ```\n", after ? after : ""), *account = NULL;
        char *m = said ? yc_work_message(said, &account) : NULL;
        if (account && strlen(account) > strlen(said)) abort();
        if (m && (!*m || strchr(" \t\r\n", *m))) abort();
        if (m) text(m, YC_WORK_MESSAGE);
        if (account) text(account, 8 * YC_WORK_REPORT);
        free(said);
    }
    free(before);
    free(after);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 2 || size > (256u << 10)) return 0;
    const char *in = (const char *)data + 1;
    const size_t n = size - 1;
    if (data[0] % 4 <= 1) { call(data[0] & 0xfc, in, n); return 0; }
    if (data[0] % 4 == 2 && data[0] >= 128) { of_git(in, n); return 0; }
    if (data[0] % 4 == 2) {   /* the words, a NUL, the message */
        const char *nul = memchr(in, 0, n);
        const size_t words = nul ? (size_t)(nul - in) : n / 2;
        size_t folded, twice;
        int chars, again;
        char *f = yc_said_fold(in, words, &folded, &chars), *g = yc_said_fold(f, folded, &twice, &again);
        if (folded > words || twice != folded || memcmp(f, g, folded) || again != chars || !yb_utf8_valid(f, folded)) abort();
        if (folded && !yc_said_in(f, folded, in, words)) abort();   /* they are in themselves */
        yc_said_in(f, folded, in + words, n - words);
        free(f); free(g);
        char *const said[] = { yb_strndup(in, words), yb_strndup(in + words, (n - words) / 2), yb_strndup(in + words + (n - words) / 2, n - words - (n - words) / 2), NULL, "x" };
        for (int k = 0; k < 3; k++) {
            char *held = yc_said_held((const char *const *)said + k, 5 - k);
            if (held && !*held) abort();
            if (held) text(held, YC_SAID_HELD);
            const char *const unready = yc_work_unready(said[k]);
            if (unready && (unready < said[k] || unready > said[k] + strlen(said[k]))) abort();
            const char *awaits = yc_work_awaits(said[k]);
            if (awaits && (awaits < said[k] || awaits > said[k] + strlen(said[k]))) abort();
        }
        for (int k = 0; k < 3; k++) free(said[k]);
        return 0;
    }
    char *json = yb_strndup(in + 1, n - 1);
    const int part = (uint8_t)in[0] % YC_WJS;
    yc_lead *l = yb_calloc(1, sizeof *l);
    yc_work *a = yc_lead_add(l, 1), *b = yc_lead_add(l, 1);   /* (one id: an item never waits for itself) */
    yc_work_from_json(a, part, json);
    char *once = yc_work_json(a, part);
    yc_work_from_json(b, part, once);
    char *twice = yc_work_json(b, part);
    if (!once != !twice || (once && strcmp(once, twice))) abort();   /* what was read stays as it is */
    free(once); free(twice);
    yb_replace(&a->who, json);
    shown(a);
    char *plan = yc_work_steps(json);   /* as a driver's plan; and what a row has for one */
    int done, of;
    const char *now;
    size_t len;
    if (plan && (!yc_work_step_at(plan, &done, &of, &now, &len) || of > YC_WORK_STEPS || done > of || len > YC_WORK_STEP)) abort();
    if (plan) text(plan, YC_WORK_STEPS * (YC_WORK_STEP + 2));
    yc_work_step_at(json, &done, &of, &now, &len);
    if (now && (now < json || now + len > json + strlen(json))) abort();
    char *words = yc_lead_clean(json, strlen(json), YC_LEAD_TEXT);   /* (as what git says of it comes) */
    text(yc_work_urge(a, words, NULL), (size_t)512 << 10);
    text(yc_work_urge(a, NULL, words), (size_t)512 << 10);
    free(words);
    yc_lead_from_json(l, json);
    if (l->together < 1 || l->together > YC_LEAD_TOGETHER) abort();
    once = yc_lead_json(l);
    yc_lead_from_json(l, once);
    twice = yc_lead_json(l);
    if (!once != !twice || (once && strcmp(once, twice))) abort();
    free(once); free(twice); free(json);
    yc_lead_free(l);
    return 0;
}
